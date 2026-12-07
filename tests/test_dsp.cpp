#include "test.h"
#include "dsp/Mixer.h"
#include "dsp/Params.h"

#include <cmath>
#include <vector>

using namespace umc22::dsp;

namespace {

constexpr float kRate = 48000;
constexpr size_t kBlock = 256;

std::vector<float> sine(float freq, float amp, size_t n, float rate = kRate) {
    std::vector<float> v(n);
    for (size_t i = 0; i < n; ++i) v[i] = amp * std::sin(2 * kPiF * freq * static_cast<float>(i) / rate);
    return v;
}

float rms(const float* x, size_t n) {
    double s = 0;
    for (size_t i = 0; i < n; ++i) s += double(x[i]) * x[i];
    return static_cast<float>(std::sqrt(s / static_cast<double>(n)));
}

// Runs `seconds` of a sine through one input strip and returns the output RMS of the last block.
float stripRms(Params& p, float freq, float amp, float seconds = 0.5f) {
    Mixer m;
    m.prepare(kRate);
    auto sig = sine(freq, amp, static_cast<size_t>(kRate * seconds));
    float out = 0;
    for (size_t off = 0; off + kBlock <= sig.size(); off += kBlock) {
        std::vector<float> a(sig.begin() + off, sig.begin() + off + kBlock), b = a;
        m.processInputs(a.data(), b.data(), kBlock, p);
        out = rms(a.data(), kBlock);
    }
    return out;
}

} // namespace

TEST_CASE(params_defaults_and_clamping) {
    Params p;
    CHECK(p.get(P::EngineBlock) == 256);
    CHECK(p.get(P::DitherMode) == 1);
    CHECK(p.set(P::In1Trim, 100) == 24);    // clamped to range
    CHECK(p.set(P::MonOn, 0.7f) == 1);      // bools are rounded
    CHECK(findParam("out.limiter.ceiling") == P::OutLimiterCeiling);
    CHECK(findParam("nope") == P::Count);
}

TEST_CASE(params_json_roundtrip) {
    Params a, b;
    a.set(P::In1HpfOn, 1);
    a.set(P::In1HpfFreq, 120);
    a.set(P::MonLevel, -12.5f);
    a.set(P::EngineBlock, 128);
    b.fromJson(a.toJson());
    CHECK(b.get(P::In1HpfFreq) == 120);
    CHECK(b.get(P::MonLevel) == -12.5f);
    CHECK(b.get(P::EngineBlock) == 128);
    // Scenes exclude engine settings, so recalling one never changes the DAW's buffer size.
    Params c;
    c.fromJson(a.toJson(false), false);
    CHECK(c.get(P::EngineBlock) == 256);
    CHECK(c.on(P::In1HpfOn));
    // Unknown keys (from a newer version) are ignored.
    CHECK(c.fromJson("{\"future.param\":3,\"mon.on\":1}") == 1);
}

TEST_CASE(strip_default_is_bit_transparent) {
    Params p; // every stage off: the input must come out unchanged
    Mixer m;
    m.prepare(kRate);
    auto a = sine(997, 0.5f, kBlock), b = sine(331, 0.25f, kBlock);
    const auto a0 = a, b0 = b;
    m.processInputs(a.data(), b.data(), kBlock, p);
    CHECK(a == a0);
    CHECK(b == b0);
}

TEST_CASE(strip_trim_and_phase) {
    Params p;
    p.set(P::In1Trim, -6.0206f);
    p.set(P::In1Phase, 1);
    const float out = stripRms(p, 750, 0.5f); // 750 Hz = exactly 4 periods per 256-sample block
    CHECK(std::fabs(out - 0.5f / std::sqrt(2.0f) * 0.5f) < 1e-3f);
}

TEST_CASE(hpf_cuts_lows_passes_highs) {
    Params p;
    p.set(P::In1HpfOn, 1);
    p.set(P::In1HpfFreq, 100);
    const float in = 0.5f / std::sqrt(2.0f);
    CHECK(stripRms(p, 25, 0.5f) < in * 0.1f);           // 2 octaves below: >20 dB down
    CHECK(std::fabs(stripRms(p, 2000, 0.5f) - in) < in * 0.01f); // passband untouched
}

TEST_CASE(eq_peak_boosts_at_centre) {
    Params p;
    p.set(P::In1EqOn, 1);
    p.set(P::In1EqMidFreq, 1000);
    p.set(P::In1EqMidGain, 6);
    const float in = 0.1f / std::sqrt(2.0f);
    const float out = stripRms(p, 1000, 0.1f);
    CHECK(std::fabs(20 * std::log10(out / in) - 6.0f) < 0.2f);
}

