#include "usb/UacDescriptors.h"

#include <algorithm>
#include <cstdio>

namespace umc22::usb {
namespace {

constexpr uint8_t kDtConfiguration = 0x02;
constexpr uint8_t kDtInterface = 0x04;
constexpr uint8_t kDtEndpoint = 0x05;
constexpr uint8_t kDtCsInterface = 0x24;
constexpr uint8_t kDtCsEndpoint = 0x25;

// Audio control interface subtypes.
constexpr uint8_t kAcHeader = 0x01;
constexpr uint8_t kAcInputTerminal = 0x02;
constexpr uint8_t kAcOutputTerminal = 0x03;
constexpr uint8_t kAcFeatureUnit = 0x06;

// Audio streaming interface subtypes.
constexpr uint8_t kAsGeneral = 0x01;
constexpr uint8_t kAsFormatType = 0x02;

uint16_t le16(const uint8_t* p) { return static_cast<uint16_t>(p[0] | (p[1] << 8)); }
uint32_t le24(const uint8_t* p) { return p[0] | (p[1] << 8) | (p[2] << 16); }

std::string fmt(const char* f, auto... args) {
    char buf[256];
    std::snprintf(buf, sizeof buf, f, args...);
    return buf;
}

const char* terminalTypeName(uint16_t t) {
    switch (t) {
    case 0x0101: return "USB streaming";
    case 0x0201: return "Microphone";
    case 0x0301: return "Speaker";
    case 0x0302: return "Headphones";
    case 0x0603: return "Line connector";
    case 0x0605: return "S/PDIF";
    default:
        switch (t & 0xFF00) {
        case 0x0200: return "Input";
        case 0x0300: return "Output";
        case 0x0600: return "External";
        default: return "Other";
        }
    }
}

const char* syncName(uint8_t s) {
    static const char* names[] = {"none", "async", "adaptive", "sync"};
    return names[s & 3];
}

std::string controlNames(uint16_t c) {
    static const char* names[] = {"mute", "volume", "bass", "mid", "treble", "geq",
                                  "agc", "delay", "bassboost", "loudness"};
    std::string out;
    for (int i = 0; i < 10; ++i)
        if (c & (1u << i)) {
            if (!out.empty()) out += ',';
            out += names[i];
        }
    return out.empty() ? "-" : out;
}

} // namespace

const EndpointInfo* AltSetting::dataEndpoint() const {
    for (const auto& ep : endpoints)
        if (ep.isIsochronous() && ep.maxPacket > 0 && ep.syncType() != 0) return &ep;
    for (const auto& ep : endpoints)
        if (ep.isIsochronous() && ep.maxPacket > 0) return &ep;
    return nullptr;
}

bool AltSetting::supportsRate(uint32_t hz) const {
    if (continuousRange) return rates.size() == 2 && hz >= rates[0] && hz <= rates[1];
    return std::find(rates.begin(), rates.end(), hz) != rates.end();
}

const AltSetting* DeviceModel::findStreaming(bool playback, uint8_t channels, uint32_t rateHz) const {
    const AltSetting* best = nullptr;
    for (const auto& alt : alts) {
        if (!alt.isStreaming() || alt.formatTag != 1) continue;
        if (rateHz && !alt.supportsRate(rateHz)) continue;
        const auto* ep = alt.dataEndpoint();
        if (!ep || ep->isIn() == playback) continue;
        auto score = [&](const AltSetting& a) {
            return (a.channels == channels ? 1000 : 0) + a.bitResolution * 10 + a.channels;
        };
        if (!best || score(alt) > score(*best)) best = &alt;
    }
    return best;
}

std::vector<uint32_t> DeviceModel::rates(bool playback) const {
    std::vector<uint32_t> out;
    for (const auto& alt : alts) {
        const auto* ep = alt.isStreaming() && alt.formatTag == 1 && alt.bitResolution == 16 ? alt.dataEndpoint() : nullptr;
        if (!ep || ep->isIn() == playback || alt.continuousRange) continue;
        out.insert(out.end(), alt.rates.begin(), alt.rates.end());
    }
    std::sort(out.begin(), out.end());
    out.erase(std::unique(out.begin(), out.end()), out.end());
    return out;
}

const FeatureUnit* DeviceModel::featureUnitFeeding(uint16_t terminalTypeMask) const {
    for (const auto& t : terminals) {
        if (t.input || (t.type & 0xFF00) != terminalTypeMask) continue;
        uint8_t src = t.sourceId;
        for (int hops = 0; hops < 8 && src; ++hops) {
            auto fu = std::find_if(featureUnits.begin(), featureUnits.end(),
                                   [&](const FeatureUnit& f) { return f.id == src; });
            if (fu != featureUnits.end()) return &*fu;
            break; // only direct feature units are expected on the PCM2902
        }
    }
    return nullptr;
}

std::optional<DeviceModel> parseConfiguration(std::span<const uint8_t> cfg, std::string* error) {
    auto fail = [&](std::string msg) -> std::optional<DeviceModel> {
        if (error) *error = std::move(msg);
        return std::nullopt;
    };
    if (cfg.size() < 9 || cfg[1] != kDtConfiguration) return fail("not a configuration descriptor");
    const uint16_t total = le16(&cfg[2]);
    if (total > cfg.size()) return fail(fmt("truncated: wTotalLength=%u, have %zu", total, cfg.size()));

    DeviceModel m;
    m.configValue = cfg[5];
    m.configAttributes = cfg[7];
    m.maxPowerMa = static_cast<uint16_t>(cfg[8] * 2);

    AltSetting* cur = nullptr;
    size_t off = 0;
    while (off + 2 <= total) {
        const uint8_t* d = &cfg[off];
        const uint8_t len = d[0];
        if (len < 2 || off + len > total) return fail(fmt("bad descriptor length %u at offset %zu", len, off));
        const uint8_t type = d[1];

        if (type == kDtInterface && len >= 9) {
            auto& alt = m.alts.emplace_back();
            alt.interfaceNumber = d[2];
            alt.alternate = d[3];
            alt.interfaceClass = d[5];
            alt.interfaceSubclass = d[6];
            cur = &alt;
        } else if (type == kDtEndpoint && len >= 7 && cur) {
            auto& ep = cur->endpoints.emplace_back();
            ep.address = d[2];
            ep.attributes = d[3];
            ep.maxPacket = le16(&d[4]) & 0x7FF;
            ep.interval = d[6];
            if (len >= 9) {
                ep.refresh = d[7];
                ep.synchAddress = d[8];
            }
        } else if (type == kDtCsEndpoint && len >= 4 && cur && !cur->endpoints.empty()) {
            auto& ep = cur->endpoints.back();
            ep.hasAudioCs = true;
            ep.audioAttributes = d[3];
        } else if (type == kDtCsInterface && len >= 3 && cur && cur->isAudio()) {
            const uint8_t sub = d[2];
            if (cur->interfaceSubclass == 0x01) {
                if (sub == kAcHeader && len >= 5) {
                    m.uacVersion = le16(&d[3]);
                } else if (sub == kAcInputTerminal && len >= 12) {
                    Terminal t;
                    t.id = d[3];
                    t.input = true;
                    t.type = le16(&d[4]);
                    t.assocTerminal = d[6];
                    t.channels = d[7];
                    t.channelConfig = le16(&d[8]);
                    m.terminals.push_back(t);
                } else if (sub == kAcOutputTerminal && len >= 9) {
                    Terminal t;
                    t.id = d[3];
                    t.type = le16(&d[4]);
                    t.assocTerminal = d[6];
                    t.sourceId = d[7];
                    m.terminals.push_back(t);
                } else if (sub == kAcFeatureUnit && len >= 7) {
                    FeatureUnit fu;
                    fu.id = d[3];
                    fu.sourceId = d[4];
                    const uint8_t cs = d[5];
                    if (cs == 0 || cs > 2) {
                        m.warnings.push_back(fmt("feature unit %u: unsupported bControlSize %u", fu.id, cs));
                    } else {
                        const size_t n = (len - 7) / cs;
                        for (size_t i = 0; i < n; ++i)
                            fu.controls.push_back(cs == 1 ? d[6 + i] : le16(&d[6 + i * 2]));
                    }
                    m.featureUnits.push_back(std::move(fu));
                }
            } else if (cur->interfaceSubclass == 0x02) {
                if (sub == kAsGeneral && len >= 7) {
                    cur->terminalLink = d[3];
                    cur->formatTag = le16(&d[5]);
                } else if (sub == kAsFormatType && len >= 8 && d[3] == 1 /* FORMAT_TYPE_I */) {
                    cur->channels = d[4];
                    cur->subframeSize = d[5];
                    cur->bitResolution = d[6];
                    const uint8_t n = d[7];
                    if (n == 0 && len >= 14) {
                        cur->continuousRange = true;
                        cur->rates = {le24(&d[8]), le24(&d[11])};
                    } else {
                        for (uint8_t i = 0; i < n && 8u + i * 3u + 3u <= len; ++i)
                            cur->rates.push_back(le24(&d[8 + i * 3]));
                    }
                }
            }
        }
        off += len;
    }
    if (m.alts.empty()) return fail("no interfaces found");
    return m;
}

std::string describe(const DeviceModel& m) {
    std::string s;
    s += fmt("Configuration %u: %s-powered, max %u mA, UAC %x.%02x\n", m.configValue,
             (m.configAttributes & 0x40) ? "self" : "bus", m.maxPowerMa, m.uacVersion >> 8,
             m.uacVersion & 0xFF);
    s += "\nTopology:\n";
    for (const auto& t : m.terminals) {
        if (t.input)
            s += fmt("  IT %u  %-14s (0x%04x) %u ch, config 0x%04x\n", t.id, terminalTypeName(t.type),
                     t.type, t.channels, t.channelConfig);
        else
            s += fmt("  OT %u  %-14s (0x%04x) <- %u\n", t.id, terminalTypeName(t.type), t.type, t.sourceId);
    }
    for (const auto& fu : m.featureUnits) {
        s += fmt("  FU %u  <- %u :", fu.id, fu.sourceId);
        for (size_t i = 0; i < fu.controls.size(); ++i)
            s += fmt(" %s=%s", i == 0 ? "master" : fmt("ch%zu", i).c_str(), controlNames(fu.controls[i]).c_str());
        s += '\n';
    }
    s += "\nInterfaces:\n";
    for (const auto& a : m.alts) {
        const char* kind = a.isHid() ? "HID" : !a.isAudio() ? "other"
                         : a.interfaceSubclass == 1 ? "audio control"
                         : a.interfaceSubclass == 2 ? "audio streaming" : "audio";
        s += fmt("  if %u alt %u  %s", a.interfaceNumber, a.alternate, kind);
        if (a.isStreaming() && a.formatTag) {
            s += fmt(" | %s %u ch %u-bit (%u-byte) link=T%u rates:", a.formatTag == 1 ? "PCM" : "fmt", a.channels,
                     a.bitResolution, a.subframeSize, a.terminalLink);
            if (a.continuousRange && a.rates.size() == 2)
                s += fmt(" %u..%u", a.rates[0], a.rates[1]);
            else
                for (auto r : a.rates) s += fmt(" %u", r);
        } else if (a.isStreaming()) {
            s += " | zero-bandwidth";
        }
        s += '\n';
        for (const auto& ep : a.endpoints) {
            s += fmt("      EP 0x%02x %s %s sync=%s maxPacket=%u interval=%u", ep.address, ep.isIn() ? "IN " : "OUT",
                     ep.isIsochronous() ? "iso" : ((ep.attributes & 3) == 3 ? "int" : "bulk"),
                     syncName(ep.syncType()), ep.maxPacket, ep.interval);
            if (ep.synchAddress) s += fmt(" synchEP=0x%02x", ep.synchAddress);
            if (ep.hasAudioCs)
                s += fmt(" [freqCtl=%s pitch=%s]", ep.hasSampleRateControl() ? "yes" : "no",
                         (ep.audioAttributes & 2) ? "yes" : "no");
            s += '\n';
        }
    }
    for (const auto& w : m.warnings) s += "warning: " + w + '\n';
    return s;
}

} // namespace umc22::usb
