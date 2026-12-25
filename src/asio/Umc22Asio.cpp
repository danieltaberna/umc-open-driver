// umc22_asio.dll: ASIO driver for the UMC22, a thin client of umc22svc.
//
// The ASIO buffers point straight into this client's slot in the service's shared memory, so the
// host reads inputs and writes outputs without any copy in this DLL. Per block the only work here
// is: wait for "go", call the host's bufferSwitch, signal "done".

#include "ipc/PipeClient.h"
#include "ipc/Shared.h"

#include <windows.h>
#include <avrt.h>
#include <olectl.h>
#include <shellapi.h>

#include "AsioInt.h"

#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <string>
#include <thread>
#include <vector>

namespace {

// {8A01559B-15CB-479B-9BC2-6E51F876D6E7}
constexpr CLSID kClsid = {0x8a01559b, 0x15cb, 0x479b, {0x9b, 0xc2, 0x6e, 0x51, 0xf8, 0x76, 0xd6, 0xe7}};
constexpr wchar_t kClsidString[] = L"{8A01559B-15CB-479B-9BC2-6E51F876D6E7}";
constexpr wchar_t kDriverName[] = L"UMC22 (umc22 engine)";
constexpr char kDriverNameA[] = "UMC22 (umc22 engine)";
constexpr long kVersion = 1;

HMODULE g_module = nullptr;
std::atomic<long> g_objects{0};
std::atomic<long> g_locks{0};

std::filesystem::path moduleDir() {
    wchar_t buf[MAX_PATH];
    GetModuleFileNameW(g_module, buf, MAX_PATH);
    return std::filesystem::path(buf).parent_path();
}

std::string hostName() {
    char buf[MAX_PATH];
    GetModuleFileNameA(nullptr, buf, MAX_PATH);
    return std::filesystem::path(buf).stem().string();
}

void toAsioSamples(uint64_t v, ASIOSamples* s) {
    s->hi = static_cast<unsigned long>(v >> 32);
    s->lo = static_cast<unsigned long>(v & 0xFFFFFFFF);
}
void toAsioTimeStamp(uint64_t v, ASIOTimeStamp* s) {
    s->hi = static_cast<unsigned long>(v >> 32);
    s->lo = static_cast<unsigned long>(v & 0xFFFFFFFF);
}

// Inputs 1/2 and 5/6 swap with the engine's daw.raw setting (read once in init): the names say
// which pair carries the channel strip ("FX") and which is dry.
const char* const kInputNamesDry[umc22::ipc::kInputs] = {"In 1", "In 2", "Loopback L", "Loopback R", "In 1 FX", "In 2 FX"};
const char* const kInputNamesFx[umc22::ipc::kInputs] = {"In 1 FX", "In 2 FX", "Loopback L", "Loopback R", "In 1 raw", "In 2 raw"};
const char* const kOutputNames[umc22::ipc::kOutputs] = {"Out L", "Out R"};

class Umc22Asio final : public IASIO {
public:
    Umc22Asio() { ++g_objects; }
    ~Umc22Asio() {
        stopThread();
        if (slot_ != UINT32_MAX) pipe_.request("bye " + std::to_string(slot_));
        if (go_) CloseHandle(go_);
        if (done_) CloseHandle(done_);
        if (shared_) UnmapViewOfFile(shared_);
        if (mapping_) CloseHandle(mapping_);
        --g_objects;
    }

