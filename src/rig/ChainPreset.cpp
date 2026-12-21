#include "freestudio/rig/ChainPreset.hpp"

#include "freestudio/rig/Catalog.hpp"
#include "freestudio/rig/MiniJson.hpp"

#include <cstdio>

namespace freestudio::rig {

ChainPreset capture(const Pedalboard& board, std::string name)
{
    ChainPreset p;
    p.name = std::move(name);
    p.inputGainDb = board.inputGainDb();
    p.outputGainDb = board.outputGainDb();
    for (std::size_t i = 0; i < board.size(); ++i) {
        const Device& d = board.at(i);
        ChainPreset::Entry e{std::string(d.info().id), d.bypassed(), {}};
        for (std::size_t k = 0; k < d.info().params.size(); ++k)
            e.params.emplace_back(std::string(d.info().params[k].id), d.param(k));
        p.chain.push_back(std::move(e));
    }
    return p;
}

std::vector<std::string> apply(const ChainPreset& preset, Pedalboard& board)
{
    std::vector<std::string> warnings;
    board.clear();
    board.setInputGainDb(preset.inputGainDb);
    board.setOutputGainDb(preset.outputGainDb);
    for (const auto& e : preset.chain) {
        auto dev = createDevice(e.device);
        if (!dev) {
            warnings.push_back("unknown device skipped: " + e.device);
            continue;
        }
        for (const auto& [id, value] : e.params)
            if (!dev->setParam(id, value))
                warnings.push_back("unknown parameter '" + id + "' on " + e.device);
        dev->setBypassed(e.bypassed);
        if (board.insert(std::move(dev)) < 0)
            warnings.push_back("board full, dropped: " + e.device);
    }
    return warnings;
}

namespace {
std::string num(float v)
{
    char buf[32];
    std::snprintf(buf, sizeof buf, "%.4g", static_cast<double>(v));
    return buf;
}
} // namespace

std::string toJson(const ChainPreset& p)
{
    std::string s;
    s += "{\n  \"format\": \"" + std::string(ChainPreset::kFormat) + "\",\n";
    s += "  \"formatVersion\": " + std::to_string(ChainPreset::kFormatVersion) + ",\n";
    s += "  \"name\": \"" + json::escape(p.name) + "\",\n";
    s += "  \"inputGainDb\": " + num(p.inputGainDb) + ",\n";
    s += "  \"outputGainDb\": " + num(p.outputGainDb) + ",\n";
    s += "  \"chain\": [";
    for (std::size_t i = 0; i < p.chain.size(); ++i) {
        const auto& e = p.chain[i];
        s += i ? ",\n    " : "\n    ";
        s += "{ \"device\": \"" + json::escape(e.device) + "\", \"bypassed\": " + (e.bypassed ? "true" : "false");
        s += ", \"params\": {";
        for (std::size_t k = 0; k < e.params.size(); ++k)
            s += (k ? ", \"" : " \"") + json::escape(e.params[k].first) + "\": " + num(e.params[k].second);
        s += e.params.empty() ? "} }" : " } }";
    }
    s += p.chain.empty() ? "]\n}\n" : "\n  ]\n}\n";
    return s;
}

std::optional<ChainPreset> fromJson(std::string_view text, std::string* error)
{
    auto setErr = [&](std::string m) { if (error) *error = std::move(m); return std::nullopt; };
    std::string perr;
    auto doc = json::parse(text, &perr);
    if (!doc) return setErr("invalid JSON: " + perr);
    const auto* fmt = doc->get("format");
    if (!fmt || fmt->string() != ChainPreset::kFormat) return setErr("not a freestudio-rig document");
    const auto* ver = doc->get("formatVersion");
    if (!ver || !ver->number() || *ver->number() > ChainPreset::kFormatVersion)
        return setErr("unsupported formatVersion");

    ChainPreset p;
    if (auto* n = doc->get("name"); n && n->string()) p.name = std::string(*n->string());
    if (auto* g = doc->get("inputGainDb"); g && g->number()) p.inputGainDb = static_cast<float>(*g->number());
    if (auto* g = doc->get("outputGainDb"); g && g->number()) p.outputGainDb = static_cast<float>(*g->number());
    const auto* chain = doc->get("chain");
    if (!chain || !chain->array()) return setErr("missing chain array");
    for (const auto& item : *chain->array()) {
        const auto* dev = item.get("device");
        if (!dev || !dev->string()) return setErr("chain entry without device id");
        ChainPreset::Entry e{std::string(*dev->string()), false, {}};
        if (auto* b = item.get("bypassed"); b && b->boolean()) e.bypassed = *b->boolean();
        if (auto* ps = item.get("params"); ps && ps->object())
            for (const auto& [k, v] : *ps->object())
                if (v.number()) e.params.emplace_back(k, static_cast<float>(*v.number()));
        p.chain.push_back(std::move(e));
    }
    return p;
}

} // namespace freestudio::rig
