// umc22svc: per-user background agent that owns the UMC22.
// Event-driven only: with no DAW running and the panel closed it sleeps in GetMessage/ConnectNamedPipe.

#include "ipc/Shared.h"
#include "service/AudioService.h"

#include <windows.h>
#include <dbt.h>
#include <shellapi.h>

#include <filesystem>
#include <string>
#include <thread>

using umc22::dsp::P;
using umc22::service::AudioService;

namespace {

constexpr UINT WM_TRAY = WM_APP + 1;
constexpr UINT WM_STATE = WM_APP + 2;
constexpr UINT WM_DIRTY = WM_APP + 3;
constexpr UINT kSaveTimer = 1;
constexpr wchar_t kRunKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";

enum MenuId : UINT {
    kMenuPanel = 100,
    kMenuMute,
    kMenuDim,
    kMenuMonitor,
    kMenuWindows,
    kMenuRestart,
    kMenuModeAsio,
    kMenuModeWindows,
    kMenuAutostart,
    kMenuExit,
};

AudioService* g_service = nullptr;
HWND g_hwnd = nullptr;
NOTIFYICONDATAW g_tray{};

std::filesystem::path exePath() {
    wchar_t buf[MAX_PATH];
    GetModuleFileNameW(nullptr, buf, MAX_PATH);
    return buf;
}

bool autostartEnabled() {
    wchar_t buf[MAX_PATH];
    DWORD size = sizeof buf;
    return RegGetValueW(HKEY_CURRENT_USER, kRunKey, L"umc22svc", RRF_RT_REG_SZ, nullptr, buf, &size) == ERROR_SUCCESS;
}

void setAutostart(bool on) {
    HKEY key;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kRunKey, 0, KEY_SET_VALUE, &key) != ERROR_SUCCESS) return;
    if (on) {
        const std::wstring cmd = L"\"" + exePath().wstring() + L"\"";
        RegSetValueExW(key, L"umc22svc", 0, REG_SZ, reinterpret_cast<const BYTE*>(cmd.c_str()),
                       static_cast<DWORD>((cmd.size() + 1) * sizeof(wchar_t)));
    } else {
        RegDeleteValueW(key, L"umc22svc");
    }
    RegCloseKey(key);
}

