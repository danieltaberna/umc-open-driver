// Sample conversion between the device's 16-bit PCM and the engine's 32-bit float.
// Loops are written branch-free so MSVC auto-vectorises them (SSE2 baseline, AVX2 with /arch:AVX2).
#pragma once

#include <cstddef>
#include <cstdint>

namespace umc22::dsp {

inline constexpr float kInt16ToFloat = 1.0f / 32768.0f;

inline void int16ToFloat(const int16_t* in, float* out, size_t n) {
    for (size_t i = 0; i < n; ++i) out[i] = static_cast<float>(in[i]) * kInt16ToFloat;
}

// De-interleave one channel of 16-bit frames into float.
inline void int16ToFloatChannel(const int16_t* in, size_t channels, size_t channel, float* out, size_t frames) {
    for (size_t i = 0; i < frames; ++i) out[i] = static_cast<float>(in[i * channels + channel]) * kInt16ToFloat;
}

inline int16_t clampToInt16(float v) {
    v = v < -32768.0f ? -32768.0f : (v > 32767.0f ? 32767.0f : v);
    return static_cast<int16_t>(v >= 0.0f ? v + 0.5f : v - 0.5f);
}

// TPDF dither (two uniform sources, ±1 LSB peak) for float -> 16-bit. Removes truncation
// distortion on quiet material at a cost of ~3 adds per sample.
class Dither {
public:
    enum class Mode : uint8_t { Off, Tpdf, NoiseShaped };

    void setMode(Mode m) { mode_ = m; }
    Mode mode() const { return mode_; }

    // Interleaved float -> interleaved int16 for `channels` channels.
    void process(const float* in, int16_t* out, size_t frames, size_t channels) {
        const size_t n = frames * channels;
        if (mode_ == Mode::Off) {
            for (size_t i = 0; i < n; ++i) out[i] = clampToInt16(in[i] * 32768.0f);
            return;
        }
        if (mode_ == Mode::Tpdf) {
            for (size_t i = 0; i < n; ++i) out[i] = clampToInt16(in[i] * 32768.0f + uniform() + uniform());
            return;
        }
        // First-order error feedback: y = x - e[n-1]; q = Q(y + d); e[n] = q - y.
        // Pushes requantisation noise towards high frequencies where hearing is least sensitive.
        for (size_t f = 0; f < frames; ++f)
            for (size_t c = 0; c < channels; ++c) {
                const size_t i = f * channels + c;
                float& e = err_[c & 1];
                const float y = in[i] * 32768.0f - e;
                const int16_t q = clampToInt16(y + uniform() + uniform());
                e = static_cast<float>(q) - y;
                out[i] = q;
            }
    }

private:
    float uniform() { // xorshift32 -> [-0.5, 0.5)
        state_ ^= state_ << 13;
        state_ ^= state_ >> 17;
        state_ ^= state_ << 5;
        return static_cast<float>(state_ >> 8) * (1.0f / 16777216.0f) - 0.5f;
    }
    uint32_t state_ = 0x9E3779B9u;
    float err_[2] = {0, 0};
    Mode mode_ = Mode::Tpdf;
};

} // namespace umc22::dsp
