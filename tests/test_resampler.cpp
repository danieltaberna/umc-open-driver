#include "test.h"
#include "dsp/DriftResampler.h"
#include "service/SpscRing.h"

#include <algorithm>
#include <cmath>
#include <vector>

using umc22::dsp::DriftResampler;
using umc22::service::FloatRing;

namespace {

// Windows side: 10 ms packets of a 1 kHz sine at 48 kHz on a clock running `ppm` fast.
// UMC22 side: 256-frame blocks at 44.1 kHz. Simulated in 0.1 ms steps.
struct Run {
    uint32_t underruns = 0;
    float maxJump = 0, minFill = 1e9f, maxFill = 0;
    double sumSq = 0;
    size_t samples = 0;
};

Run simulate(double ppm, double seconds) {
    constexpr double inRate = 48000, outRate = 44100;
    constexpr uint32_t packet = 480, block = 256;
    const uint32_t target = static_cast<uint32_t>(inRate * (block / outRate + 0.02));
    FloatRing ring(65536);
    DriftResampler rs;
    rs.reset(inRate / outRate, target);
    std::vector<float> in(packet * 2), out(block * 2);
    double phase = 0, nextIn = 0, nextOut = 0;
    const double inPeriod = packet / (inRate * (1 + ppm * 1e-6)), outPeriod = block / outRate;
    float last = 0;
    Run r;
    for (double t = 0; t < seconds; t += 1e-4) {
        while (t >= nextIn) {
            for (uint32_t i = 0; i < packet; ++i) {
                in[2 * i] = in[2 * i + 1] = 0.5f * static_cast<float>(std::sin(phase));
                phase += 2 * 3.14159265358979 * 1000 / inRate;
            }
            ring.write(in.data(), packet);
            nextIn += inPeriod;
        }
        while (t >= nextOut) {
            const bool warm = t > 20;
            if (warm) {
                r.minFill = std::min<float>(r.minFill, static_cast<float>(ring.available()));
                r.maxFill = std::max<float>(r.maxFill, static_cast<float>(ring.available()));
            }
            const bool primedBefore = rs.primed();
            rs.process(ring, out.data(), block);
            if (warm && (!primedBefore || !rs.primed())) ++r.underruns;
            for (uint32_t i = 0; i < block && warm; ++i) {
                r.maxJump = std::max(r.maxJump, std::fabs(out[2 * i] - last));
                r.sumSq += double(out[2 * i]) * out[2 * i];
                ++r.samples;
                last = out[2 * i];
            }
            if (!warm) last = out[2 * block - 2];
            nextOut += outPeriod;
        }
    }
    return r;
}

} // namespace

TEST_CASE(resampler_locks_to_drifting_clock) {
    for (double ppm : {-300.0, 0.0, 300.0}) {
        const Run r = simulate(ppm, 60);
        CHECK(r.underruns == 0);
        // A clean 1 kHz sine at 44.1 kHz moves at most 2*pi*1000/44100*0.5 = 0.071 per sample.
        CHECK(r.maxJump < 0.08f);
        const double rms = std::sqrt(r.sumSq / static_cast<double>(r.samples));
        CHECK(std::fabs(rms - 0.5 / std::sqrt(2.0)) < 0.01);
        CHECK(r.minFill > 0);
        CHECK(r.maxFill < 48000 * 0.08f); // latency stays bounded (< 80 ms)
    }
}

TEST_CASE(resampler_waits_for_input_then_recovers) {
    FloatRing ring(4096);
    DriftResampler rs;
    rs.reset(1.0, 512);
    std::vector<float> out(256 * 2, 1.0f), in(1024 * 2, 0.25f);
    CHECK(!rs.process(ring, out.data(), 256)); // nothing yet: silence
    CHECK(out[0] == 0.0f && out[511] == 0.0f);
    ring.write(in.data(), 1024);
    CHECK(rs.process(ring, out.data(), 256));
    CHECK(std::fabs(out[300] - 0.25f) < 1e-4f);
}
