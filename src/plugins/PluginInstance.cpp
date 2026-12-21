#include "freestudio/plugins/PluginInstance.hpp"

#include "freestudio/plugins/ClapHost.hpp"
#include "freestudio/plugins/Lv2Host.hpp"
#include "freestudio/plugins/Vst3Host.hpp"

namespace freestudio::plugins {

std::unique_ptr<PluginInstance> loadPlugin(PluginFormat format, const std::string& id, const std::string& path,
                                           std::string& error)
{
    switch (format) {
    case PluginFormat::Clap: return loadClapPlugin(id, path, error);
    case PluginFormat::Lv2: return loadLv2Plugin(id, error);
    case PluginFormat::Vst3: return loadVst3Plugin(id, path, error);
    }
    error = "unknown format";
    return nullptr;
}

} // namespace freestudio::plugins