    // IUnknown. ASIO hosts pass the CLSID as the IID.
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** out) override {
        if (!out) return E_POINTER;
        if (riid == IID_IUnknown || riid == kClsid) {
            *out = static_cast<IASIO*>(this);
            AddRef();
            return S_OK;
        }
        *out = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++refs_; }
    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG r = --refs_;
        if (r == 0) delete this;
        return r;
    }

    ASIOBool init(void*) override {
        if (!pipe_.connect(moduleDir())) return fail("umc22svc is not running and could not be started");
        const std::string hello = pipe_.request("hello2 " + std::to_string(GetCurrentProcessId()) + " " + hostName());
        if (hello.rfind("ok", 0) != 0) return fail(hello);
        slot_ = umc22::ipc::responseValue(hello, "slot");

        mapping_ = OpenFileMappingW(FILE_MAP_ALL_ACCESS, FALSE, umc22::ipc::kSharedName);
        if (mapping_)
            shared_ = static_cast<umc22::ipc::SharedBlock*>(
                MapViewOfFile(mapping_, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(umc22::ipc::SharedBlock)));
        if (!shared_ || shared_->magic != umc22::ipc::kMagic || shared_->version != umc22::ipc::kVersion)
            return fail("umc22svc version mismatch");
        wchar_t name[64];
        std::swprintf(name, 64, umc22::ipc::kGoEventFmt, slot_);
        go_ = OpenEventW(SYNCHRONIZE | EVENT_MODIFY_STATE, FALSE, name);
        std::swprintf(name, 64, umc22::ipc::kDoneEventFmt, slot_);
        done_ = OpenEventW(SYNCHRONIZE | EVENT_MODIFY_STATE, FALSE, name);
        if (!go_ || !done_) return fail("cannot open engine events");

        if (shared_->state == static_cast<uint32_t>(umc22::ipc::EngineState::NoDevice))
            return fail("UMC22 not connected, or it is in Windows mode (use the tray menu to switch to ASIO mode)");
        // Start from whatever the engine runs at (another DAW) or the user's preferred settings.
        rate_ = engineBusyByOthers() ? shared_->sampleRate.load() : getParam("engine.rate", 48000);
        if (rate_ == 0) rate_ = 48000;
        dawRaw_ = getParam("daw.raw", 1) != 0;
        // Offer only what the user wants to record: the two inputs, plus (if switched on) the
        // loopback pair and the other version of the inputs. Each extra pair multiplies the mono and
        // stereo choices a DAW lists. ASIO channel k is shared input inMap_[k] (zero copy either way).
        inMap_ = {0, 1};
        if (getParam("loopback.on", 0) != 0) inMap_.insert(inMap_.end(), {2, 3});
        if (getParam("daw.both", 0) != 0) inMap_.insert(inMap_.end(), {4, 5});
        return ASIOTrue;
    }

    void getDriverName(char* name) override { strcpy_s(name, 32, kDriverNameA); } // ASIO: 32-byte buffer
    AsioInt getDriverVersion() override { return kVersion; }
    void getErrorMessage(char* s) override { strncpy_s(s, 124, error_.c_str(), _TRUNCATE); }

    ASIOError start() override {
        if (!buffersCreated_) return ASE_InvalidMode;
        if (running_) return ASE_OK;
        // Output halves start silent so the first block never plays stale memory.
        auto& c = slot();
        for (auto& half : c.out)
            for (auto& ch : half) std::memset(ch, 0, block_ * sizeof(float));
        const std::string r = pipe_.request("start " + std::to_string(slot_) + " " + std::to_string(static_cast<unsigned>(rate_)) +
                                            " " + std::to_string(block_));
        if (r.rfind("ok", 0) != 0) {
            fail(r);
            return ASE_HWMalfunction;
        }
        inLatency_ = umc22::ipc::responseValue(r, "inlat");
        outLatency_ = umc22::ipc::responseValue(r, "outlat");
        running_ = true;
        resetSent_ = false;
        bufferChange_ = shared_->bufferChange.load();
        thread_ = std::thread([this] { run(); });
        return ASE_OK;
    }

    ASIOError stop() override {
        if (!running_) return ASE_OK;
        // Tell the service first so it stops waiting for this client, then end the thread.
        pipe_.request("stop " + std::to_string(slot_));
        stopThread();
        return ASE_OK;
    }

    ASIOError getChannels(AsioInt* in, AsioInt* out) override {
        *in = static_cast<long>(inMap_.size());
        *out = umc22::ipc::kOutputs;
        return ASE_OK;
    }

    ASIOError getLatencies(AsioInt* in, AsioInt* out) override {
        // Before start() the service has not computed them; estimate from the buffer size.
        const long block = buffersCreated_ ? static_cast<long>(block_) : preferredBlock();
        *in = inLatency_ ? static_cast<long>(inLatency_) : block + static_cast<long>(rate_ / 500) + 20;
        *out = outLatency_ ? static_cast<long>(outLatency_) : block + static_cast<long>(rate_ / 250) + 20;
        return ASE_OK;
    }

    ASIOError getBufferSize(AsioInt* minSize, AsioInt* maxSize, AsioInt* preferred, AsioInt* granularity) override {
        if (engineBusyByOthers()) {
            // Another DAW drives the clock: offer only its buffer size so both stay in sync.
            *minSize = *maxSize = *preferred = static_cast<long>(shared_->blockFrames.load());
            *granularity = 0;
            return ASE_OK;
        }
        *minSize = 32;
        *maxSize = static_cast<long>(umc22::ipc::kMaxBlock);
        *preferred = preferredBlock();
        *granularity = -1; // powers of two
        return ASE_OK;
    }

    ASIOError canSampleRate(ASIOSampleRate rate) override {
        const auto r = static_cast<uint32_t>(rate);
        if (r != 32000 && r != 44100 && r != 48000) return ASE_NoClock;
        if (engineBusyByOthers() && r != shared_->sampleRate.load()) return ASE_NoClock;
        return ASE_OK;
    }

    ASIOError getSampleRate(ASIOSampleRate* rate) override {
        *rate = rate_;
        return ASE_OK;
    }

    ASIOError setSampleRate(ASIOSampleRate rate) override {
        if (rate == 0) return ASE_OK; // "external clock" request: we are always internal
        if (canSampleRate(rate) != ASE_OK) return ASE_NoClock;
        if (rate == rate_) return ASE_OK;
        rate_ = rate;
        pipe_.request("set engine.rate " + std::to_string(static_cast<unsigned>(rate)));
        if (running_) {
            // Restart the stream at the new rate and tell the host its timing changed.
            stop();
            start();
            if (callbacks_ && callbacks_->sampleRateDidChange) callbacks_->sampleRateDidChange(rate_);
        }
        return ASE_OK;
    }

    ASIOError getClockSources(ASIOClockSource* clocks, AsioInt* count) override {
        if (*count < 1) return ASE_InvalidParameter;
        clocks[0].index = 0;
        clocks[0].associatedChannel = -1;
        clocks[0].associatedGroup = -1;
        clocks[0].isCurrentSource = ASIOTrue;
        strcpy_s(clocks[0].name, sizeof clocks[0].name, "Internal (USB)");
        *count = 1;
        return ASE_OK;
    }
    ASIOError setClockSource(AsioInt reference) override { return reference == 0 ? ASE_OK : ASE_InvalidParameter; }

    ASIOError getSamplePosition(ASIOSamples* pos, ASIOTimeStamp* stamp) override {
        if (!shared_) return ASE_NotPresent;
        toAsioSamples(shared_->samplePosition.load(std::memory_order_acquire), pos);
        toAsioTimeStamp(shared_->systemTimeNs.load(std::memory_order_acquire), stamp);
        return ASE_OK;
    }

    ASIOError getChannelInfo(ASIOChannelInfo* info) override {
        const bool in = info->isInput == ASIOTrue;
        const long limit = in ? static_cast<long>(inMap_.size()) : umc22::ipc::kOutputs;
        if (info->channel < 0 || info->channel >= limit) return ASE_InvalidParameter;
        info->isActive = (in ? inActive_ : outActive_) & (1u << info->channel) ? ASIOTrue : ASIOFalse;
        info->channelGroup = 0;
        info->type = ASIOSTFloat32LSB;
        std::snprintf(info->name, sizeof info->name, "UMC22 %s",
                      in ? (dawRaw_ ? kInputNamesDry : kInputNamesFx)[inMap_[info->channel]] : kOutputNames[info->channel]);
        return ASE_OK;
    }

    ASIOError createBuffers(ASIOBufferInfo* infos, AsioInt count, AsioInt size, ASIOCallbacks* callbacks) override {
        if (buffersCreated_) disposeBuffers();
        if (size < 16 || size > static_cast<long>(umc22::ipc::kMaxBlock) || !callbacks) return ASE_InvalidMode;
        if (engineBusyByOthers() && static_cast<uint32_t>(size) != shared_->blockFrames.load()) return ASE_InvalidMode;
        auto& c = slot();
        inActive_ = outActive_ = 0;
        for (long i = 0; i < count; ++i) {
            auto& b = infos[i];
            const bool in = b.isInput == ASIOTrue;
            if (b.channelNum < 0 || b.channelNum >= (in ? static_cast<long>(inMap_.size()) : long(umc22::ipc::kOutputs)))
                return ASE_InvalidParameter;
            for (int half = 0; half < 2; ++half)
                b.buffers[half] = in ? static_cast<void*>(c.in[half][inMap_[b.channelNum]]) : static_cast<void*>(c.out[half][b.channelNum]);
            (in ? inActive_ : outActive_) |= 1u << b.channelNum;
        }
        block_ = static_cast<uint32_t>(size);
        callbacks_ = callbacks;
        timeInfo_ = callbacks->asioMessage &&
                    callbacks->asioMessage(kAsioSelectorSupported, kAsioSupportsTimeInfo, nullptr, nullptr) == 1;
        buffersCreated_ = true;
        pipe_.request("set engine.block " + std::to_string(block_));
        return ASE_OK;
    }

    ASIOError disposeBuffers() override {
        stop();
        buffersCreated_ = false;
        callbacks_ = nullptr;
        return ASE_OK;
    }

    ASIOError controlPanel() override {
        // Already open: bring it to the front (the host is in the foreground, so it may do that).
        if (HWND w = FindWindowW(nullptr, L"UMC22 Control")) {
            if (IsIconic(w)) ShowWindow(w, SW_RESTORE);
            SetForegroundWindow(w);
            return ASE_OK;
        }
        // The panel is published next to the DLL or in its panel\ subfolder.
        const auto dir = moduleDir();
        for (const auto& panel : {dir / L"Umc22Panel.exe", dir / L"panel" / L"Umc22Panel.exe"}) {
            if (!std::filesystem::exists(panel)) continue;
            const auto r = reinterpret_cast<INT_PTR>(
                ShellExecuteW(nullptr, L"open", panel.c_str(), nullptr, panel.parent_path().c_str(), SW_SHOWNORMAL));
            return r > 32 ? ASE_OK : ASE_NotPresent;
        }
        return ASE_NotPresent;
    }

    ASIOError future(AsioInt selector, void*) override {
        switch (selector) {
        case kAsioCanTimeInfo:
        case kAsioCanReportOverload:
            return ASE_SUCCESS;
        default:
            return ASE_NotPresent;
        }
    }

    ASIOError outputReady() override { return ASE_NotPresent; }

