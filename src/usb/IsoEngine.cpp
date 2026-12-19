#include "usb/IsoEngine.h"

#include <avrt.h>

#include <algorithm>
#include <future>
#include <cstdio>
#include <cstring>

namespace umc22::usb {
namespace {

std::string errorText(const char* what, DWORD err) {
    char buf[160];
    std::snprintf(buf, sizeof buf, "%s failed (error %lu)", what, err);
    return buf;
}

void updateMin(std::atomic<uint32_t>& a, uint32_t v) {
    uint32_t cur = a.load(std::memory_order_relaxed);
    while (v < cur && !a.compare_exchange_weak(cur, v, std::memory_order_relaxed)) {}
}
void updateMax(std::atomic<uint32_t>& a, uint32_t v) {
    uint32_t cur = a.load(std::memory_order_relaxed);
    while (v > cur && !a.compare_exchange_weak(cur, v, std::memory_order_relaxed)) {}
}

} // namespace

bool IsoEngine::setupStream(Stream& s, bool playback, std::string* error) {
    const auto& model = device_->model();
    const AltSetting* alt = model.findStreaming(playback, config_.channels, config_.rate);
    if (!alt || alt->channels != config_.channels || alt->bitResolution != 16) {
        if (error) {
            char buf[128];
            std::snprintf(buf, sizeof buf, "%s does not support %u Hz %u-channel 16-bit",
                          playback ? "playback" : "capture", config_.rate, config_.channels);
            *error = buf;
        }
        return false;
    }
    s.iface = alt->interfaceNumber;
    s.endpoint = alt->dataEndpoint()->address;
    s.alt = alt->alternate;
    s.active = true; // alt chosen; buffers are registered in allocateStream()
    return true;
}

bool IsoEngine::allocateStream(Stream& s, bool playback, std::string* error) {
    WINUSB_PIPE_INFORMATION_EX pipe{};
    if (!device_->queryPipe(s.iface, s.endpoint, pipe)) {
        if (error) *error = errorText("WinUsb_QueryPipeEx", GetLastError());
        return false;
    }
    s.maxPacket = pipe.MaximumBytesPerInterval;

    const uint32_t wake = std::max<uint32_t>(1, config_.wakeMs);
    uint32_t transfers = 0, packetsPer = 0;
    if (playback) {
        // Batch only when every packet is exactly wMaxPacketSize (WinUSB packetizes OUT that way).
        const bool batch = scheduler_.isConstant() && scheduler_.maxFramesPerPacket() * frameBytes_ == s.maxPacket;
        playPacketsPerTransfer_ = batch ? wake : 1;
        // Refilled when capture wakes us (every `wake` ms): keep two wake periods plus 4 ms queued
        // so a short scheduling hiccup (another process starting/exiting) never starves the DAC.
        const uint32_t queue = std::max(config_.queueMs, 2 * wake + 4);
        const uint32_t queueRounded = (queue + wake - 1) / wake * wake;
        packetsPer = playPacketsPerTransfer_;
        transfers = queueRounded / packetsPer;
        playGroup_ = wake / packetsPer; // transfers per wake-up
    } else {
        // Many small transfers in flight cost no latency (each completes as soon as its packets
        // arrive) but give the thread slack before data is lost: at least 8 wake periods and
        // about 48 ms (16 ms at a 2 ms wake was not enough while a busy DAW competed for the CPU).
        packetsPer = wake;
        transfers = std::max<uint32_t>(8, (48 + wake - 1) / wake);
    }

    s.buffer.assign(static_cast<size_t>(transfers) * packetsPer * s.maxPacket, 0);
    if (!WinUsb_RegisterIsochBuffer(device_->handle(s.iface), s.endpoint, s.buffer.data(),
                                    static_cast<ULONG>(s.buffer.size()), &s.bufferHandle)) {
        if (error) *error = errorText("WinUsb_RegisterIsochBuffer", GetLastError());
        return false;
    }
    s.transfers.resize(transfers);
    for (uint32_t i = 0; i < transfers; ++i) {
        auto& t = s.transfers[i];
        t.offset = i * packetsPer * s.maxPacket;
        t.packets = packetsPer;
        t.ov.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (!playback) t.iso.resize(packetsPer);
    }
    s.next = 0;
    return true;
}

void IsoEngine::releaseStream(Stream& s) {
    if (!s.active) return;
    if (s.bufferHandle) WinUsb_AbortPipe(device_->handle(s.iface), s.endpoint);
    for (auto& t : s.transfers) {
        DWORD n = 0;
        if (t.ov.hEvent) {
            WinUsb_GetOverlappedResult(device_->handle(s.iface), &t.ov, &n, TRUE);
            CloseHandle(t.ov.hEvent);
        }
    }
    if (s.bufferHandle) WinUsb_UnregisterIsochBuffer(s.bufferHandle);
    s.bufferHandle = nullptr;
    s.transfers.clear();
}

void IsoEngine::releaseAll() {
    releaseStream(cap_);
    releaseStream(play_);
    // Zero-bandwidth alts release the USB bandwidth (only possible once no buffer is registered).
    if (cap_.active) device_->selectAlt(cap_.iface, 0);
    if (play_.active) device_->selectAlt(play_.iface, 0);
    cap_ = Stream{};
    play_ = Stream{};
}

bool IsoEngine::submitCapture(Transfer& t, bool continueStream) {
    ResetEvent(t.ov.hEvent);
    const ULONG len = t.packets * cap_.maxPacket;
    if (WinUsb_ReadIsochPipeAsap(cap_.bufferHandle, t.offset, len, continueStream, t.packets, t.iso.data(), &t.ov) ||
        GetLastError() == ERROR_IO_PENDING)
        return true;
    return false;
}

void IsoEngine::fillPlayback(Transfer& t) {
    uint32_t frames = 0;
    for (uint32_t p = 0; p < t.packets; ++p) frames += scheduler_.next();
    callback_->render(reinterpret_cast<int16_t*>(play_.buffer.data() + t.offset), frames);
    t.length = frames * frameBytes_;
    stats_.playedFrames.fetch_add(frames, std::memory_order_relaxed);
}

bool IsoEngine::submitPlayback(Transfer& t, bool continueStream) {
    ResetEvent(t.ov.hEvent);
    if (WinUsb_WriteIsochPipeAsap(play_.bufferHandle, t.offset, t.length, continueStream, &t.ov) ||
        GetLastError() == ERROR_IO_PENDING)
        return true;
    return false;
}

bool IsoEngine::onCaptureDone() {
    auto& t = cap_.transfers[cap_.next];
    DWORD n = 0;
    const bool ok = WinUsb_GetOverlappedResult(device_->handle(cap_.iface), &t.ov, &n, FALSE);
    bool broken = false; // the stream lost its place: restart at the current frame, not "continue"
    if (!ok) {
        const DWORD e = GetLastError();
        if (e == ERROR_IO_INCOMPLETE) return true;
        if (isFatal(e)) return giveUp(1, e);
        noteFirstFailure(1, e, 0);
        stats_.capturePacketErrors.fetch_add(t.packets, std::memory_order_relaxed);
        broken = true;
    } else {
        for (const auto& d : t.iso) {
            if (d.Status != 0) {
                noteFirstFailure(2, 0, static_cast<uint32_t>(d.Status));
                stats_.capturePacketErrors.fetch_add(1, std::memory_order_relaxed);
                continue;
            }
            const uint32_t frames = d.Length / frameBytes_;
            if (!frames) continue;
            updateMin(stats_.minCaptureFrames, frames);
            updateMax(stats_.maxCaptureFrames, frames);
            callback_->captured(reinterpret_cast<const int16_t*>(cap_.buffer.data() + t.offset + d.Offset), frames);
            stats_.capturedFrames.fetch_add(frames, std::memory_order_relaxed);
        }
    }
    if (!noteResult(captureFailures_, broken)) return giveUp(5, 0);
    if (broken || !submitCapture(t, true)) return restartStream(cap_, false);
    cap_.next = (cap_.next + 1) % cap_.transfers.size();
    return true;
}

// The stream missed its frames (thread starved, or a transfer failed). Resubmitting one transfer
// "as soon as possible" would put it out of order with those still queued, so restart the whole
// ring cleanly: abort, drain, requeue every transfer in order from the next free frame.
bool IsoEngine::restartStream(Stream& s, bool playback) {
    stats_.streamRestarts.fetch_add(1, std::memory_order_relaxed);
    if (playback) stats_.playbackRestarts.fetch_add(1, std::memory_order_relaxed);
    WINUSB_INTERFACE_HANDLE h = device_->handle(s.iface);
    WinUsb_AbortPipe(h, s.endpoint);
    for (auto& t : s.transfers) {
        DWORD n = 0;
        WinUsb_GetOverlappedResult(h, &t.ov, &n, TRUE);
    }
    s.next = 0;
    for (size_t i = 0; i < s.transfers.size(); ++i) {
        auto& t = s.transfers[i];
        if (playback) fillPlayback(t);
        if (!(playback ? submitPlayback(t, i != 0) : submitCapture(t, i != 0)))
            return giveUp(playback ? 4 : 2, GetLastError());
    }
    return true;
}

bool IsoEngine::isFatal(DWORD e) {
    // ERROR_GEN_FAILURE is deliberately not fatal: on a full-speed audio stream it is usually a
    // single bad packet. The stream is restarted; a device that is really gone keeps failing and
    // trips the consecutive-failure limit instead.
    return e == ERROR_DEVICE_NOT_CONNECTED || e == ERROR_BAD_COMMAND ||
           e == ERROR_FILE_NOT_FOUND || e == ERROR_OPERATION_ABORTED;
}

void IsoEngine::noteFirstFailure(uint32_t where, uint32_t error, uint32_t usbdStatus) {
    if (stats_.firstFailWhere.load(std::memory_order_relaxed)) return;
    stats_.firstFailError.store(error, std::memory_order_relaxed);
    stats_.firstFailStatus.store(usbdStatus, std::memory_order_relaxed);
    stats_.firstFailWhere.store(where, std::memory_order_relaxed);
}

bool IsoEngine::giveUp(uint32_t reason, uint32_t error) {
    stats_.lostReason.store(reason, std::memory_order_relaxed);
    stats_.lostError.store(error, std::memory_order_relaxed);
    return false;
}

bool IsoEngine::noteResult(uint32_t& failures, bool failed) {
    // One failed transfer is a glitch: the ring restart below fixes it. Several in a row mean the
    // stream is stuck in a state a ring restart can't clear (seen at 44.1 kHz: every restart failed
    // again until 100 had gone by, about a second of broken sound). Report it as lost after 4: the
    // service checks the device is still there and reopens the stream from scratch, which works,
    // in a few hundredths of a second. A really unplugged or wedged device takes the same path.
    // Counted per stream: with one shared counter every good capture transfer reset it, so a
    // playback stream failing on every refill restarted forever and drained the output (silence
    // until a manual restart, found 2026-12-19).
    failures = failed ? failures + 1 : 0;
    return failures < 4;
}

bool IsoEngine::onPlaybackGroupDone() {
    for (uint32_t g = 0; g < playGroup_; ++g) {
        auto& t = play_.transfers[play_.next];
        DWORD n = 0;
        bool broken = false;
        if (!WinUsb_GetOverlappedResult(device_->handle(play_.iface), &t.ov, &n, TRUE)) {
            const DWORD e = GetLastError();
            if (isFatal(e)) return giveUp(3, e);
            noteFirstFailure(3, e, (t.length << 16) | (t.offset & 0xFFFF));
            broken = true;
        }
        if (!noteResult(playbackFailures_, broken)) return giveUp(5, 0);
        if (broken) return restartStream(play_, true);
        fillPlayback(t);
        if (!submitPlayback(t, true)) return restartStream(play_, true);
        play_.next = (play_.next + 1) % play_.transfers.size();
    }
    return true;
}

bool IsoEngine::start(WinUsbDevice& device, const IsoConfig& config, IsoCallback& callback, std::string* error) {
    stop();
    device_ = &device;
    callback_ = &callback;
    config_ = config;
    frameBytes_ = 2u * config.channels;
    scheduler_.reset(config.rate);
    stats_.capturedFrames = 0;
    stats_.playedFrames = 0;
    stats_.capturePacketErrors = 0;
    stats_.streamRestarts = 0;
    stats_.playbackRestarts = 0;
    stats_.wakeups = 0;
    captureFailures_ = 0;
    playbackFailures_ = 0;
    stats_.lostReason = 0;
    stats_.maxWaitUs = 0;
    stats_.firstFailWhere = 0;
    stats_.maxBusyUs = 0;
    LARGE_INTEGER f;
    QueryPerformanceFrequency(&f);
    qpcFreq_ = f.QuadPart;
    stats_.lostError = 0;
    stats_.minCaptureFrames = UINT32_MAX;
    stats_.maxCaptureFrames = 0;

    // Everything that issues I/O runs on the engine thread. Windows cancels a thread's pending I/O
    // when it exits, and WinUSB's isoch buffer registration goes with it: registering from a
    // short-lived caller (a pipe or thread-pool thread) made every later transfer fail with
    // ERROR_INVALID_PARAMETER the moment that thread ended.
    stopEvent_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    std::promise<bool> ready;
    std::string prepareError;
    thread_ = std::thread([this, &ready, &prepareError] {
        const bool ok = prepare(&prepareError);
        running_ = ok;
        ready.set_value(ok);
        if (ok) run();
        releaseAll();
        if (lost_) callback_->deviceLost();
    });
    if (!ready.get_future().get()) {
        thread_.join();
        CloseHandle(stopEvent_);
        stopEvent_ = nullptr;
        if (error) *error = prepareError;
        return false;
    }
    return true;
}

bool IsoEngine::prepare(std::string* error) {
    lost_ = false;
    // WinUSB rejects alt-setting changes (ERROR_BUSY) while any isoch buffer is registered on the
    // device, so select both alt settings before registering either buffer.
    bool ok = (!config_.capture || setupStream(cap_, false, error)) && (!config_.playback || setupStream(play_, true, error));
    if (ok && cap_.active) ok = device_->selectAlt(cap_.iface, cap_.alt);
    if (ok && play_.active) ok = device_->selectAlt(play_.iface, play_.alt);
    if (!ok && error && error->empty()) *error = errorText("select alt setting", device_->lastError());
    if (ok && cap_.active) ok = allocateStream(cap_, false, error);
    if (ok && play_.active) ok = allocateStream(play_, true, error);
    if (!ok) {
        releaseAll();
        return false;
    }
    // Prime: queue every transfer before the thread starts so the stream begins gap-free.
    for (size_t i = 0; i < cap_.transfers.size(); ++i)
        if (!submitCapture(cap_.transfers[i], i != 0)) {
            if (error) *error = errorText("WinUsb_ReadIsochPipeAsap", GetLastError());
            releaseAll();
            return false;
        }
    for (size_t i = 0; i < play_.transfers.size(); ++i) {
        auto& t = play_.transfers[i];
        uint32_t frames = 0;
        for (uint32_t p = 0; p < t.packets; ++p) frames += scheduler_.next();
        std::memset(play_.buffer.data() + t.offset, 0, static_cast<size_t>(frames) * frameBytes_); // silence lead-in
        t.length = frames * frameBytes_;
        if (!submitPlayback(t, i != 0)) {
            if (error) *error = errorText("WinUsb_WriteIsochPipeAsap", GetLastError());
            releaseAll();
            return false;
        }
    }
    return true;
}

void IsoEngine::run() {
    DWORD taskIndex = 0;
    HANDLE mmcss = AvSetMmThreadCharacteristicsW(L"Pro Audio", &taskIndex);
    // CRITICAL, above a DAW's own audio threads (Pro Audio, up to HIGH): a heavy project once kept
    // this thread off the CPU past the end of its queue, and every late transfer failed (error 31,
    // thousands of stream restarts at 44.1 kHz in FL Studio). It needs well under 1 ms per wake.
    if (mmcss) AvSetMmThreadPriority(mmcss, AVRT_PRIORITY_CRITICAL);

    bool lost = false;
    while (true) {
        // One wake-up source: capture when it runs (it is the device clock), else playback. The
        // other stream is serviced on the same wake-up, so duplex costs no extra wake-ups.
        auto playGroupEvent = [&] {
            return play_.transfers[(play_.next + playGroup_ - 1) % play_.transfers.size()].ov.hEvent;
        };
        HANDLE waits[3] = {stopEvent_, cap_.active ? cap_.transfers[cap_.next].ov.hEvent : playGroupEvent()};
        DWORD count = 2;
        if (cap_.active && play_.active) {
            // Safety net: also wake when playback is down to its last two wake periods of queued
            // packets (never the transfer the normal refill waits for, so no extra wake-ups while
            // capture is on time). When capture completions came late (waits of 25-35 ms were
            // logged against a 24 ms playback queue), the queue ran dry, every refill failed and
            // the output went silent.
            const size_t n = play_.transfers.size(), g = playGroup_;
            const size_t ahead = std::max<size_t>(g, n > 2 * g + 1 ? n - 2 * g - 1 : 0);
            waits[count++] = play_.transfers[(play_.next + ahead) % n].ov.hEvent;
        }
        LARGE_INTEGER t0, t1, t2;
        QueryPerformanceCounter(&t0);
        const DWORD r = WaitForMultipleObjects(count, waits, FALSE, 1000);
        QueryPerformanceCounter(&t1);
        if (r == WAIT_OBJECT_0) break;
        if (r < WAIT_OBJECT_0 + 1 || r >= WAIT_OBJECT_0 + count) { // timeout or failure: no USB completion for a second, device gone
            lost = !giveUp(6, r == WAIT_TIMEOUT ? WAIT_TIMEOUT : GetLastError());
            break;
        }
        stats_.wakeups.fetch_add(1, std::memory_order_relaxed);
        // Bounded: at most one ring's worth per wake-up, so a stream whose transfers complete
        // instantly (errors) can never keep this thread from seeing the stop event.
        for (size_t i = 0; !lost && cap_.active && i < cap_.transfers.size() &&
                           WaitForSingleObject(cap_.transfers[cap_.next].ov.hEvent, 0) == WAIT_OBJECT_0;
             ++i)
            lost = !onCaptureDone();
        for (size_t i = 0; !lost && play_.active && i < play_.transfers.size() &&
                           WaitForSingleObject(playGroupEvent(), 0) == WAIT_OBJECT_0;
             i += playGroup_)
            lost = !onPlaybackGroupDone();
        QueryPerformanceCounter(&t2);
        // Diagnostics: how long we slept and how long one wake-up took (microseconds).
        updateMax(stats_.maxWaitUs, static_cast<uint32_t>((t1.QuadPart - t0.QuadPart) * 1000000 / qpcFreq_));
        updateMax(stats_.maxBusyUs, static_cast<uint32_t>((t2.QuadPart - t1.QuadPart) * 1000000 / qpcFreq_));
        if (lost) break;
    }
    if (mmcss) AvRevertMmThreadCharacteristics(mmcss);
    lost_ = lost;
    running_ = false;
}

void IsoEngine::stop() {
    if (thread_.joinable()) {
        SetEvent(stopEvent_);
        thread_.join();
    }
    if (stopEvent_) {
        CloseHandle(stopEvent_);
        stopEvent_ = nullptr;
    }
    if (device_) releaseAll();
    running_ = false;
}

uint32_t IsoEngine::playbackQueueFrames() const {
    if (!play_.active) return 0;
    const uint64_t packets = static_cast<uint64_t>(play_.transfers.size()) * playPacketsPerTransfer_;
    return static_cast<uint32_t>(packets * config_.rate / 1000);
}

} // namespace umc22::usb
