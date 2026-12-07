// Shared-memory contract between umc22svc (owns the device) and its clients (ASIO DLL, panel).
//
// Real-time path (no syscalls besides one event signal/wait per block, no copies for ASIO):
//   service: writes the input block into every active client's slot.in[idx], signals slot "go"
//   client : host's bufferSwitch(idx) reads slot.in[idx], writes slot.out[idx], signals "done"
//   service: mixes slot.out[idx] of every client that finished in time
// ASIO buffers point straight into the slot, so the host reads/writes shared memory directly.
//
// Control (open/start/stop, parameters, scenes) goes over the named pipe kPipeName.
#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>

namespace umc22::ipc {

// v2: 6 ASIO inputs and 10 meters. A new name, so a DLL still loaded from v1 never maps the wrong layout.
inline constexpr wchar_t kSharedName[] = L"Local\\umc22.engine.v2";
inline constexpr wchar_t kPipeName[] = L"\\\\.\\pipe\\umc22.v1";
inline constexpr wchar_t kServiceMutex[] = L"Local\\umc22.service.v1";
// Per-slot event names: printf-style with the slot index.
inline constexpr wchar_t kGoEventFmt[] = L"Local\\umc22.go.%u";
inline constexpr wchar_t kDoneEventFmt[] = L"Local\\umc22.done.%u";

inline constexpr uint32_t kMagic = 0x32324D55; // "UM22"
inline constexpr uint32_t kVersion = 2;
inline constexpr uint32_t kMaxClients = 8;
inline constexpr uint32_t kMaxBlock = 2048;
inline constexpr uint32_t kInputs = 6;  // 1-2 inputs after the channel strip, 3-4 loopback, 5-6 raw inputs
inline constexpr uint32_t kOutputs = 2;
inline constexpr uint32_t kMeterCount = 10; // in1, in2, loop1, loop2, out1, out2, win1, win2, busB1, busB2

enum class EngineState : uint32_t { Idle = 0, Running = 1, NoDevice = 2, Error = 3 };
enum class SlotState : uint32_t { Free = 0, Open = 1, Running = 2 };

struct alignas(64) Meter {
    std::atomic<float> peak;   // linear, decays in the service
    std::atomic<float> rms;    // linear, ~300 ms window
    std::atomic<uint32_t> clip; // sticky count, panel clears it
};

struct alignas(64) ClientSlot {
    std::atomic<uint32_t> state;     // SlotState
    std::atomic<uint32_t> pid;
    std::atomic<uint32_t> xruns;     // blocks this client missed
    std::atomic<uint32_t> bufferIndex; // which half (0/1) the current "go" refers to
    wchar_t name[64];                // host name for the mixer strip
    float in[2][kInputs][kMaxBlock];
    float out[2][kOutputs][kMaxBlock];
};

struct SharedBlock {
    uint32_t magic;
    uint32_t version;
    std::atomic<uint32_t> state;        // EngineState
    std::atomic<uint32_t> sampleRate;
    std::atomic<uint32_t> blockFrames;
    std::atomic<uint32_t> inputLatency; // frames, reported to ASIO hosts
    std::atomic<uint32_t> outputLatency;
    std::atomic<uint64_t> samplePosition; // first frame of the current block
    std::atomic<uint64_t> systemTimeNs;   // QPC time at which the current block was captured
    std::atomic<uint32_t> blockCounter;
    std::atomic<uint32_t> engineXruns;    // device-side under/overruns
    std::atomic<uint32_t> usbErrors;
    std::atomic<float> dspLoad;           // engine time per block / block duration
    std::atomic<uint64_t> panelHeartbeatMs; // GetTickCount64 from the panel: meters only run while fresh
    std::atomic<uint32_t> settingsGeneration; // bumps whenever a parameter changes
    // Live buffer-size change: bumps when the user picks a new size while DAWs run. Each running
    // DLL then asks its host for an ASIO reset, and offers pendingBlock when the host re-opens.
    std::atomic<uint32_t> bufferChange;
    std::atomic<uint32_t> pendingBlock;   // 0 = no change in progress
    Meter meters[kMeterCount];
    ClientSlot clients[kMaxClients];
};

// The 32-bit ASIO DLL (for 32-bit hosts) maps the same block as the 64-bit service: the layout
// must not depend on pointer size. These are the offsets of the 64-bit build.
static_assert(offsetof(SharedBlock, state) == 8);
static_assert(offsetof(SharedBlock, samplePosition) == 32);
static_assert(offsetof(SharedBlock, panelHeartbeatMs) == 64);
static_assert(offsetof(SharedBlock, pendingBlock) == 80); // used the padding before meters
static_assert(offsetof(SharedBlock, meters) == 128);
static_assert(sizeof(Meter) == 64);
static_assert(sizeof(ClientSlot) % 64 == 0);
static_assert(sizeof(SharedBlock) == 1050880);

} // namespace umc22::ipc
