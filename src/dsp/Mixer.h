// The engine's signal path, block by block (planar float):
//
//   hw in 1/2 -> [trim/phase] -> [HPF] -> [gate] -> [comp] -> [EQ] -> input mode -> clients + monitor
//   clients' outputs x level + monitor mix -> [swap] -> [mono] -> [limiter] -> loopback + dither -> USB
//
// Stages that are switched off are skipped entirely: the default chain is a copy, a sum and a dither.
// Volume, mute and dim are applied by the device's own feature unit (zero CPU), not here.
#pragma once

#include "dsp/Convert.h"
#include "dsp/Params.h"
#include "dsp/Processors.h"

#include <cstddef>
#include <cstdint>

namespace umc22::dsp {

inline constexpr int kMixerClients = 8;

class Mixer {
public:
    void prepare(float rate);

    // Channel strip + input mode, in place on the two hardware input channels.
    void processInputs(float* in1, float* in2, size_t n, const Params& p);
    // The two mono inputs as a stereo pair for the apps' mic: input 1 left, input 2 right, or in the
    // middle where input.mode centres it (the MONO buttons).
    static void inputsToStereo(const float* in1, const float* in2, float* l, float* r, size_t n, const Params& p);
    // Whether MONO centres input 0 or 1.
    static bool centred(int input, const Params& p);

    // Output bus: clear, accumulate sources, then finish.
    void addClient(int slot, const float* l, const float* r, float* outL, float* outR, size_t n, const Params& p);
    // A client that is open but missed this block: keep its ramp state consistent.
    void skipClient(int slot) { clientGain_[slot][0].set(0.0f); clientGain_[slot][1].set(0.0f); }
    void addMonitor(const float* in1, const float* in2, float* outL, float* outR, size_t n, const Params& p);
    // Windows audio (from the WASAPI bridge): its fader and mute, in place, before it is routed.
    void windowsGain(float* l, float* r, size_t n, const Params& p);
    void finishOutput(float* l, float* r, size_t n, const Params& p);

    // Interleaves and dithers the final bus to 16-bit for the device.
    void toDevice(const float* l, const float* r, int16_t* out, size_t n);

private:
    void refresh(const Params& p);

    struct Strip {
        Biquad hpf, low, mid, high;
        Gate gate;
        Compressor comp;
        SmoothedGain trim;
    };
    float rate_ = 48000;
    uint32_t generation_ = UINT32_MAX;
    Strip strips_[2];
    SmoothedGain clientGain_[kMixerClients][2];
    SmoothedGain monGain_[2][2]; // [input][output side]
    SmoothedGain winGain_[2];
    Limiter limiter_;
    Dither dither_;
    float scratch_[2][4096];
};

} // namespace umc22::dsp
