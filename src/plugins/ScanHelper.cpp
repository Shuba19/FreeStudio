// The scan side of freestudio-plugin-host: loads plugin code, so it never runs inside the DAW.
#include "freestudio/plugins/ClapHost.hpp"
#include "freestudio/plugins/HostProcess.hpp"
#include "freestudio/plugins/Lv2Host.hpp"
#include "freestudio/plugins/Vst3Host.hpp"
#include "freestudio/plugins/Vst3Scan.hpp"

#include <cstdio>

namespace freestudio::plugins {

int runScanHelper(PluginFormat format, const std::string& path)
{
    std::string error;
    std::vector<PluginInfo> found;
    switch (format) {
    case PluginFormat::Clap: found = scanClapFile(path, error); break;
    case PluginFormat::Lv2: found = scanLv2(error); break;
    case PluginFormat::Vst3:
        // moduleinfo.json first (no code runs); otherwise load the bundle, as most Linux builds
        // and yabridge's bridged Windows plugins ship without one.
        found = scanVst3Bundle(path, error);
        if (found.empty()) {
            error.clear();
            found = scanVst3BundleByLoading(path, error);
        }
        break;
    }
    for (const auto& p : found)
        std::printf("%s\n", serialize(p).c_str());
    if (!error.empty())
        std::printf("error\t%s\n", escapeField(error).c_str());
    std::fflush(stdout);
    return error.empty() || !found.empty() ? 0 : 2;
}

} // namespace freestudio::plugins
