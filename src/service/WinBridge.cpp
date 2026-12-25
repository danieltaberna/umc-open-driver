#include "service/WinBridge.h"

#include <audioclient.h>
#include <endpointvolume.h>
#include <avrt.h>
#include <mmdeviceapi.h>
#include <cstring>
#include <wrl/client.h>

#include <algorithm>
#include <cstdio>
#include <cwctype>

using Microsoft::WRL::ComPtr;

namespace {

// Undocumented but stable since Windows 7: the interface the Sound control panel uses to change
// the default device (also used by SoundSwitch, EarTrumpet and AudioDeviceCmdlets).
struct __declspec(uuid("f8679f50-850a-41cf-9c72-430f290290c8")) IPolicyConfig : IUnknown {
    virtual HRESULT STDMETHODCALLTYPE GetMixFormat(PCWSTR, WAVEFORMATEX**) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetDeviceFormat(PCWSTR, INT, WAVEFORMATEX**) = 0;
    virtual HRESULT STDMETHODCALLTYPE ResetDeviceFormat(PCWSTR) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetDeviceFormat(PCWSTR, WAVEFORMATEX*, WAVEFORMATEX*) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetProcessingPeriod(PCWSTR, INT, PINT64, PINT64) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetProcessingPeriod(PCWSTR, PINT64) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetShareMode(PCWSTR, void*) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetShareMode(PCWSTR, void*) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetPropertyValue(PCWSTR, const PROPERTYKEY&, PROPVARIANT*) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetPropertyValue(PCWSTR, const PROPERTYKEY&, PROPVARIANT*) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetDefaultEndpoint(PCWSTR, ERole) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetEndpointVisibility(PCWSTR, INT) = 0;
};
class __declspec(uuid("870af99c-171d-4f9e-af0d-e63df40c2bc9")) CPolicyConfigClient;

// PKEY_Device_FriendlyName, spelled out so no extra import library is needed.
constexpr PROPERTYKEY kFriendlyName = {{0xa45c254e, 0xdf1c, 0x4efd, {0x80, 0x20, 0x67, 0xd1, 0x46, 0xa8, 0x50, 0xe0}}, 14};

constexpr REFERENCE_TIME kCaptureBuffer = 1'000'000; // 100 ms
constexpr REFERENCE_TIME kRenderBuffer = 500'000;    // 50 ms
constexpr double kRenderFill = 0.020;                // keep 20 ms queued in render streams
constexpr double kRingSlack = 0.020;                 // ring fill target on top of one engine block
constexpr DWORD kRetryMs = 2000;
constexpr ULONGLONG kSessionCheckMs = 1000;           // how often the mixer entry is checked for a mute
constexpr uint32_t kRingFrames = 65536;

enum class Sample { F32, I16, I24, I32 };

struct Format {
    Sample sample = Sample::F32;
    uint32_t channels = 2, rate = 48000, blockAlign = 8;

    bool from(const WAVEFORMATEX* w) {
        channels = w->nChannels;
        rate = w->nSamplesPerSec;
        blockAlign = w->nBlockAlign;
        WORD tag = w->wFormatTag;
        if (tag == WAVE_FORMAT_EXTENSIBLE && w->cbSize >= 22)
            tag = static_cast<WORD>(reinterpret_cast<const WAVEFORMATEXTENSIBLE*>(w)->SubFormat.Data1);
        if (tag == WAVE_FORMAT_IEEE_FLOAT && w->wBitsPerSample == 32) sample = Sample::F32;
        else if (tag == WAVE_FORMAT_PCM && w->wBitsPerSample == 16) sample = Sample::I16;
        else if (tag == WAVE_FORMAT_PCM && w->wBitsPerSample == 24) sample = Sample::I24;
        else if (tag == WAVE_FORMAT_PCM && w->wBitsPerSample == 32) sample = Sample::I32;
        else return false;
        return channels >= 1;
    }

