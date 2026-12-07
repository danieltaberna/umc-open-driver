// Lock-free single-producer/single-consumer ring of interleaved stereo frames.
#pragma once

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <vector>

namespace umc22::service {

template <typename T>
class BasicSpscRing {
public:
    static constexpr uint32_t kFrameBytes = 2 * sizeof(T);

    explicit BasicSpscRing(uint32_t capacityFrames = 16384) { reset(capacityFrames); }

    void reset(uint32_t capacityFrames) {
        uint32_t cap = 1;
        while (cap < capacityFrames) cap <<= 1;
        buf_.assign(static_cast<size_t>(cap) * 2, T{});
        mask_ = cap - 1;
        read_.store(0);
        write_.store(0);
    }

    uint32_t available() const { return write_.load(std::memory_order_acquire) - read_.load(std::memory_order_acquire); }
    uint32_t space() const { return mask_ + 1 - available(); }

    // Producer. Returns frames written (drops what does not fit).
    uint32_t write(const T* frames, uint32_t n) {
        const uint32_t w = write_.load(std::memory_order_relaxed);
        n = std::min(n, mask_ + 1 - (w - read_.load(std::memory_order_acquire)));
        copyIn(w, frames, n);
        write_.store(w + n, std::memory_order_release);
        return n;
    }
    uint32_t writeSilence(uint32_t n) {
        const uint32_t w = write_.load(std::memory_order_relaxed);
        n = std::min(n, mask_ + 1 - (w - read_.load(std::memory_order_acquire)));
        for (uint32_t i = 0; i < n; ++i) buf_[((w + i) & mask_) * 2] = buf_[((w + i) & mask_) * 2 + 1] = T{};
        write_.store(w + n, std::memory_order_release);
        return n;
    }

    // Consumer. Returns frames read.
    uint32_t read(T* frames, uint32_t n) {
        const uint32_t r = read_.load(std::memory_order_relaxed);
        n = std::min(n, write_.load(std::memory_order_acquire) - r);
        const uint32_t first = std::min(n, mask_ + 1 - (r & mask_));
        std::memcpy(frames, &buf_[(r & mask_) * 2], first * kFrameBytes);
        std::memcpy(frames + first * 2, buf_.data(), (n - first) * kFrameBytes);
        read_.store(r + n, std::memory_order_release);
        return n;
    }
    // Consumer: discard frames (used for drift correction).
    void skip(uint32_t n) {
        const uint32_t r = read_.load(std::memory_order_relaxed);
        n = std::min(n, write_.load(std::memory_order_acquire) - r);
        read_.store(r + n, std::memory_order_release);
    }

private:
    void copyIn(uint32_t w, const T* frames, uint32_t n) {
        const uint32_t first = std::min(n, mask_ + 1 - (w & mask_));
        std::memcpy(&buf_[(w & mask_) * 2], frames, first * kFrameBytes);
        std::memcpy(buf_.data(), frames + first * 2, (n - first) * kFrameBytes);
    }

    std::vector<T> buf_;
    uint32_t mask_ = 0;
    alignas(64) std::atomic<uint32_t> read_{0};
    alignas(64) std::atomic<uint32_t> write_{0};
};

using SpscRing = BasicSpscRing<int16_t>;  // device PCM
using FloatRing = BasicSpscRing<float>;   // Windows audio bridge

} // namespace umc22::service
