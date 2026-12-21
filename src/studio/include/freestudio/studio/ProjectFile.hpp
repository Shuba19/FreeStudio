#pragma once

#include "freestudio/core/Project.hpp"

#include <filesystem>
#include <optional>
#include <string>

namespace freestudio::studio {

/// A project on disk is a folder, `MyBeat.fsproj/`, with project.json and a samples/ folder
/// holding a copy of every audio file the project uses.
inline constexpr const char* kProjectSuffix = ".fsproj";

[[nodiscard]] std::string projectToJson(const core::Project& project);
[[nodiscard]] std::optional<core::Project> projectFromJson(const std::string& text, std::string* error = nullptr);

/// Copies samples from outside the folder into samples/ and points the project at the copies.
bool saveProject(core::Project& project, const std::filesystem::path& folder, std::string* error = nullptr);
[[nodiscard]] std::optional<core::Project> loadProject(const std::filesystem::path& folder, std::string* error = nullptr);

} // namespace freestudio::studio
