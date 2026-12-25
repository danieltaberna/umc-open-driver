#include "service/AudioService.h"

#include <shellapi.h>
#include <knownfolders.h>
#include <shlobj.h>
#include <avrt.h>

#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <fstream>
#include <sstream>
#include <vector>

namespace umc22::service {
namespace {

using dsp::P;

constexpr uint32_t kIdleStopMs = 2000;
constexpr uint32_t kDeviceConverterDelay = 20; // PCM2902 ADC/DAC group delay, ~0.4 ms

uint64_t qpcNow() {
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return static_cast<uint64_t>(t.QuadPart);
}
double qpcSeconds(uint64_t ticks) {
    static const double freq = [] {
        LARGE_INTEGER f;
        QueryPerformanceFrequency(&f);
        return static_cast<double>(f.QuadPart);
    }();
    return static_cast<double>(ticks) / freq;
}

std::string narrow(const std::wstring& w) {
    if (w.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    std::string s(n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()), s.data(), n, nullptr, nullptr);
    return s;
}
std::wstring widen(const std::string& s) {
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring w(n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), w.data(), n);
    return w;
}

std::string jsonEscape(const std::string& s) {
    std::string o;
    for (char c : s) {
        if (c == '"' || c == '\\') o += '\\';
        if (static_cast<unsigned char>(c) >= 0x20) o += c;
    }
    return o;
}

bool validSceneName(const std::string& n) {
    if (n.empty() || n.size() > 64) return false;
    return std::all_of(n.begin(), n.end(), [](char c) {
        return std::isalnum(static_cast<unsigned char>(c)) || c == ' ' || c == '-' || c == '_';
    });
}

std::filesystem::path exeDir() {
    wchar_t buf[MAX_PATH];
    GetModuleFileNameW(nullptr, buf, MAX_PATH);
    return std::filesystem::path(buf).parent_path();
}

} // namespace

AudioService::AudioService() = default;

AudioService::~AudioService() { shutdown(); }

std::filesystem::path AudioService::dataDir() const {
    PWSTR appData = nullptr;
    std::filesystem::path dir;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &appData))) dir = appData;
    CoTaskMemFree(appData);
    dir /= L"umc22";
    std::error_code ec;
    std::filesystem::create_directories(dir / L"scenes", ec);
    return dir;
}

bool AudioService::init(std::string* error) {
    mapping_ = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, sizeof(ipc::SharedBlock),
                                  ipc::kSharedName);
    // A DAW still holds the block from a previous service process: its slots are stale.
    const bool inherited = GetLastError() == ERROR_ALREADY_EXISTS;
    // Hosts still running a v1 driver watch the old block: mark it stopped (state is at offset 8 in
    // every version) so they request a reset, and the refused "hello" tells them to restart.
    if (HANDLE old = OpenFileMappingW(FILE_MAP_WRITE, FALSE, L"Local\\umc22.engine.v1")) {
        if (auto* words = static_cast<std::atomic<uint32_t>*>(MapViewOfFile(old, FILE_MAP_WRITE, 0, 0, 64))) {
            words[2] = static_cast<uint32_t>(ipc::EngineState::NoDevice);
            UnmapViewOfFile(words);
        }
        CloseHandle(old);
    }
    if (!mapping_) {
        if (error) *error = "cannot create shared memory";
        return false;
    }
    shared_ = static_cast<ipc::SharedBlock*>(MapViewOfFile(mapping_, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(ipc::SharedBlock)));
    if (!shared_) {
        if (error) *error = "cannot map shared memory";
        return false;
    }
    // Pagefile-backed sections start zeroed; only the header needs values.
    shared_->magic = ipc::kMagic;
    shared_->version = ipc::kVersion;
    shared_->state = static_cast<uint32_t>(ipc::EngineState::NoDevice);
    if (inherited) {
        // Their DLLs see the state change, ask the host for a reset and say hello again.
        for (auto& c : shared_->clients) c.state = static_cast<uint32_t>(ipc::SlotState::Free), c.pid = 0;
        shared_->engineXruns = 0; // counters belong to the old process
        shared_->pendingBlock = 0;
        shared_->usbErrors = 0;
        log("service restarted while clients were attached: their slots were released");
    }
    for (uint32_t i = 0; i < ipc::kMaxClients; ++i) {
        wchar_t name[64];
        std::swprintf(name, 64, ipc::kGoEventFmt, i);
        goEvents_[i] = CreateEventW(nullptr, FALSE, FALSE, name);
        std::swprintf(name, 64, ipc::kDoneEventFmt, i);
        doneEvents_[i] = CreateEventW(nullptr, FALSE, FALSE, name);
    }
    blockReady_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    engineStop_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    watchdog_ = CreateThreadpoolTimer(
        [](PTP_CALLBACK_INSTANCE, void* ctx, PTP_TIMER) { static_cast<AudioService*>(ctx)->watchdogTick(); }, this,
        nullptr);

    std::ifstream f(dataDir() / L"settings.json");
    if (f) {
        std::stringstream ss;
        ss << f.rdbuf();
        params_.fromJson(ss.str());
    }
    bridge_.log = [this](const char* msg) { log("%s", msg); };
    loadWindowsConfig();
    std::lock_guard lock(mutex_);
    if (openDeviceLocked()) ensureRunningLocked();
    return true;
}

void AudioService::shutdown() {
    {
        std::lock_guard lock(mutex_);
        stopEngineLocked();
        device_.reset();
    }
    if (watchdog_) {
        SetThreadpoolTimer(watchdog_, nullptr, 0, 0);
        WaitForThreadpoolTimerCallbacks(watchdog_, TRUE);
        CloseThreadpoolTimer(watchdog_);
        watchdog_ = nullptr;
    }
    if (dirty_) saveSettings();
    for (auto& [pid, w] : watched_) {
        UnregisterWaitEx(w.wait, INVALID_HANDLE_VALUE);
        CloseHandle(w.process);
    }
    watched_.clear();
    for (auto* arr : {goEvents_, doneEvents_})
        for (uint32_t i = 0; i < ipc::kMaxClients; ++i)
            if (arr[i]) CloseHandle(arr[i]), arr[i] = nullptr;
    if (blockReady_) CloseHandle(blockReady_), blockReady_ = nullptr;
    if (engineStop_) CloseHandle(engineStop_), engineStop_ = nullptr;
    if (shared_) UnmapViewOfFile(shared_), shared_ = nullptr;
    if (mapping_) CloseHandle(mapping_), mapping_ = nullptr;
}