    float get(const BYTE* p) const {
        switch (sample) {
        case Sample::F32: { float v; memcpy(&v, p, 4); return v; }
        case Sample::I16: { int16_t v; memcpy(&v, p, 2); return v / 32768.0f; }
        case Sample::I24: return static_cast<float>((p[0] << 8 | p[1] << 16 | p[2] << 24) >> 8) / 8388608.0f;
        case Sample::I32: { int32_t v; memcpy(&v, p, 4); return static_cast<float>(v / 2147483648.0); }
        }
        return 0;
    }
    void put(BYTE* p, float v) const {
        v = std::clamp(v, -1.0f, 1.0f);
        switch (sample) {
        case Sample::F32: memcpy(p, &v, 4); break;
        case Sample::I16: { const auto s = static_cast<int16_t>(v * 32767.0f); memcpy(p, &s, 2); break; }
        case Sample::I24: { const auto s = static_cast<int32_t>(v * 8388607.0f); p[0] = BYTE(s); p[1] = BYTE(s >> 8); p[2] = BYTE(s >> 16); break; }
        case Sample::I32: { const auto s = static_cast<int32_t>(v * 2147483647.0); memcpy(p, &s, 4); break; }
        }
    }
    uint32_t bytesPerSample() const { return blockAlign / channels; }

    // Device frames -> interleaved stereo float (first two channels; mono is doubled).
    void toStereo(const BYTE* src, float* dst, uint32_t frames) const {
        const uint32_t bps = bytesPerSample();
        for (uint32_t i = 0; i < frames; ++i, src += blockAlign) {
            dst[2 * i] = get(src);
            dst[2 * i + 1] = channels > 1 ? get(src + bps) : dst[2 * i];
        }
    }
    // Interleaved stereo float -> device frames (extra channels silent).
    void fromStereo(const float* src, BYTE* dst, uint32_t frames) const {
        const uint32_t bps = bytesPerSample();
        memset(dst, 0, static_cast<size_t>(frames) * blockAlign);
        for (uint32_t i = 0; i < frames; ++i, dst += blockAlign) {
            if (channels == 1) {
                put(dst, 0.5f * (src[2 * i] + src[2 * i + 1]));
            } else {
                put(dst, src[2 * i]);
                put(dst + bps, src[2 * i + 1]);
            }
        }
    }
};

std::string narrow(const std::wstring& w) {
    if (w.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    std::string s(n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()), s.data(), n, nullptr, nullptr);
    return s;
}

std::string jsonString(const std::string& s) {
    std::string o = "\"";
    for (char c : s) {
        if (c == '"' || c == '\\') o += '\\';
        if (static_cast<unsigned char>(c) >= 0x20) o += c;
    }
    return o + "\"";
}

std::wstring lower(std::wstring s) {
    for (auto& c : s) c = static_cast<wchar_t>(std::towlower(c));
    return s;
}

bool contains(const std::wstring& haystack, const wchar_t* needle) { return lower(haystack).find(lower(needle)) != std::wstring::npos; }

bool looksVirtual(const std::wstring& name) {
    for (const wchar_t* k : {L"cable", L"voicemeeter", L"vb-audio", L"virtual", L"steam streaming"})
        if (contains(name, k)) return true;
    return false;
}

// Automatic choices. Playback: Windows' default output if it is a virtual device, else the first
// known virtual sink. Record: a VB-CABLE input that is not the playback source (feedback).
// A VB-CABLE shows up as several outputs ("CABLE Input" and "CABLE In 16ch") that all feed the one
// "CABLE Output": they share the bracketed driver name. Sending the mic into one of them while
// Windows plays into another would put desktop audio into the mic.
bool sameCable(const umc22::service::AudioEndpoint& a, const umc22::service::AudioEndpoint& b) {
    if (a.id == b.id) return true;
    auto suffix = [](const std::wstring& n) {
        const auto open = n.rfind(L" (");
        return open == std::wstring::npos ? std::wstring() : n.substr(open);
    };
    return lower(a.name).rfind(L"cable", 0) == 0 && lower(b.name).rfind(L"cable", 0) == 0 &&
           !suffix(a.name).empty() && suffix(a.name) == suffix(b.name);
}

const umc22::service::AudioEndpoint* findEndpoint(const std::vector<umc22::service::AudioEndpoint>& eps,
                                                  const std::wstring& id) {
    for (const auto& e : eps)
        if (e.id == id) return &e;
    return nullptr;
}

// win.via = builtin: Windows plays into the PC's own output (Windows' default if it is one, else
// speakers before anything else) and the engine captures it there, so the one VB-CABLE is free for
// the mic. Whatever is plugged into that output hears it too.
std::wstring pickBuiltin(const std::vector<umc22::service::AudioEndpoint>& eps) {
    for (const auto& e : eps)
        if (e.isDefault && !looksVirtual(e.name)) return e.id;
    for (const wchar_t* k : {L"Speakers", L"Realtek", L"Headphones"})
        for (const auto& e : eps)
            if (!looksVirtual(e.name) && contains(e.name, k)) return e.id;
    for (const auto& e : eps)
        if (!looksVirtual(e.name)) return e.id;
    return {};
}

std::wstring autoPick(const std::vector<umc22::service::AudioEndpoint>& eps, bool play, const std::wstring& avoidId,
                      bool builtin) {
    if (play && builtin) return pickBuiltin(eps);
    const auto* avoidEp = findEndpoint(eps, avoidId);
    auto clash = [&](const umc22::service::AudioEndpoint& e) { return avoidEp && sameCable(e, *avoidEp); };
    if (play)
        for (const auto& e : eps)
            if (e.isDefault && looksVirtual(e.name)) return e.id;
    const std::initializer_list<const wchar_t*> playOrder = {L"Voicemeeter Input", L"Voicemeeter AUX Input", L"Steam Streaming Speakers", L"CABLE Input", L"CABLE"};
    const std::initializer_list<const wchar_t*> recOrder = {L"CABLE-B Input", L"CABLE-A Input", L"CABLE Input", L"CABLE"};
    for (const wchar_t* k : play ? playOrder : recOrder)
        for (const auto& e : eps)
            if (!clash(e) && contains(e.name, k)) return e.id;
    if (play)
        for (const auto& e : eps)
            if (!clash(e) && looksVirtual(e.name)) return e.id;
    return {};
}

ComPtr<IMMDeviceEnumerator> enumerator() {
    ComPtr<IMMDeviceEnumerator> e;
    CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&e));
    return e;
}

