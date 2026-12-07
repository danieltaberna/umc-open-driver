// umc22_probe: reconnaissance and test tool for the UMC22 (PCM2902).
//
//   umc22_probe descriptors [--save <file.bin>]   read descriptors from the live device via its hub
//   umc22_probe parse <file.bin>                   parse a saved configuration descriptor
//   umc22_probe info                               open via WinUSB, show controls (volume range, mute)
//   umc22_probe volume <dB|mute|unmute>
//   umc22_probe tone   [--rate R] [--seconds S] [--freq F] [--db D] [--wake W] [--queue Q]
//   umc22_probe record <out.wav> [--rate R] [--seconds S] [--mono]
//   umc22_probe clock  [--rate R] [--seconds S] [--wake W]   full duplex: compare device vs host clocks
//   umc22_probe latency [--rate R] [--wake W] [--queue Q]    round trip with an OUT->IN loopback cable
//   umc22_probe svc <request...>                   send one request to umc22svc (e.g. "svc status")
//   umc22_probe shm                                engine counters straight from shared memory

#include "ipc/PipeClient.h"
#include "usb/HubDescriptorReader.h"
#include "usb/IsoEngine.h"
#include "usb/UacDescriptors.h"
#include "usb/WinUsbDevice.h"

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

using namespace umc22::usb;