void AudioService::log(const char* fmt, ...) {
    char msg[512];
    va_list args;
    va_start(args, fmt);
    std::vsnprintf(msg, sizeof msg, fmt, args);
    va_end(args);
    SYSTEMTIME t;
    GetLocalTime(&t);
    char line[600];
    std::snprintf(line, sizeof line, "%04u-%02u-%02u %02u:%02u:%02u.%03u %s\n", t.wYear, t.wMonth, t.wDay, t.wHour,
                  t.wMinute, t.wSecond, t.wMilliseconds, msg);
    static std::mutex logMutex;
    std::lock_guard lock(logMutex);
    const auto path = dataDir() / L"umc22svc.log";
    std::error_code ec;
    if (std::filesystem::file_size(path, ec) > 1 << 20) std::filesystem::remove(path, ec); // keep it small
    std::ofstream(path, std::ios::app) << line;
}

void AudioService::saveSettings() {
    std::ofstream(dataDir() / L"settings.json") << params_.toJson();
    dirty_ = false;
}

// ---------------------------------------------------------------------------------------------
// Device

bool AudioService::devicePresent() const {
    std::lock_guard lock(mutex_);
    return device_ != nullptr;
}

bool AudioService::openDeviceLocked() {
    if (device_) return true;
    std::string err;
    device_ = usb::WinUsbDevice::open(&err);
    shared_->state = static_cast<uint32_t>(device_ ? ipc::EngineState::Idle : ipc::EngineState::NoDevice);
    if (device_) applyHardwareLocked();
    if (onStateChanged) onStateChanged();
    return device_ != nullptr;
}

void AudioService::onDeviceArrival() {
    std::lock_guard lock(mutex_);
    if (!device_ && openDeviceLocked()) ensureRunningLocked();
    // Clients that were running before the unplug get a reset request from their DLL and re-start.
}

void AudioService::onDeviceRemoval() {
    std::lock_guard lock(mutex_);
    if (!device_) return;
    if (deviceLost_) stopEngineLocked();
    // Only drop the handle if our device is really gone (another USB device may have been removed).
    const auto present = usb::WinUsbDevice::enumerate();
    if (std::find(present.begin(), present.end(), device_->path()) != present.end()) {
        if (!deviceLost_) return;
        // The stream died but the UMC22 is still here (a bus error burst): restart it with the same
        // settings and keep every client attached. They see one glitch instead of a reset.
        deviceLost_ = false;
        // Playback lost its place first: the USB thread stalled for longer than the queue lasts (6 ms at
        // block 128, against stalls of 6-9 ms). It would happen again, so queue more from now on. Only
        // PCs that need it pay the extra latency, until the service restarts.
        const auto& st = iso_.stats();
        if (st.firstFailWhere.load() == 3 && minQueueMs_ < 24) {
            const uint32_t queuedMs = queuedMs_;
            if (queuedMs < 24) {
                minQueueMs_ = std::clamp<uint32_t>(queuedMs * 2, 12, 24);
                log("playback queue ran dry at %u ms: using %u ms from now on", queuedMs, minQueueMs_);
            }
        }
        bool clients = false;
        for (const auto& c : shared_->clients) clients |= c.state == static_cast<uint32_t>(ipc::SlotState::Running);
        std::string err;
        if ((clients || keepAliveLocked()) && startEngineLocked(rate_, block_, &err)) {
            log("stream recovered: engine restarted at %u Hz / %u", rate_, block_);
        } else {
            if (!err.empty()) log("stream recovery failed: %s", err.c_str());
            shared_->state = static_cast<uint32_t>(ipc::EngineState::Idle);
        }
        return;
    }
    stopEngineLocked();
    device_.reset();
    shared_->state = static_cast<uint32_t>(ipc::EngineState::NoDevice);
    if (onStateChanged) onStateChanged();
}

void AudioService::deviceLost() {
    // USB thread: the engine has already stopped streaming. Hand the cleanup to a pool thread so
    // the USB thread can exit (stopEngineLocked joins it).
    const auto& st = iso_.stats();
    log("device lost: reason %u (error %u), packet errors %u, restarts %u, max wait %u us, max busy %u us",
        st.lostReason.load(), st.lostError.load(), st.capturePacketErrors.load(), st.streamRestarts.load(),
        st.maxWaitUs.load(), st.maxBusyUs.load());
    log("  first failure: where %u, error %u, USBD status 0x%08x", st.firstFailWhere.load(), st.firstFailError.load(),
        st.firstFailStatus.load());
    deviceLost_ = true;
    shared_->state = static_cast<uint32_t>(ipc::EngineState::NoDevice);
    TrySubmitThreadpoolCallback(
        [](PTP_CALLBACK_INSTANCE, void* ctx) { static_cast<AudioService*>(ctx)->onDeviceRemoval(); }, this, nullptr);
}

void AudioService::applyHardwareLocked() {
    if (!device_) return;
    device_->setMute(params_.on(P::OutMute));
    float db = params_.get(P::OutVolume) + (params_.on(P::OutDim) ? params_.get(P::OutDimLevel) : 0.0f);
    db = std::clamp(db, -127.0f, 0.0f);
    const auto v = static_cast<int16_t>(std::lround(db) * 256);
    device_->setVolume(1, v);
    device_->setVolume(2, v);
}

void AudioService::setParam(P p, float v) {
    params_.set(p, v);
    dirty_ = true;
    std::lock_guard lock(mutex_);
    if (p == P::OutVolume || p == P::OutMute || p == P::OutDim || p == P::OutDimLevel) applyHardwareLocked();
    if (p == P::MonOn || p == P::WinOn || p == P::WinRecOn) {
        // Software monitoring and Windows audio keep the engine alive without a DAW; switching
        // the last of them off may idle it.
        if (keepAliveLocked()) ensureRunningLocked();
        else maybeIdleLocked();
        bridge_.poke();
    }
    shared_->settingsGeneration.fetch_add(1);
}

// ---------------------------------------------------------------------------------------------
// Engine