std::string hr(const char* what, HRESULT h) {
    char buf[96];
    std::snprintf(buf, sizeof buf, "%s failed (0x%08lx)", what, static_cast<unsigned long>(h));
    return buf;
}

} // namespace

namespace umc22::service {

// WASAPI objects of the bridge thread.
struct WinBridge::Streams {
    struct Dir {
        bool open = false;
        std::wstring id;
        Format fmt;
        ComPtr<IAudioClient> client;          // loopback capture (play) or render (rec)
        ComPtr<IAudioCaptureClient> capture;
        ComPtr<IAudioRenderClient> render;
        ComPtr<IAudioClient> keepClient;      // play: silent render that keeps loopback ticking
        ComPtr<IAudioRenderClient> keepRender;
        UINT32 bufferFrames = 0, keepFrames = 0;
        std::vector<float> tmp;
        ULONGLONG retryAt = 0;
        ComPtr<IAudioEndpointVolume> volume; // play from a real output: we muted it, so restore it
        bool mutedByUs = false;
        ComPtr<ISimpleAudioVolume> session; // our own entry in Windows' volume mixer

        // Windows remembers a mute in its volume mixer per app and device, and applies it to loopback
        // capture too: with "umc22svc" muted there, everything looked healthy but computer sound and
        // the mic were silent, whatever was restarted (found 2026-12-23). Nothing is heard from this
        // entry itself, and the panel has its own mutes, so undo it. True = it was silenced.
        bool unmuteSession() {
            if (!session) return false;
            BOOL muted = FALSE;
            float level = 1.0f;
            const bool isMuted = SUCCEEDED(session->GetMute(&muted)) && muted;
            const bool isZero = SUCCEEDED(session->GetMasterVolume(&level)) && level < 0.001f;
            bool restored = false;
            if (isMuted) restored |= SUCCEEDED(session->SetMute(FALSE, nullptr));
            if (isZero) restored |= SUCCEEDED(session->SetMasterVolume(1.0f, nullptr));
            return restored;
        }