namespace {

constexpr double kPi = 3.14159265358979323846;

int usage() {
    std::fputs("usage:\n"
               "  umc22_probe descriptors [--save <file.bin>]\n"
               "  umc22_probe parse <file.bin>\n"
               "  umc22_probe info\n"
               "  umc22_probe volume <dB|mute|unmute>\n"
               "  umc22_probe tone [--rate R] [--seconds S] [--freq F] [--db D] [--wake W] [--queue Q]\n"
               "  umc22_probe record <out.wav> [--rate R] [--seconds S] [--mono]\n"
               "  umc22_probe clock [--rate R] [--seconds S] [--wake W]\n"
               "  umc22_probe latency [--rate R] [--wake W] [--queue Q]\n",
               stderr);
    return 2;
}

struct Options {
    uint32_t rate = 48000;
    double seconds = 5;
    double freq = 1000;
    double db = -12;
    uint32_t wake = 4;
    uint32_t queue = 8;
    bool mono = false;
};

Options parseOptions(int argc, char** argv, int first) {
    Options o;
    for (int i = first; i < argc; ++i) {
        const std::string_view a = argv[i];
        auto val = [&] { return i + 1 < argc ? argv[++i] : "0"; };
        if (a == "--rate") o.rate = static_cast<uint32_t>(std::atoi(val()));
        else if (a == "--seconds") o.seconds = std::atof(val());
        else if (a == "--freq") o.freq = std::atof(val());
        else if (a == "--db") o.db = std::atof(val());
        else if (a == "--wake") o.wake = static_cast<uint32_t>(std::atoi(val()));
        else if (a == "--queue") o.queue = static_cast<uint32_t>(std::atoi(val()));
        else if (a == "--mono") o.mono = true;
    }
    return o;
}

// ---------------------------------------------------------------------------------------------
// Descriptor commands (work with any driver bound)

void hexdump(const std::vector<uint8_t>& data) {
    for (size_t i = 0; i < data.size(); i += 16) {
        std::printf("  %04zx:", i);
        for (size_t j = i; j < i + 16 && j < data.size(); ++j) std::printf(" %02x", data[j]);
        std::printf("\n");
    }
}

int printModel(const std::vector<uint8_t>& config) {
    std::string err;
    auto model = parseConfiguration(config, &err);
    if (!model) {
        std::fprintf(stderr, "parse error: %s\n", err.c_str());
        return 1;
    }
    std::printf("%s", describe(*model).c_str());
    return 0;
}

int cmdDescriptors(int argc, char** argv) {
    const char* savePath = nullptr;
    for (int i = 2; i < argc; ++i)
        if (std::string_view(argv[i]) == "--save" && i + 1 < argc) savePath = argv[++i];

    std::string err;
    auto info = readDeviceViaHub(kUmc22Vid, kUmc22Pid, &err);
    if (!info) {
        std::fprintf(stderr, "UMC22 not readable: %s\n", err.c_str());
        return 1;
    }
    static const char* speeds[] = {"low", "full", "high", "super"};
    const auto& dd = info->deviceDescriptor;
    std::printf("Device     %ls\n", info->instanceId.c_str());
    std::printf("Strings    '%ls' / '%ls' / serial '%ls'\n", info->manufacturer.c_str(), info->product.c_str(),
                info->serial.c_str());
    std::printf("Bound to   %ls\n", info->boundService.empty() ? L"(none)" : info->boundService.c_str());
    std::printf("Hub port   %u, %s speed\n", info->port, info->speed < 4 ? speeds[info->speed] : "?");
    if (dd.size() >= 18)
        std::printf("USB %x.%02x  VID %02x%02x PID %02x%02x  bcdDevice %x.%02x  EP0 %u bytes\n\n", dd[3], dd[2], dd[9],
                    dd[8], dd[11], dd[10], dd[13], dd[12], dd[7]);

    std::printf("Configuration descriptor (%zu bytes):\n", info->configDescriptor.size());
    hexdump(info->configDescriptor);
    std::printf("\n");

    if (savePath) {
        std::ofstream(savePath, std::ios::binary)
            .write(reinterpret_cast<const char*>(info->configDescriptor.data()),
                   static_cast<std::streamsize>(info->configDescriptor.size()));
        std::printf("saved to %s\n\n", savePath);
    }
    return printModel(info->configDescriptor);
}

int cmdParse(const char* path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) {
        std::fprintf(stderr, "cannot open %s\n", path);
        return 1;
    }
    std::vector<uint8_t> data((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    return printModel(data);
}

// ---------------------------------------------------------------------------------------------
// WinUSB commands (device must be in ASIO mode)

std::unique_ptr<WinUsbDevice> openDevice() {
    std::string err;
    auto dev = WinUsbDevice::open(&err);
    if (!dev) std::fprintf(stderr, "cannot open UMC22: %s\n", err.c_str());
    return dev;
}

double processCpuSeconds() {
    FILETIME c, e, k, u;
    GetProcessTimes(GetCurrentProcess(), &c, &e, &k, &u);
    auto t = [](FILETIME f) { return (static_cast<uint64_t>(f.dwHighDateTime) << 32 | f.dwLowDateTime) / 1e7; };
    return t(k) + t(u);
}

void printStats(const IsoEngine& eng, double seconds, double cpu) {
    const auto& st = eng.stats();
    std::printf("captured %llu frames (%.1f/s), played %llu frames (%.1f/s)\n",
                static_cast<unsigned long long>(st.capturedFrames.load()), st.capturedFrames.load() / seconds,
                static_cast<unsigned long long>(st.playedFrames.load()), st.playedFrames.load() / seconds);
    if (st.maxCaptureFrames.load())
        std::printf("capture packet sizes %u..%u frames\n", st.minCaptureFrames.load(), st.maxCaptureFrames.load());
    std::printf("wake-ups %.0f/s, packet errors %u, stream restarts %u, process CPU %.3f%% of one core\n",
                st.wakeups.load() / seconds, st.capturePacketErrors.load(), st.streamRestarts.load(),
                100.0 * cpu / seconds);
}

// Runs the engine for `seconds` (or until `done`) and prints statistics.
int runEngine(WinUsbDevice& dev, const IsoConfig& cfg, IsoCallback& cb, double seconds,
              const std::atomic<bool>* done = nullptr) {
    IsoEngine eng;
    std::string err;
    const double cpu0 = processCpuSeconds();
    const auto t0 = std::chrono::steady_clock::now();
    if (!eng.start(dev, cfg, cb, &err)) {
        std::fprintf(stderr, "start failed: %s\n", err.c_str());
        return 1;
    }
    std::printf("streaming %u Hz, wake every %u ms, playback queue %u frames\n", cfg.rate, cfg.wakeMs,
                eng.playbackQueueFrames());
    while (eng.running() && std::chrono::steady_clock::now() - t0 < std::chrono::duration<double>(seconds) &&
           !(done && done->load()))
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    const double elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    const bool lost = !eng.running();
    eng.stop();
    printStats(eng, elapsed, processCpuSeconds() - cpu0);
    if (lost) std::puts("device lost during streaming");
    return lost ? 1 : 0;
}

int cmdInfo() {
    auto dev = openDevice();
    if (!dev) return 1;
    std::printf("Opened %ls\n", dev->path().c_str());
    std::printf("Playback rates:");
    for (auto r : dev->model().rates(true)) std::printf(" %u", r);
    std::printf("\nCapture rates: ");
    for (auto r : dev->model().rates(false)) std::printf(" %u", r);
    std::printf("\nFeature unit %u\n", dev->featureUnitId());
    if (auto m = dev->mute()) std::printf("  mute: %s\n", *m ? "on" : "off");
    else std::printf("  mute: unreadable (error %u)\n", dev->lastError());
    for (uint8_t ch = 1; ch <= 2; ++ch) {
        auto v = dev->volume(ch);
        auto r = dev->volumeRange(ch);
        if (v && r)
            std::printf("  ch%u volume %.2f dB (range %.2f .. %.2f dB, step %.3f dB)\n", ch, *v / 256.0, r->min / 256.0,
                        r->max / 256.0, r->res / 256.0);
        else
            std::printf("  ch%u volume unreadable (error %u)\n", ch, dev->lastError());
    }
    return 0;
}

int cmdVolume(const char* arg) {
    auto dev = openDevice();
    if (!dev) return 1;
    const std::string_view a = arg;
    bool ok;
    if (a == "mute" || a == "unmute") {
        ok = dev->setMute(a == "mute");
    } else {
        const auto v = static_cast<int16_t>(std::lround(std::atof(arg) * 256.0));
        ok = dev->setVolume(1, v) && dev->setVolume(2, v);
    }
    if (!ok) std::fprintf(stderr, "failed (error %u)\n", dev->lastError());
    return ok ? 0 : 1;
}

struct ToneCallback : IsoCallback {
    double phase = 0, step, amp;
    explicit ToneCallback(const Options& o)
        : step(2 * kPi * o.freq / o.rate), amp(32767.0 * std::pow(10.0, o.db / 20.0)) {}
    void captured(const int16_t*, uint32_t) override {}
    void render(int16_t* out, uint32_t frames) override {
        for (uint32_t i = 0; i < frames; ++i) {
            out[2 * i] = out[2 * i + 1] = static_cast<int16_t>(std::lround(std::sin(phase) * amp));
            phase += step;
        }
        phase = std::fmod(phase, 2 * kPi);
    }
};

int cmdTone(const Options& o) {
    auto dev = openDevice();
    if (!dev) return 1;
    ToneCallback cb(o);
    IsoConfig cfg{o.rate, true, false, 2, o.wake, o.queue};
    std::printf("%.0f Hz tone at %.1f dBFS for %.1f s\n", o.freq, o.db, o.seconds);
    return runEngine(*dev, cfg, cb, o.seconds);
}

struct RecordCallback : IsoCallback {
    std::vector<int16_t> data;
    size_t limit;
    std::atomic<bool> full{false};
    explicit RecordCallback(size_t samples) : limit(samples) { data.reserve(samples); }
    void captured(const int16_t* in, uint32_t frames) override {
        const size_t n = std::min<size_t>(frames * channels, limit - data.size());
        data.insert(data.end(), in, in + n);
        if (data.size() >= limit) full = true;
    }
    void render(int16_t*, uint32_t) override {}
    uint8_t channels = 2;
};

void writeWav(const char* path, const std::vector<int16_t>& s, uint32_t rate, uint16_t ch) {
    std::ofstream f(path, std::ios::binary);
    auto u32 = [&](uint32_t v) { f.write(reinterpret_cast<const char*>(&v), 4); };
    auto u16 = [&](uint16_t v) { f.write(reinterpret_cast<const char*>(&v), 2); };
    const auto bytes = static_cast<uint32_t>(s.size() * 2);
    f.write("RIFF", 4);
    u32(36 + bytes);
    f.write("WAVEfmt ", 8);
    u32(16);
    u16(1);
    u16(ch);
    u32(rate);
    u32(rate * ch * 2);
    u16(static_cast<uint16_t>(ch * 2));
    u16(16);
    f.write("data", 4);
    u32(bytes);
    f.write(reinterpret_cast<const char*>(s.data()), bytes);
}

int cmdRecord(const char* path, const Options& o) {
    auto dev = openDevice();
    if (!dev) return 1;
    const uint8_t ch = o.mono ? 1 : 2;
    RecordCallback cb(static_cast<size_t>(o.seconds * o.rate) * ch);
    cb.channels = ch;
    IsoConfig cfg{o.rate, false, true, ch, o.wake, o.queue};
    const int rc = runEngine(*dev, cfg, cb, o.seconds + 2, &cb.full);
    writeWav(path, cb.data, o.rate, ch);
    int16_t peak = 0;
    for (auto v : cb.data) peak = std::max<int16_t>(peak, static_cast<int16_t>(std::min(32767, std::abs(v))));
    std::printf("wrote %s (%zu frames, peak %.1f dBFS)\n", path, cb.data.size() / ch,
                peak ? 20 * std::log10(peak / 32768.0) : -120.0);
    return rc;
}

int cmdClock(const Options& o) {
    auto dev = openDevice();
    if (!dev) return 1;
    struct Silent : IsoCallback {
        void captured(const int16_t*, uint32_t) override {}
        void render(int16_t* out, uint32_t frames) override { std::memset(out, 0, frames * 4); }
    } cb;
    IsoConfig cfg{o.rate, true, true, 2, o.wake, o.queue};
    std::printf("full duplex for %.0f s; capture/playback frame counts reveal clock drift\n", o.seconds);
    return runEngine(*dev, cfg, cb, o.seconds);
}

// Plays a click every 0.5 s and finds it in the capture stream (needs OUT L -> IN 1 cable).
struct LatencyCallback : IsoCallback {
    uint64_t playPos = 0, capPos = 0;
    uint64_t lastClick = UINT64_MAX;
    uint32_t period;
    std::vector<int64_t> results;
    bool armed = false;
    explicit LatencyCallback(uint32_t rate) : period(rate / 2) {}
    void render(int16_t* out, uint32_t frames) override {
        for (uint32_t i = 0; i < frames; ++i, ++playPos) {
            const bool click = playPos % period == period / 2;
            out[2 * i] = out[2 * i + 1] = click ? 24000 : 0;
            if (click) {
                lastClick = playPos;
                armed = true;
            }
        }
    }
    void captured(const int16_t* in, uint32_t frames) override {
        for (uint32_t i = 0; i < frames; ++i, ++capPos)
            if (armed && (std::abs(in[2 * i]) > 4000 || std::abs(in[2 * i + 1]) > 4000)) {
                results.push_back(static_cast<int64_t>(capPos) - static_cast<int64_t>(lastClick));
                armed = false;
            }
    }
};

int cmdLatency(const Options& o) {
    auto dev = openDevice();
    if (!dev) return 1;
    LatencyCallback cb(o.rate);
    IsoConfig cfg{o.rate, true, true, 2, o.wake, o.queue};
    std::puts("connect OUTPUT L to INPUT 1, set the input gain to about noon");
    const int rc = runEngine(*dev, cfg, cb, 5.2);
    if (cb.results.empty()) {
        std::puts("no clicks detected: check the loopback cable and gain");
        return 1;
    }
    int64_t lo = INT64_MAX, hi = INT64_MIN;
    for (auto r : cb.results) {
        lo = std::min(lo, r);
        hi = std::max(hi, r);
    }
    std::printf("engine round trip: %lld..%lld frames = %.2f..%.2f ms (%zu clicks)\n", static_cast<long long>(lo),
                static_cast<long long>(hi), lo * 1000.0 / o.rate, hi * 1000.0 / o.rate, cb.results.size());
    std::puts("(USB queue + device converters; a DAW adds 2x its ASIO buffer on top)");
    return rc;
}

int cmdService(int argc, char** argv) {
    std::string req;
    for (int i = 2; i < argc; ++i) req += (i > 2 ? " " : "") + std::string(argv[i]);
    wchar_t self[MAX_PATH];
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    umc22::ipc::PipeClient pipe;
    if (!pipe.connect(std::filesystem::path(self).parent_path())) {
        std::fputs("umc22svc not reachable\n", stderr);
        return 1;
    }
    const std::string resp = pipe.request(req);
    std::printf("%s\n", resp.c_str());
    return resp.rfind("ok", 0) == 0 ? 0 : 1;
}

// Reads the service's shared counters directly (works even if the control pipe is unresponsive).
int cmdShared() {
    HANDLE map = OpenFileMappingW(FILE_MAP_READ, FALSE, umc22::ipc::kSharedName);
    if (!map) {
        std::fputs("umc22svc is not running\n", stderr);
        return 1;
    }
    const auto* sh = static_cast<const umc22::ipc::SharedBlock*>(MapViewOfFile(map, FILE_MAP_READ, 0, 0, 0));
    static const char* states[] = {"idle", "running", "no-device", "error"};
    std::printf("state %s, %u Hz, block %u, blocks %u, xruns %u, usb errors %u, dsp load %.2f%%\n",
                states[std::min<uint32_t>(3, sh->state.load())], sh->sampleRate.load(), sh->blockFrames.load(),
                sh->blockCounter.load(), sh->engineXruns.load(), sh->usbErrors.load(), sh->dspLoad.load() * 100);
    std::printf("meters (peak dBFS):");
    for (uint32_t i = 0; i < 6; ++i) {
        const float pk = sh->meters[i].peak.load();
        std::printf(" %.1f", pk > 0 ? 20 * std::log10(pk) : -120.0);
    }
    std::printf("  heartbeat age %llu ms\n",
                static_cast<unsigned long long>(GetTickCount64() - sh->panelHeartbeatMs.load()));
    for (uint32_t i = 0; i < umc22::ipc::kMaxClients; ++i) {
        const auto& c = sh->clients[i];
        if (c.state.load()) std::printf("  slot %u: %ls pid %u state %u xruns %u\n", i, c.name, c.pid.load(),
                                        c.state.load(), c.xruns.load());
    }
    UnmapViewOfFile(sh);
    CloseHandle(map);
    return 0;
}

} // namespace

int main(int argc, char** argv) {
    if (argc < 2) return usage();
    const std::string_view cmd = argv[1];
    if (cmd == "descriptors") return cmdDescriptors(argc, argv);
    if (cmd == "parse" && argc >= 3) return cmdParse(argv[2]);
    if (cmd == "info") return cmdInfo();
    if (cmd == "volume" && argc >= 3) return cmdVolume(argv[2]);
    if (cmd == "tone") return cmdTone(parseOptions(argc, argv, 2));
    if (cmd == "record" && argc >= 3) return cmdRecord(argv[2], parseOptions(argc, argv, 3));
    if (cmd == "clock") return cmdClock(parseOptions(argc, argv, 2));
    if (cmd == "latency") return cmdLatency(parseOptions(argc, argv, 2));
    if (cmd == "svc" && argc >= 3) return cmdService(argc, argv);
    if (cmd == "shm") return cmdShared();
    return usage();
}
