#include "freestudio/plugins/PackPlugins.hpp"

#include <sstream>

namespace freestudio::plugins {

std::vector<RequirementStatus> checkRequirements(const packages::PackManifest& manifest, const PluginRegistry& registry)
{
    std::vector<RequirementStatus> out;
    for (const auto& req : manifest.plugins) {
        RequirementStatus s{req, nullptr, false};
        const std::string key = req.format + ":" + req.id;
        s.installed = registry.find(key);
        s.blocked = s.installed && registry.isBlocked(key);
        out.push_back(s);
    }
    return out;
}

bool canImport(const std::vector<RequirementStatus>& statuses)
{
    for (const auto& s : statuses)
        if (!s.requirement.optional && (!s.installed || s.blocked))
            return false;
    return true;
}

namespace {
constexpr char kB64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
}

std::string base64Encode(std::string_view in)
{
    std::string out;
    out.reserve((in.size() + 2) / 3 * 4);
    std::size_t i = 0;
    for (; i + 2 < in.size(); i += 3) {
        const auto n = (std::uint32_t(std::uint8_t(in[i])) << 16) | (std::uint32_t(std::uint8_t(in[i + 1])) << 8) |
                       std::uint8_t(in[i + 2]);
        out += kB64[(n >> 18) & 63];
        out += kB64[(n >> 12) & 63];
        out += kB64[(n >> 6) & 63];
        out += kB64[n & 63];
    }
    if (i < in.size()) {
        std::uint32_t n = std::uint32_t(std::uint8_t(in[i])) << 16;
        if (i + 1 < in.size())
            n |= std::uint32_t(std::uint8_t(in[i + 1])) << 8;
        out += kB64[(n >> 18) & 63];
        out += kB64[(n >> 12) & 63];
        out += i + 1 < in.size() ? kB64[(n >> 6) & 63] : '=';
        out += '=';
    }
    return out;
}

std::optional<std::string> base64Decode(std::string_view in)
{
    auto val = [](char c) -> int {
        if (c >= 'A' && c <= 'Z') return c - 'A';
        if (c >= 'a' && c <= 'z') return c - 'a' + 26;
        if (c >= '0' && c <= '9') return c - '0' + 52;
        if (c == '+') return 62;
        if (c == '/') return 63;
        return -1;
    };
    if (in.size() % 4)
        return std::nullopt;
    std::string out;
    for (std::size_t i = 0; i < in.size(); i += 4) {
        int v[4];
        int pad = 0;
        for (int k = 0; k < 4; ++k) {
            if (in[i + k] == '=' && i + 4 == in.size() && k >= 2) {
                v[k] = 0;
                ++pad;
            } else if ((v[k] = val(in[i + k])) < 0 || pad) {
                return std::nullopt;
            }
        }
        const std::uint32_t n = (std::uint32_t(v[0]) << 18) | (std::uint32_t(v[1]) << 12) | (std::uint32_t(v[2]) << 6) |
                                std::uint32_t(v[3]);
        out += char((n >> 16) & 255);
        if (pad < 2)
            out += char((n >> 8) & 255);
        if (pad < 1)
            out += char(n & 255);
    }
    return out;
}

std::string writePreset(const PluginPreset& p)
{
    return "freestudio-preset\t1\nplugin\t" + escapeField(p.pluginKey) + "\nplugin-name\t" + escapeField(p.pluginName) +
           "\nname\t" + escapeField(p.name) + "\nstate\t" + base64Encode(p.state) + "\n";
}

std::optional<PluginPreset> readPreset(std::string_view text)
{
    std::istringstream in{std::string(text)};
    std::string line;
    if (!std::getline(in, line) || line != "freestudio-preset\t1")
        return std::nullopt;
    PluginPreset p;
    bool haveState = false;
    while (std::getline(in, line)) {
        const auto f = splitTabs(line);
        if (f.size() < 2)
            continue;
        if (f[0] == "plugin")
            p.pluginKey = f[1];
        else if (f[0] == "plugin-name")
            p.pluginName = f[1];
        else if (f[0] == "name")
            p.name = f[1];
        else if (f[0] == "state") {
            auto s = base64Decode(f[1]);
            if (!s)
                return std::nullopt;
            p.state = std::move(*s);
            haveState = true;
        }
    }
    if (!parseKey(p.pluginKey) || !haveState)
        return std::nullopt;
    return p;
}

packages::PackManifest presetManifest(const PluginPreset& preset, const std::string& fileName)
{
    packages::PackManifest m;
    m.name = preset.name;
    m.type = packages::PackType::Preset;
    const auto key = parseKey(preset.pluginKey);
    if (key)
        m.plugins.push_back({std::string(toString(key->first)), key->second, false});
    m.files.push_back({"content/" + fileName, ""});
    m.tags.push_back("preset");
    return m;
}

} // namespace freestudio::plugins
