// Adaptive resampler for joining two audio clocks (Windows' audio engine and the UMC22).
//
// It sits on the consumer side of a ring: each call produces exactly n output frames and pulls
// whatever input that takes. The ratio is the nominal rate ratio, nudged by at most +-0.3% so the
// ring's fill level stays near a target. That absorbs both the rate difference (48k <-> 44.1k)
// and the few-ppm drift between two crystals, with no clicks from dropped or repeated frames.
// 4-point Hermite interpolation: cheap (about 20 flops per frame and channel) and clean enough
// for system audio.
#pragma once

#include <algorithm>
#include <cstdint>
#include <cstring>

namespace umc22::dsp {

class DriftResampler {
public:
    // ratio = input frames per output frame (input rate / output rate); target = ring fill to hold.
    void reset(double ratio, uint32_t target) {
        nominal_ = ratio;
        target_ = std::max<uint32_t>(target, 16);
        primed_ = false;
        pos_ = 1.0;
        avg_ = 0;
        bufLen_ = bufPos_ = 0;
        std::memset(hist_, 0, sizeof hist_);
    }

    // Ring needs available(), read(T*, n) and skip(n) over interleaved stereo floats.
    // Writes n interleaved stereo frames. Returns false when it output silence (waiting for input).
    template <typename Ring>
    bool process(Ring& ring, float* out, uint32_t n) {
        const uint32_t fill = ring.available() + (bufLen_ - bufPos_);
        if (!primed_) {
            if (fill < target_) {
                std::memset(out, 0, n * 2 * sizeof(float));
                return false;
            }
            primed_ = true;
            avg_ = fill;
        }
        if (fill > target_ * 4 + 2048) {
            // The producer ran far ahead (a stall on our side): jump back to the target.
            ring.skip(fill - target_);
            bufLen_ = bufPos_ = 0;
            avg_ = target_;
        }
        avg_ += (static_cast<double>(fill) - avg_) * 0.01;
        const double err = (avg_ - target_) / target_;
        step_ = nominal_ * (1.0 + std::clamp(err * 0.005, -0.003, 0.003));

        for (uint32_t i = 0; i < n; ++i) {
            while (pos_ >= 1.0) {
                if (!next(ring)) {
                    // Ran dry: silence for the rest, and wait for the target again.
                    std::memset(out + 2 * i, 0, (n - i) * 2 * sizeof(float));
                    primed_ = false;
                    return i > 0;
                }
                pos_ -= 1.0;
            }
            const float t = static_cast<float>(pos_);
            for (int c = 0; c < 2; ++c) {
                const float y0 = hist_[0][c], y1 = hist_[1][c], y2 = hist_[2][c], y3 = hist_[3][c];
                const float c1 = 0.5f * (y2 - y0);
                const float c2 = y0 - 2.5f * y1 + 2.0f * y2 - 0.5f * y3;
                const float c3 = 0.5f * (y3 - y0) + 1.5f * (y1 - y2);
                out[2 * i + c] = ((c3 * t + c2) * t + c1) * t + y1;
            }
            pos_ += step_;
        }
        return true;
    }

    double ratio() const { return step_; }
    bool primed() const { return primed_; }
    double averageFill() const { return avg_; }

private:
    template <typename Ring>
    bool next(Ring& ring) {
        if (bufPos_ == bufLen_) {
            bufLen_ = ring.read(buf_, kChunk);
            bufPos_ = 0;
            if (bufLen_ == 0) return false;
        }
        std::memmove(hist_[0], hist_[1], sizeof(float) * 6);
        hist_[3][0] = buf_[2 * bufPos_];
        hist_[3][1] = buf_[2 * bufPos_ + 1];
        ++bufPos_;
        return true;
    }

    static constexpr uint32_t kChunk = 256;
    double nominal_ = 1.0, step_ = 1.0, pos_ = 1.0, avg_ = 0;
    uint32_t target_ = 1024;
    bool primed_ = false;
    float hist_[4][2] = {};
    float buf_[kChunk * 2] = {};
    uint32_t bufLen_ = 0, bufPos_ = 0;
};

} // namespace umc22::dsp
