#pragma once

#include "freestudio/plugins/PluginInfo.hpp"

#include <string>
#include <string_view>
#include <vector>

namespace freestudio::plugins {

/// Lists the audio processor classes of a .vst3 bundle from Contents/Resources/moduleinfo.json.
/// No plugin code runs. Bundles without that file report an error and are listed as unscanned.
std::vector<PluginInfo> scanVst3Bundle(const std::string& bundlePath, std::string& error);

/// Exposed for tests.
std::vector<PluginInfo> parseVst3ModuleInfo(std::string_view json, const std::string& bundlePath, std::string& error);

} // namespace freestudio::plugins
