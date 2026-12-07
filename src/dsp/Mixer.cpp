#include "dsp/Mixer.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace umc22::dsp {
namespace {

// Per-channel parameter ids, indexed [channel][field].
struct StripIds {
    P trim, phase, hpfOn, hpfFreq, gateOn, gateThr, compOn, compThr, compRatio, compAtt, compRel, compMakeup, eqOn,
        lowGain, lowFreq, midGain, midFreq, midQ, highGain, highFreq;
};
constexpr StripIds kStrip[2] = {
    {P::In1Trim, P::In1Phase, P::In1HpfOn, P::In1HpfFreq, P::In1GateOn, P::In1GateThreshold, P::In1CompOn,
     P::In1CompThreshold, P::In1CompRatio, P::In1CompAttack, P::In1CompRelease, P::In1CompMakeup, P::In1EqOn,
     P::In1EqLowGain, P::In1EqLowFreq, P::In1EqMidGain, P::In1EqMidFreq, P::In1EqMidQ, P::In1EqHighGain,
     P::In1EqHighFreq},
    {P::In2Trim, P::In2Phase, P::In2HpfOn, P::In2HpfFreq, P::In2GateOn, P::In2GateThreshold, P::In2CompOn,
     P::In2CompThreshold, P::In2CompRatio, P::In2CompAttack, P::In2CompRelease, P::In2CompMakeup, P::In2EqOn,
     P::In2EqLowGain, P::In2EqLowFreq, P::In2EqMidGain, P::In2EqMidFreq, P::In2EqMidQ, P::In2EqHighGain,
     P::In2EqHighFreq},
};

P clientLevel(int slot) { return static_cast<P>(static_cast<int>(P::Client1Level) + slot * 2); }
P clientMute(int slot) { return static_cast<P>(static_cast<int>(P::Client1Mute) + slot * 2); }

// Equal-power pan: -1 = left, +1 = right.
void panGains(float pan, float& l, float& r) {
    const float a = (pan + 1.0f) * 0.25f * kPiF;
    l = std::cos(a);
    r = std::sin(a);
}

} // namespace

void Mixer::prepare(float rate) {
    rate_ = rate;
    generation_ = UINT32_MAX;
    for (auto& s : strips_) {
        s.hpf.reset();
        s.low.reset();
        s.mid.reset();
        s.high.reset();
    }
    for (auto& c : clientGain_) c[0].set(1.0f), c[1].set(1.0f);
    for (auto& m : monGain_) m[0].set(0.0f), m[1].set(0.0f);
    for (auto& w : winGain_) w.set(0.0f); // Windows audio fades in
}

void Mixer::refresh(const Params& p) {
    const uint32_t g = p.generation();
    if (g == generation_) return;
    generation_ = g;
    for (int c = 0; c < 2; ++c) {
        const auto& id = kStrip[c];
        auto& s = strips_[c];
        s.hpf.design(Biquad::Type::HighPass, rate_, p.get(id.hpfFreq), 0.7071f, 0);
        s.gate.setup(rate_, p.get(id.gateThr));
        s.comp.setup(rate_, p.get(id.compThr), p.get(id.compRatio), p.get(id.compAtt), p.get(id.compRel),
                     p.get(id.compMakeup));
        s.low.design(Biquad::Type::LowShelf, rate_, p.get(id.lowFreq), 0.7071f, p.get(id.lowGain));
        s.mid.design(Biquad::Type::Peak, rate_, p.get(id.midFreq), p.get(id.midQ), p.get(id.midGain));
        s.high.design(Biquad::Type::HighShelf, rate_, p.get(id.highFreq), 0.7071f, p.get(id.highGain));
    }
    limiter_.setup(rate_, p.get(P::OutLimiterCeiling));
    dither_.setMode(static_cast<Dither::Mode>(static_cast<int>(p.get(P::DitherMode))));
}

