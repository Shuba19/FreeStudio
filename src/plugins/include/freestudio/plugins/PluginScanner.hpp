#pragma once

#include "freestudio/plugins/PluginRegistry.hpp"

#include <cstdlib>
#include <functional>
#include <string>
#include <vector>

namespace freestudio::plugins {

/// Standard Linux plugin folders, user folder first. Environment variables (CLAP_PATH,
/// LV2_PATH, VST3_PATH) replace the defaults when set, as other hosts do.
std::vector<std::string> defaultSearchPaths(PluginFormat format);

/// Finds freestudio-plugin-host: $FREESTUDIO_PLUGIN_HOST, then next to the running executable,
/// then ../libexec/freestudio/ relative to it (the installed layout).
std::string findHostExecutable();

struct ScanOptions {
    std::string helperPath;            // freestudio-plugin-host; scanning runs plugin code out of process
    int timeoutMs = 15000;             // per file; a guess, generous for plugins that check licenses
    int bridgedTimeoutFactor = 4;      // yabridge plugins get 4x: the first Wine start is slow
    /// Where the helper's stderr goes. Plugins print a lot while loading; by default it is
    /// dropped unless FREESTUDIO_PLUGIN_DEBUG is set in the environment.
    bool helperStderr = std::getenv("FREESTUDIO_PLUGIN_DEBUG") != nullptr;
    unsigned jobs = 0;                 // parallel helper processes; 0 = number of CPU cores
    bool force = false;                // rescan files even if unchanged since the last scan
    std::vector<PluginFormat> formats{PluginFormat::Lv2, PluginFormat::Clap, PluginFormat::Vst3};
    /// Overrides defaultSearchPaths() when non-empty (tests use this).
    std::vector<std::string> clapPaths, vst3Paths;
    std::function<void(const std::string& path)> progress;  // called per file, from the scanning thread
};

struct ScanReport {
    int scanned = 0;     // files that went through the helper this time
    int unchanged = 0;   // files skipped because the cache was current
    int failed = 0;      // crashed, hung or rejected
    int plugins = 0;     // total plugins in the registry afterwards
};

/// Lists candidate files: *.clap files, *.vst3 bundles. LV2 is one unit (lilv reads all bundles).
std::vector<std::string> findClapFiles(const std::vector<std::string>& roots);
std::vector<std::string> findVst3Bundles(const std::vector<std::string>& roots);

/// Incremental scan. Each changed file is scanned in a separate helper process, so a plugin
/// that crashes or hangs while loading is recorded as a failure instead of taking the DAW down.
ScanReport scanPlugins(PluginRegistry& registry, const ScanOptions& options);

} // namespace freestudio::plugins