TEST_CASE(compressor_reduces_loud_signal) {
    Params p;
    p.set(P::In1CompOn, 1);
    p.set(P::In1CompThreshold, -20);
    p.set(P::In1CompRatio, 4);
    const float in = 0.5f / std::sqrt(2.0f); // ~ -9 dBFS RMS, well above threshold
    const float out = stripRms(p, 200, 0.5f, 1.0f);
    CHECK(out < in * 0.6f);
}

TEST_CASE(gate_silences_below_threshold) {
    Params p;
    p.set(P::In1GateOn, 1);
    p.set(P::In1GateThreshold, -30);
    CHECK(stripRms(p, 500, 0.001f) < 0.0001f); // -60 dBFS noise is gated
    CHECK(stripRms(p, 500, 0.5f) > 0.3f);       // loud signal passes
}

TEST_CASE(mono_centres_inputs_without_mixing_them) {
    Params p;
    Mixer m;
    m.prepare(kRate);
    std::vector<float> a(kBlock, 0.5f), b(kBlock, 0.0f), l(kBlock), r(kBlock);
    p.set(P::InputMode, 2); // MONO 1: the mic in the middle
    m.processInputs(a.data(), b.data(), kBlock, p);
    CHECK(a[10] == 0.5f && b[10] == 0.0f); // the inputs themselves are untouched
    Mixer::inputsToStereo(a.data(), b.data(), l.data(), r.data(), kBlock, p);
    CHECK(l[10] == 0.5f && r[10] == 0.5f);
    p.set(P::InputMode, 0); // neither: input 1 left only
    Mixer::inputsToStereo(a.data(), b.data(), l.data(), r.data(), kBlock, p);
    CHECK(l[10] == 0.5f && r[10] == 0.0f);
}

TEST_CASE(client_mix_and_mute) {
    Params p;
    Mixer m;
    m.prepare(kRate);
    std::vector<float> l(kBlock, 0.5f), r(kBlock, 0.25f), outL(kBlock, 0), outR(kBlock, 0);
    m.addClient(0, l.data(), r.data(), outL.data(), outR.data(), kBlock, p);
    m.addClient(1, l.data(), r.data(), outL.data(), outR.data(), kBlock, p);
    CHECK(outL[kBlock - 1] == 1.0f && outR[kBlock - 1] == 0.5f); // two clients sum at unity
    p.set(P::Client2Mute, 1);
    std::fill(outL.begin(), outL.end(), 0.0f);
    m.addClient(1, l.data(), r.data(), outL.data(), outR.data(), kBlock, p);
    CHECK(outL[kBlock - 1] == 0.0f); // ramps to silence within one block (no click)
    CHECK(outL[0] > 0.0f);
}

TEST_CASE(monitor_off_costs_nothing_and_adds_nothing) {
    Params p; // mon.on defaults to off
    Mixer m;
    m.prepare(kRate);
    std::vector<float> in(kBlock, 0.5f), outL(kBlock, 0), outR(kBlock, 0);
    m.addMonitor(in.data(), in.data(), outL.data(), outR.data(), kBlock, p);
    CHECK(outL[100] == 0.0f && outR[100] == 0.0f);
}

TEST_CASE(limiter_holds_ceiling) {
    Params p;
    p.set(P::OutLimiterOn, 1);
    p.set(P::OutLimiterCeiling, -6);
    Mixer m;
    m.prepare(kRate);
    auto l = sine(440, 1.0f, kBlock * 8), r = l;
    m.finishOutput(l.data(), r.data(), l.size(), p);
    float peak = 0;
    for (float v : l) peak = std::max(peak, std::fabs(v));
    CHECK(peak <= std::pow(10.0f, -6.0f / 20.0f) + 1e-4f);
}

TEST_CASE(output_swap_and_mono) {
    Params p;
    Mixer m;
    m.prepare(kRate);
    std::vector<float> l(4, 1.0f), r(4, 0.0f);
    p.set(P::OutSwap, 1);
    m.finishOutput(l.data(), r.data(), 4, p);
    CHECK(l[0] == 0.0f && r[0] == 1.0f);
    p.set(P::OutSwap, 0);
    p.set(P::OutMono, 1);
    m.finishOutput(l.data(), r.data(), 4, p);
    CHECK(l[0] == 0.5f && r[0] == 0.5f);
}