        void close() {
            if (mutedByUs && volume) volume->SetMute(FALSE, nullptr);
            mutedByUs = false;
            volume.Reset();
            session.Reset();
            if (client) client->Stop();
            if (keepClient) keepClient->Stop();
            capture.Reset();
            render.Reset();
            client.Reset();
            keepRender.Reset();
            keepClient.Reset();
            open = false;
            id.clear();
        }
    } dir[2]; // [0] = play, [1] = rec
};

WinBridge::WinBridge(const dsp::Params& params) : params_(params) {
    stop_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    wake_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
}

WinBridge::~WinBridge() {
    stop();
    CloseHandle(stop_);
    CloseHandle(wake_);
}

std::vector<AudioEndpoint> WinBridge::listRender() {
    std::vector<AudioEndpoint> out;
    auto en = enumerator();
    if (!en) return out;
    std::wstring def;
    ComPtr<IMMDevice> d;
    if (SUCCEEDED(en->GetDefaultAudioEndpoint(eRender, eConsole, &d))) {
        LPWSTR id = nullptr;
        if (SUCCEEDED(d->GetId(&id))) def = id;
        CoTaskMemFree(id);
    }
    ComPtr<IMMDeviceCollection> col;
    if (FAILED(en->EnumAudioEndpoints(eRender, DEVICE_STATE_ACTIVE, &col))) return out;
    UINT n = 0;
    col->GetCount(&n);
    for (UINT i = 0; i < n; ++i) {
        ComPtr<IMMDevice> dev;
        if (FAILED(col->Item(i, &dev))) continue;
        AudioEndpoint e;
        LPWSTR id = nullptr;
        if (FAILED(dev->GetId(&id))) continue;
        e.id = id;
        CoTaskMemFree(id);
        ComPtr<IPropertyStore> props;
        if (SUCCEEDED(dev->OpenPropertyStore(STGM_READ, &props))) {
            PROPVARIANT v;
            PropVariantInit(&v);
            if (SUCCEEDED(props->GetValue(kFriendlyName, &v)) && v.vt == VT_LPWSTR) e.name = v.pwszVal;
            PropVariantClear(&v);
        }
        e.isDefault = e.id == def;
        out.push_back(std::move(e));
    }
    return out;
}

bool WinBridge::setDefaultRender(const std::wstring& id) {
    ComPtr<IPolicyConfig> pc;
    if (FAILED(CoCreateInstance(__uuidof(CPolicyConfigClient), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&pc)))) return false;
    bool ok = true;
    for (ERole r : {eConsole, eMultimedia, eCommunications}) ok &= SUCCEEDED(pc->SetDefaultEndpoint(id.c_str(), r));
    return ok;
}

void WinBridge::setEndpoints(const std::wstring& play, const std::wstring& rec) {
    {
        std::lock_guard lock(mutex_);
        playId_ = play;
        recId_ = rec;
        ++configGen_;
    }
    poke();
}

std::wstring WinBridge::playEndpoint() const {
    std::lock_guard lock(mutex_);
    return playId_;
}

std::wstring WinBridge::recEndpoint() const {
    std::lock_guard lock(mutex_);
    return recId_;
}

void WinBridge::poke() { SetEvent(wake_); }

void WinBridge::start(uint32_t engineRate, uint32_t block) {
    stop();
    engineRate_ = engineRate;
    block_ = block;
    // Allocated on first use only: with Windows audio off the service stays at its small footprint.
    if (playRing_.space() < kRingFrames) {
        playRing_.reset(kRingFrames);
        recRing_.reset(kRingFrames);
    }
    playRing_.skip(playRing_.available());
    recRing_.skip(recRing_.available());
    enginePlayEpoch_ = UINT32_MAX;
    drops_[0] = drops_[1] = 0;
    ResetEvent(stop_);
    thread_ = std::thread([this] { run(); });
}

void WinBridge::stop() {
    if (!thread_.joinable()) return;
    SetEvent(stop_);
    thread_.join();
    playActive_ = false;
    recActive_ = false;
}

void WinBridge::setStatus(bool play, const DirStatus& s) {
    std::lock_guard lock(mutex_);
    auto& cur = status_[play ? 0 : 1];
    if (log && (cur.state != s.state || cur.id != s.id)) {
        static const char* names[] = {"off", "starting", "running", "no endpoint", "error"};
        char buf[400];
        std::snprintf(buf, sizeof buf, "windows %s: %s %s %s", play ? "playback" : "record",
                      names[static_cast<int>(s.state)], narrow(s.name).c_str(), s.error.c_str());
        log(buf);
    }
    cur = s;
}

