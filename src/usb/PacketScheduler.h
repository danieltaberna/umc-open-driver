// Frames-per-1ms-packet scheduling for the adaptive playback endpoint.
//
// The PCM2902 derives its DAC clock from the amount of data we send per USB frame, so the
// sequence of packet sizes *is* the sample rate. A Bresenham-style accumulator spreads the
// fractional part evenly: 44100 Hz -> nine packets of 44 frames then one of 45, every 10 ms.
#pragma once

#include <cstdint>

namespace umc22::usb {

class PacketScheduler {
public:
    explicit PacketScheduler(uint32_t rateHz = 48000, uint32_t packetsPerSecond = 1000)
        : rate_(rateHz), pps_(packetsPerSecond) {}

    void reset(uint32_t rateHz) {
        rate_ = rateHz;
        acc_ = 0;
    }

    uint32_t rate() const { return rate_; }
    uint32_t maxFramesPerPacket() const { return (rate_ + pps_ - 1) / pps_; }
    // True when every packet carries the same number of frames (e.g. 48 kHz, 32 kHz), which
    // lets the engine batch several packets into one WinUSB transfer.
    bool isConstant() const { return rate_ % pps_ == 0; }

    uint32_t next() {
        acc_ += rate_;
        const uint32_t n = acc_ / pps_;
        acc_ -= n * pps_;
        return n;
    }

private:
    uint32_t rate_;
    uint32_t pps_;
    uint32_t acc_ = 0;
};

} // namespace umc22::usb
