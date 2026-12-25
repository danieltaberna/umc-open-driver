// umc22_setup: binds the UMC22 to the right driver (needs administrator).
//
//   umc22_setup status                 show every connected UMC22 and the driver bound to it
//   umc22_setup asio-mode <inf>        stage our WinUSB INF and bind it (ASIO mode)
//   umc22_setup windows-mode           bind Microsoft's class driver (usb.inf composite -> usbaudio)
//
// Binding uses the device's own compatible-driver list plus DiInstallDevice, so the chosen
// package is used regardless of driver ranking (Behringer's package is signed at the same rank).

#include <windows.h>
#include <initguid.h> // instantiate DEVPKEYs
#include <cfgmgr32.h>
#include <devpkey.h>
#include <newdev.h>
#include <setupapi.h>

#include <cstdio>
#include <cwchar>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace {

constexpr wchar_t kOurProvider[] = L"UMC22 Open Driver";

std::vector<std::wstring> presentInstances() {
    std::vector<std::wstring> out;
    ULONG len = 0;
    const ULONG flags = CM_GETIDLIST_FILTER_ENUMERATOR | CM_GETIDLIST_FILTER_PRESENT;
    if (CM_Get_Device_ID_List_SizeW(&len, L"USB", flags) != CR_SUCCESS) return out;
    std::wstring list(len, L'\0');
    if (CM_Get_Device_ID_ListW(L"USB", list.data(), len, flags) != CR_SUCCESS) return out;
    for (const wchar_t* p = list.c_str(); *p; p += wcslen(p) + 1)
        if (_wcsnicmp(p, L"USB\\VID_08BB&PID_2902\\", 22) == 0) out.emplace_back(p);
    return out;
}

std::wstring property(const std::wstring& id, const DEVPROPKEY& key) {
    DEVINST dev = 0;
    if (CM_Locate_DevNodeW(&dev, const_cast<wchar_t*>(id.c_str()), CM_LOCATE_DEVNODE_NORMAL) != CR_SUCCESS) return {};
    DEVPROPTYPE type = 0;
    wchar_t buf[512] = {};
    ULONG size = sizeof buf;
    if (CM_Get_DevNode_PropertyW(dev, &key, &type, reinterpret_cast<PBYTE>(buf), &size, 0) != CR_SUCCESS) return {};
    return buf;
}

using DriverMatch = std::function<bool(const SP_DRVINFO_DATA_W&, const SP_DRVINFO_DETAIL_DATA_W&)>;

bool installOn(const std::wstring& instanceId, const DriverMatch& match, bool& reboot) {
    HDEVINFO set = SetupDiCreateDeviceInfoList(nullptr, nullptr);
    if (set == INVALID_HANDLE_VALUE) return false;
    SP_DEVINFO_DATA dev{sizeof dev};
    bool ok = false;
    if (SetupDiOpenDeviceInfoW(set, instanceId.c_str(), nullptr, 0, &dev) &&
        SetupDiBuildDriverInfoList(set, &dev, SPDIT_COMPATDRIVER)) {
        SP_DRVINFO_DATA_W drv{sizeof drv};
        for (DWORD i = 0; SetupDiEnumDriverInfoW(set, &dev, SPDIT_COMPATDRIVER, i, &drv); ++i) {
            std::vector<uint8_t> buf(8192);
            auto* detail = reinterpret_cast<SP_DRVINFO_DETAIL_DATA_W*>(buf.data());
            detail->cbSize = sizeof(SP_DRVINFO_DETAIL_DATA_W);
            DWORD need = 0;
            if (!SetupDiGetDriverInfoDetailW(set, &dev, &drv, detail, static_cast<DWORD>(buf.size()), &need)) continue;
            if (!match(drv, *detail)) continue;
            std::wprintf(L"  installing '%ls' (%ls) from %ls\n", drv.Description, drv.ProviderName, detail->InfFileName);
            BOOL needReboot = FALSE;
            ok = DiInstallDevice(nullptr, set, &dev, &drv, DIIDFLAG_NOFINISHINSTALLUI, &needReboot) != FALSE;
            if (!ok) std::wprintf(L"  DiInstallDevice failed (error 0x%08lx)\n", GetLastError());
            reboot = reboot || needReboot;
            break;
        }
        SetupDiDestroyDriverInfoList(set, &dev, SPDIT_COMPATDRIVER);
    }
    SetupDiDestroyDeviceInfoList(set);
    return ok;
}

