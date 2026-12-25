// asio_host_test: drives umc22_asio.dll the way a DAW does, for end-to-end checks without a DAW.
//
//   asio_host_test [--dll <path>] [--seconds S] [--block N] [--rate R] [--tone dB] [--expect-loopback]
//
// Plays an optional sine on Out L/R, records all four inputs and reports callback timing, input
// peaks and whether the loopback inputs carry exactly what was played (one block later).

#include <windows.h>
#include <objbase.h>

#include "AsioInt.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <string_view>

namespace {

constexpr CLSID kClsid = {0x8a01559b, 0x15cb, 0x479b, {0x9b, 0xc2, 0x6e, 0x51, 0xf8, 0x76, 0xd6, 0xe7}};

IASIO* g_drv = nullptr;
ASIOBufferInfo g_buffers[6];
long g_block = 256;
double g_rate = 48000;
double g_amp = 0;
double g_phase = 0;
std::atomic<long> g_callbacks{0};
std::atomic<long> g_resets{0};
float g_peak[4] = {};
double g_maxGapMs = 0;
LARGE_INTEGER g_last{}, g_freq{};
// Loopback check: last block we played vs. what comes back on inputs 3/4 one block later.
float g_prevOut[2048];
double g_loopErr = 0;
long g_loopBlocks = 0;

ASIOTime* onBufferSwitchTimeInfo(ASIOTime*, AsioInt idx, ASIOBool) {
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    if (g_last.QuadPart) {
        const double gap = 1000.0 * (now.QuadPart - g_last.QuadPart) / g_freq.QuadPart;
        if (g_callbacks > 10 && gap > g_maxGapMs) g_maxGapMs = gap;
    }
    g_last = now;

    for (int ch = 0; ch < 4; ++ch) {
        const auto* in = static_cast<const float*>(g_buffers[ch].buffers[idx]);
        for (long i = 0; i < g_block; ++i) g_peak[ch] = std::max(g_peak[ch], std::fabs(in[i]));
    }
    if (g_callbacks > 4) { // loopback L carries the bus we produced in the previous callback
        const auto* loop = static_cast<const float*>(g_buffers[2].buffers[idx]);
        for (long i = 0; i < g_block; ++i) g_loopErr = std::max(g_loopErr, double(std::fabs(loop[i] - g_prevOut[i])));
        ++g_loopBlocks;
    }
    auto* l = static_cast<float*>(g_buffers[4].buffers[idx]);
    auto* r = static_cast<float*>(g_buffers[5].buffers[idx]);
    const double step = 2 * 3.14159265358979 * 440.0 / g_rate;
    for (long i = 0; i < g_block; ++i) {
        l[i] = r[i] = static_cast<float>(std::sin(g_phase) * g_amp);
        g_prevOut[i] = l[i];
        g_phase += step;
    }
    g_phase = std::fmod(g_phase, 2 * 3.14159265358979);
    ++g_callbacks;
    return nullptr;
}
void onBufferSwitch(AsioInt idx, ASIOBool direct) { onBufferSwitchTimeInfo(nullptr, idx, direct); }
void onRateChange(ASIOSampleRate r) { std::printf("sample rate changed to %.0f\n", r); }
AsioInt onMessage(AsioInt selector, AsioInt value, void*, double*) {
    switch (selector) {
    case kAsioSelectorSupported:
        return value == kAsioResetRequest || value == kAsioSupportsTimeInfo || value == kAsioEngineVersion;
    case kAsioEngineVersion: return 2;
    case kAsioSupportsTimeInfo: return 1;
    case kAsioResetRequest: ++g_resets; return 1;
    default: return 0;
    }
}

const char* errName(ASIOError e) {
    switch (e) {
    case ASE_OK: return "ok";
    case ASE_SUCCESS: return "success";
    case ASE_NotPresent: return "not present";
    case ASE_HWMalfunction: return "hw malfunction";
    case ASE_InvalidParameter: return "invalid parameter";
    case ASE_InvalidMode: return "invalid mode";
    case ASE_NoClock: return "no clock";
    case ASE_NoMemory: return "no memory";
    default: return "?";
    }
}

} // namespace

