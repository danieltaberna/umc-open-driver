// Small, allocation-free DSP building blocks for the channel strip and monitor section.
// Each processes a planar float block in place. Coefficients are recomputed only when the
// parameter generation changes, never per sample.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>

namespace umc22::dsp {

inline constexpr float kPiF = 3.14159265358979f;

inline float gainToDb(float g) { return g <= 1e-6f ? -120.0f : 20.0f * std::log10(g); }

// RBJ audio-EQ-cookbook biquad, transposed direct form II.
class Biquad {
public:
    enum class Type { HighPass, LowShelf, Peak, HighShelf };

    void design(Type type, float rate, float freq, float q, float gainDb) {
        const float A = std::pow(10.0f, gainDb / 40.0f);
        const float w0 = 2.0f * kPiF * std::min(freq, rate * 0.45f) / rate;
        const float cw = std::cos(w0), sw = std::sin(w0);
        const float alpha = sw / (2.0f * q);
        float b0, b1, b2, a0, a1, a2;
        switch (type) {
        case Type::HighPass:
            b0 = (1 + cw) / 2; b1 = -(1 + cw); b2 = (1 + cw) / 2;
            a0 = 1 + alpha; a1 = -2 * cw; a2 = 1 - alpha;
            break;
        case Type::Peak:
            b0 = 1 + alpha * A; b1 = -2 * cw; b2 = 1 - alpha * A;
            a0 = 1 + alpha / A; a1 = -2 * cw; a2 = 1 - alpha / A;
            break;
        case Type::LowShelf: {
            const float s = 2 * std::sqrt(A) * alpha;
            b0 = A * ((A + 1) - (A - 1) * cw + s); b1 = 2 * A * ((A - 1) - (A + 1) * cw); b2 = A * ((A + 1) - (A - 1) * cw - s);
            a0 = (A + 1) + (A - 1) * cw + s; a1 = -2 * ((A - 1) + (A + 1) * cw); a2 = (A + 1) + (A - 1) * cw - s;
            break;
        }
        case Type::HighShelf:
        default: {
            const float s = 2 * std::sqrt(A) * alpha;
            b0 = A * ((A + 1) + (A - 1) * cw + s); b1 = -2 * A * ((A - 1) + (A + 1) * cw); b2 = A * ((A + 1) + (A - 1) * cw - s);
            a0 = (A + 1) - (A - 1) * cw + s; a1 = 2 * ((A - 1) - (A + 1) * cw); a2 = (A + 1) - (A - 1) * cw - s;
            break;
        }
        }
        b0_ = b0 / a0; b1_ = b1 / a0; b2_ = b2 / a0; a1_ = a1 / a0; a2_ = a2 / a0;
    }

    void process(float* x, size_t n) {
        float z1 = z1_, z2 = z2_;
        for (size_t i = 0; i < n; ++i) {
            const float in = x[i];
            const float out = b0_ * in + z1;
            z1 = b1_ * in - a1_ * out + z2;
            z2 = b2_ * in - a2_ * out;
            x[i] = out;
        }
        // Flush denormals so silence never costs extra CPU.
        z1_ = std::fabs(z1) < 1e-20f ? 0.0f : z1;
        z2_ = std::fabs(z2) < 1e-20f ? 0.0f : z2;
    }

