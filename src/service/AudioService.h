// umc22svc core: owns the UMC22, runs the engine thread, serves ASIO clients through shared memory
// and answers control requests (pipe / tray).
#pragma once

#include "dsp/Mixer.h"
#include "dsp/Params.h"
#include "ipc/Shared.h"
#include "service/SpscRing.h"
#include "service/WinBridge.h"
#include "usb/IsoEngine.h"
#include "usb/WinUsbDevice.h"

#include <windows.h>

#include <atomic>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

namespace umc22::service {

class AudioService : private usb::IsoCallback {
public:
    AudioService();
    ~AudioService();

    bool init(std::string* error);
    void shutdown();

    // Device plug/unplug (called from the window thread on WM_DEVICECHANGE).
    void onDeviceArrival();
    void onDeviceRemoval();
    bool devicePresent() const;

    // One request line in, one response line out (pipe protocol, see docs/protocol.md).
    std::string handle(const std::string& request);

    dsp::Params& params() { return params_; }
    const ipc::SharedBlock& shared() const { return *shared_; }
    std::wstring statusText() const;
    std::function<void()> onStateChanged; // tray tooltip refresh

    // Parameter changes that touch hardware or the engine.
    void setParam(dsp::P p, float v);
    void saveSettings();
    // Tray / panel "force restart": reopens the USB device and restarts the engine and the Windows
    // bridge with the same settings, keeping ASIO clients attached. Clears the counters.
    std::string restart();
    // Appends a timestamped line to %APPDATA%\umc22\umc22svc.log (control-path events only, never RT).
    void log(const char* fmt, ...);

private:
    // IsoCallback (USB thread)
    void captured(const int16_t* frames, uint32_t count) override;
    void render(int16_t* frames, uint32_t count) override;
    void deviceLost() override;

    // Engine lifecycle (control thread, under mutex_)
    bool openDeviceLocked();
    bool startEngineLocked(uint32_t rate, uint32_t block, std::string* error);
    void stopEngineLocked();
    void applyHardwareLocked();
    void engineThread();
    void processBlock(uint32_t n);
    void updateMeters(int index, const float* x, uint32_t n);
    bool watchProcessLocked(uint32_t pid);
    void processExited(uint32_t pid);

    // Client commands
    std::string cmdHello(uint32_t pid, const std::string& name);
    std::string cmdStart(uint32_t slot, uint32_t rate, uint32_t block);
    std::string cmdStop(uint32_t slot);
    std::string cmdBye(uint32_t slot);
    std::string cmdStatus();
    std::string cmdScene(const std::string& verb, const std::string& name);
    std::string cmdMode(const std::string& mode);
    std::string cmdWin(const std::string& verb, const std::string& arg);
    std::string cmdBuffer(uint32_t block);
    std::string restartLocked();
    void watchdogTick(); // thread-pool timer, once a second while the engine runs
    void maybeIdleLocked();
    // Software monitoring and Windows audio run the engine without any ASIO client.
    bool keepAliveLocked() const;
    void ensureRunningLocked();
    void loadWindowsConfig();

    std::filesystem::path dataDir() const;

    mutable std::mutex mutex_;
    dsp::Params params_;
    dsp::Mixer mixer_;
    std::unique_ptr<usb::WinUsbDevice> device_;
    usb::IsoEngine iso_;
    WinBridge bridge_{params_};

    HANDLE mapping_ = nullptr;
    ipc::SharedBlock* shared_ = nullptr;
    HANDLE goEvents_[ipc::kMaxClients] = {};
    HANDLE doneEvents_[ipc::kMaxClients] = {};
    struct Watch {
        AudioService* service = nullptr;
        uint32_t pid = 0;
        HANDLE process = nullptr;
        HANDLE wait = nullptr;
    };
    std::map<uint32_t, Watch> watched_; // client processes (one wait per DAW, not per open)

    SpscRing captureRing_;
    SpscRing playbackRing_;
    HANDLE blockReady_ = nullptr;
    HANDLE engineStop_ = nullptr;
    std::thread engine_;
    std::atomic<bool> engineRunning_{false};
    std::atomic<bool> deviceLost_{false};
    uint32_t block_ = 256;
    uint32_t rate_ = 48000;
    uint32_t playbackTarget_ = 0; // playback ring fill we steer towards (drift control)
    float fillAverage_ = 0;
    uint32_t missed_[ipc::kMaxClients] = {}; // deadlines a client missed in a row (engine thread only)
    uint64_t idleSince_ = 0;      // GetTickCount64 when the last client stopped (0 = not idle)
    // Watchdog: restarts a stream whose output keeps dropping out (see watchdogTick).
    static constexpr uint32_t kStuckXrunsPerSecond = 100; // healthy: 0; stuck: hundreds
    static constexpr uint32_t kStuckSeconds = 3;
    PTP_TIMER watchdog_ = nullptr;
    uint32_t watchXruns_ = 0;
    uint32_t badSeconds_ = 0;
    uint32_t minQueueMs_ = 0; // playback queue floor, raised when the queue has run dry on this PC
    uint32_t queuedMs_ = 0;   // what the running (or last) stream queued
    uint64_t lastAutoRestart_ = 0;

    // Engine scratch (planar float)
    float in_[2][ipc::kMaxBlock];
    float out_[2][ipc::kMaxBlock];
    float loop_[2][ipc::kMaxBlock];
    float win_[2][ipc::kMaxBlock];
    float raw_[2][ipc::kMaxBlock];  // inputs before the channel strip
    float inStereo_[2][ipc::kMaxBlock]; // the inputs placed left / right / centre for the B bus
    float daw_[2][ipc::kMaxBlock];  // all ASIO clients, before routing
    float busB_[2][ipc::kMaxBlock]; // the Windows mic
    // Click-free routing switches: DAW->A, Windows->A, inputs->B, DAW->B, Windows->B.
    dsp::SmoothedGain route_[5][2];
    void route(dsp::SmoothedGain (&g)[2], const float (&src)[2][ipc::kMaxBlock], float (&dst)[2][ipc::kMaxBlock],
               uint32_t n, bool on);
    int16_t pcm_[ipc::kMaxBlock * 2];
    uint64_t lastSave_ = 0;
    std::atomic<bool> dirty_{false};
};

} // namespace umc22::service
