#include "freestudio/plugins/PluginRegistry.hpp"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace fs = std::filesystem;

namespace freestudio::plugins {

namespace {

std::string lower(std::string_view s)
{
    std::string out(s);
    std::transform(out.begin(), out.end(), out.begin(), [](unsigned char c) { return std::tolower(c); });
    return out;
}

std::vector<std::string> words(std::string_view s)
{
    std::vector<std::string> out;
    std::istringstream in{std::string(s)};
    std::string w;
    while (in >> w)
        out.push_back(lower(w));
    return out;
}

std::string xdgDir(const char* env, const char* fallback)
{
    if (const char* v = std::getenv(env); v && *v)
        return v;
    const char* home = std::getenv("HOME");
    return std::string(home ? home : ".") + "/" + fallback;
}

bool writeAtomically(const std::string& path, const std::string& content)
{
    std::error_code ec;
    fs::create_directories(fs::path(path).parent_path(), ec);
    const std::string tmp = path + ".tmp";
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out)
            return false;
        out << content;
        if (!out)
            return false;
    }
    fs::rename(tmp, path, ec);
    return !ec;
}

} // namespace

std::string PluginRegistry::stampKey(PluginFormat f, const std::string& path)
{
    return std::string(toString(f)) + "|" + path;
}

void PluginRegistry::replaceForPath(PluginFormat format, const std::string& path, std::vector<PluginInfo> plugins,
                                    std::int64_t stamp)
{
    std::erase_if(plugins_, [&](const PluginInfo& p) { return p.format == format && p.path == path; });
    std::erase_if(failures_, [&](const ScanFailure& f) { return f.format == format && f.path == path; });
    for (auto& p : plugins) {
        // The same id in two places (e.g. ~/.clap and /usr/lib/clap): the first one scanned wins,
        // which with our path order means the user's own folder beats the system one.
        const auto key = p.key();
        if (std::none_of(plugins_.begin(), plugins_.end(), [&](const PluginInfo& q) { return q.key() == key; }))
            plugins_.push_back(std::move(p));
    }
    stamps_[stampKey(format, path)] = stamp;
}

void PluginRegistry::recordFailure(ScanFailure failure, std::int64_t stamp)
{
    const auto format = failure.format;
    const auto path = failure.path;
    std::erase_if(plugins_, [&](const PluginInfo& p) { return p.format == format && p.path == path; });
    std::erase_if(failures_, [&](const ScanFailure& f) { return f.format == format && f.path == path; });
    failures_.push_back(std::move(failure));
    stamps_[stampKey(format, path)] = stamp;
}

void PluginRegistry::removeMissing(PluginFormat format, const std::set<std::string>& present)
{
    std::erase_if(plugins_, [&](const PluginInfo& p) { return p.format == format && !present.count(p.path); });
    std::erase_if(failures_, [&](const ScanFailure& f) { return f.format == format && !present.count(f.path); });
    const std::string prefix = std::string(toString(format)) + "|";
    std::erase_if(stamps_, [&](const auto& kv) {
        return kv.first.rfind(prefix, 0) == 0 && !present.count(kv.first.substr(prefix.size()));
    });
}

std::optional<std::int64_t> PluginRegistry::stampFor(PluginFormat format, const std::string& path) const
{
    auto it = stamps_.find(stampKey(format, path));
    if (it == stamps_.end())
        return std::nullopt;
    return it->second;
}

const PluginInfo* PluginRegistry::find(const std::string& key) const
{
    for (const auto& p : plugins_)
        if (p.key() == key)
            return &p;
    return nullptr;
}

void PluginRegistry::setFavorite(const std::string& key, bool on)
{
    if (on)
        favorites_.insert(key);
    else
        favorites_.erase(key);
}

void PluginRegistry::setBlocked(const std::string& key, bool on)
{
    if (on)
        blocked_.insert(key);
    else
        blocked_.erase(key);
}