bool AudioService::startEngineLocked(uint32_t rate, uint32_t block, std::string* error) {
    if (!openDeviceLocked()) {
        if (error) *error = "no device";
        return false;
    }
    stopEngineLocked();
    rate_ = rate;
    block_ = std::clamp<uint32_t>(block, 16, ipc::kMaxBlock);

    // Wake period: about half a block (so a block is ready every 1-2 wake-ups), 1..8 ms.
    // "efficient" doubles it, "low-latency" forces 1 ms.
    const uint32_t blockMs = std::max<uint32_t>(1, block_ * 1000 / rate_);
    uint32_t wake = std::clamp<uint32_t>(blockMs / 2, 1, 8);
    const int profile = static_cast<int>(params_.get(P::EngineProfile));
    if (profile == 1) wake = std::min<uint32_t>(16, wake * 2);
    if (profile == 2) wake = 1;
    // Playback queued at the USB host: it grows with the block, up to 48 ms (like capture). Big
    // buffers already mean big latency, and 24 ms ran dry when the USB thread was woken 25-35 ms
    // apart (silent output until a restart, 2026-12-19). Small buffers keep their low latency.
    const uint32_t queueMs = std::max(std::clamp<uint32_t>(blockMs, wake + 2, 48), minQueueMs_);
    usb::IsoConfig cfg{rate_, true, true, 2, wake, queueMs};

    captureRing_.reset(block_ * 4 + 4096);
    playbackRing_.reset(block_ * 4 + 4096);
    const uint32_t wakeFrames = wake * rate_ / 1000;
    // Prefill: one block, two wake periods and 1 ms of slack absorb OS scheduling jitter (a single
    // wake period was too thin at 64-sample buffers).
    const uint32_t prefill = block_ + 2 * wakeFrames + rate_ / 1000;
    playbackRing_.writeSilence(prefill);
    playbackTarget_ = 0;
    fillAverage_ = 0;
    mixer_.prepare(static_cast<float>(rate_));
    std::fill(&loop_[0][0], &loop_[0][0] + 2 * ipc::kMaxBlock, 0.0f);
    deviceLost_ = false;

    shared_->sampleRate = rate_;
    shared_->blockFrames = block_;
    shared_->samplePosition = 0;
    shared_->blockCounter = 0;

    bridge_.start(rate_, block_); // before the engine thread, which consumes the bridge's rings
    ResetEvent(engineStop_);
    engineRunning_ = true;
    engine_ = std::thread([this] { engineThread(); });
    if (!iso_.start(*device_, cfg, *this, error)) {
        SetEvent(engineStop_);
        engine_.join();
        bridge_.stop();
        engineRunning_ = false;
        return false;
    }
    shared_->inputLatency = block_ + wakeFrames + kDeviceConverterDelay;
    queuedMs_ = iso_.playbackQueueFrames() * 1000 / rate_;
    shared_->outputLatency = prefill + iso_.playbackQueueFrames() + kDeviceConverterDelay;
    shared_->state = static_cast<uint32_t>(ipc::EngineState::Running);
    watchXruns_ = shared_->engineXruns.load();
    badSeconds_ = 0;
    if (watchdog_) {
        ULARGE_INTEGER rel;
        rel.QuadPart = static_cast<ULONGLONG>(-10'000'000LL); // 1 s from now (relative, 100 ns units)
        FILETIME due{rel.LowPart, rel.HighPart};
        SetThreadpoolTimer(watchdog_, &due, 1000, 200);
    }
    log("engine start: %u Hz, block %u, wake %u ms, out latency %u", rate_, block_, wake, shared_->outputLatency.load());
    params_.set(P::EngineRate, static_cast<float>(rate_));
    params_.set(P::EngineBlock, static_cast<float>(block_));
    if (onStateChanged) onStateChanged();
    return true;
}

std::string AudioService::cmdBuffer(uint32_t block) {
    if (block < 32 || block > ipc::kMaxBlock || (block & (block - 1)) != 0) return "err buffer must be a power of two, 32..2048";
    params_.set(P::EngineBlock, static_cast<float>(block));
    dirty_ = true;
    std::lock_guard lock(mutex_);
    if (!engineRunning_ || block == block_) return "ok";
    bool clients = false;
    for (const auto& c : shared_->clients) clients |= c.state == static_cast<uint32_t>(ipc::SlotState::Running);
    if (clients) {
        // DAWs own their buffers: ask each to re-open the driver; they come back at this size.
        shared_->pendingBlock = block;
        shared_->bufferChange.fetch_add(1);
        log("buffer change to %u requested from the running clients", block);
        // A host that ignores reset requests keeps running at the old size: give up after 10 s so
        // the next DAW to open follows the running engine again.
        TrySubmitThreadpoolCallback(
            [](PTP_CALLBACK_INSTANCE, void* ctx) {
                Sleep(10000);
                auto* self = static_cast<AudioService*>(ctx);
                std::lock_guard lock(self->mutex_);
                const uint32_t pending = self->shared_->pendingBlock.load();
                if (pending && pending != self->block_) {
                    self->shared_->pendingBlock = 0;
                    self->log("buffer change to %u: no client re-opened within 10 s, kept %u", pending, self->block_);
                }
            },
            this, nullptr);
        return "ok reset";
    }
    std::string err;
    return startEngineLocked(rate_, block, &err) ? "ok" : "err " + err; // only Windows audio / monitoring: just restart
}

void AudioService::stopEngineLocked() {
    if (watchdog_) SetThreadpoolTimer(watchdog_, nullptr, 0, 0); // no wait: may run inside its callback
    if (engineRunning_) {
        const auto& st = iso_.stats();
        log("engine stop after %u blocks, xruns %u, usb max wait %u us, max busy %u us, packet errors %u, "
            "restarts %u (playback %u)",
            shared_->blockCounter.load(), shared_->engineXruns.load(), st.maxWaitUs.load(), st.maxBusyUs.load(),
            st.capturePacketErrors.load(), st.streamRestarts.load(), st.playbackRestarts.load());
    }
    iso_.stop();
    if (engine_.joinable()) {
        SetEvent(engineStop_);
        engine_.join();
    }
    bridge_.stop();
    engineRunning_ = false;
    if (shared_ && shared_->state == static_cast<uint32_t>(ipc::EngineState::Running))
        shared_->state = static_cast<uint32_t>(ipc::EngineState::Idle);
    if (onStateChanged) onStateChanged();
}

void AudioService::maybeIdleLocked() {
    for (uint32_t i = 0; i < ipc::kMaxClients; ++i)
        if (shared_->clients[i].state == static_cast<uint32_t>(ipc::SlotState::Running)) return;
    if (keepAliveLocked() || !engineRunning_) return;
    // Stop after a grace period so a DAW that restarts its stream (buffer change) stays glitch-free.
    idleSince_ = GetTickCount64();
    TrySubmitThreadpoolCallback(
        [](PTP_CALLBACK_INSTANCE, void* ctx) {
            Sleep(kIdleStopMs);
            auto* self = static_cast<AudioService*>(ctx);
            std::lock_guard lock(self->mutex_);
            if (!self->idleSince_ || GetTickCount64() - self->idleSince_ < kIdleStopMs) return;
            for (uint32_t i = 0; i < ipc::kMaxClients; ++i)
                if (self->shared_->clients[i].state == static_cast<uint32_t>(ipc::SlotState::Running)) return;
            self->log("idle: no running clients for %u ms", kIdleStopMs);
            self->shared_->pendingBlock = 0; // a host that ignored a reset request must not leave it pending
            if (!self->keepAliveLocked()) self->stopEngineLocked();
            self->idleSince_ = 0;
        },
        this, nullptr);
}

bool AudioService::keepAliveLocked() const {
    return params_.on(P::MonOn) || params_.on(P::WinOn) || params_.on(P::WinRecOn);
}

