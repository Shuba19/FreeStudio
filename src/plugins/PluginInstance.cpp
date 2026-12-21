#include "beatloom/plugins/PluginInstance.hpp"

#include "beatloom/plugins/ClapHost.hpp"
#include "beatloom/plugins/Lv2Host.hpp"

namespace beatloom::plugins {

std::unique_ptr<PluginInstance> loadPlugin(PluginFormat format, const std::string& id, const std::string& path,
                                           std::string& error)
{
    switch (format) {
    case PluginFormat::Clap: return loadClapPlugin(id, path, error);
    case PluginFormat::Lv2: return loadLv2Plugin(id, error);
    case PluginFormat::Vst3:
        error = "VST3 plugins are listed but not hosted yet (planned next, see the plugin hosting design)";
        return nullptr;
    }
    error = "unknown format";
    return nullptr;
}

} // namespace beatloom::plugins
