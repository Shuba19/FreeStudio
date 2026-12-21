// The scan side of beatloom-plugin-host: loads plugin code, so it never runs inside the DAW.
#include "beatloom/plugins/ClapHost.hpp"
#include "beatloom/plugins/HostProcess.hpp"
#include "beatloom/plugins/Lv2Host.hpp"
#include "beatloom/plugins/Vst3Scan.hpp"

#include <cstdio>

namespace beatloom::plugins {

int runScanHelper(PluginFormat format, const std::string& path)
{
    std::string error;
    std::vector<PluginInfo> found;
    switch (format) {
    case PluginFormat::Clap: found = scanClapFile(path, error); break;
    case PluginFormat::Lv2: found = scanLv2(error); break;
    case PluginFormat::Vst3: found = scanVst3Bundle(path, error); break;
    }
    for (const auto& p : found)
        std::printf("%s\n", serialize(p).c_str());
    if (!error.empty())
        std::printf("error\t%s\n", escapeField(error).c_str());
    std::fflush(stdout);
    return error.empty() || !found.empty() ? 0 : 2;
}

} // namespace beatloom::plugins