void AudioService::ensureRunningLocked() {
    if (!keepAliveLocked() || !device_ || engineRunning_) return;
    std::string err;
    if (!startEngineLocked(static_cast<uint32_t>(params_.get(P::EngineRate)),
                           static_cast<uint32_t>(params_.get(P::EngineBlock)), &err))
        log("engine start for monitoring / Windows audio failed: %s", err.c_str());
}

std::string AudioService::restart() {
    std::lock_guard lock(mutex_);
    log("force restart");
    return restartLocked();
}

void AudioService::watchdogTick() {
    // Once a second while the engine runs. A healthy stream has no engine xruns; a stuck one (the
    // playback queue draining on every refill) counts hundreds a second and sounds silent. Do what
    // the user had to do by hand: reopen the device and restart the stream, at most every 10 s.
    std::lock_guard lock(mutex_);
    if (!engineRunning_) return;
    const uint32_t xruns = shared_->engineXruns.load();
    const uint32_t delta = xruns - watchXruns_;
    watchXruns_ = xruns;
    badSeconds_ = delta >= kStuckXrunsPerSecond ? badSeconds_ + 1 : 0;
    if (badSeconds_ < kStuckSeconds) return;
    const uint64_t now = GetTickCount64();
    if (lastAutoRestart_ && now - lastAutoRestart_ < 10000) return;
    lastAutoRestart_ = now;
    const auto& st = iso_.stats();
    log("output dropping out (%u xruns in the last second, usb max wait %u us, restarts %u, playback %u): "
        "restarting the stream",
        delta, st.maxWaitUs.load(), st.streamRestarts.load(), st.playbackRestarts.load());
    const std::string r = restartLocked();
    if (r != "ok") log("automatic restart failed: %s", r.c_str());
}

std::string AudioService::restartLocked() {
    bool clients = false;
    for (const auto& c : shared_->clients) clients |= c.state == static_cast<uint32_t>(ipc::SlotState::Running);
    const uint32_t rate = rate_, block = block_;
    stopEngineLocked();
    device_.reset(); // a fresh WinUSB handle, as after a replug
    deviceLost_ = false;
    shared_->engineXruns = 0;
    shared_->usbErrors = 0;
    shared_->dspLoad = 0;
    shared_->pendingBlock = 0;
    for (auto& c : shared_->clients) c.xruns = 0;
    for (auto& m : shared_->meters) m.clip = 0;
    std::fill(std::begin(missed_), std::end(missed_), 0u);
    if (!openDeviceLocked()) return "err UMC22 not found (plugged in, and in ASIO mode?)";
    std::string err;
    if (clients) {
        // DAWs keep their slots and settings; they see one short gap.
        if (!startEngineLocked(rate, block, &err)) return "err " + err;
    } else {
        ensureRunningLocked();
    }
    return "ok";
}

void AudioService::captured(const int16_t* frames, uint32_t count) {
    if (captureRing_.write(frames, count) < count) shared_->engineXruns.fetch_add(1, std::memory_order_relaxed);
    if (captureRing_.available() >= block_) SetEvent(blockReady_);
}

void AudioService::render(int16_t* frames, uint32_t count) {
    const uint32_t got = playbackRing_.read(frames, count);
    if (got < count) {
        std::memset(frames + got * 2, 0, (count - got) * 4);
        if (shared_->blockCounter.load(std::memory_order_relaxed) > 0)
            shared_->engineXruns.fetch_add(1, std::memory_order_relaxed);
    }
}

void AudioService::engineThread() {
    DWORD task = 0;
    HANDLE mmcss = AvSetMmThreadCharacteristicsW(L"Pro Audio", &task);
    if (mmcss) AvSetMmThreadPriority(mmcss, AVRT_PRIORITY_HIGH);
    HANDLE waits[2] = {engineStop_, blockReady_};
    while (WaitForMultipleObjects(2, waits, FALSE, INFINITE) == WAIT_OBJECT_0 + 1)
        while (captureRing_.available() >= block_) processBlock(block_);
    if (mmcss) AvRevertMmThreadCharacteristics(mmcss);
}

void AudioService::updateMeters(int index, const float* x, uint32_t n) {
    float peak = 0, sum = 0;
    for (uint32_t i = 0; i < n; ++i) {
        const float a = std::fabs(x[i]);
        peak = a > peak ? a : peak;
        sum += x[i] * x[i];
    }
    auto& m = shared_->meters[index];
    // Peak falls ~20 dB/s; RMS is a ~300 ms running mean of the block mean-square.
    const float blockSec = static_cast<float>(n) / static_cast<float>(rate_);
    const float decay = std::pow(10.0f, -20.0f * blockSec / 20.0f);
    m.peak.store(std::max(peak, m.peak.load(std::memory_order_relaxed) * decay), std::memory_order_relaxed);
    const float a = std::min(1.0f, blockSec / 0.3f);
    const float prev = m.rms.load(std::memory_order_relaxed);
    m.rms.store(std::sqrt((1 - a) * prev * prev + a * (sum / static_cast<float>(n))), std::memory_order_relaxed);
    if (peak >= 0.999f) m.clip.fetch_add(1, std::memory_order_relaxed);
}

