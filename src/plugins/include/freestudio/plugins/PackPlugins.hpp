#pragma once
// Where plugins meet community packs: what a pack needs, and plugin presets as pack content.

#include "freestudio/packages/PackManifest.hpp"
#include "freestudio/plugins/PluginRegistry.hpp"

#include <optional>
#include <string>
#include <vector>

namespace freestudio::plugins {

struct RequirementStatus {
    packages::PluginRequirement requirement;
    const PluginInfo* installed = nullptr;   // null when missing
    bool blocked = false;                    // installed but on the user's blocklist
};

/// Checks every plugin a pack lists against the registry, for the import review dialog.
std::vector<RequirementStatus> checkRequirements(const packages::PackManifest& manifest, const PluginRegistry& registry);

/// True when nothing required is missing or blocked (optional plugins may be missing).
bool canImport(const std::vector<RequirementStatus>& statuses);

/// A plugin preset as stored in a pack's content/ folder (content/<name>.fspreset).
/// Text header, then the plugin's opaque state, base64 encoded:
///
///   freestudio-preset 1
///   plugin  clap:com.example.synth
///   name    Pluck lead
///   state   <base64>
struct PluginPreset {
    std::string pluginKey;   // "<format>:<id>"
    std::string pluginName;  // for display when the plugin is missing
    std::string name;
    std::string state;       // raw bytes from PluginInstance::saveState()
};

std::string writePreset(const PluginPreset& preset);
std::optional<PluginPreset> readPreset(std::string_view text);

/// The manifest skeleton for exporting one preset: fills type, plugin requirement and file entry.
/// The caller sets id, version, license and the file hash (hashing lands with the zip writer).
packages::PackManifest presetManifest(const PluginPreset& preset, const std::string& fileName);

std::string base64Encode(std::string_view in);
std::optional<std::string> base64Decode(std::string_view in);

} // namespace freestudio::plugins