    void reset() { z1_ = z2_ = 0; }

private:
    float b0_ = 1, b1_ = 0, b2_ = 0, a1_ = 0, a2_ = 0;
    float z1_ = 0, z2_ = 0;
};

inline float timeCoeff(float ms, float rate) { return ms <= 0 ? 0.0f : std::exp(-1.0f / (ms * 0.001f * rate)); }

// Downward expander/gate: 1 ms open, 50 ms hold, 120 ms close, 60 dB range.
class Gate {
public:
    void setup(float rate, float thresholdDb) {
        threshold_ = std::pow(10.0f, thresholdDb / 20.0f);
        open_ = timeCoeff(1.0f, rate);
        close_ = timeCoeff(120.0f, rate);
        env_ = timeCoeff(5.0f, rate);
        holdSamples_ = static_cast<int>(rate * 0.05f);
    }
    // `key` lets a stereo-linked pair share one detector; pass x for an unlinked channel.
    void process(float* x, const float* key, size_t n) {
        for (size_t i = 0; i < n; ++i) {
            const float a = std::fabs(key[i]);
            level_ = a > level_ ? a : level_ * env_ + a * (1 - env_);
            if (level_ >= threshold_) hold_ = holdSamples_;
            const float target = (hold_-- > 0) ? 1.0f : 0.001f;
            const float c = target > gain_ ? open_ : close_;
            gain_ = target + (gain_ - target) * c;
            x[i] *= gain_;
        }
        if (hold_ < 0) hold_ = 0;
    }

private:
    float threshold_ = 0, open_ = 0, close_ = 0, env_ = 0, level_ = 0, gain_ = 1;
    int holdSamples_ = 0, hold_ = 0;
};

// Feed-forward RMS-ish compressor with soft attack/release on the gain-reduction signal.
class Compressor {
public:
    void setup(float rate, float thresholdDb, float ratio, float attackMs, float releaseMs, float makeupDb) {
        threshold_ = thresholdDb;
        slope_ = 1.0f - 1.0f / std::max(1.0f, ratio);
        attack_ = timeCoeff(attackMs, rate);
        release_ = timeCoeff(releaseMs, rate);
        makeup_ = std::pow(10.0f, makeupDb / 20.0f);
    }
    void process(float* x, const float* key, size_t n) {
        for (size_t i = 0; i < n; ++i) {
            const float levelDb = gainToDb(std::fabs(key[i]));
            const float over = levelDb - threshold_;
            const float target = over > 0 ? over * slope_ : 0.0f; // dB of reduction wanted
            const float c = target > gr_ ? attack_ : release_;
            gr_ = target + (gr_ - target) * c;
            x[i] *= std::pow(10.0f, -gr_ / 20.0f) * makeup_;
        }
    }
    float reductionDb() const { return gr_; }

private:
    float threshold_ = 0, slope_ = 0, attack_ = 0, release_ = 0, makeup_ = 1, gr_ = 0;
};

// Safety limiter for the monitor output: instant attack, 80 ms release, hard ceiling.
class Limiter {
public:
    void setup(float rate, float ceilingDb) {
        ceiling_ = std::pow(10.0f, ceilingDb / 20.0f);
        release_ = timeCoeff(80.0f, rate);
    }
    void process(float* l, float* r, size_t n) {
        for (size_t i = 0; i < n; ++i) {
            const float peak = std::max(std::fabs(l[i]), std::fabs(r[i]));
            const float need = peak > ceiling_ ? ceiling_ / peak : 1.0f;
            gain_ = need < gain_ ? need : need + (gain_ - need) * release_;
            l[i] *= gain_;
            r[i] *= gain_;
        }
    }

private:
    float ceiling_ = 1, release_ = 0, gain_ = 1;
};

// Applies a gain that moves linearly from the previous block's value to `target` (no zipper noise).
class SmoothedGain {
public:
    void apply(float* x, size_t n, float target) {
        if (target == current_) {
            if (target != 1.0f)
                for (size_t i = 0; i < n; ++i) x[i] *= target;
            return;
        }
        const float step = (target - current_) / static_cast<float>(n);
        float g = current_;
        for (size_t i = 0; i < n; ++i) {
            g += step;
            x[i] *= g;
        }
        current_ = target;
    }
    // Adds src * gain into dst with the same ramping.
    void mixInto(float* dst, const float* src, size_t n, float target) {
        const float step = (target - current_) / static_cast<float>(n);
        float g = current_;
        if (step == 0.0f) {
            if (g != 0.0f)
                for (size_t i = 0; i < n; ++i) dst[i] += src[i] * g;
        } else {
            for (size_t i = 0; i < n; ++i) {
                g += step;
                dst[i] += src[i] * g;
            }
        }
        current_ = target;
    }
    float current() const { return current_; }
    void set(float g) { current_ = g; }

private:
    float current_ = 1.0f;
};

} // namespace umc22::dsp