std::string WinBridge::statusJson() const {
    std::lock_guard lock(mutex_);
    static const char* names[] = {"off", "starting", "running", "no-endpoint", "error"};
    std::string out = "{";
    for (int d = 0; d < 2; ++d) {
        const auto& s = status_[d];
        char buf[64];
        std::snprintf(buf, sizeof buf, "\"rate\":%u,\"drops\":%u,", s.rate, drops_[d].load());
        out += (d ? ",\"rec\":{" : "\"play\":{");
        out += "\"state\":" + jsonString(names[static_cast<int>(s.state)]) + "," + buf;
        out += "\"auto\":" + std::string((d ? recId_ : playId_).empty() ? "true" : "false") + ",";
        out += "\"id\":" + jsonString(narrow(s.id)) + ",\"name\":" + jsonString(narrow(s.name)) + ",";
        out += "\"error\":" + jsonString(s.error) + "}";
    }
    return out + "}";
}

// ---------------------------------------------------------------------------------------------
// Engine thread

bool WinBridge::pull(float* l, float* r, uint32_t n) {
    if (!playActive_.load(std::memory_order_acquire)) return false;
    const uint32_t epoch = playEpoch_.load(std::memory_order_acquire);
    if (epoch != enginePlayEpoch_) {
        enginePlayEpoch_ = epoch;
        const double rate = playRate_.load(std::memory_order_relaxed);
        playRing_.skip(playRing_.available());
        playRs_.reset(rate / engineRate_, static_cast<uint32_t>(rate * (static_cast<double>(block_) / engineRate_ + kRingSlack)));
    }
    n = std::min(n, ipc::kMaxBlock);
    const bool wasPrimed = playRs_.primed();
    playRs_.process(playRing_, scratch_, n);
    if (wasPrimed && !playRs_.primed()) drops_[0].fetch_add(1, std::memory_order_relaxed);
    for (uint32_t i = 0; i < n; ++i) {
        l[i] = scratch_[2 * i];
        r[i] = scratch_[2 * i + 1];
    }
    return true;
}

void WinBridge::push(const float* l, const float* r, uint32_t n) {
    if (!recActive_.load(std::memory_order_relaxed)) return;
    n = std::min(n, ipc::kMaxBlock);
    for (uint32_t i = 0; i < n; ++i) {
        scratch_[2 * i] = l[i];
        scratch_[2 * i + 1] = r[i];
    }
    recRing_.write(scratch_, n); // a stalled reader just drops input; it re-primes on its own
}

// ---------------------------------------------------------------------------------------------
// Bridge thread

