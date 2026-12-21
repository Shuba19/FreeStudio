#pragma once

#include "beatloom/plugins/PluginInstance.hpp"

#include <memory>
#include <string>
#include <vector>

namespace beatloom::plugins {

/// Loads the .clap file and lists its plugins. Runs plugin code, so only the scan helper calls it.
std::vector<PluginInfo> scanClapFile(const std::string& path, std::string& error);

std::unique_ptr<PluginInstance> loadClapPlugin(const std::string& id, const std::string& path, std::string& error);

} // namespace beatloom::plugins