int status() {
    const auto ids = presentInstances();
    if (ids.empty()) {
        std::puts("No UMC22 (VID_08BB PID_2902) connected.");
        return 1;
    }
    for (const auto& id : ids) {
        const auto service = property(id, DEVPKEY_Device_Service);
        const char* mode = _wcsicmp(service.c_str(), L"WinUSB") == 0      ? "ASIO mode (umc22 engine)"
                           : _wcsicmp(service.c_str(), L"usbccgp") == 0    ? "Windows mode (class driver)"
                           : _wcsnicmp(service.c_str(), L"BEHRINGER", 9) == 0 ? "Behringer 2.8.40 driver"
                                                                              : "other";
        std::wprintf(L"%ls\n  driver: %ls (%ls)\n  service: %ls -> %hs\n", id.c_str(),
                     property(id, DEVPKEY_Device_DriverDesc).c_str(), property(id, DEVPKEY_Device_DriverProvider).c_str(),
                     service.c_str(), mode);
    }
    return 0;
}

int bindAll(const DriverMatch& match) {
    const auto ids = presentInstances();
    if (ids.empty()) {
        std::puts("No UMC22 connected.");
        return 3; // install.ps1 treats this as "plug it in later"
    }
    bool reboot = false;
    int failures = 0;
    for (const auto& id : ids) {
        std::wprintf(L"%ls\n", id.c_str());
        if (!installOn(id, match, reboot)) {
            std::puts("  no matching driver found or install failed");
            ++failures;
        }
    }
    if (reboot) std::puts("A reboot is required to finish.");
    return failures ? 1 : 0;
}

int asioMode(const wchar_t* inf) {
    wchar_t full[MAX_PATH];
    if (!GetFullPathNameW(inf, MAX_PATH, full, nullptr)) return 1;
    wchar_t staged[MAX_PATH] = {};
    if (!SetupCopyOEMInfW(full, nullptr, SPOST_PATH, 0, staged, MAX_PATH, nullptr, nullptr)) {
        const DWORD e = GetLastError();
        if (e != ERROR_FILE_EXISTS) {
            std::wprintf(L"Staging %ls failed (error 0x%08lx). Is the catalog signed and its certificate trusted?\n",
                         full, e);
            return 1;
        }
    }
    return bindAll([](const SP_DRVINFO_DATA_W& d, const SP_DRVINFO_DETAIL_DATA_W&) {
        return wcscmp(d.ProviderName, kOurProvider) == 0;
    });
}

int windowsMode() {
    // Microsoft's composite parent driver; it then loads usbaudio.sys + HID on the interfaces.
    return bindAll([](const SP_DRVINFO_DATA_W&, const SP_DRVINFO_DETAIL_DATA_W& detail) {
        std::wstring_view inf = detail.InfFileName;
        return inf.size() >= 8 && _wcsicmp(inf.substr(inf.size() - 8).data(), L"\\usb.inf") == 0 &&
               _wcsicmp(detail.HardwareID, L"USB\\COMPOSITE") == 0; // Windows reports it in lower case
    });
}

} // namespace

int wmain(int argc, wchar_t** argv) {
    if (argc >= 2 && wcscmp(argv[1], L"status") == 0) return status();
    if (argc >= 3 && wcscmp(argv[1], L"asio-mode") == 0) return asioMode(argv[2]);
    if (argc >= 2 && wcscmp(argv[1], L"windows-mode") == 0) return windowsMode();
    std::fputs("usage:\n  umc22_setup status\n  umc22_setup asio-mode <umc22_winusb.inf>\n  umc22_setup windows-mode\n",
               stderr);
    return 2;
}
