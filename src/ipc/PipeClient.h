// Minimal client for the umc22svc control pipe (one request line -> one response line).
#pragma once

#include "ipc/Shared.h"

#include <windows.h>

#include <filesystem>
#include <string>

namespace umc22::ipc {

class PipeClient {
public:
    ~PipeClient() { close(); }

    // Connects, starting umc22svc.exe from `serviceDir` when it is not running yet.
    bool connect(const std::filesystem::path& serviceDir, DWORD timeoutMs = 4000) {
        close();
        const ULONGLONG deadline = GetTickCount64() + timeoutMs;
        bool launched = false;
        while (GetTickCount64() < deadline) {
            pipe_ = CreateFileW(kPipeName, GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
            if (pipe_ != INVALID_HANDLE_VALUE) {
                DWORD mode = PIPE_READMODE_MESSAGE;
                SetNamedPipeHandleState(pipe_, &mode, nullptr, nullptr);
                return true;
            }
            const DWORD err = GetLastError();
            if (err == ERROR_PIPE_BUSY) {
                WaitNamedPipeW(kPipeName, 500);
                continue;
            }
            if (!launched) {
                launched = true;
                const auto exe = serviceDir / L"umc22svc.exe";
                STARTUPINFOW si{sizeof si};
                PROCESS_INFORMATION pi{};
                std::wstring cmd = L"\"" + exe.wstring() + L"\"";
                if (CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, FALSE, DETACHED_PROCESS, nullptr,
                                   serviceDir.c_str(), &si, &pi)) {
                    CloseHandle(pi.hThread);
                    CloseHandle(pi.hProcess);
                }
            }
            Sleep(50);
        }
        return false;
    }

    std::string request(const std::string& line) {
        if (pipe_ == INVALID_HANDLE_VALUE) return "err not connected";
        char buf[65536];
        DWORD got = 0;
        if (!TransactNamedPipe(pipe_, const_cast<char*>(line.data()), static_cast<DWORD>(line.size()), buf,
                               sizeof buf, &got, nullptr) &&
            GetLastError() != ERROR_MORE_DATA)
            return "err pipe";
        return std::string(buf, got);
    }

    void close() {
        if (pipe_ != INVALID_HANDLE_VALUE) CloseHandle(pipe_);
        pipe_ = INVALID_HANDLE_VALUE;
    }

    bool connected() const { return pipe_ != INVALID_HANDLE_VALUE; }

private:
    HANDLE pipe_ = INVALID_HANDLE_VALUE;
};

// Reads `key=value` (unsigned) out of a response like "ok rate=48000 block=256".
inline unsigned long responseValue(const std::string& resp, const char* key) {
    const std::string k = std::string(" ") + key + "=";
    const size_t p = resp.find(k);
    return p == std::string::npos ? 0 : std::stoul(resp.substr(p + k.size()));
}

} // namespace umc22::ipc
