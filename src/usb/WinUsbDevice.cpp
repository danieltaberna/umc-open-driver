#include "usb/WinUsbDevice.h"

#include <cfgmgr32.h>

#include <cstdio>

namespace umc22::usb {
namespace {

// UAC1 class-specific requests and feature-unit control selectors.
constexpr uint8_t kSetCur = 0x01;
constexpr uint8_t kGetCur = 0x81;
constexpr uint8_t kGetMin = 0x82;
constexpr uint8_t kGetMax = 0x83;
constexpr uint8_t kGetRes = 0x84;
constexpr uint8_t kCsMute = 0x01;
constexpr uint8_t kCsVolume = 0x02;

std::string errorText(const char* what, DWORD err) {
    char buf[160];
    std::snprintf(buf, sizeof buf, "%s failed (error %lu)", what, err);
    return buf;
}

} // namespace

std::vector<std::wstring> WinUsbDevice::enumerate() {
    std::vector<std::wstring> out;
    GUID guid = kUmc22InterfaceGuid;
    ULONG len = 0;
    if (CM_Get_Device_Interface_List_SizeW(&len, &guid, nullptr, CM_GET_DEVICE_INTERFACE_LIST_PRESENT) != CR_SUCCESS ||
        len <= 1)
        return out;
    std::wstring list(len, L'\0');
    if (CM_Get_Device_Interface_ListW(&guid, nullptr, list.data(), len, CM_GET_DEVICE_INTERFACE_LIST_PRESENT) !=
        CR_SUCCESS)
        return out;
    for (const wchar_t* p = list.c_str(); *p; p += wcslen(p) + 1) out.emplace_back(p);
    return out;
}

std::unique_ptr<WinUsbDevice> WinUsbDevice::open(std::string* error) {
    auto fail = [&](std::string msg) -> std::unique_ptr<WinUsbDevice> {
        if (error) *error = std::move(msg);
        return nullptr;
    };
    const auto paths = enumerate();
    if (paths.empty()) return fail("no UMC22 bound to the umc22 WinUSB driver (run installer/install.ps1)");

    std::unique_ptr<WinUsbDevice> dev(new WinUsbDevice());
    dev->path_ = paths.front();
    dev->file_ = CreateFileW(dev->path_.c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                             nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OVERLAPPED, nullptr);
    if (dev->file_ == INVALID_HANDLE_VALUE) {
        const DWORD e = GetLastError();
        return fail(e == ERROR_ACCESS_DENIED ? "device is in use by another process (is umc22svc running?)"
                                              : errorText("CreateFile", e));
    }
    if (!WinUsb_Initialize(dev->file_, &dev->interfaces_[0])) return fail(errorText("WinUsb_Initialize", GetLastError()));
    for (UCHAR i = 0; i < 3; ++i)
        if (!WinUsb_GetAssociatedInterface(dev->interfaces_[0], i, &dev->interfaces_[i + 1]))
            return fail(errorText("WinUsb_GetAssociatedInterface", GetLastError()));

    // Configuration descriptor: header first for wTotalLength, then the whole thing.
    uint8_t head[9] = {};
    ULONG got = 0;
    if (!WinUsb_GetDescriptor(dev->interfaces_[0], USB_CONFIGURATION_DESCRIPTOR_TYPE, 0, 0, head, sizeof head, &got) ||
        got < 4)
        return fail(errorText("WinUsb_GetDescriptor", GetLastError()));
    std::vector<uint8_t> cfg(head[2] | (head[3] << 8));
    if (!WinUsb_GetDescriptor(dev->interfaces_[0], USB_CONFIGURATION_DESCRIPTOR_TYPE, 0, 0, cfg.data(),
                              static_cast<ULONG>(cfg.size()), &got))
        return fail(errorText("WinUsb_GetDescriptor", GetLastError()));
    cfg.resize(got);
    std::string perr;
    auto model = parseConfiguration(cfg, &perr);
    if (!model) return fail("descriptor parse: " + perr);
    dev->model_ = std::move(*model);
    if (const auto* fu = dev->model_.featureUnitFeeding(0x0300)) dev->fuId_ = fu->id;
    return dev;
}

WinUsbDevice::~WinUsbDevice() {
    for (int i = 3; i >= 1; --i)
        if (interfaces_[i]) WinUsb_Free(interfaces_[i]);
    if (interfaces_[0]) WinUsb_Free(interfaces_[0]);
    if (file_ != INVALID_HANDLE_VALUE) CloseHandle(file_);
}

WINUSB_INTERFACE_HANDLE WinUsbDevice::handle(uint8_t n) const { return n < 4 ? interfaces_[n] : nullptr; }

bool WinUsbDevice::selectAlt(uint8_t n, uint8_t alt) {
    if (n >= 4 || !interfaces_[n]) return false;
    if (WinUsb_SetCurrentAlternateSetting(interfaces_[n], alt)) return true;
    lastError_ = GetLastError();
    return false;
}

bool WinUsbDevice::queryPipe(uint8_t n, uint8_t endpoint, WINUSB_PIPE_INFORMATION_EX& info) const {
    UCHAR alt = 0;
    if (n >= 4 || !WinUsb_GetCurrentAlternateSetting(interfaces_[n], &alt)) return false;
    for (UCHAR i = 0; WinUsb_QueryPipeEx(interfaces_[n], alt, i, &info); ++i)
        if (info.PipeId == endpoint) return true;
    return false;
}

bool WinUsbDevice::classRequest(bool in, uint8_t request, uint16_t value, uint16_t index, void* data, uint16_t length) {
    WINUSB_SETUP_PACKET setup = {};
    setup.RequestType = in ? 0xA1 : 0x21; // class, interface recipient
    setup.Request = request;
    setup.Value = value;
    setup.Index = index;
    setup.Length = length;
    ULONG done = 0;
    if (WinUsb_ControlTransfer(interfaces_[0], setup, static_cast<PUCHAR>(data), length, &done, nullptr) &&
        done == length)
        return true;
    lastError_ = GetLastError();
    return false;
}

std::optional<bool> WinUsbDevice::mute() {
    uint8_t v = 0;
    if (!fuId_ || !classRequest(true, kGetCur, kCsMute << 8, static_cast<uint16_t>(fuId_ << 8), &v, 1))
        return std::nullopt;
    return v != 0;
}

bool WinUsbDevice::setMute(bool on) {
    uint8_t v = on ? 1 : 0;
    return fuId_ && classRequest(false, kSetCur, kCsMute << 8, static_cast<uint16_t>(fuId_ << 8), &v, 1);
}

std::optional<int16_t> WinUsbDevice::volume(uint8_t ch) {
    int16_t v = 0;
    if (!fuId_ || !classRequest(true, kGetCur, static_cast<uint16_t>(kCsVolume << 8 | ch),
                                static_cast<uint16_t>(fuId_ << 8), &v, 2))
        return std::nullopt;
    return v;
}

bool WinUsbDevice::setVolume(uint8_t ch, int16_t value) {
    return fuId_ && classRequest(false, kSetCur, static_cast<uint16_t>(kCsVolume << 8 | ch),
                                 static_cast<uint16_t>(fuId_ << 8), &value, 2);
}

std::optional<VolumeRange> WinUsbDevice::volumeRange(uint8_t ch) {
    VolumeRange r;
    const uint16_t value = static_cast<uint16_t>(kCsVolume << 8 | ch);
    const uint16_t index = static_cast<uint16_t>(fuId_ << 8);
    if (!fuId_ || !classRequest(true, kGetMin, value, index, &r.min, 2) ||
        !classRequest(true, kGetMax, value, index, &r.max, 2) || !classRequest(true, kGetRes, value, index, &r.res, 2))
        return std::nullopt;
    return r;
}

} // namespace umc22::usb