std::vector<const PluginInfo*> PluginRegistry::search(const BrowserQuery& q) const
{
    const auto needles = words(q.text);
    std::vector<const PluginInfo*> out;
    for (const auto& p : plugins_) {
        const auto key = p.key();
        if (q.format && p.format != *q.format)
            continue;
        if (q.kind && p.kind != *q.kind)
            continue;
        if (q.favoritesOnly && !isFavorite(key))
            continue;
        if (!q.includeBlocked && isBlocked(key))
            continue;
        const auto hay = lower(p.name + " " + p.vendor + " " + p.category + " " + std::string(toString(p.format)) +
                               (p.bridge.empty() ? "" : " windows " + p.bridge));
        if (std::all_of(needles.begin(), needles.end(), [&](const std::string& w) { return hay.find(w) != std::string::npos; }))
            out.push_back(&p);
    }
    std::stable_sort(out.begin(), out.end(), [&](const PluginInfo* a, const PluginInfo* b) {
        const bool fa = isFavorite(a->key()), fb = isFavorite(b->key());
        if (fa != fb)
            return fa;
        return lower(a->name) < lower(b->name);
    });
    return out;
}

std::string PluginRegistry::defaultCachePath() { return xdgDir("XDG_CACHE_HOME", ".cache") + "/freestudio/plugin-cache.tsv"; }
std::string PluginRegistry::defaultPrefsPath() { return xdgDir("XDG_CONFIG_HOME", ".config") + "/freestudio/plugins.tsv"; }

// Cache format, one record per line:
//   freestudio-plugin-cache <version>
//   stamp <format> <path> <mtime>
//   plugin <fields...>                   (see serialize())
//   failure <format> <path> <reason>
bool PluginRegistry::saveCache(const std::string& path) const
{
    std::string s = "freestudio-plugin-cache\t" + std::to_string(kCacheVersion) + "\n";
    for (const auto& [k, v] : stamps_) {
        const auto bar = k.find('|');
        s += "stamp\t" + k.substr(0, bar) + "\t" + escapeField(k.substr(bar + 1)) + "\t" + std::to_string(v) + "\n";
    }
    for (const auto& p : plugins_)
        s += serialize(p) + "\n";
    for (const auto& f : failures_)
        s += "failure\t" + std::string(toString(f.format)) + "\t" + escapeField(f.path) + "\t" + escapeField(f.reason) + "\n";
    return writeAtomically(path, s);
}

bool PluginRegistry::loadCache(const std::string& path)
{
    std::ifstream in(path);
    if (!in)
        return false;
    std::string line;
    if (!std::getline(in, line) || line != "freestudio-plugin-cache\t" + std::to_string(kCacheVersion))
        return false;  // unknown version: rescan from scratch
    plugins_.clear();
    failures_.clear();
    stamps_.clear();
    while (std::getline(in, line)) {
        const auto f = splitTabs(line);
        if (f.empty())
            continue;
        if (f[0] == "plugin") {
            if (auto p = deserialize(line))
                plugins_.push_back(std::move(*p));
        } else if (f[0] == "stamp" && f.size() >= 4) {
            if (auto fmt = parseFormat(f[1]))
                stamps_[stampKey(*fmt, f[2])] = std::stoll(f[3]);
        } else if (f[0] == "failure" && f.size() >= 4) {
            if (auto fmt = parseFormat(f[1]))
                failures_.push_back({*fmt, f[2], f[3]});
        }
    }
    return true;
}

bool PluginRegistry::savePrefs(const std::string& path) const
{
    std::string s = "freestudio-plugin-prefs\t1\n";
    for (const auto& k : favorites_)
        s += "favorite\t" + escapeField(k) + "\n";
    for (const auto& k : blocked_)
        s += "blocked\t" + escapeField(k) + "\n";
    return writeAtomically(path, s);
}

bool PluginRegistry::loadPrefs(const std::string& path)
{
    std::ifstream in(path);
    if (!in)
        return false;
    std::string line;
    std::getline(in, line);
    favorites_.clear();
    blocked_.clear();
    while (std::getline(in, line)) {
        const auto f = splitTabs(line);
        if (f.size() < 2)
            continue;
        if (f[0] == "favorite")
            favorites_.insert(f[1]);
        else if (f[0] == "blocked")
            blocked_.insert(f[1]);
    }
    return true;
}

} // namespace freestudio::plugins
