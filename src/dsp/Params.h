// Parameter registry: every user-facing control of the engine, addressable by a stable string id
// (used by the pipe protocol, the panel and scene files) and by enum index (used on the RT thread).
// Values are atomics: the control thread writes, the engine reads once per block.
#pragma once

#include <atomic>
#include <cmath>
#include <cstdint>
#include <string>
#include <string_view>

namespace umc22::dsp {

#define UMC22_INPUT_PARAMS(C)                                                                           \
    X(In##C##Trim, "in" #C ".trim", -24, 24, 0, "dB")                                                    \
    X(In##C##Phase, "in" #C ".phase", 0, 1, 0, "bool")                                                   \
    X(In##C##HpfOn, "in" #C ".hpf.on", 0, 1, 0, "bool")                                                  \
    X(In##C##HpfFreq, "in" #C ".hpf.freq", 20, 400, 80, "Hz")                                            \
    X(In##C##GateOn, "in" #C ".gate.on", 0, 1, 0, "bool")                                                \
    X(In##C##GateThreshold, "in" #C ".gate.threshold", -90, 0, -50, "dB")                                \
    X(In##C##CompOn, "in" #C ".comp.on", 0, 1, 0, "bool")                                                \
    X(In##C##CompThreshold, "in" #C ".comp.threshold", -60, 0, -18, "dB")                                \
    X(In##C##CompRatio, "in" #C ".comp.ratio", 1, 20, 3, "ratio")                                        \
    X(In##C##CompAttack, "in" #C ".comp.attack", 0.1f, 100, 10, "ms")                                    \
    X(In##C##CompRelease, "in" #C ".comp.release", 10, 1000, 120, "ms")                                  \
    X(In##C##CompMakeup, "in" #C ".comp.makeup", 0, 24, 0, "dB")                                         \
    X(In##C##EqOn, "in" #C ".eq.on", 0, 1, 0, "bool")                                                    \
    X(In##C##EqLowGain, "in" #C ".eq.low.gain", -15, 15, 0, "dB")                                        \
    X(In##C##EqLowFreq, "in" #C ".eq.low.freq", 40, 400, 100, "Hz")                                      \
    X(In##C##EqMidGain, "in" #C ".eq.mid.gain", -15, 15, 0, "dB")                                        \
    X(In##C##EqMidFreq, "in" #C ".eq.mid.freq", 200, 8000, 1000, "Hz")                                   \
    X(In##C##EqMidQ, "in" #C ".eq.mid.q", 0.3f, 5, 1, "Q")                                               \
    X(In##C##EqHighGain, "in" #C ".eq.high.gain", -15, 15, 0, "dB")                                      \
    X(In##C##EqHighFreq, "in" #C ".eq.high.freq", 2000, 16000, 8000, "Hz")

#define UMC22_CLIENT_PARAMS(N)                                                                          \
    X(Client##N##Level, "client" #N ".level", -60, 6, 0, "dB")                                           \
    X(Client##N##Mute, "client" #N ".mute", 0, 1, 0, "bool")

#define UMC22_PARAMS                                                                                    \
    UMC22_INPUT_PARAMS(1)                                                                               \
    UMC22_INPUT_PARAMS(2)                                                                               \
    X(InputMode, "input.mode", 0, 3, 1, "enum:stereo,mono-sum,in1-both,in2-both")                            \
    X(InputLink, "input.link", 0, 1, 0, "bool")                                                         \
    X(MonOn, "mon.on", 0, 1, 0, "bool")                                                                 \
    X(MonLevel, "mon.level", -60, 6, -6, "dB")                                                          \
    X(MonPan1, "mon.pan1", -1, 1, -1, "pan")                                                            \
    X(MonPan2, "mon.pan2", -1, 1, 1, "pan")                                                             \
    UMC22_CLIENT_PARAMS(1) UMC22_CLIENT_PARAMS(2) UMC22_CLIENT_PARAMS(3) UMC22_CLIENT_PARAMS(4)         \
    UMC22_CLIENT_PARAMS(5) UMC22_CLIENT_PARAMS(6) UMC22_CLIENT_PARAMS(7) UMC22_CLIENT_PARAMS(8)         \
    X(OutVolume, "out.volume", -60, 0, 0, "dB")                                                         \
    X(OutMute, "out.mute", 0, 1, 0, "bool")                                                             \
    X(OutDim, "out.dim", 0, 1, 0, "bool")                                                               \
    X(OutDimLevel, "out.dim.level", -40, 0, -20, "dB")                                                  \
    X(OutMono, "out.mono", 0, 1, 0, "bool")                                                             \
    X(OutSwap, "out.swap", 0, 1, 0, "bool")                                                             \
    X(OutLimiterOn, "out.limiter.on", 0, 1, 0, "bool")                                                  \
    X(OutLimiterCeiling, "out.limiter.ceiling", -12, 0, -1, "dB")                                       \
    X(DitherMode, "dither.mode", 0, 2, 1, "enum:off,tpdf,shaped")                                       \
    X(LoopbackOn, "loopback.on", 0, 1, 0, "bool")                                                       \
    X(WinOn, "win.on", 0, 1, 0, "bool")                                                                 \
    X(WinLevel, "win.level", -60, 6, 0, "dB")                                                           \
    X(WinMute, "win.mute", 0, 1, 0, "bool")                                                             \
    X(WinRecOn, "win.rec.on", 0, 1, 0, "bool")                                                          \
    /* How Windows sound reaches the engine when its device is Automatic: 0 = a virtual cable,          \
       1 = the PC's built-in output (captured, not heard), which leaves the one cable for the mic. */  \
    X(WinVia, "win.via", 0, 1, 0, "enum:cable,builtin")                                                 \
    /* Routing, Voicemeeter style: A = the UMC22 output, B = the Windows mic (cable). The inputs reach A \
       through software monitoring (mon.on). */                                                         \
    X(RouteDawA, "route.daw.a", 0, 1, 1, "bool")                                                        \
    X(RouteWinA, "route.win.a", 0, 1, 1, "bool")                                                        \
    X(RouteInB, "route.in.b", 0, 1, 1, "bool")                                                          \
    X(RouteInBRaw, "route.in.b.raw", 0, 1, 0, "bool")                                                   \
    X(RouteWinB, "route.win.b", 0, 1, 0, "bool")                                                        \
    X(RouteDawB, "route.daw.b", 0, 1, 0, "bool")                                                        \
    /* On: ASIO inputs 1/2 are the dry inputs and 5/6 carry the channel strip (FX for apps only). */    \
    X(DawRaw, "daw.raw", 0, 1, 1, "bool")                                                               \
    /* Also offer the DAW the other version of the inputs (ASIO 5/6). Off: fewer inputs to pick from. */ \
    X(DawBoth, "daw.both", 0, 1, 0, "bool")                                                             \
    X(EngineRate, "engine.rate", 32000, 48000, 48000, "Hz")                                             \
    X(EngineBlock, "engine.block", 32, 2048, 256, "frames")                                             \
    X(EngineProfile, "engine.profile", 0, 2, 0, "enum:auto,efficient,low-latency")

enum class P : uint16_t {
#define X(e, id, mn, mx, def, unit) e,
    UMC22_PARAMS
#undef X
    Count
};

struct ParamInfo {
    const char* id;
    float min, max, def;
    const char* unit;
};

const ParamInfo& paramInfo(P p);
// Returns P::Count when the id is unknown.
P findParam(std::string_view id);

class Params {
public:
    Params();
    float get(P p) const { return values_[static_cast<size_t>(p)].load(std::memory_order_relaxed); }
    bool on(P p) const { return get(p) >= 0.5f; }
    // Clamps to the parameter's range. Returns the stored value.
    float set(P p, float v);
    void resetDefaults();
    uint32_t generation() const { return generation_.load(std::memory_order_acquire); }

    // Flat JSON object {"id": value, ...}. fromJson ignores unknown ids, so old scenes keep loading.
    std::string toJson(bool includeEngine = true) const;
    size_t fromJson(std::string_view json, bool includeEngine = true);

private:
    std::atomic<float> values_[static_cast<size_t>(P::Count)];
    std::atomic<uint32_t> generation_{0};
};

inline float dbToGain(float db) { return db <= -96.0f ? 0.0f : std::pow(10.0f, db / 20.0f); }

} // namespace umc22::dsp
