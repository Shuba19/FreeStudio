#include "freestudio/plugins/PluginInfo.hpp"

#include <algorithm>
#include <charconv>
#include <filesystem>

namespace freestudio::plugins {

std::string_view toString(PluginFormat f)
{
    switch (f) {
    case PluginFormat::Lv2: return "lv2";
    case PluginFormat::Clap: return "clap";
    case PluginFormat::Vst3: return "vst3";
    }
    return "?";
}

std::string_view toString(PluginKind k)
{
    switch (k) {
    case PluginKind::Instrument: return "instrument";
    case PluginKind::Effect: return "effect";
    case PluginKind::NoteEffect: return "note-effect";
    case PluginKind::Analyzer: return "analyzer";
    case PluginKind::Unknown: return "unknown";
    }
    return "unknown";
}

std::optional<PluginFormat> parseFormat(std::string_view s)
{
    if (s == "lv2") return PluginFormat::Lv2;
    if (s == "clap") return PluginFormat::Clap;
    if (s == "vst3") return PluginFormat::Vst3;
    return std::nullopt;
}

std::optional<PluginKind> parseKind(std::string_view s)
{
    for (auto k : {PluginKind::Instrument, PluginKind::Effect, PluginKind::NoteEffect, PluginKind::Analyzer,
                   PluginKind::Unknown})
        if (toString(k) == s)
            return k;
    return std::nullopt;
}

std::string PluginInfo::key() const
{
    std::string k(toString(format));
    k += ':';
    k += id;
    return k;
}

std::optional<std::pair<PluginFormat, std::string>> parseKey(std::string_view key)
{
    const auto colon = key.find(':');
    if (colon == std::string_view::npos || colon + 1 >= key.size())
        return std::nullopt;
    auto f = parseFormat(key.substr(0, colon));
    if (!f)
        return std::nullopt;
    return std::pair{*f, std::string(key.substr(colon + 1))};
}

std::string escapeField(std::string_view s)
{
    std::string out;
    out.reserve(s.size());
    for (char c : s) {
        switch (c) {
        case '\\': out += "\\\\"; break;
        case '\t': out += "\\t"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        default: out += c;
        }
    }
    return out;
}

std::string unescapeField(std::string_view s)
{
    std::string out;
    out.reserve(s.size());
    for (std::size_t i = 0; i < s.size(); ++i) {
        if (s[i] != '\\' || i + 1 == s.size()) {
            out += s[i];
            continue;
        }
        switch (s[++i]) {
        case 't': out += '\t'; break;
        case 'n': out += '\n'; break;
        case 'r': out += '\r'; break;
        default: out += s[i];
        }
    }
    return out;
}

std::vector<std::string> splitTabs(std::string_view line)
{
    std::vector<std::string> fields;
    std::size_t start = 0;
    while (true) {
        const auto tab = line.find('\t', start);
        fields.push_back(unescapeField(line.substr(start, tab == std::string_view::npos ? tab : tab - start)));
        if (tab == std::string_view::npos)
            return fields;
        start = tab + 1;
    }
}

namespace {
std::uint32_t toU32(const std::string& s)
{
    std::uint32_t v = 0;
    std::from_chars(s.data(), s.data() + s.size(), v);
    return v;
}
} // namespace

// Field order is part of the cache format. Append new fields at the end only.
std::string serialize(const PluginInfo& p)
{
    std::string out = "plugin";
    for (const std::string& f :
         {std::string(toString(p.format)), p.id, p.name, p.vendor, p.version, p.category,
          std::string(toString(p.kind)), p.path, std::to_string(p.audioInputs), std::to_string(p.audioOutputs),
          std::string(p.hasMidiInput ? "1" : "0"), p.bridge}) {
        out += '\t';
        out += escapeField(f);
    }
    return out;
}

std::optional<PluginInfo> deserialize(std::string_view line)
{
    const auto f = splitTabs(line);
    if (f.size() < 12 || f[0] != "plugin")
        return std::nullopt;
    PluginInfo p;
    auto fmt = parseFormat(f[1]);
    if (!fmt || f[2].empty())
        return std::nullopt;
    p.format = *fmt;
    p.id = f[2];
    p.name = f[3];
    p.vendor = f[4];
    p.version = f[5];
    p.category = f[6];
    p.kind = parseKind(f[7]).value_or(PluginKind::Unknown);
    p.path = f[8];
    p.audioInputs = toU32(f[9]);
    p.audioOutputs = toU32(f[10]);
    p.hasMidiInput = f[11] == "1";
    if (f.size() > 12)  // added after the first cache version; older lines simply have no bridge
        p.bridge = f[12];
    return p;
}

PluginKind kindFromClapFeatures(const std::vector<std::string>& features)
{
    auto has = [&](std::string_view f) { return std::find(features.begin(), features.end(), f) != features.end(); };
    if (has("instrument")) return PluginKind::Instrument;
    if (has("note-effect")) return PluginKind::NoteEffect;
    if (has("analyzer")) return PluginKind::Analyzer;
    if (has("audio-effect")) return PluginKind::Effect;
    return PluginKind::Unknown;
}

PluginKind kindFromVst3SubCategories(std::string_view sub)
{
    // VST3 sub categories look like "Instrument|Synth" or "Fx|Reverb".
    if (sub.find("Instrument") != std::string_view::npos) return PluginKind::Instrument;
    if (sub.find("Analyzer") != std::string_view::npos) return PluginKind::Analyzer;
    if (sub.find("Fx") != std::string_view::npos) return PluginKind::Effect;
    return PluginKind::Unknown;
}

bool isYabridgePath(const std::string& path)
{
    namespace fs = std::filesystem;
    std::error_code ec;
    const fs::path p(path);
    for (const auto& part : p)
        if (part == "yabridge")
            return true;
    return fs::exists(p / "Contents" / "x86_64-win", ec) || fs::exists(p / "Contents" / "x86-win", ec);
}

} // namespace freestudio::plugins
