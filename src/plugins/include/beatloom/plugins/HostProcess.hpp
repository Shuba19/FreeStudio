#pragma once
// Entry points of beatloom-plugin-host, the only executable that loads third-party plugin code.
// Linked from beatloom::plugin_hosting, which the DAW itself never links.

#include "beatloom/plugins/PluginInfo.hpp"

#include <string>

namespace beatloom::plugins {

/// `beatloom-plugin-host --scan <format> <path>`: prints one serialized record per line
/// ("plugin\t..." or "error\t<message>") and exits.
int runScanHelper(PluginFormat format, const std::string& path);

/// `beatloom-plugin-host --sandbox`: hosts one plugin, talking to the DAW over fds 3 and 4.
int runSandboxHost();

} // namespace beatloom::plugins
