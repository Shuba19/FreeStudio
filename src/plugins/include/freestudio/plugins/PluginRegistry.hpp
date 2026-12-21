#pragma once

#include "freestudio/plugins/PluginInfo.hpp"

#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace freestudio::plugins {

/// A file or bundle that failed to scan. It stays out of the browser until the file
/// changes on disk or the user asks for a forced rescan.
struct ScanFailure {
    PluginFormat format = PluginFormat::Clap;
    std::string path;
    std::string reason;   // "crashed during scan (signal 11)", "timed out after 15 s", ...
};

struct BrowserQuery {
    std::string text;                      // words matched against name, vendor and category
    std::optional<PluginFormat> format;
    std::optional<PluginKind> kind;
    bool favoritesOnly = false;
    bool includeBlocked = false;
};

/// Everything the DAW knows about installed plugins: the scan cache plus the user's choices
/// (favorites, blocklist). The UI thread owns it; it is never touched from the audio thread.
class PluginRegistry {
public:
    // ---- scan results ----
    void replaceForPath(PluginFormat format, const std::string& path, std::vector<PluginInfo> plugins,
                        std::int64_t stamp);
    void recordFailure(ScanFailure failure, std::int64_t stamp);
    /// Drops everything for paths that no longer exist in `present`.
    void removeMissing(PluginFormat format, const std::set<std::string>& present);
    [[nodiscard]] std::optional<std::int64_t> stampFor(PluginFormat format, const std::string& path) const;

    [[nodiscard]] const std::vector<PluginInfo>& plugins() const { return plugins_; }
    [[nodiscard]] const std::vector<ScanFailure>& failures() const { return failures_; }
    [[nodiscard]] const PluginInfo* find(const std::string& key) const;

    // ---- user choices ----
    void setFavorite(const std::string& key, bool on);
    void setBlocked(const std::string& key, bool on);
    [[nodiscard]] bool isFavorite(const std::string& key) const { return favorites_.count(key) != 0; }
    [[nodiscard]] bool isBlocked(const std::string& key) const { return blocked_.count(key) != 0; }

    /// The browser list: filtered, favorites first, then by name (case-insensitive).
    [[nodiscard]] std::vector<const PluginInfo*> search(const BrowserQuery& q) const;

    // ---- persistence ----
    /// Cache: $XDG_CACHE_HOME/freestudio/plugin-cache.tsv. Prefs: $XDG_CONFIG_HOME/freestudio/plugins.tsv.
    static std::string defaultCachePath();
    static std::string defaultPrefsPath();
    bool loadCache(const std::string& path);
    bool saveCache(const std::string& path) const;
    bool loadPrefs(const std::string& path);
    bool savePrefs(const std::string& path) const;

    static constexpr int kCacheVersion = 1;

private:
    static std::string stampKey(PluginFormat f, const std::string& path);

    std::vector<PluginInfo> plugins_;
    std::vector<ScanFailure> failures_;
    std::map<std::string, std::int64_t> stamps_;  // "<format>|<path>" -> mtime fingerprint
    std::set<std::string> favorites_;
    std::set<std::string> blocked_;
};

} // namespace freestudio::plugins