void AudioService::processBlock(uint32_t n) {
    const uint64_t t0 = qpcNow();
    const uint32_t idx = shared_->blockCounter.load(std::memory_order_relaxed) & 1;

    // 1. Inputs: device PCM -> float -> channel strip.
    captureRing_.read(pcm_, n);
    dsp::int16ToFloatChannel(pcm_, 2, 0, in_[0], n);
    dsp::int16ToFloatChannel(pcm_, 2, 1, in_[1], n);
    std::memcpy(raw_[0], in_[0], n * sizeof(float)); // raw copies for ASIO 5/6 and the B bus
    std::memcpy(raw_[1], in_[1], n * sizeof(float));
    mixer_.processInputs(in_[0], in_[1], n, params_);
    const bool meters = GetTickCount64() - shared_->panelHeartbeatMs.load(std::memory_order_relaxed) < 1500;
    if (meters) {
        updateMeters(0, in_[0], n);
        updateMeters(1, in_[1], n);
    }

    // 2. Hand the block to every running client (ASIO buffers live in their slot).
    const bool loopback = params_.on(P::LoopbackOn);
    const bool dawRaw = params_.on(P::DawRaw);
    shared_->systemTimeNs.store(static_cast<uint64_t>(qpcSeconds(t0) * 1e9), std::memory_order_relaxed);
    HANDLE waiting[ipc::kMaxClients];
    uint32_t slots[ipc::kMaxClients];
    uint32_t count = 0;
    for (uint32_t s = 0; s < ipc::kMaxClients; ++s) {
        auto& c = shared_->clients[s];
        if (c.state.load(std::memory_order_acquire) != static_cast<uint32_t>(ipc::SlotState::Running)) continue;
        // daw.raw: the DAW records the dry inputs on 1/2 and gets the channel strip on 5/6.
        const auto& main = dawRaw ? raw_ : in_;
        const auto& alt = dawRaw ? in_ : raw_;
        std::memcpy(c.in[idx][0], main[0], n * sizeof(float));
        std::memcpy(c.in[idx][1], main[1], n * sizeof(float));
        if (loopback) {
            std::memcpy(c.in[idx][2], loop_[0], n * sizeof(float));
            std::memcpy(c.in[idx][3], loop_[1], n * sizeof(float));
        } else {
            std::memset(c.in[idx][2], 0, n * sizeof(float));
            std::memset(c.in[idx][3], 0, n * sizeof(float));
        }
        std::memcpy(c.in[idx][4], alt[0], n * sizeof(float));
        std::memcpy(c.in[idx][5], alt[1], n * sizeof(float));
        c.bufferIndex.store(idx, std::memory_order_release);
        ResetEvent(doneEvents_[s]); // drop a stale "done" from a client that was late last time
        SetEvent(goEvents_[s]);
        waiting[count] = doneEvents_[s];
        slots[count++] = s;
    }
    const uint64_t t1 = qpcNow();

    // 3. Wait for them, bounded so a stuck DAW can never stall the device stream.
    bool finished[ipc::kMaxClients] = {};
    if (count) {
        // A whole block, as other ASIO drivers give a DAW: the playback ring is prefilled with a block
        // plus two wake periods and 1 ms, so waiting one block still leaves that margin for the USB
        // thread. (80% dropped the blocks of a heavy FL Studio project that took 85-95% of a block,
        // which it would have finished in time on any other driver.)
        // A client that missed one deadline (a CPU spike) still gets the full
        // wait, so it is mixed again as soon as it keeps up. Only clients that missed many in a row
        // (paused, stalled or stopping) get a short wait, so they can't cost the others time; they
        // are still waited on every block and come back the moment they answer.
        // (A zero wait here once left a DAW silent for good after a single late block.)
        constexpr uint32_t kStalledBlocks = 16;
        bool anyActive = false;
        for (uint32_t i = 0; i < count; ++i) anyActive |= missed_[slots[i]] < kStalledBlocks;
        const DWORD budgetMs = std::max<DWORD>(1, static_cast<DWORD>(n * (anyActive ? 1000 : 250) / rate_));
        if (WaitForMultipleObjects(count, waiting, TRUE, budgetMs) < WAIT_OBJECT_0 + count) {
            std::fill(finished, finished + count, true);
        } else {
            for (uint32_t i = 0; i < count; ++i) finished[i] = WaitForSingleObject(waiting[i], 0) == WAIT_OBJECT_0;
        }
        for (uint32_t i = 0; i < count; ++i) {
            auto& m = missed_[slots[i]];
            m = finished[i] ? 0 : std::min<uint32_t>(m + 1, 1000);
        }
    }
    const uint64_t t2 = qpcNow();

    // 4. Mix. Each source is summed once, then routed like Voicemeeter's buses:
    //    A = the UMC22 output (speakers / headphones), B = the Windows mic (a cable apps record from).
    std::memset(daw_[0], 0, n * sizeof(float));
    std::memset(daw_[1], 0, n * sizeof(float));
    for (uint32_t i = 0; i < count; ++i) {
        auto& c = shared_->clients[slots[i]];
        if (finished[i]) {
            mixer_.addClient(static_cast<int>(slots[i]), c.out[idx][0], c.out[idx][1], daw_[0], daw_[1], n, params_);
        } else {
            mixer_.skipClient(static_cast<int>(slots[i]));
            c.xruns.fetch_add(1, std::memory_order_relaxed);
        }
    }
    if (meters) { // the DAW mix on its own (meters 2/3), before it is routed
        updateMeters(2, daw_[0], n);
        updateMeters(3, daw_[1], n);
    }
    std::memset(out_[0], 0, n * sizeof(float));
    std::memset(out_[1], 0, n * sizeof(float));
    route(route_[0], daw_, out_, n, params_.on(P::RouteDawA));
    mixer_.addMonitor(in_[0], in_[1], out_[0], out_[1], n, params_); // inputs -> A is software monitoring
    const bool windows = bridge_.pull(win_[0], win_[1], n);
    if (windows) {
        if (meters) {
            updateMeters(6, win_[0], n);
            updateMeters(7, win_[1], n);
        }
        mixer_.windowsGain(win_[0], win_[1], n, params_);
        route(route_[1], win_, out_, n, params_.on(P::RouteWinA));
    } else if (meters) {
        for (int i : {6, 7}) shared_->meters[i].peak = shared_->meters[i].rms = 0; // off: no stale level
    }
    if (bridge_.recording()) {
        std::memset(busB_[0], 0, n * sizeof(float));
        std::memset(busB_[1], 0, n * sizeof(float));
        const auto& src = params_.on(P::RouteInBRaw) ? raw_ : in_;
        dsp::Mixer::inputsToStereo(src[0], src[1], inStereo_[0], inStereo_[1], n, params_);
        route(route_[2], inStereo_, busB_, n, params_.on(P::RouteInB));
        route(route_[3], daw_, busB_, n, params_.on(P::RouteDawB));
        if (windows) route(route_[4], win_, busB_, n, params_.on(P::RouteWinB));
        bridge_.push(busB_[0], busB_[1], n);
        if (meters) {
            updateMeters(8, busB_[0], n);
            updateMeters(9, busB_[1], n);
        }
    } else if (meters) {
        for (int i : {8, 9}) shared_->meters[i].peak = shared_->meters[i].rms = 0;
    }
    mixer_.finishOutput(out_[0], out_[1], n, params_); // swap / mono / limiter belong to the speakers
    if (loopback) {
        std::memcpy(loop_[0], out_[0], n * sizeof(float));
        std::memcpy(loop_[1], out_[1], n * sizeof(float));
    }
    if (meters) {
        updateMeters(4, out_[0], n);
        updateMeters(5, out_[1], n);
    }
    mixer_.toDevice(out_[0], out_[1], pcm_, n);

    // 5. Drift control: the ADC clock and USB frame clock can differ by a few ppm. Steer the
    //    playback ring towards the fill level it settled at by dropping or repeating one frame.
    const uint32_t fill = playbackRing_.available();
    const uint64_t blocks = shared_->blockCounter.load(std::memory_order_relaxed);
    fillAverage_ = blocks == 0 ? static_cast<float>(fill) : fillAverage_ * 0.98f + static_cast<float>(fill) * 0.02f;
    if (blocks == 200) playbackTarget_ = static_cast<uint32_t>(fillAverage_);
    uint32_t write = n;
    if (playbackTarget_) {
        const float tolerance = static_cast<float>(rate_ / 1000 * 2);
        if (fillAverage_ > static_cast<float>(playbackTarget_) + tolerance) {
            write = n - 1;
            fillAverage_ -= 1;
        } else if (fillAverage_ < static_cast<float>(playbackTarget_) - tolerance) {
            playbackRing_.write(pcm_, 1);
            fillAverage_ += 1;
        }
    }
    if (playbackRing_.write(pcm_, write) < write) shared_->engineXruns.fetch_add(1, std::memory_order_relaxed);

    shared_->samplePosition.fetch_add(n, std::memory_order_relaxed);
    shared_->blockCounter.fetch_add(1, std::memory_order_release);
    const double blockSec = static_cast<double>(n) / rate_;
    const double own = qpcSeconds((t1 - t0) + (qpcNow() - t2));
    const float load = static_cast<float>(own / blockSec);
    shared_->dspLoad.store(shared_->dspLoad.load(std::memory_order_relaxed) * 0.95f + load * 0.05f,
                           std::memory_order_relaxed);
    shared_->usbErrors.store(iso_.stats().capturePacketErrors.load(std::memory_order_relaxed) +
                                 iso_.stats().streamRestarts.load(std::memory_order_relaxed),
                             std::memory_order_relaxed);
}

