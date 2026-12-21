#pragma once

#include "freestudio/plugins/PluginInstance.hpp"

#include <memory>
#include <string>
#include <vector>

namespace freestudio::plugins {

/// Lists a .vst3 bundle's audio processors by loading it. Used by the scan helper for bundles
/// without moduleinfo.json, which includes most Linux builds and yabridge-bridged Windows plugins.
std::vector<PluginInfo> scanVst3BundleByLoading(const std::string& bundle, std::string& error);

/// `id` is the class id as 32 hex digits, as the scanner records it.
std::unique_ptr<PluginInstance> loadVst3Plugin(const std::string& id, const std::string& bundle, std::string& error);

} // namespace freestudio::plugins