void WinBridge::run() {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    DWORD task = 0;
    HANDLE mmcss = AvSetMmThreadCharacteristicsW(L"Audio", &task);
    HANDLE timer = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
    if (!timer) timer = CreateWaitableTimerW(nullptr, FALSE, nullptr);

    Streams st;
    dsp::DriftResampler recRs;
    uint32_t seenGen = UINT32_MAX;
    bool lastWant[2] = {false, false};
    bool lastBuiltin = false;
    bool recheck = true;

    auto fail = [&](int d, const std::wstring& id, const std::wstring& name, const std::string& err) {
        st.dir[d].close();
        st.dir[d].retryAt = GetTickCount64() + kRetryMs;
        (d == 0 ? playActive_ : recActive_) = false;
        DirStatus s;
        s.state = id.empty() ? State::NoEndpoint : State::Error;
        s.id = id;
        s.name = name;
        s.error = err;
        setStatus(d == 0, s);
    };

    auto checkSession = [&](int d) {
        if (st.dir[d].unmuteSession() && log)
            log(d == 0 ? "windows playback: umc22svc was muted in Windows' volume mixer, unmuted it"
                       : "windows record: umc22svc was muted in Windows' volume mixer, unmuted it");
    };

    auto openDir = [&](int d, const std::wstring& id, const std::wstring& name) {
        auto& x = st.dir[d];
        x.close();
        auto en = enumerator();
        ComPtr<IMMDevice> dev;
        HRESULT h = en ? en->GetDevice(id.c_str(), &dev) : E_FAIL;
        if (FAILED(h)) return fail(d, id, name, hr("open endpoint", h));
        h = dev->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, &x.client);
        if (FAILED(h)) return fail(d, id, name, hr("activate", h));
        WAVEFORMATEX* mix = nullptr;
        h = x.client->GetMixFormat(&mix);
        if (FAILED(h)) return fail(d, id, name, hr("mix format", h));
        const bool fmtOk = x.fmt.from(mix);
        if (!fmtOk) {
            CoTaskMemFree(mix);
            return fail(d, id, name, "unsupported mix format");
        }
        // Some drivers (seen with Realtek after its format or effects were changed) reject the very
        // mix format they report. Then let Windows convert: same format, AUTOCONVERTPCM.
        auto init = [&](IAudioClient* c, DWORD flags, REFERENCE_TIME buffer) {
            HRESULT r = c->Initialize(AUDCLNT_SHAREMODE_SHARED, flags, buffer, 0, mix, nullptr);
            if (r == AUDCLNT_E_UNSUPPORTED_FORMAT)
                r = c->Initialize(AUDCLNT_SHAREMODE_SHARED,
                                  flags | AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY,
                                  buffer, 0, mix, nullptr);
            return r;
        };
        const char* step = "initialize";
        if (d == 0) {
            step = "initialize capture";
            h = init(x.client.Get(), AUDCLNT_STREAMFLAGS_LOOPBACK, kCaptureBuffer);
            if (SUCCEEDED(h)) h = x.client->GetService(IID_PPV_ARGS(&x.capture));
            // Loopback delivers nothing while no app plays; a silent stream of our own keeps its
            // clock running, so the drift loop stays locked and sound starts without re-priming.
            if (SUCCEEDED(h)) {
                step = "initialize keep-alive";
                h = dev->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, &x.keepClient);
            }
            if (SUCCEEDED(h)) h = init(x.keepClient.Get(), 0, kRenderBuffer);
            if (SUCCEEDED(h)) h = x.keepClient->GetService(IID_PPV_ARGS(&x.keepRender));
            if (SUCCEEDED(h)) h = x.keepClient->GetBufferSize(&x.keepFrames);
            if (FAILED(h) && x.capture) {
                // The keep-alive is a convenience: some drivers refuse a render stream (seen with
                // Realtek laptop speakers, 0x88890008 even with AUTOCONVERTPCM). Capture without it;
                // the stream then re-syncs when sound starts after a silence.
                x.keepRender.Reset();
                x.keepClient.Reset();
                h = S_OK;
            }
        } else {
            h = init(x.client.Get(), 0, kRenderBuffer);
            if (SUCCEEDED(h)) h = x.client->GetService(IID_PPV_ARGS(&x.render));
        }
        CoTaskMemFree(mix);
        if (SUCCEEDED(h)) h = x.client->GetBufferSize(&x.bufferFrames);
        if (FAILED(h)) return fail(d, id, name, hr(step, h));
        x.tmp.assign(static_cast<size_t>(std::max<UINT32>(x.bufferFrames, 4096)) * 2, 0.0f);
        if (d == 0) {
            h = x.keepClient ? x.keepClient->Start() : S_OK;
            if (SUCCEEDED(h)) h = x.client->Start();
            if (FAILED(h)) return fail(d, id, name, hr("start", h));
            // A real output (the "built-in output" setup, e.g. laptop speakers) would also play the
            // sound out loud. Loopback is taken before the endpoint mute, so mute it while we capture
            // (only if it wasn't muted already, so close() restores exactly what the user had).
            if (!looksVirtual(name) &&
                SUCCEEDED(dev->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_ALL, nullptr, &x.volume))) {
                BOOL muted = FALSE;
                if (SUCCEEDED(x.volume->GetMute(&muted)) && !muted)
                    x.mutedByUs = SUCCEEDED(x.volume->SetMute(TRUE, nullptr));
            }
            playRate_ = x.fmt.rate;
            playEpoch_.fetch_add(1, std::memory_order_release);
            playActive_.store(true, std::memory_order_release);
        } else {
            recRing_.skip(recRing_.available());
            recRs.reset(static_cast<double>(engineRate_) / x.fmt.rate,
                        static_cast<uint32_t>(block_ + engineRate_ * kRingSlack));
            // Start with the buffer prefilled with silence (no underrun on the first period).
            BYTE* data = nullptr;
            const UINT32 pre = static_cast<UINT32>(x.fmt.rate * kRenderFill);
            if (SUCCEEDED(x.render->GetBuffer(pre, &data))) x.render->ReleaseBuffer(pre, AUDCLNT_BUFFERFLAGS_SILENT);
            h = x.client->Start();
            if (FAILED(h)) return fail(d, id, name, hr("start", h));
            recActive_.store(true, std::memory_order_release);
        }
        if (FAILED(x.client->GetService(IID_PPV_ARGS(&x.session))) && x.keepClient)
            x.keepClient->GetService(IID_PPV_ARGS(&x.session)); // same process and device: same mixer entry
        checkSession(d);
        x.open = true;
        x.id = id;
        x.retryAt = 0;
        DirStatus s;
        s.state = State::Running;
        s.id = id;
        s.name = name;
        s.rate = x.fmt.rate;
        setStatus(d == 0, s);
    };

    auto reconcile = [&] {
        const bool want[2] = {params_.on(dsp::P::WinOn), params_.on(dsp::P::WinRecOn)};
        const bool builtin = params_.on(dsp::P::WinVia);
        std::wstring cfg[2];
        uint32_t gen;
        {
            std::lock_guard lock(mutex_);
            cfg[0] = playId_;
            cfg[1] = recId_;
            gen = configGen_;
        }
        const ULONGLONG now = GetTickCount64();
        bool retryDue = false;
        for (int d = 0; d < 2; ++d) retryDue |= want[d] && !st.dir[d].open && now >= st.dir[d].retryAt;
        if (!recheck && gen == seenGen && want[0] == lastWant[0] && want[1] == lastWant[1] && builtin == lastBuiltin && !retryDue) return;
        recheck = false;
        seenGen = gen;
        lastBuiltin = builtin;
        lastWant[0] = want[0];
        lastWant[1] = want[1];

        std::vector<AudioEndpoint> eps;
        if (want[0] || want[1]) eps = listRender();
        auto nameOf = [&](const std::wstring& id) {
            for (const auto& e : eps)
                if (e.id == id) return e.name;
            return std::wstring();
        };
        std::wstring target[2];
        target[0] = want[0] ? (cfg[0].empty() ? autoPick(eps, true, {}, builtin) : cfg[0]) : std::wstring();
        target[1] = want[1] ? (cfg[1].empty() ? autoPick(eps, false, target[0], builtin) : cfg[1]) : std::wstring();

        for (int d = 0; d < 2; ++d) {
            auto& x = st.dir[d];
            if (!want[d]) {
                if (x.open || status_[d].state != State::Off) {
                    x.close();
                    (d == 0 ? playActive_ : recActive_) = false;
                    setStatus(d == 0, DirStatus{});
                }
                continue;
            }
            if (x.open && x.id == target[d]) continue;
            if (x.open) x.close();
            if (target[d].empty()) {
                fail(d, {}, {}, d == 0 ? (builtin ? "no built-in output device found" : "no virtual output device found")
                                       : builtin ? "needs VB-CABLE (free) for the mic"
                                                 : "needs a second cable (VB-CABLE A+B), or a different playback device");
                continue;
            }
            const auto* recEp = findEndpoint(eps, target[1]);
            const auto* playEp = findEndpoint(eps, target[0]);
            if (d == 1 && want[0] && recEp && playEp && sameCable(*recEp, *playEp)) {
                fail(d, target[1], nameOf(target[1]), "same cable as Windows playback (apps would hear your desktop audio)");
                continue;
            }
            if (nameOf(target[d]).empty()) {
                fail(d, target[d], {}, "device not present");
                continue;
            }
            openDir(d, target[d], nameOf(target[d]));
        }
    };

    auto servePlay = [&]() -> HRESULT {
        auto& x = st.dir[0];
        HRESULT h;
        for (;;) {
            UINT32 packet = 0;
            if (FAILED(h = x.capture->GetNextPacketSize(&packet))) return h;
            if (packet == 0) break;
            BYTE* data = nullptr;
            UINT32 frames = 0;
            DWORD flags = 0;
            if (FAILED(h = x.capture->GetBuffer(&data, &frames, &flags, nullptr, nullptr))) return h;
            if (frames * 2 > x.tmp.size()) x.tmp.resize(static_cast<size_t>(frames) * 2);
            if (flags & AUDCLNT_BUFFERFLAGS_SILENT) std::fill(x.tmp.begin(), x.tmp.begin() + frames * 2, 0.0f);
            else x.fmt.toStereo(data, x.tmp.data(), frames);
            playRing_.write(x.tmp.data(), frames);
            if (FAILED(h = x.capture->ReleaseBuffer(frames))) return h;
        }
        if (!x.keepClient) return S_OK; // capturing without a keep-alive stream
        UINT32 pad = 0;
        if (FAILED(h = x.keepClient->GetCurrentPadding(&pad))) return h;
        const UINT32 want = static_cast<UINT32>(x.fmt.rate * kRenderFill);
        if (pad < want) {
            const UINT32 n = std::min(want - pad, x.keepFrames - pad);
            BYTE* data = nullptr;
            if (FAILED(h = x.keepRender->GetBuffer(n, &data))) return h;
            if (FAILED(h = x.keepRender->ReleaseBuffer(n, AUDCLNT_BUFFERFLAGS_SILENT))) return h;
        }
        return S_OK;
    };

    auto serveRec = [&]() -> HRESULT {
        auto& x = st.dir[1];
        HRESULT h;
        UINT32 pad = 0;
        if (FAILED(h = x.client->GetCurrentPadding(&pad))) return h;
        const UINT32 want = static_cast<UINT32>(x.fmt.rate * kRenderFill);
        if (pad >= want) return S_OK;
        UINT32 n = std::min(want - pad, x.bufferFrames - pad);
        n = std::min<UINT32>(n, static_cast<UINT32>(x.tmp.size() / 2));
        BYTE* data = nullptr;
        if (FAILED(h = x.render->GetBuffer(n, &data))) return h;
        const bool wasPrimed = recRs.primed();
        recRs.process(recRing_, x.tmp.data(), n);
        if (wasPrimed && !recRs.primed()) drops_[1].fetch_add(1, std::memory_order_relaxed);
        x.fmt.fromStereo(x.tmp.data(), data, n);
        return x.render->ReleaseBuffer(n, 0);
    };

    ULONGLONG sessionCheckAt = 0;
    for (;;) {
        reconcile();
        const bool active = st.dir[0].open || st.dir[1].open;
        bool retrying = false;
        for (int d = 0; d < 2; ++d) retrying |= lastWant[d] && !st.dir[d].open;
        if (active) {
            LARGE_INTEGER due;
            due.QuadPart = -50'000; // 5 ms
            SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE);
        }
        HANDLE waits[3] = {stop_, wake_, timer};
        const DWORD r = WaitForMultipleObjects(active ? 3 : 2, waits, FALSE, retrying ? kRetryMs : INFINITE);
        if (r == WAIT_OBJECT_0) break;
        if (r == WAIT_OBJECT_0 + 1) recheck = true;
        const ULONGLONG now = GetTickCount64();
        const bool sessionCheck = now >= sessionCheckAt;
        if (sessionCheck) sessionCheckAt = now + kSessionCheckMs;
        for (int d = 0; d < 2; ++d) {
            if (!st.dir[d].open) continue;
            if (sessionCheck) checkSession(d);
            const HRESULT h = d == 0 ? servePlay() : serveRec();
            if (FAILED(h)) {
                // Device removed, format changed, or taken in exclusive mode: reopen shortly.
                const auto& s = status_[d];
                fail(d, s.id, s.name, hr("stream", h));
            }
        }
    }

    for (auto& x : st.dir) x.close();
    playActive_ = false;
    recActive_ = false;
    for (int d = 0; d < 2; ++d) setStatus(d == 0, DirStatus{});
    if (timer) CloseHandle(timer);
    if (mmcss) AvRevertMmThreadCharacteristics(mmcss);
    CoUninitialize();
}

} // namespace umc22::service