void AudioService::route(dsp::SmoothedGain (&g)[2], const float (&src)[2][ipc::kMaxBlock],
                         float (&dst)[2][ipc::kMaxBlock], uint32_t n, bool on) {
    if (!on && g[0].current() == 0.0f && g[1].current() == 0.0f) return; // off and silent: no work
    g[0].mixInto(dst[0], src[0], n, on ? 1.0f : 0.0f);                  // ramps over one block: no click
    g[1].mixInto(dst[1], src[1], n, on ? 1.0f : 0.0f);
}

// ---------------------------------------------------------------------------------------------
// Clients

std::string AudioService::cmdHello(uint32_t pid, const std::string& name) {
    std::lock_guard lock(mutex_);
    for (uint32_t s = 0; s < ipc::kMaxClients; ++s) {
        auto& c = shared_->clients[s];
        if (c.state != static_cast<uint32_t>(ipc::SlotState::Free)) continue;
        if (!watchProcessLocked(pid)) return "err cannot watch client process";
        c.pid = pid;
        c.xruns = 0;
        const std::wstring w = widen(name).substr(0, 63);
        std::wmemset(c.name, 0, 64);
        std::wmemcpy(c.name, w.c_str(), w.size());
        c.state = static_cast<uint32_t>(ipc::SlotState::Open);
        log("client hello: slot %u pid %u '%s'", s, pid, name.c_str());
        if (onStateChanged) onStateChanged();
        return "ok slot=" + std::to_string(s);
    }
    return "err too many clients";
}

bool AudioService::watchProcessLocked(uint32_t pid) {
    if (watched_.count(pid)) return true;
    HANDLE proc = OpenProcess(SYNCHRONIZE, FALSE, pid);
    if (!proc) return false;
    auto& w = watched_[pid];
    w.service = this;
    w.pid = pid;
    w.process = proc;
    // Fires once when the DAW exits or crashes without saying goodbye.
    RegisterWaitForSingleObject(
        &w.wait, proc,
        [](void* ctx, BOOLEAN) {
            auto* wp = static_cast<Watch*>(ctx);
            wp->service->processExited(wp->pid);
        },
        &w, INFINITE, WT_EXECUTEONLYONCE);
    return true;
}

void AudioService::processExited(uint32_t pid) {
    std::lock_guard lock(mutex_);
    for (auto& c : shared_->clients)
        if (c.pid == pid && c.state != static_cast<uint32_t>(ipc::SlotState::Free)) {
            c.state = static_cast<uint32_t>(ipc::SlotState::Free);
            c.pid = 0;
        }
    if (auto it = watched_.find(pid); it != watched_.end()) {
        UnregisterWait(it->second.wait); // non-blocking: we are inside its callback
        CloseHandle(it->second.process);
        watched_.erase(it);
    }
    maybeIdleLocked();
    if (onStateChanged) onStateChanged();
}

std::string AudioService::cmdStart(uint32_t slot, uint32_t rate, uint32_t block) {
    if (slot >= ipc::kMaxClients) return "err bad slot";
    std::lock_guard lock(mutex_);
    auto& c = shared_->clients[slot];
    if (c.state == static_cast<uint32_t>(ipc::SlotState::Free)) return "err slot not open";
    if (!device_ && !openDeviceLocked()) return "err no device";
    const auto rates = device_->model().rates(true);
    if (std::find(rates.begin(), rates.end(), rate) == rates.end()) return "err unsupported rate";
    block = std::clamp<uint32_t>(block, 16, ipc::kMaxBlock);

    if (!engineRunning_ || !iso_.running() || rate != rate_ || block != block_) {
        const bool switching = block == shared_->pendingBlock.load();
        for (uint32_t s = 0; s < ipc::kMaxClients && !switching; ++s)
            if (s != slot && engineRunning_ && iso_.running() &&
                shared_->clients[s].state == static_cast<uint32_t>(ipc::SlotState::Running)) {
                char buf[96];
                std::snprintf(buf, sizeof buf, "err busy rate=%u block=%u", rate_, block_);
                return buf; // another DAW owns the clock; this one must follow it
            }
        std::string err;
        if (!startEngineLocked(rate, block, &err)) return "err " + err;
    }
    idleSince_ = 0;
    c.xruns = 0;
    missed_[slot] = 0;
    if (block_ == shared_->pendingBlock.load()) {
        // The change has landed. Clients that were running at the old size are still resetting;
        // they now see a running engine at the new size and follow it as usual.
        shared_->pendingBlock = 0;
        log("buffer change to %u done", block_);
    }
    c.state = static_cast<uint32_t>(ipc::SlotState::Running);
    log("client start: slot %u at %u Hz / %u", slot, rate_, block_);
    char buf[128];
    std::snprintf(buf, sizeof buf, "ok rate=%u block=%u inlat=%u outlat=%u", rate_, block_,
                  shared_->inputLatency.load(), shared_->outputLatency.load());
    if (onStateChanged) onStateChanged();
    return buf;
}

std::string AudioService::cmdStop(uint32_t slot) {
    if (slot >= ipc::kMaxClients) return "err bad slot";
    std::lock_guard lock(mutex_);
    log("client stop: slot %u", slot);
    auto& c = shared_->clients[slot];
    if (c.state == static_cast<uint32_t>(ipc::SlotState::Running)) c.state = static_cast<uint32_t>(ipc::SlotState::Open);
    maybeIdleLocked();
    if (onStateChanged) onStateChanged();
    return "ok";
}