void openPanel() {
    // Already open: bring it to the front instead of starting a second copy.
    if (HWND w = FindWindowW(nullptr, L"UMC22 Control")) {
        if (IsIconic(w)) ShowWindow(w, SW_RESTORE);
        SetForegroundWindow(w);
        return;
    }
    const auto dir = exePath().parent_path();
    for (const auto& p : {dir / L"Umc22Panel.exe", dir / L"panel\\Umc22Panel.exe"})
        if (std::filesystem::exists(p)) {
            ShellExecuteW(nullptr, L"open", p.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
            return;
        }
    MessageBoxW(g_hwnd, L"The control panel (Umc22Panel.exe) is not installed next to umc22svc.exe.", L"UMC22",
                MB_ICONINFORMATION);
}

void updateTray() {
    const std::wstring tip = g_service->statusText();
    wcsncpy_s(g_tray.szTip, tip.c_str(), _TRUNCATE);
    g_tray.uFlags = NIF_TIP;
    Shell_NotifyIconW(NIM_MODIFY, &g_tray);
}

void toggle(P p) {
    g_service->setParam(p, g_service->params().on(p) ? 0.0f : 1.0f);
    PostMessageW(g_hwnd, WM_DIRTY, 0, 0);
}

void showMenu() {
    HMENU m = CreatePopupMenu();
    const bool device = g_service->devicePresent();
    AppendMenuW(m, MF_STRING | MF_GRAYED, 0, g_service->statusText().c_str());
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(m, MF_STRING | MF_DEFAULT, kMenuPanel, L"Open control panel");
    const UINT dev = device ? 0 : MF_GRAYED;
    AppendMenuW(m, MF_STRING | dev | (g_service->params().on(P::OutMute) ? MF_CHECKED : 0), kMenuMute, L"Mute output");
    AppendMenuW(m, MF_STRING | dev | (g_service->params().on(P::OutDim) ? MF_CHECKED : 0), kMenuDim, L"Dim output");
    AppendMenuW(m, MF_STRING | dev | (g_service->params().on(P::MonOn) ? MF_CHECKED : 0), kMenuMonitor,
                L"Software input monitoring");
    AppendMenuW(m, MF_STRING | (g_service->params().on(P::WinOn) ? MF_CHECKED : 0), kMenuWindows,
                L"Play Windows audio");
    AppendMenuW(m, MF_STRING | dev, kMenuRestart, L"Force restart audio engine");
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(m, MF_STRING | (device ? MF_GRAYED : 0), kMenuModeAsio, L"Switch to ASIO mode (umc22 engine)");
    AppendMenuW(m, MF_STRING, kMenuModeWindows, L"Switch to Windows mode (system audio)");
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(m, MF_STRING | (autostartEnabled() ? MF_CHECKED : 0), kMenuAutostart, L"Start with Windows");
    AppendMenuW(m, MF_STRING, kMenuExit, L"Exit");
    POINT pt;
    GetCursorPos(&pt);
    SetForegroundWindow(g_hwnd);
    const UINT cmd = TrackPopupMenu(m, TPM_RETURNCMD | TPM_RIGHTBUTTON, pt.x, pt.y, 0, g_hwnd, nullptr);
    DestroyMenu(m);
    switch (cmd) {
    case kMenuPanel: openPanel(); break;
    case kMenuMute: toggle(P::OutMute); break;
    case kMenuDim: toggle(P::OutDim); break;
    case kMenuMonitor: toggle(P::MonOn); break;
    case kMenuWindows: toggle(P::WinOn); break;
    case kMenuRestart:
        std::thread([] {
            const std::string r = g_service->restart();
            if (r.rfind("err", 0) == 0) MessageBoxA(nullptr, r.c_str() + 4, "UMC22", MB_ICONWARNING);
            PostMessageW(g_hwnd, WM_STATE, 0, 0);
        }).detach();
        break;
    case kMenuModeAsio:
    case kMenuModeWindows: {
        const char* mode = cmd == kMenuModeAsio ? "asio" : "windows";
        std::thread([mode] {
            const std::string r = g_service->handle(std::string("mode ") + mode);
            if (r.rfind("err", 0) == 0) MessageBoxA(nullptr, r.c_str(), "UMC22", MB_ICONWARNING);
            PostMessageW(g_hwnd, WM_STATE, 0, 0);
        }).detach();
        break;
    }
    case kMenuAutostart: setAutostart(!autostartEnabled()); break;
    case kMenuExit: DestroyWindow(g_hwnd); break;
    default: break;
    }
}

LRESULT CALLBACK wndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_TRAY:
        if (LOWORD(lp) == WM_LBUTTONUP) openPanel();
        else if (LOWORD(lp) == WM_RBUTTONUP || LOWORD(lp) == WM_CONTEXTMENU) showMenu();
        return 0;
    case WM_STATE:
        updateTray();
        return 0;
    case WM_DIRTY:
        SetTimer(hwnd, kSaveTimer, 2000, nullptr); // one-shot debounce; no timer runs when idle
        return 0;
    case WM_TIMER:
        if (wp == kSaveTimer) {
            KillTimer(hwnd, kSaveTimer);
            g_service->saveSettings();
        }
        return 0;
    case WM_DEVICECHANGE:
        if (wp == DBT_DEVICEARRIVAL) g_service->onDeviceArrival();
        if (wp == DBT_DEVICEREMOVECOMPLETE) g_service->onDeviceRemoval();
        return TRUE;
    case WM_QUERYENDSESSION:
        g_service->saveSettings();
        return TRUE;
    case WM_DESTROY:
        Shell_NotifyIconW(NIM_DELETE, &g_tray);
        PostQuitMessage(0);
        return 0;
    default:
        // Explorer restarted: put the icon back.
        static const UINT taskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
        if (msg == taskbarCreated) Shell_NotifyIconW(NIM_ADD, &g_tray);
        return DefWindowProcW(hwnd, msg, wp, lp);
    }
}