private:
    ASIOBool fail(const std::string& msg) {
        error_ = msg.rfind("err ", 0) == 0 ? msg.substr(4) : msg;
        return ASIOFalse;
    }

    umc22::ipc::ClientSlot& slot() { return shared_->clients[slot_]; }

    bool engineBusyByOthers() const {
        if (!shared_ || shared_->state != static_cast<uint32_t>(umc22::ipc::EngineState::Running)) return false;
        if (shared_->pendingBlock.load() != 0) return false; // a buffer change: every DAW re-opens at the new size
        for (uint32_t s = 0; s < umc22::ipc::kMaxClients; ++s)
            if (s != slot_ && shared_->clients[s].state == static_cast<uint32_t>(umc22::ipc::SlotState::Running))
                return true;
        return false;
    }

    uint32_t getParam(const char* id, uint32_t fallback) {
        const std::string r = pipe_.request(std::string("get ") + id);
        return r.rfind("ok ", 0) == 0 ? static_cast<uint32_t>(std::stod(r.substr(3))) : fallback;
    }

    long preferredBlock() {
        // Not cached: the user can change it from the panel while the host is open.
        if (shared_ && shared_->pendingBlock.load() != 0) return static_cast<long>(shared_->pendingBlock.load());
        return static_cast<long>(getParam("engine.block", 256));
    }

    void stopThread() {
        if (!thread_.joinable()) return;
        running_ = false;
        SetEvent(go_); // wake the thread so it sees running_ == false
        thread_.join();
    }

    void run() {
        DWORD task = 0;
        HANDLE mmcss = AvSetMmThreadCharacteristicsW(L"Pro Audio", &task);
        // The DAW renders its whole mix on this thread (bufferSwitch): give it the priority ASIO hosts
        // expect from a driver's callback thread, above ordinary Pro Audio work.
        if (mmcss) AvSetMmThreadPriority(mmcss, AVRT_PRIORITY_HIGH);
        auto& c = slot();
        ASIOTime time{};
        while (running_) {
            // The user picked a new buffer size in the panel: the host must re-open the driver.
            if (const uint32_t change = shared_->bufferChange.load(std::memory_order_relaxed); change != bufferChange_) {
                bufferChange_ = change;
                if (!resetSent_ && callbacks_ && callbacks_->asioMessage) {
                    resetSent_ = true;
                    callbacks_->asioMessage(kAsioResetRequest, 0, nullptr, nullptr);
                }
            }
            if (WaitForSingleObject(go_, 500) != WAIT_OBJECT_0) {
                // No block for 500 ms: device unplugged or the engine stopped under us.
                if (!resetSent_ && callbacks_ && callbacks_->asioMessage &&
                    shared_->state != static_cast<uint32_t>(umc22::ipc::EngineState::Running)) {
                    resetSent_ = true;
                    callbacks_->asioMessage(kAsioResetRequest, 0, nullptr, nullptr);
                }
                continue;
            }
            if (!running_) break;
            // After a service restart this instance's slot is released and can go to another app,
            // which then shares the slot's named events. Never take its blocks: hand the "go" back
            // and ask the host to re-open the driver (it gets a slot of its own). Without this, two
            // apps alternate on one slot and each hears only every other block.
            if (c.pid.load(std::memory_order_acquire) != GetCurrentProcessId()) {
                SetEvent(go_);
                if (!resetSent_ && callbacks_ && callbacks_->asioMessage) {
                    resetSent_ = true;
                    callbacks_->asioMessage(kAsioResetRequest, 0, nullptr, nullptr);
                }
                break;
            }
            const long idx = static_cast<long>(c.bufferIndex.load(std::memory_order_acquire));
            if (timeInfo_) {
                time.timeInfo.flags = kSystemTimeValid | kSamplePositionValid | kSampleRateValid;
                time.timeInfo.speed = 1.0;
                time.timeInfo.sampleRate = rate_;
                toAsioSamples(shared_->samplePosition.load(std::memory_order_acquire), &time.timeInfo.samplePosition);
                toAsioTimeStamp(shared_->systemTimeNs.load(std::memory_order_acquire), &time.timeInfo.systemTime);
                callbacks_->bufferSwitchTimeInfo(&time, idx, ASIOTrue);
            } else {
                callbacks_->bufferSwitch(idx, ASIOTrue);
            }
            SetEvent(done_);
        }
        if (mmcss) AvRevertMmThreadCharacteristics(mmcss);
    }

    std::atomic<ULONG> refs_{1};
    umc22::ipc::PipeClient pipe_;
    HANDLE mapping_ = nullptr;
    umc22::ipc::SharedBlock* shared_ = nullptr;
    HANDLE go_ = nullptr;
    HANDLE done_ = nullptr;
    uint32_t slot_ = UINT32_MAX;
    std::string error_ = "not initialised";
    ASIOSampleRate rate_ = 48000;
    uint32_t block_ = 256;
    uint32_t bufferChange_ = 0; // last shared bufferChange this client has acted on
    uint32_t inLatency_ = 0, outLatency_ = 0;
    uint32_t inActive_ = 0, outActive_ = 0;
    bool dawRaw_ = true;
    std::vector<int> inMap_ = {0, 1, 2, 3, 4, 5}; // ASIO input -> shared input (set in init)
    bool buffersCreated_ = false;
    bool timeInfo_ = false;
    std::atomic<bool> running_{false};
    bool resetSent_ = false;
    ASIOCallbacks* callbacks_ = nullptr;
    std::thread thread_;
};

