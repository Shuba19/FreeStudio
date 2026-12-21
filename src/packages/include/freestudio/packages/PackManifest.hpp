#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace freestudio::packages {

enum class PackType { Preset, EffectChain, Instrument, Kit, Template, ScriptDevice };

struct PluginRequirement {
    std::string format;   // "lv2", "clap" or "vst3"
    std::string id;       // LV2 URI or CLAP id
    bool optional = false;
};

struct PackFile {
    std::string path;     // relative path inside the archive
    std::string sha256;   // "sha256:<hex>"
};

/// In-memory form of manifest.json at the root of a .fspack archive.
struct PackManifest {
    static constexpr const char* kFormat = "freestudio-pack";
    static constexpr int kFormatVersion = 1;

    std::string id;        // reverse-DNS, e.g. "io.github.someproducer.dark-808"
    std::string name;
    std::string version;   // semver, e.g. "1.2.0"
    PackType type = PackType::Preset;
    std::string license;   // SPDX identifier, required
    std::vector<std::string> tags;
    std::vector<PluginRequirement> plugins;
    std::vector<PackFile> files;
};

/// True for "io.github.user.pack-name": at least two dot-separated segments of [a-z0-9-].
bool isValidPackId(std::string_view id);

/// True for MAJOR.MINOR.PATCH with no leading zeros (pre-release tags not supported yet).
bool isValidVersion(std::string_view version);

/// Rejects absolute paths, "..", backslashes and empty segments (zip-slip protection).
bool isSafeEntryPath(std::string_view path);

/// Rejects files that could run code when a pack is imported (.so, .dll, scripts with shebangs are checked later).
bool isAllowedFileType(std::string_view path);

struct ValidationError {
    std::string field;
    std::string message;
};

/// Checks everything that can be checked without opening the archive.
std::vector<ValidationError> validate(const PackManifest& manifest);

} // namespace freestudio::packages
