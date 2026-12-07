// UMC22 access through WinUSB: discovery, alt settings, UAC1 feature-unit controls, raw handles
// for the isochronous engine.
#pragma once

#include "usb/UacDescriptors.h"

#include <windows.h>
#include <winusb.h>

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace umc22::usb {

// DeviceInterfaceGUID written by driver/umc22_winusb.inf.
// {2A05708A-D193-46D5-B633-EE444B8ED3B9}
inline constexpr GUID kUmc22InterfaceGuid = {0x2a05708a, 0xd193, 0x46d5, {0xb6, 0x33, 0xee, 0x44, 0x4b, 0x8e, 0xd3, 0xb9}};

inline constexpr uint8_t kIfControl = 0;
inline constexpr uint8_t kIfPlayback = 1;
inline constexpr uint8_t kIfCapture = 2;
inline constexpr uint8_t kIfHid = 3;

struct VolumeRange {
    int16_t min = 0, max = 0, res = 0; // 1/256 dB units
};

class WinUsbDevice {
public:
    // Opens the first device exposing kUmc22InterfaceGuid. Returns nullptr when none is bound to WinUSB.
    static std::unique_ptr<WinUsbDevice> open(std::string* error = nullptr);
    // Device interface paths currently present (used for hot-plug checks).
    static std::vector<std::wstring> enumerate();

    ~WinUsbDevice();
    WinUsbDevice(const WinUsbDevice&) = delete;
    WinUsbDevice& operator=(const WinUsbDevice&) = delete;

    const DeviceModel& model() const { return model_; }
    const std::wstring& path() const { return path_; }
    WINUSB_INTERFACE_HANDLE handle(uint8_t interfaceNumber) const;

    bool selectAlt(uint8_t interfaceNumber, uint8_t alt);
    bool queryPipe(uint8_t interfaceNumber, uint8_t endpoint, WINUSB_PIPE_INFORMATION_EX& info) const;

    // UAC1 Feature Unit (playback path). channel 0 = master.
    std::optional<bool> mute();
    bool setMute(bool on);
    std::optional<int16_t> volume(uint8_t channel);
    bool setVolume(uint8_t channel, int16_t value);
    std::optional<VolumeRange> volumeRange(uint8_t channel);
    uint8_t featureUnitId() const { return fuId_; }

    uint32_t lastError() const { return lastError_; }

private:
    WinUsbDevice() = default;
    bool classRequest(bool in, uint8_t request, uint16_t value, uint16_t index, void* data, uint16_t length);

    std::wstring path_;
    HANDLE file_ = INVALID_HANDLE_VALUE;
    WINUSB_INTERFACE_HANDLE interfaces_[4] = {};
    DeviceModel model_;
    uint8_t fuId_ = 0;
    uint32_t lastError_ = 0;
};

} // namespace umc22::usb