void Mixer::processInputs(float* in1, float* in2, size_t n, const Params& p) {
    refresh(p);
    float* ch[2] = {in1, in2};
    const bool link = p.on(P::InputLink);
    // Stereo link: both detectors listen to the louder channel.
    float* key = nullptr;
    if (link && (p.on(P::In1GateOn) || p.on(P::In1CompOn) || p.on(P::In2GateOn) || p.on(P::In2CompOn))) {
        key = scratch_[0];
        for (size_t i = 0; i < n; ++i) key[i] = std::max(std::fabs(in1[i]), std::fabs(in2[i]));
    }
    for (int c = 0; c < 2; ++c) {
        const auto& id = kStrip[c];
        auto& s = strips_[c];
        float* x = ch[c];
        const float trim = dbToGain(p.get(id.trim)) * (p.on(id.phase) ? -1.0f : 1.0f);
        s.trim.apply(x, n, trim);
        if (p.on(id.hpfOn)) s.hpf.process(x, n);
        if (p.on(id.gateOn)) s.gate.process(x, key ? key : x, n);
        if (p.on(id.compOn)) s.comp.process(x, key ? key : x, n);
        if (p.on(id.eqOn)) {
            if (p.get(id.lowGain) != 0) s.low.process(x, n);
            if (p.get(id.midGain) != 0) s.mid.process(x, n);
            if (p.get(id.highGain) != 0) s.high.process(x, n);
        }
    }
}

bool Mixer::centred(int input, const Params& p) {
    const int mode = static_cast<int>(p.get(P::InputMode));
    return input == 0 ? (mode == 1 || mode == 2) : (mode == 1 || mode == 3);
}

void Mixer::inputsToStereo(const float* in1, const float* in2, float* l, float* r, size_t n, const Params& p) {
    // Input 1 is the left side and input 2 the right, unless MONO centres it (full level on both sides).
    const bool c1 = centred(0, p), c2 = centred(1, p);
    for (size_t i = 0; i < n; ++i) {
        l[i] = in1[i] + (c2 ? in2[i] : 0.0f);
        r[i] = in2[i] + (c1 ? in1[i] : 0.0f);
    }
}

void Mixer::addClient(int slot, const float* l, const float* r, float* outL, float* outR, size_t n,
                      const Params& p) {
    const float g = p.on(clientMute(slot)) ? 0.0f : dbToGain(p.get(clientLevel(slot)));
    clientGain_[slot][0].mixInto(outL, l, n, g);
    clientGain_[slot][1].mixInto(outR, r, n, g);
}

void Mixer::addMonitor(const float* in1, const float* in2, float* outL, float* outR, size_t n, const Params& p) {
    const bool on = p.on(P::MonOn);
    if (!on && monGain_[0][0].current() == 0.0f && monGain_[1][0].current() == 0.0f &&
        monGain_[0][1].current() == 0.0f && monGain_[1][1].current() == 0.0f)
        return; // fully off: no work at all
    const float level = on ? dbToGain(p.get(P::MonLevel)) : 0.0f;
    const float* in[2] = {in1, in2};
    const P pans[2] = {P::MonPan1, P::MonPan2};
    for (int c = 0; c < 2; ++c) {
        float gl, gr;
        panGains(centred(c, p) ? 0.0f : p.get(pans[c]), gl, gr); // MONO puts the input in the middle
        monGain_[c][0].mixInto(outL, in[c], n, level * gl);
        monGain_[c][1].mixInto(outR, in[c], n, level * gr);
    }
}

void Mixer::windowsGain(float* l, float* r, size_t n, const Params& p) {
    const float g = p.on(P::WinMute) ? 0.0f : dbToGain(p.get(P::WinLevel));
    winGain_[0].apply(l, n, g);
    winGain_[1].apply(r, n, g);
}

void Mixer::finishOutput(float* l, float* r, size_t n, const Params& p) {
    refresh(p);
    if (p.on(P::OutSwap))
        for (size_t i = 0; i < n; ++i) std::swap(l[i], r[i]);
    if (p.on(P::OutMono))
        for (size_t i = 0; i < n; ++i) l[i] = r[i] = 0.5f * (l[i] + r[i]);
    if (p.on(P::OutLimiterOn)) limiter_.process(l, r, n);
}

void Mixer::toDevice(const float* l, const float* r, int16_t* out, size_t n) {
    // Interleave into scratch, then dither in one pass.
    float* il = scratch_[0];
    for (size_t done = 0; done < n;) {
        const size_t chunk = std::min<size_t>(n - done, std::size(scratch_[0]) / 2);
        for (size_t i = 0; i < chunk; ++i) {
            il[2 * i] = l[done + i];
            il[2 * i + 1] = r[done + i];
        }
        dither_.process(il, out + 2 * done, chunk, 2);
        done += chunk;
    }
}

} // namespace umc22::dsp
