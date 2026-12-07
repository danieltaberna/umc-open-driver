// Reads raw descriptors of a USB device through its parent hub (IOCTL_USB_GET_DESCRIPTOR_FROM_NODE_CONNECTION).
// This works whatever function driver is bound (Behringer, usbaudio.sys or WinUSB), so it is safe
// for reconnaissance and diagnostics.
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace umc22::usb {

inline constexpr uint16_t kUmc22Vid = 0x08BB;
inline constexpr uint16_t kUmc22Pid = 0x2902;

struct RawDeviceInfo {
    std::wstring instanceId;
    std::wstring hubPath;
    uint32_t port = 0;
    uint8_t speed = 0;              // USB_DEVICE_SPEED: 0 low, 1 full, 2 high, 3 super
    std::vector<uint8_t> deviceDescriptor;
    std::vector<uint8_t> configDescriptor;
    std::wstring manufacturer;
    std::wstring product;
    std::wstring serial;
    std::wstring boundService;      // e.g. BEHRINGER_2902, usbaudio, WinUSB
};

// Finds the first present device with the given VID/PID and reads its descriptors.
std::optional<RawDeviceInfo> readDeviceViaHub(uint16_t vid, uint16_t pid, std::string* error = nullptr);

} // namespace umc22::usb
