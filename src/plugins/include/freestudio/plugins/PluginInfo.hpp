#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace freestudio::plugins {

enum class PluginFormat : std::uint8_t { Lv2, Clap, Vst3 };

/// What the browser shows in its "type" column and how the channel rack uses the plugin.
enum class PluginKind : std::uint8_t { Instrument, Effect, NoteEffect, Analyzer, Unknown };

std::string_view toString(PluginFormat f);
std::string_view toString(PluginKind k);
std::optional<PluginFormat> parseFormat(std::string_view s);
std::optional<PluginKind> parseKind(std::string_view s);

/// One plugin as found by the scanner. A single file or bundle can hold several plugins.
struct PluginInfo {
    PluginFormat format = PluginFormat::Clap;
    std::string id;           // LV2 URI, CLAP id or VST3 class id (32 hex digits)
    std::string name;
    std::string vendor;
    std::string version;
    std::string category;     // free text from the plugin, e.g. "Reverb" or "Fx|Delay"
    PluginKind kind = PluginKind::Unknown;
    std::string path;         // file or bundle the plugin lives in
    std::uint32_t audioInputs = 0;   // channel count, 0 if unknown
    std::uint32_t audioOutputs = 0;
    bool hasMidiInput = false;
    /// Empty for native Linux plugins; "yabridge" for Windows plugins bridged through Wine.
    std::string bridge;

    /// Stable key used by projects, packs and the registry: "<format>:<id>".
    [[nodiscard]] std::string key() const;
};

/// Splits "clap:com.example.gain" into format and id.
std::optional<std::pair<PluginFormat, std::string>> parseKey(std::string_view key);

/// One record per line, tab separated, with \t \n \\ escaped. Used by the scan helper's
/// output and by the on-disk cache, so the format has no dependency on a JSON library.
std::string serialize(const PluginInfo& info);
std::optional<PluginInfo> deserialize(std::string_view line);

std::string escapeField(std::string_view s);
std::string unescapeField(std::string_view s);
std::vector<std::string> splitTabs(std::string_view line);

/// Best-effort mapping of plugin-provided categories to a kind.
PluginKind kindFromClapFeatures(const std::vector<std::string>& features);
PluginKind kindFromVst3SubCategories(std::string_view subCategories);

/// True for a .vst3 or .clap that yabridge generated to bridge a Windows plugin. yabridge puts
/// its bundles in a "yabridge" folder and keeps the Windows binary next to the Linux one
/// (Contents/x86_64-win). Detection by layout is a best guess; it never loads the plugin.
bool isYabridgePath(const std::string& path);

} // namespace freestudio::plugins
