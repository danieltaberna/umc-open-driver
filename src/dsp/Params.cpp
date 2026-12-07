#include "dsp/Params.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace umc22::dsp {
namespace {

const ParamInfo kInfo[] = {
#define X(e, id, mn, mx, def, unit) {id, static_cast<float>(mn), static_cast<float>(mx), static_cast<float>(def), unit},
    UMC22_PARAMS
#undef X
};
static_assert(std::size(kInfo) == static_cast<size_t>(P::Count));

bool isEngineParam(const ParamInfo& i) { return std::string_view(i.id).starts_with("engine."); }

} // namespace

const ParamInfo& paramInfo(P p) { return kInfo[static_cast<size_t>(p)]; }

P findParam(std::string_view id) {
    for (size_t i = 0; i < std::size(kInfo); ++i)
        if (id == kInfo[i].id) return static_cast<P>(i);
    return P::Count;
}

Params::Params() { resetDefaults(); }

void Params::resetDefaults() {
    for (size_t i = 0; i < std::size(kInfo); ++i) values_[i].store(kInfo[i].def, std::memory_order_relaxed);
    generation_.fetch_add(1, std::memory_order_release);
}

float Params::set(P p, float v) {
    const auto& info = paramInfo(p);
    if (std::isnan(v)) v = info.def;
    v = std::clamp(v, info.min, info.max);
    if (std::string_view(info.unit) == "bool" || std::string_view(info.unit).starts_with("enum")) v = std::round(v);
    values_[static_cast<size_t>(p)].store(v, std::memory_order_relaxed);
    generation_.fetch_add(1, std::memory_order_release);
    return v;
}

std::string Params::toJson(bool includeEngine) const {
    std::string out = "{";
    char buf[128];
    for (size_t i = 0; i < std::size(kInfo); ++i) {
        if (!includeEngine && isEngineParam(kInfo[i])) continue;
        std::snprintf(buf, sizeof buf, "%s\"%s\":%g", out.size() > 1 ? "," : "", kInfo[i].id,
                      values_[i].load(std::memory_order_relaxed));
        out += buf;
    }
    return out + "}";
}

size_t Params::fromJson(std::string_view json, bool includeEngine) {
    size_t applied = 0;
    size_t pos = 0;
    while ((pos = json.find('"', pos)) != std::string_view::npos) {
        const size_t end = json.find('"', pos + 1);
        if (end == std::string_view::npos) break;
        const std::string_view key = json.substr(pos + 1, end - pos - 1);
        const size_t colon = json.find(':', end);
        if (colon == std::string_view::npos) break;
        const std::string number(json.substr(colon + 1, std::min<size_t>(32, json.size() - colon - 1)));
        char* stop = nullptr;
        const float v = std::strtof(number.c_str(), &stop);
        pos = colon + 1;
        const P p = findParam(key);
        if (p == P::Count || stop == number.c_str()) continue;
        if (!includeEngine && isEngineParam(paramInfo(p))) continue;
        set(p, v);
        ++applied;
    }
    return applied;
}

} // namespace umc22::dsp
