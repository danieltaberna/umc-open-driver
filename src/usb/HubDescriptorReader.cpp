#include "usb/HubDescriptorReader.h"

#include <windows.h>
#include <initguid.h> // must precede the headers that define GUIDs/DEVPROPKEYs
#include <cfgmgr32.h>
#include <devpkey.h>
#include <winioctl.h>
#include <usbiodef.h>
#include <usbioctl.h>

#include <algorithm>
#include <cstddef>
#include <cstdio>
#include <cwchar>
#include <vector>
#include <memory>

namespace umc22::usb {
namespace {

struct HandleCloser {
    void operator()(HANDLE h) const { if (h && h != INVALID_HANDLE_VALUE) CloseHandle(h); }
};
using UniqueHandle = std::unique_ptr<void, HandleCloser>;

std::string win32Error(const char* what, DWORD err = GetLastError()) {
    char buf[160];
    std::snprintf(buf, sizeof buf, "%s failed (error %lu)", what, err);
    return buf;
}

std::optional<std::wstring> findInstance(uint16_t vid, uint16_t pid) {
    wchar_t prefix[32];
    std::swprintf(prefix, 32, L"USB\\VID_%04X&PID_%04X\\", vid, pid);

    ULONG len = 0;
    if (CM_Get_Device_ID_List_SizeW(&len, L"USB", CM_GETIDLIST_FILTER_ENUMERATOR | CM_GETIDLIST_FILTER_PRESENT) !=
        CR_SUCCESS)
        return std::nullopt;
    std::wstring list(len, L'\0');
    if (CM_Get_Device_ID_ListW(L"USB", list.data(), len, CM_GETIDLIST_FILTER_ENUMERATOR | CM_GETIDLIST_FILTER_PRESENT) !=
        CR_SUCCESS)
        return std::nullopt;
    for (const wchar_t* p = list.c_str(); *p; p += wcslen(p) + 1)
        if (_wcsnicmp(p, prefix, wcslen(prefix)) == 0) return std::wstring(p);
    return std::nullopt;
}

std::wstring stringProperty(DEVINST dev, const DEVPROPKEY& key) {
    DEVPROPTYPE type = 0;
    wchar_t buf[512] = {};
    ULONG size = sizeof buf;
    if (CM_Get_DevNode_PropertyW(dev, &key, &type, reinterpret_cast<PBYTE>(buf), &size, 0) == CR_SUCCESS &&
        type == DEVPROP_TYPE_STRING)
        return buf;
    return {};
}

bool getDescriptor(HANDLE hub, uint32_t port, uint8_t type, uint8_t index, uint16_t langId, std::vector<uint8_t>& out,
                   uint16_t length = 4096) {
    std::vector<uint8_t> buf(sizeof(USB_DESCRIPTOR_REQUEST) + length);
    auto* req = reinterpret_cast<USB_DESCRIPTOR_REQUEST*>(buf.data());
    req->ConnectionIndex = port;
    req->SetupPacket.bmRequest = 0x80;
    req->SetupPacket.bRequest = USB_REQUEST_GET_DESCRIPTOR;
    req->SetupPacket.wValue = static_cast<USHORT>((type << 8) | index);
    req->SetupPacket.wIndex = langId;
    req->SetupPacket.wLength = length;
    DWORD got = 0;
    if (!DeviceIoControl(hub, IOCTL_USB_GET_DESCRIPTOR_FROM_NODE_CONNECTION, buf.data(), static_cast<DWORD>(buf.size()),
                         buf.data(), static_cast<DWORD>(buf.size()), &got, nullptr))
        return false;
    constexpr size_t kHeader = offsetof(USB_DESCRIPTOR_REQUEST, Data);
    if (got <= kHeader) return false;
    size_t n = std::min<size_t>(got - kHeader, length);
    // Trust the descriptor's own length fields over the transfer size.
    if (type == USB_CONFIGURATION_DESCRIPTOR_TYPE && n >= 4) n = std::min<size_t>(n, req->Data[2] | (req->Data[3] << 8));
    else if (n >= 1 && type != USB_CONFIGURATION_DESCRIPTOR_TYPE) n = std::min<size_t>(n, req->Data[0]);
    out.assign(req->Data, req->Data + n);
    return true;
}

std::wstring getString(HANDLE hub, uint32_t port, uint8_t index, uint16_t lang) {
    std::vector<uint8_t> d;
    if (!index || !getDescriptor(hub, port, USB_STRING_DESCRIPTOR_TYPE, index, lang, d, 255) || d.size() < 2)
        return {};
    const size_t chars = (std::min<size_t>(d[0], d.size()) - 2) / 2;
    return std::wstring(reinterpret_cast<const wchar_t*>(d.data() + 2), chars);
}

} // namespace

std::optional<RawDeviceInfo> readDeviceViaHub(uint16_t vid, uint16_t pid, std::string* error) {
    auto fail = [&](std::string msg) -> std::optional<RawDeviceInfo> {
        if (error) *error = std::move(msg);
        return std::nullopt;
    };

    RawDeviceInfo info;
    auto id = findInstance(vid, pid);
    if (!id) return fail("device not present");
    info.instanceId = *id;

    DEVINST dev = 0, hubDev = 0;
    if (CM_Locate_DevNodeW(&dev, info.instanceId.data(), CM_LOCATE_DEVNODE_NORMAL) != CR_SUCCESS)
        return fail("CM_Locate_DevNode failed");
    info.boundService = stringProperty(dev, DEVPKEY_Device_Service);

    DEVPROPTYPE type = 0;
    ULONG address = 0, size = sizeof address;
    if (CM_Get_DevNode_PropertyW(dev, &DEVPKEY_Device_Address, &type, reinterpret_cast<PBYTE>(&address), &size, 0) !=
        CR_SUCCESS)
        return fail("cannot read device port (DEVPKEY_Device_Address)");
    info.port = address;

    if (CM_Get_Parent(&hubDev, dev, 0) != CR_SUCCESS) return fail("CM_Get_Parent failed");
    wchar_t hubId[MAX_DEVICE_ID_LEN];
    if (CM_Get_Device_IDW(hubDev, hubId, MAX_DEVICE_ID_LEN, 0) != CR_SUCCESS) return fail("CM_Get_Device_ID failed");

    ULONG ifLen = 0;
    if (CM_Get_Device_Interface_List_SizeW(&ifLen, const_cast<LPGUID>(&GUID_DEVINTERFACE_USB_HUB), hubId,
                                           CM_GET_DEVICE_INTERFACE_LIST_PRESENT) != CR_SUCCESS ||
        ifLen <= 1)
        return fail("parent hub has no interface");
    std::wstring ifList(ifLen, L'\0');
    CM_Get_Device_Interface_ListW(const_cast<LPGUID>(&GUID_DEVINTERFACE_USB_HUB), hubId, ifList.data(), ifLen,
                                  CM_GET_DEVICE_INTERFACE_LIST_PRESENT);
    info.hubPath = ifList.c_str();

    UniqueHandle hub(CreateFileW(info.hubPath.c_str(), GENERIC_WRITE, FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0,
                                 nullptr));
    if (hub.get() == INVALID_HANDLE_VALUE) return fail(win32Error("open hub"));

    // The struct ends in a variable-length PipeList; leave room for up to 32 pipes.
    std::vector<uint8_t> connBuf(offsetof(USB_NODE_CONNECTION_INFORMATION_EX, PipeList) + 32 * sizeof(USB_PIPE_INFO));
    auto& conn = *reinterpret_cast<USB_NODE_CONNECTION_INFORMATION_EX*>(connBuf.data());
    conn.ConnectionIndex = info.port;
    DWORD got = 0;
    if (!DeviceIoControl(hub.get(), IOCTL_USB_GET_NODE_CONNECTION_INFORMATION_EX, &conn,
                         static_cast<DWORD>(connBuf.size()), &conn, static_cast<DWORD>(connBuf.size()), &got, nullptr))
        return fail(win32Error("IOCTL_USB_GET_NODE_CONNECTION_INFORMATION_EX"));
    info.speed = conn.Speed;
    const auto* dd = reinterpret_cast<const uint8_t*>(&conn.DeviceDescriptor);
    info.deviceDescriptor.assign(dd, dd + sizeof(USB_DEVICE_DESCRIPTOR));

    std::vector<uint8_t> head;
    if (!getDescriptor(hub.get(), info.port, USB_CONFIGURATION_DESCRIPTOR_TYPE, 0, 0, head, 9) || head.size() < 4)
        return fail(win32Error("read configuration header"));
    const uint16_t total = static_cast<uint16_t>(head[2] | (head[3] << 8));
    if (!getDescriptor(hub.get(), info.port, USB_CONFIGURATION_DESCRIPTOR_TYPE, 0, 0, info.configDescriptor, total))
        return fail(win32Error("read configuration descriptor"));

    std::vector<uint8_t> langs;
    uint16_t lang = 0x0409;
    if (getDescriptor(hub.get(), info.port, USB_STRING_DESCRIPTOR_TYPE, 0, 0, langs, 255) && langs.size() >= 4)
        lang = static_cast<uint16_t>(langs[2] | (langs[3] << 8));
    info.manufacturer = getString(hub.get(), info.port, conn.DeviceDescriptor.iManufacturer, lang);
    info.product = getString(hub.get(), info.port, conn.DeviceDescriptor.iProduct, lang);
    info.serial = getString(hub.get(), info.port, conn.DeviceDescriptor.iSerialNumber, lang);
    return info;
}

} // namespace umc22::usb
