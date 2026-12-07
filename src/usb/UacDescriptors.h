// USB Audio Class 1.0 descriptor model and parser for the UMC22 (TI PCM2902).
#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace umc22::usb {

// UAC1 Feature Unit control bits (bmaControls).
enum FeatureControl : uint16_t {
    kFuMute = 1u << 0,
    kFuVolume = 1u << 1,
    kFuBass = 1u << 2,
    kFuMid = 1u << 3,
    kFuTreble = 1u << 4,
    kFuGraphicEq = 1u << 5,
    kFuAgc = 1u << 6,
    kFuDelay = 1u << 7,
    kFuBassBoost = 1u << 8,
    kFuLoudness = 1u << 9,
};

struct Terminal {
    uint8_t id = 0;
    bool input = false;       // input terminal vs output terminal
    uint16_t type = 0;        // 0x0101 = USB streaming, 0x0301 = speaker, 0x0201 = mic, ...
    uint8_t assocTerminal = 0;
    uint8_t channels = 0;     // input terminals only
    uint16_t channelConfig = 0;
    uint8_t sourceId = 0;     // output terminals only
};

struct FeatureUnit {
    uint8_t id = 0;
    uint8_t sourceId = 0;
    std::vector<uint16_t> controls; // [0] = master, [1..n] = logical channels
};

struct EndpointInfo {
    uint8_t address = 0;      // bit 7 set = IN (device -> host)
    uint8_t attributes = 0;   // bits 0-1 transfer type, bits 2-3 sync type
    uint16_t maxPacket = 0;
    uint8_t interval = 0;
    uint8_t refresh = 0;
    uint8_t synchAddress = 0;
    bool hasAudioCs = false;
    uint8_t audioAttributes = 0; // bit0 sampling freq control, bit1 pitch, bit7 MaxPacketsOnly

    bool isIn() const { return (address & 0x80) != 0; }
    bool isIsochronous() const { return (attributes & 0x03) == 0x01; }
    uint8_t syncType() const { return (attributes >> 2) & 0x03; } // 1 async, 2 adaptive, 3 sync
    bool hasSampleRateControl() const { return hasAudioCs && (audioAttributes & 0x01); }
};

struct AltSetting {
    uint8_t interfaceNumber = 0;
    uint8_t alternate = 0;
    uint8_t interfaceClass = 0;
    uint8_t interfaceSubclass = 0; // 1 control, 2 streaming, 3 MIDI
    // Audio streaming fields (valid when isStreaming() and a format was described).
    uint8_t terminalLink = 0;
    uint16_t formatTag = 0;       // 1 = PCM, 2 = PCM8
    uint8_t channels = 0;
    uint8_t subframeSize = 0;
    uint8_t bitResolution = 0;
    std::vector<uint32_t> rates;  // discrete rates, or {min, max} when continuousRange
    bool continuousRange = false;
    std::vector<EndpointInfo> endpoints;

    bool isAudio() const { return interfaceClass == 0x01; }
    bool isStreaming() const { return isAudio() && interfaceSubclass == 0x02; }
    bool isHid() const { return interfaceClass == 0x03; }
    const EndpointInfo* dataEndpoint() const;
    bool supportsRate(uint32_t hz) const;
};

struct DeviceModel {
    uint8_t configValue = 0;
    uint8_t configAttributes = 0;
    uint16_t maxPowerMa = 0;
    uint16_t uacVersion = 0;
    std::vector<Terminal> terminals;
    std::vector<FeatureUnit> featureUnits;
    std::vector<AltSetting> alts;
    std::vector<std::string> warnings;

    // Best PCM alt setting for a direction (playback = OUT endpoint) that supports `rateHz`
    // (0 = any), preferring `channels` and then the highest bit resolution. The PCM2902 capture
    // interface has one alt setting per sample rate, so the rate selects the alt.
    const AltSetting* findStreaming(bool playback, uint8_t channels, uint32_t rateHz = 0) const;
    // Union of sample rates offered for a direction in 16-bit PCM.
    std::vector<uint32_t> rates(bool playback) const;
    // Feature unit on the path to the given output terminal type range (e.g. speaker = 0x03xx).
    const FeatureUnit* featureUnitFeeding(uint16_t terminalTypeMask) const;
};

std::optional<DeviceModel> parseConfiguration(std::span<const uint8_t> config, std::string* error = nullptr);
std::string describe(const DeviceModel& model);

} // namespace umc22::usb
