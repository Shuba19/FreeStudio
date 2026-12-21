// Built when lilv is not found: LV2 plugins show up as unavailable instead of failing the build.
#include "freestudio/plugins/Lv2Host.hpp"

namespace freestudio::plugins {

bool lv2Available() { return false; }

std::vector<PluginInfo> scanLv2(std::string& error)
{
    error = "built without lilv, LV2 support is disabled";
    return {};
}

std::unique_ptr<PluginInstance> loadLv2Plugin(const std::string&, std::string& error)
{
    error = "built without lilv, LV2 support is disabled";
    return nullptr;
}

} // namespace freestudio::plugins