std::string AudioService::cmdBye(uint32_t slot) {
    if (slot >= ipc::kMaxClients) return "err bad slot";
    std::lock_guard lock(mutex_);
    log("client bye: slot %u", slot);
    auto& c = shared_->clients[slot];
    c.state = static_cast<uint32_t>(ipc::SlotState::Free);
    c.pid = 0;
    maybeIdleLocked();
    if (onStateChanged) onStateChanged();
    return "ok";
}

std::string AudioService::cmdStatus() {
    std::lock_guard lock(mutex_);
    static const char* states[] = {"idle", "running", "no-device", "error"};
    const auto& st = iso_.stats();
    char buf[768];
    std::snprintf(buf, sizeof buf,
                  "{\"state\":\"%s\",\"device\":%s,\"rate\":%u,\"block\":%u,\"preferredBlock\":%u,\"pendingBlock\":%u,"
                  "\"inLatency\":%u,\"outLatency\":%u,"
                  "\"xruns\":%u,\"usbErrors\":%u,\"usbMaxWaitUs\":%u,\"playbackRestarts\":%u,\"dspLoad\":%.4f,"
                  "\"wakeups\":%u,\"capturedFrames\":%llu,"
                  "\"playbackRates\":[32000,44100,48000],\"volMin\":-127,\"volMax\":0,\"clients\":[",
                  states[std::min<uint32_t>(3, shared_->state.load())], device_ ? "true" : "false",
                  shared_->sampleRate.load(), shared_->blockFrames.load(),
                  static_cast<uint32_t>(params_.get(P::EngineBlock)), shared_->pendingBlock.load(), shared_->inputLatency.load(),
                  shared_->outputLatency.load(), shared_->engineXruns.load(), shared_->usbErrors.load(),
                  st.maxWaitUs.load(), st.playbackRestarts.load(), shared_->dspLoad.load(), st.wakeups.load(),
                  static_cast<unsigned long long>(st.capturedFrames.load()));
    std::string out = buf;
    out.insert(out.size() - std::strlen("\"clients\":["), "\"windows\":" + bridge_.statusJson() + ",");
    bool first = true;
    for (uint32_t s = 0; s < ipc::kMaxClients; ++s) {
        const auto& c = shared_->clients[s];
        if (c.state == static_cast<uint32_t>(ipc::SlotState::Free)) continue;
        std::snprintf(buf, sizeof buf, "%s{\"slot\":%u,\"name\":\"%s\",\"pid\":%u,\"state\":\"%s\",\"xruns\":%u}",
                      first ? "" : ",", s, jsonEscape(narrow(c.name)).c_str(), c.pid.load(),
                      c.state == static_cast<uint32_t>(ipc::SlotState::Running) ? "running" : "open", c.xruns.load());
        out += buf;
        first = false;
    }
    return out + "]}";
}

std::string AudioService::cmdScene(const std::string& verb, const std::string& name) {
    const auto dir = dataDir() / L"scenes";
    if (verb == "list") {
        std::string out = "[";
        std::error_code ec;
        for (const auto& e : std::filesystem::directory_iterator(dir, ec)) {
            if (e.path().extension() != L".json") continue;
            if (out.size() > 1) out += ',';
            out += "\"" + jsonEscape(narrow(e.path().stem().wstring())) + "\"";
        }
        return "ok " + out + "]";
    }
    if (!validSceneName(name)) return "err invalid scene name";
    const auto file = dir / (widen(name) + L".json");
    if (verb == "save") {
        std::ofstream(file) << params_.toJson(false);
        return "ok";
    }
    if (verb == "delete") {
        std::error_code ec;
        return std::filesystem::remove(file, ec) ? "ok" : "err no such scene";
    }
    if (verb == "load") {
        std::ifstream f(file);
        if (!f) return "err no such scene";
        std::stringstream ss;
        ss << f.rdbuf();
        const size_t n = params_.fromJson(ss.str(), false);
        dirty_ = true;
        {
            std::lock_guard lock(mutex_);
            applyHardwareLocked();
        }
        shared_->settingsGeneration.fetch_add(1);
        return "ok " + std::to_string(n);
    }
    return "err unknown scene command";
}

void AudioService::loadWindowsConfig() {
    std::ifstream f(dataDir() / L"windows.json");
    if (!f) return;
    std::stringstream ss;
    ss << f.rdbuf();
    const std::string json = ss.str();
    auto field = [&](const char* key) {
        const std::string k = std::string("\"") + key + "\":\"";
        const auto at = json.find(k);
        if (at == std::string::npos) return std::wstring();
        const auto end = json.find('"', at + k.size());
        return widen(json.substr(at + k.size(), end - at - k.size()));
    };
    bridge_.setEndpoints(field("play"), field("rec"));
}

std::string AudioService::cmdWin(const std::string& verb, const std::string& arg) {
    if (verb == "status") return "ok " + bridge_.statusJson();
    const HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED); // pipe threads have no apartment yet
    std::string out;
    if (verb == "list") {
        out = "ok [";
        for (const auto& e : WinBridge::listRender()) {
            if (out.size() > 4) out += ',';
            out += "{\"id\":\"" + jsonEscape(narrow(e.id)) + "\",\"name\":\"" + jsonEscape(narrow(e.name)) +
                   "\",\"default\":" + (e.isDefault ? "true" : "false") + "}";
        }
        out += "]";
    } else if (verb == "play" || verb == "rec") {
        const std::wstring id = arg == "auto" ? std::wstring() : widen(arg);
        const bool play = verb == "play";
        const std::wstring p = play ? id : bridge_.playEndpoint(), r = play ? bridge_.recEndpoint() : id;
        bridge_.setEndpoints(p, r);
        std::ofstream(dataDir() / L"windows.json")
            << "{\"play\":\"" << jsonEscape(narrow(p)) << "\",\"rec\":\"" << jsonEscape(narrow(r)) << "\"}\n";
        out = "ok";
    } else if (verb == "default") {
        out = WinBridge::setDefaultRender(widen(arg)) ? "ok" : "err Windows refused to change the default device";
    } else {
        out = "err usage: win list | status | play <id|auto> | rec <id|auto> | default <id>";
    }
    if (SUCCEEDED(co)) CoUninitialize();
    return out;
}

