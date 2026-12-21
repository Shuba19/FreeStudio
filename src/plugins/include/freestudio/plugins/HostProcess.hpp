#pragma once
// Entry points of freestudio-plugin-host, the only executable that loads third-party plugin code.
// Linked from freestudio::plugin_hosting, which the DAW itself never links.

#include "freestudio/plugins/PluginInfo.hpp"

#include <string>

namespace freestudio::plugins {

/// `freestudio-plugin-host --scan <format> <path>`: prints one serialized record per line
/// ("plugin\t..." or "error\t<message>") and exits.
int runScanHelper(PluginFormat format, const std::string& path);

/// `freestudio-plugin-host --sandbox`: hosts one plugin, talking to the DAW over fds 3 and 4.
int runSandboxHost();

} // namespace freestudio::plugins