class Factory final : public IClassFactory {
public:
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** out) override {
        if (riid == IID_IUnknown || riid == IID_IClassFactory) {
            *out = this;
            return S_OK;
        }
        *out = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return 2; }
    ULONG STDMETHODCALLTYPE Release() override { return 1; }
    HRESULT STDMETHODCALLTYPE CreateInstance(IUnknown* outer, REFIID riid, void** out) override {
        if (outer) return CLASS_E_NOAGGREGATION;
        auto* obj = new Umc22Asio();
        const HRESULT hr = obj->QueryInterface(riid, out);
        obj->Release();
        return hr;
    }
    HRESULT STDMETHODCALLTYPE LockServer(BOOL lock) override {
        lock ? ++g_locks : --g_locks;
        return S_OK;
    }
};

Factory g_factory;

LONG setString(HKEY root, const std::wstring& path, const wchar_t* name, const std::wstring& value) {
    HKEY key;
    LONG r = RegCreateKeyExW(root, path.c_str(), 0, nullptr, 0, KEY_WRITE, nullptr, &key, nullptr);
    if (r != ERROR_SUCCESS) return r;
    r = RegSetValueExW(key, name, 0, REG_SZ, reinterpret_cast<const BYTE*>(value.c_str()),
                       static_cast<DWORD>((value.size() + 1) * sizeof(wchar_t)));
    RegCloseKey(key);
    return r;
}

} // namespace

