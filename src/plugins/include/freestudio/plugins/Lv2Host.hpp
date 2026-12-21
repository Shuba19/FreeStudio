#pragma once

#include "freestudio/plugins/PluginInstance.hpp"

#include <memory>
#include <string>
#include <vector>

namespace freestudio::plugins {

/// True when this build links lilv. Without it, LV2 plugins are listed as unavailable.
bool lv2Available();

/// Reads every LV2 bundle on LV2_PATH (Turtle metadata only, no plugin code runs).
std::vector<PluginInfo> scanLv2(std::string& error);

std::unique_ptr<PluginInstance> loadLv2Plugin(const std::string& uri, std::string& error);

} // namespace freestudio::plugins
