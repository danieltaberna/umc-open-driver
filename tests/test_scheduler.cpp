#include "test.h"
#include "usb/PacketScheduler.h"
#include "dsp/Convert.h"

#include <cmath>
#include <vector>

using umc22::usb::PacketScheduler;

TEST_CASE(scheduler_exact_frames_per_second) {
    for (uint32_t rate : {32000u, 44100u, 48000u, 22050u, 16000u, 11025u}) {
        PacketScheduler s(rate);
        uint64_t total = 0;
        uint32_t lo = UINT32_MAX, hi = 0;
        for (int i = 0; i < 1000; ++i) {
            const uint32_t n = s.next();
            total += n;
            lo = n < lo ? n : lo;
            hi = n > hi ? n : hi;
        }
        CHECK(total == rate);
        CHECK(hi - lo <= 1); // evenly spread, never bunched
        CHECK(hi == s.maxFramesPerPacket());
    }
}

TEST_CASE(scheduler_44k1_pattern) {
    PacketScheduler s(44100);
    std::vector<uint32_t> first10;
    for (int i = 0; i < 10; ++i) first10.push_back(s.next());
    uint32_t sum = 0;
    for (auto n : first10) sum += n;
    CHECK(sum == 441);
    CHECK(!s.isConstant());
    CHECK(PacketScheduler(48000).isConstant());
}

TEST_CASE(scheduler_fits_umc22_max_packet) {
    // Playback wMaxPacketSize is 192 bytes = 48 stereo frames: every rate must fit.
    for (uint32_t rate : {32000u, 44100u, 48000u}) CHECK(PacketScheduler(rate).maxFramesPerPacket() * 4 <= 192);
}

TEST_CASE(convert_roundtrip_without_dither) {
    std::vector<int16_t> in = {0, 1, -1, 32767, -32768, 12345, -12345};
    std::vector<float> f(in.size());
    std::vector<int16_t> out(in.size());
    umc22::dsp::int16ToFloat(in.data(), f.data(), in.size());
    umc22::dsp::Dither d;
    d.setMode(umc22::dsp::Dither::Mode::Off);
    d.process(f.data(), out.data(), in.size(), 1);
    CHECK(in == out);
}

TEST_CASE(dither_is_bounded_and_unbiased) {
    umc22::dsp::Dither d;
    std::vector<float> silence(48000 * 2, 0.0f);
    std::vector<int16_t> out(silence.size());
    d.process(silence.data(), out.data(), 48000, 2);
    double sum = 0;
    int maxAbs = 0;
    for (auto v : out) {
        sum += v;
        maxAbs = std::abs(v) > maxAbs ? std::abs(v) : maxAbs;
    }
    CHECK(maxAbs <= 1);                          // TPDF never exceeds ±1 LSB
    CHECK(std::fabs(sum / out.size()) < 0.01);   // no DC offset
}

TEST_CASE(convert_clips_instead_of_wrapping) {
    float hot[] = {1.5f, -1.5f};
    int16_t out[2];
    umc22::dsp::Dither d;
    d.setMode(umc22::dsp::Dither::Mode::Off);
    d.process(hot, out, 1, 2);
    CHECK(out[0] == 32767);
    CHECK(out[1] == -32768);
}