void servePipe(HANDLE pipe) {
    char buf[4096];
    for (;;) {
        DWORD got = 0;
        if (!ReadFile(pipe, buf, sizeof buf - 1, &got, nullptr) || got == 0) break;
        buf[got] = 0;
        std::string req(buf, got);
        while (!req.empty() && (req.back() == '\n' || req.back() == '\r')) req.pop_back();
        const std::string resp = g_service->handle(req);
        if (req.rfind("set ", 0) == 0 || req.rfind("scene load", 0) == 0 || req.rfind("reset", 0) == 0)
            PostMessageW(g_hwnd, WM_DIRTY, 0, 0);
        DWORD wrote = 0;
        if (!WriteFile(pipe, resp.data(), static_cast<DWORD>(resp.size()), &wrote, nullptr)) break;
    }
    DisconnectNamedPipe(pipe);
    CloseHandle(pipe);
}

void pipeListener() {
    for (;;) {
        HANDLE pipe = CreateNamedPipeW(umc22::ipc::kPipeName, PIPE_ACCESS_DUPLEX,
                                       PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS,
                                       PIPE_UNLIMITED_INSTANCES, 65536, 4096, 0, nullptr);
        if (pipe == INVALID_HANDLE_VALUE) return;
        if (ConnectNamedPipe(pipe, nullptr) || GetLastError() == ERROR_PIPE_CONNECTED)
            std::thread(servePipe, pipe).detach();
        else
            CloseHandle(pipe);
    }
}

} // namespace

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR cmdLine, int) {
    HANDLE single = CreateMutexW(nullptr, TRUE, umc22::ipc::kServiceMutex);
    if (GetLastError() == ERROR_ALREADY_EXISTS) return 0; // already running
    if (wcsstr(cmdLine, L"--autostart-on")) setAutostart(true);

    // A windowless tray process is a prime target for Windows' power throttling (EcoQoS, coarse
    // timers). The USB thread must wake every few ms; opt out (it costs nothing while idle).
    PROCESS_POWER_THROTTLING_STATE throttle{};
    throttle.Version = PROCESS_POWER_THROTTLING_CURRENT_VERSION;
    throttle.ControlMask = PROCESS_POWER_THROTTLING_EXECUTION_SPEED | PROCESS_POWER_THROTTLING_IGNORE_TIMER_RESOLUTION;
    throttle.StateMask = 0;
    SetProcessInformation(GetCurrentProcess(), ProcessPowerThrottling, &throttle, sizeof throttle);

    AudioService service;
    g_service = &service;
    std::string err;
    if (!service.init(&err)) {
        MessageBoxA(nullptr, err.c_str(), "umc22svc", MB_ICONERROR);
        return 1;
    }

    WNDCLASSW wc{};
    wc.lpfnWndProc = wndProc;
    wc.hInstance = inst;
    wc.lpszClassName = L"umc22svc";
    RegisterClassW(&wc);
    g_hwnd = CreateWindowExW(0, wc.lpszClassName, L"umc22svc", 0, 0, 0, 0, 0, nullptr, nullptr, inst, nullptr);
    service.onStateChanged = [] { PostMessageW(g_hwnd, WM_STATE, 0, 0); };

    DEV_BROADCAST_DEVICEINTERFACE_W filter{};
    filter.dbcc_size = sizeof filter;
    filter.dbcc_devicetype = DBT_DEVTYP_DEVICEINTERFACE;
    filter.dbcc_classguid = umc22::usb::kUmc22InterfaceGuid;
    HDEVNOTIFY notify = RegisterDeviceNotificationW(g_hwnd, &filter, DEVICE_NOTIFY_WINDOW_HANDLE);

    g_tray.cbSize = sizeof g_tray;
    g_tray.hWnd = g_hwnd;
    g_tray.uID = 1;
    g_tray.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    g_tray.uCallbackMessage = WM_TRAY;
    g_tray.hIcon = LoadIconW(inst, MAKEINTRESOURCEW(1));
    if (!g_tray.hIcon) g_tray.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
    wcsncpy_s(g_tray.szTip, service.statusText().c_str(), _TRUNCATE);
    Shell_NotifyIconW(NIM_ADD, &g_tray);

    std::thread(pipeListener).detach();

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    if (notify) UnregisterDeviceNotification(notify);
    service.shutdown();
    ReleaseMutex(single);
    CloseHandle(single);
    ExitProcess(0); // pipe threads are blocked in ConnectNamedPipe/ReadFile; end them with the process
}