int main(int argc, char** argv) {
    std::wstring dll;
    double seconds = 5, toneDb = -200, linger = 0;
    bool expectLoopback = false;
    for (int i = 1; i < argc; ++i) {
        const std::string_view a = argv[i];
        auto val = [&] { return i + 1 < argc ? argv[++i] : "0"; };
        if (a == "--dll") {
            const std::string s = val();
            dll.assign(s.begin(), s.end());
        } else if (a == "--seconds") seconds = std::atof(val());
        else if (a == "--block") g_block = std::atol(val());
        else if (a == "--rate") g_rate = std::atof(val());
        else if (a == "--tone") toneDb = std::atof(val());
        else if (a == "--expect-loopback") expectLoopback = true;
        else if (a == "--linger") linger = std::atof(val()); // stay alive after Release (debugging)
    }
    g_amp = toneDb <= -150 ? 0.0 : std::pow(10.0, toneDb / 20.0);
    QueryPerformanceFrequency(&g_freq);
    CoInitialize(nullptr);

    HRESULT hr;
    if (dll.empty()) {
        hr = CoCreateInstance(kClsid, nullptr, CLSCTX_INPROC_SERVER, kClsid, reinterpret_cast<void**>(&g_drv));
    } else { // unregistered build: load the DLL directly
        HMODULE mod = LoadLibraryW(dll.c_str());
        auto get = mod ? reinterpret_cast<HRESULT(STDAPICALLTYPE*)(REFCLSID, REFIID, void**)>(
                             GetProcAddress(mod, "DllGetClassObject"))
                       : nullptr;
        IClassFactory* f = nullptr;
        hr = get ? get(kClsid, IID_IClassFactory, reinterpret_cast<void**>(&f)) : E_FAIL;
        if (SUCCEEDED(hr)) hr = f->CreateInstance(nullptr, kClsid, reinterpret_cast<void**>(&g_drv));
    }
    if (FAILED(hr) || !g_drv) {
        std::printf("cannot create driver (0x%08lx)\n", hr);
        return 1;
    }
    if (!g_drv->init(GetConsoleWindow())) {
        char msg[128];
        g_drv->getErrorMessage(msg);
        std::printf("init failed: %s\n", msg);
        return 1;
    }
    char name[64];
    g_drv->getDriverName(name);
    AsioInt ins = 0, outs = 0, mn, mx, pref, gran;
    g_drv->getChannels(&ins, &outs);
    g_drv->getBufferSize(&mn, &mx, &pref, &gran);
    std::printf("%s: %ld in / %ld out, buffer %ld..%ld (preferred %ld, granularity %ld)\n", name, long(ins),
                long(outs), long(mn), long(mx), long(pref), long(gran));
    for (AsioInt ch = 0; ch < ins; ++ch) {
        ASIOChannelInfo ci{ch, ASIOTrue};
        g_drv->getChannelInfo(&ci);
        std::printf("  in %ld: %s (type %ld)\n", long(ch), ci.name, long(ci.type));
    }
    if (ins < 4) { // the driver lists the loopback pair (inputs 3/4) only while loopback.on is set
        std::printf("this test needs the loopback inputs: run 'umc22_probe svc set loopback.on 1' first\n");
        return 1;
    }
    ASIOError e = g_drv->setSampleRate(g_rate);
    if (e != ASE_OK) std::printf("setSampleRate(%.0f): %s\n", g_rate, errName(e));

    for (int i = 0; i < 6; ++i) {
        g_buffers[i].isInput = i < 4 ? ASIOTrue : ASIOFalse;
        g_buffers[i].channelNum = i < 4 ? i : i - 4;
    }
    static ASIOCallbacks cb{onBufferSwitch, onRateChange, onMessage, onBufferSwitchTimeInfo};
    e = g_drv->createBuffers(g_buffers, 6, g_block, &cb);
    if (e != ASE_OK) {
        std::printf("createBuffers(%ld): %s\n", g_block, errName(e));
        return 1;
    }
    AsioInt inLat = 0, outLat = 0;
    e = g_drv->start();
    if (e != ASE_OK) {
        char msg[128];
        g_drv->getErrorMessage(msg);
        std::printf("start: %s (%s)\n", errName(e), msg);
        return 1;
    }
    g_drv->getLatencies(&inLat, &outLat);
    std::printf("running %.0f Hz / %ld frames: latency in %ld (%.2f ms) out %ld (%.2f ms)\n", g_rate, g_block, long(inLat),
                inLat * 1000 / g_rate, long(outLat), outLat * 1000 / g_rate);

    FILETIME c0, x, k0, u0, k1, u1;
    GetProcessTimes(GetCurrentProcess(), &c0, &x, &k0, &u0);
    const auto t0 = std::chrono::steady_clock::now();
    Sleep(static_cast<DWORD>(seconds * 1000));
    const double elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    GetProcessTimes(GetCurrentProcess(), &c0, &x, &k1, &u1);
    auto ft = [](FILETIME f) { return (static_cast<uint64_t>(f.dwHighDateTime) << 32 | f.dwLowDateTime) / 1e7; };
    const double cpu = ft(k1) + ft(u1) - ft(k0) - ft(u0);

    g_drv->stop();
    g_drv->disposeBuffers();
    g_drv->Release();

    const double expected = elapsed * g_rate / g_block;
    std::printf("callbacks %ld (expected %.0f), worst gap %.2f ms (block %.2f ms), resets %ld, host CPU %.3f%%\n",
                g_callbacks.load(), expected, g_maxGapMs, g_block * 1000 / g_rate, g_resets.load(), 100 * cpu / elapsed);
    for (int ch = 0; ch < 4; ++ch)
        std::printf("  in %d peak %.1f dBFS\n", ch + 1, g_peak[ch] > 0 ? 20 * std::log10(g_peak[ch]) : -150.0);
    if (expectLoopback)
        std::printf("loopback: max deviation %.6f over %ld blocks -> %s\n", g_loopErr, g_loopBlocks,
                    g_loopErr < 1e-4 ? "exact" : "MISMATCH");
    const bool ok = g_callbacks > expected * 0.97 && (!expectLoopback || g_loopErr < 1e-4);
    std::printf("%s\n", ok ? "PASS" : "FAIL");
    Sleep(static_cast<DWORD>(linger * 1000));
    CoUninitialize();
    return ok ? 0 : 1;
}