std::string AudioService::cmdMode(const std::string& mode) {
    const auto dir = exeDir();
    std::wstring args;
    if (mode == "windows") {
        args = L"windows-mode";
    } else if (mode == "asio") {
        std::filesystem::path inf;
        for (const auto& c : {dir / L"umc22_winusb.inf", dir / L"..\\driver\\umc22_winusb.inf",
                              dir / L"..\\..\\..\\driver\\umc22_winusb.inf"})
            if (std::filesystem::exists(c)) inf = std::filesystem::weakly_canonical(c);
        if (inf.empty()) return "err umc22_winusb.inf not found";
        args = L"asio-mode \"" + inf.wstring() + L"\"";
    } else {
        return "err mode must be asio or windows";
    }
    {
        std::lock_guard lock(mutex_);
        stopEngineLocked();
        device_.reset(); // release the WinUSB handle before the driver changes
        shared_->state = static_cast<uint32_t>(ipc::EngineState::NoDevice);
    }
    const std::wstring setup = (dir / L"umc22_setup.exe").wstring();
    SHELLEXECUTEINFOW sei{sizeof sei};
    sei.fMask = SEE_MASK_NOCLOSEPROCESS;
    sei.lpVerb = L"runas";
    sei.lpFile = setup.c_str();
    sei.lpParameters = args.c_str();
    sei.nShow = SW_HIDE;
    if (!ShellExecuteExW(&sei)) return "err elevation cancelled";
    WaitForSingleObject(sei.hProcess, 120000);
    DWORD code = 1;
    GetExitCodeProcess(sei.hProcess, &code);
    CloseHandle(sei.hProcess);
    if (mode == "asio") onDeviceArrival();
    return code == 0 ? "ok (replug the UMC22 if it does not switch immediately)" : "err umc22_setup failed";
}

// ---------------------------------------------------------------------------------------------
// Protocol

std::string AudioService::handle(const std::string& request) {
    std::istringstream in(request);
    std::string cmd;
    in >> cmd;
    if (cmd == "hello") return "err The UMC22 driver was updated: restart this application to load it.";
    if (cmd == "hello2") {
        uint32_t pid = 0;
        in >> pid;
        std::string name;
        std::getline(in >> std::ws, name);
        return cmdHello(pid, name.empty() ? "client" : name);
    }
    if (cmd == "start") {
        uint32_t slot = 0, rate = 0, block = 0;
        in >> slot >> rate >> block;
        return cmdStart(slot, rate, block);
    }
    if (cmd == "stop" || cmd == "bye") {
        uint32_t slot = UINT32_MAX;
        in >> slot;
        return cmd == "stop" ? cmdStop(slot) : cmdBye(slot);
    }
    if (cmd == "status") return "ok " + cmdStatus();
    if (cmd == "params") return "ok " + params_.toJson();
    if (cmd == "info") {
        std::string out = "ok [";
        char buf[256];
        for (int i = 0; i < static_cast<int>(P::Count); ++i) {
            const auto& pi = dsp::paramInfo(static_cast<P>(i));
            std::snprintf(buf, sizeof buf, "%s{\"id\":\"%s\",\"min\":%g,\"max\":%g,\"def\":%g,\"unit\":\"%s\"}",
                          i ? "," : "", pi.id, pi.min, pi.max, pi.def, pi.unit);
            out += buf;
        }
        return out + "]";
    }
    if (cmd == "get" || cmd == "set") {
        std::string id;
        float v = 0;
        in >> id >> v;
        const P p = dsp::findParam(id);
        if (p == P::Count) return "err unknown parameter";
        if (cmd == "set") {
            if (p == P::EngineRate || p == P::EngineBlock) {
                // Preferred values for the next start (an ASIO host decides while it runs).
                params_.set(p, v);
                dirty_ = true;
            } else {
                setParam(p, v);
            }
        }
        char buf[64];
        std::snprintf(buf, sizeof buf, "ok %g", params_.get(p));
        return buf;
    }
    if (cmd == "reset") {
        params_.resetDefaults();
        dirty_ = true;
        std::lock_guard lock(mutex_);
        applyHardwareLocked();
        return "ok";
    }
    if (cmd == "layout") {
        // Lets non-C++ clients (the WinUI panel) read the shared block without mirroring the struct.
        char buf[320];
        std::snprintf(buf, sizeof buf,
                      "ok {\"size\":%zu,\"state\":%zu,\"sampleRate\":%zu,\"blockFrames\":%zu,\"blockCounter\":%zu,"
                      "\"engineXruns\":%zu,\"dspLoad\":%zu,\"heartbeat\":%zu,\"meters\":%zu,\"meterStride\":%zu,"
                      "\"meterCount\":%u}",
                      sizeof(ipc::SharedBlock), offsetof(ipc::SharedBlock, state), offsetof(ipc::SharedBlock, sampleRate),
                      offsetof(ipc::SharedBlock, blockFrames), offsetof(ipc::SharedBlock, blockCounter),
                      offsetof(ipc::SharedBlock, engineXruns), offsetof(ipc::SharedBlock, dspLoad),
                      offsetof(ipc::SharedBlock, panelHeartbeatMs), offsetof(ipc::SharedBlock, meters),
                      sizeof(ipc::Meter), ipc::kMeterCount);
        return buf;
    }
    if (cmd == "clear-clips") {
        for (auto& m : shared_->meters) m.clip = 0;
        return "ok";
    }
    if (cmd == "scene") {
        std::string verb, name;
        in >> verb;
        std::getline(in >> std::ws, name);
        return cmdScene(verb, name);
    }
    if (cmd == "mode") {
        std::string m;
        in >> m;
        return cmdMode(m);
    }
    if (cmd == "save") {
        saveSettings();
        return "ok";
    }
    if (cmd == "restart") return restart();
    if (cmd == "buffer") {
        uint32_t block = 0;
        in >> block;
        return cmdBuffer(block);
    }
    if (cmd == "win") {
        std::string verb, arg;
        in >> verb;
        std::getline(in >> std::ws, arg);
        return cmdWin(verb, arg);
    }
    if (cmd == "diag") {
        const auto file = dataDir() / L"diagnostics.txt";
        std::ofstream f(file);
        f << "umc22 diagnostics\n\nstatus: " << cmdStatus() << "\n\nparams: " << params_.toJson() << "\n\n";
        {
            std::lock_guard lock(mutex_);
            if (device_) f << "device: " << narrow(device_->path()) << "\n" << usb::describe(device_->model());
            else f << "device: not connected / not in ASIO mode\n";
        }
        return "ok " + narrow(file.wstring());
    }
    return "err unknown command";
}

std::wstring AudioService::statusText() const {
    std::lock_guard lock(mutex_);
    wchar_t buf[128];
    if (!device_) return L"UMC22: not connected (or in Windows mode)";
    if (!engineRunning_) return L"UMC22: ready (idle, 0% CPU)";
    int clients = 0;
    for (const auto& c : shared_->clients) clients += c.state == static_cast<uint32_t>(ipc::SlotState::Running);
    std::swprintf(buf, 128, L"UMC22: %u Hz, %u samples, %d client%s%s", rate_, block_, clients, clients == 1 ? L"" : L"s",
                  params_.on(P::WinOn) ? L" + Windows audio" : L"");
    return buf;
}

} // namespace umc22::service
