// Isochronous streaming engine for the UMC22 over WinUSB.
//
// One MMCSS "Pro Audio" thread keeps capture and playback transfers queued and wakes once per
// `wakeMs` (not once per USB frame). Playback packets are sized by PacketScheduler because the
// PCM2902 playback endpoint is adaptive; WinUSB always fills OUT packets to wMaxPacketSize, so
// variable-size packets are sent as single-packet transfers and only constant-size streams
// (48 kHz stereo = exactly 192 bytes) are batched.
#pragma once

#include "usb/PacketScheduler.h"
#include "usb/WinUsbDevice.h"

#include <atomic>
#include <cstdint>
#include <string>
#include <thread>
#include <vector>

namespace umc22::usb {

struct IsoConfig {
    uint32_t rate = 48000;
    bool playback = true;
    bool capture = true;
    uint8_t channels = 2;  // 1 uses the mono alt settings (half the USB payload)
    uint32_t wakeMs = 4;   // packets handled per wake-up: higher = fewer wake-ups, more latency
    uint32_t queueMs = 8;  // playback packets kept in flight (output safety margin)
};

class IsoCallback {
public:
    virtual ~IsoCallback() = default;
    // Interleaved 16-bit frames from one USB packet (async: 47..49 frames at 48 kHz).
    virtual void captured(const int16_t* frames, uint32_t count) = 0;
    // Fill exactly `count` interleaved 16-bit frames for one playback packet/transfer.
    virtual void render(int16_t* frames, uint32_t count) = 0;
    // Called on the engine thread after a fatal I/O error (usually unplug). The engine has stopped.
    virtual void deviceLost() {}
};

struct IsoStats {
    std::atomic<uint64_t> capturedFrames{0};
    std::atomic<uint64_t> playedFrames{0};
    std::atomic<uint32_t> capturePacketErrors{0};
    std::atomic<uint32_t> streamRestarts{0};
    std::atomic<uint32_t> playbackRestarts{0}; // the part of streamRestarts that was playback
    std::atomic<uint32_t> wakeups{0};
    std::atomic<uint32_t> minCaptureFrames{UINT32_MAX};
    std::atomic<uint32_t> maxCaptureFrames{0};
    // Why the engine gave up (see IsoEngine::LostReason) and the Win32 error involved.
    std::atomic<uint32_t> lostReason{0};
    std::atomic<uint32_t> lostError{0};
    std::atomic<uint32_t> maxWaitUs{0}; // longest sleep between USB wake-ups
    std::atomic<uint32_t> maxBusyUs{0}; // longest time spent handling one wake-up
    // First transfer failure: where (1 capture result, 2 capture packet status, 3 playback result).
    std::atomic<uint32_t> firstFailWhere{0};
    std::atomic<uint32_t> firstFailError{0};
    std::atomic<uint32_t> firstFailStatus{0};
};

class IsoEngine {
public:
    IsoEngine() = default;
    ~IsoEngine() { stop(); }
    IsoEngine(const IsoEngine&) = delete;
    IsoEngine& operator=(const IsoEngine&) = delete;

    bool start(WinUsbDevice& device, const IsoConfig& config, IsoCallback& callback, std::string* error = nullptr);
    void stop();
    bool running() const { return running_.load(); }
    const IsoStats& stats() const { return stats_; }
    const IsoConfig& config() const { return config_; }
    // Output latency added by the queued playback packets, in frames.
    uint32_t playbackQueueFrames() const;

private:
    struct Transfer {
        OVERLAPPED ov{};
        uint32_t offset = 0;
        uint32_t packets = 0;
        uint32_t length = 0;                         // playback: bytes queued in this transfer
        std::vector<USBD_ISO_PACKET_DESCRIPTOR> iso; // capture: per-packet results
    };
    struct Stream {
        uint8_t iface = 0;
        uint8_t endpoint = 0;
        uint8_t alt = 0;
        uint32_t maxPacket = 0;
        std::vector<uint8_t> buffer;
        WINUSB_ISOCH_BUFFER_HANDLE bufferHandle = nullptr;
        std::vector<Transfer> transfers;
        size_t next = 0; // oldest in-flight transfer
        bool active = false;
    };

    bool setupStream(Stream& s, bool playback, std::string* error);    // choose alt setting
    bool allocateStream(Stream& s, bool playback, std::string* error); // register buffer, transfers
    void releaseStream(Stream& s);
    void releaseAll();
    bool submitCapture(Transfer& t, bool continueStream);
    bool submitPlayback(Transfer& t, bool continueStream);
    void fillPlayback(Transfer& t);
    bool onCaptureDone();
    bool onPlaybackGroupDone();
    static bool isFatal(DWORD error);
    bool noteResult(uint32_t& failures, bool failed); // false once failures look permanent
    // Records why streaming stopped and returns false. Reasons: 1 capture completion fatal,
    // 2 capture resubmit failed, 3 playback completion fatal, 4 playback resubmit failed,
    // 5 four failed transfers in a row (stream stuck; the service reopens it), 6 no completion within 1 s.
    bool giveUp(uint32_t reason, uint32_t error);
    bool restartStream(Stream& s, bool playback);
    void noteFirstFailure(uint32_t where, uint32_t error, uint32_t usbdStatus);
    bool prepare(std::string* error); // engine thread: alt settings, buffers, priming
    void run();

    WinUsbDevice* device_ = nullptr;
    IsoCallback* callback_ = nullptr;
    IsoConfig config_;
    PacketScheduler scheduler_;
    Stream cap_, play_;
    uint32_t frameBytes_ = 4;
    uint32_t playPacketsPerTransfer_ = 1;
    uint32_t playGroup_ = 1; // transfers completed per playback wake-up
    uint32_t captureFailures_ = 0;  // failed transfers in a row, per stream: capture successes must
    uint32_t playbackFailures_ = 0; // not hide a playback stream that keeps failing (silent output)
    int64_t qpcFreq_ = 1;
    HANDLE stopEvent_ = nullptr;
    std::thread thread_;
    std::atomic<bool> running_{false};
    bool lost_ = false;
    IsoStats stats_;
};

} // namespace umc22::usb
