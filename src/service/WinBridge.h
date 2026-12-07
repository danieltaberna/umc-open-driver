// WinBridge: Windows audio in and out of the umc22 engine, so system sounds, browsers, games and
// calls use the UMC22 while ASIO hosts use it too (no Voicemeeter needed).
//
// Windows gives audio endpoints only to kernel drivers, and the UMC22 is bound to WinUSB, so the
// bridge borrows a virtual endpoint (VB-CABLE, Voicemeeter VAIO, Steam Streaming Speakers, ...):
//   playback: Windows' output is set to the virtual device; the bridge loopback-captures its mix
//             and the engine adds it to the UMC22 output at the "win.level" fader.
//   record:   the processed UMC22 inputs are rendered into a cable's input, so apps can record
//             the cable's output (e.g. "CABLE Output") as their microphone.
// Each direction crosses clocks through a ring with a DriftResampler on its consumer side.
// All WASAPI work happens on one thread, which wakes every 5 ms only while a direction is on.
#pragma once

#include "dsp/DriftResampler.h"
#include "dsp/Params.h"
#include "ipc/Shared.h"
#include "service/SpscRing.h"

#include <windows.h>

#include <atomic>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace umc22::service {

struct AudioEndpoint {
    std::wstring id, name;
    bool isDefault = false;
};

class WinBridge {
public:
    explicit WinBridge(const dsp::Params& params);
    ~WinBridge();

    // COM must be initialised on the calling thread.
    static std::vector<AudioEndpoint> listRender();
    // Makes an endpoint Windows' default output for every role (console, multimedia, communications).
    static bool setDefaultRender(const std::wstring& id);

    // Control thread. Empty id = pick automatically.
    void setEndpoints(const std::wstring& play, const std::wstring& rec);
    std::wstring playEndpoint() const;
    std::wstring recEndpoint() const;
    void start(uint32_t engineRate, uint32_t block); // while the engine thread is not running
    void stop();                                     // after the engine thread has stopped
    void poke();                                     // a parameter changed: re-check on the bridge thread
    std::string statusJson() const;

    // Engine thread.
    bool pull(float* l, float* r, uint32_t n);             // Windows playback for this block; false = none
    void push(const float* l, const float* r, uint32_t n); // the B bus to Windows
    bool recording() const { return recActive_.load(std::memory_order_relaxed); }

    std::function<void(const char*)> log;

private:
    enum class State { Off, Starting, Running, NoEndpoint, Error };
    struct DirStatus {
        State state = State::Off;
        std::wstring id, name;
        uint32_t rate = 0;
        std::string error;
        bool automatic = true;
    };
    struct Streams;

    void run();
    void setStatus(bool play, const DirStatus& s);

    const dsp::Params& params_;
    mutable std::mutex mutex_; // endpoints + status
    std::wstring playId_, recId_;
    uint32_t configGen_ = 0;
    DirStatus status_[2];

    std::thread thread_;
    HANDLE stop_ = nullptr;
    HANDLE wake_ = nullptr;
    uint32_t engineRate_ = 48000;
    uint32_t block_ = 256;

    FloatRing playRing_{16}; // bridge thread -> engine thread
    FloatRing recRing_{16};  // engine thread -> bridge thread
    std::atomic<bool> playActive_{false};
    std::atomic<bool> recActive_{false};
    std::atomic<uint32_t> playEpoch_{0}; // bumps when the playback stream (re)opens
    std::atomic<uint32_t> playRate_{48000};
    uint32_t enginePlayEpoch_ = UINT32_MAX;
    std::atomic<uint32_t> drops_[2] = {}; // times a direction ran dry after it had started
    dsp::DriftResampler playRs_;           // engine thread
    float scratch_[ipc::kMaxBlock * 2] = {}; // engine thread
};

} // namespace umc22::service