BOOL WINAPI DllMain(HINSTANCE inst, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        g_module = inst;
        DisableThreadLibraryCalls(inst);
    }
    return TRUE;
}

STDAPI DllGetClassObject(REFCLSID clsid, REFIID riid, void** out) {
    if (clsid != kClsid) return CLASS_E_CLASSNOTAVAILABLE;
    return g_factory.QueryInterface(riid, out);
}

STDAPI DllCanUnloadNow() { return g_objects == 0 && g_locks == 0 ? S_OK : S_FALSE; }

STDAPI DllRegisterServer() {
    wchar_t path[MAX_PATH];
    GetModuleFileNameW(g_module, path, MAX_PATH);
    const std::wstring clsidKey = std::wstring(L"CLSID\\") + kClsidString;
    if (setString(HKEY_CLASSES_ROOT, clsidKey, nullptr, kDriverName) ||
        setString(HKEY_CLASSES_ROOT, clsidKey + L"\\InprocServer32", nullptr, path) ||
        setString(HKEY_CLASSES_ROOT, clsidKey + L"\\InprocServer32", L"ThreadingModel", L"Apartment") ||
        setString(HKEY_LOCAL_MACHINE, L"SOFTWARE\\ASIO\\UMC22", L"CLSID", kClsidString) ||
        setString(HKEY_LOCAL_MACHINE, L"SOFTWARE\\ASIO\\UMC22", L"Description", kDriverName))
        return SELFREG_E_CLASS;
    return S_OK;
}

STDAPI DllUnregisterServer() {
    RegDeleteTreeW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\ASIO\\UMC22");
    RegDeleteTreeW(HKEY_CLASSES_ROOT, (std::wstring(L"CLSID\\") + kClsidString).c_str());
    return S_OK;
}
