#include "freestudio/studio/PluginRack.hpp"

#include "freestudio/plugins/PackPlugins.hpp"
#include "freestudio/plugins/PluginScanner.hpp"
#include "freestudio/studio/StudioNode.hpp"

#include <functional>
#include <set>

namespace freestudio::studio {

namespace {
/// Calls f(id, key, state) for every plugin in the project.
template <typename P, typename F>
void forEachPlugin(P& project, F&& f)
{
    for (auto& c : project.channels)
        if (!c.deviceUri.starts_with("freestudio:"))
            f(c.id, c.deviceUri, c.pluginState);
    for (auto& m : project.mixer)
        for (auto& s : m.plugins)
            f(s.id, s.key, s.state);
}
} // namespace

PluginRack::PluginRack(StudioNode& node, const plugins::PluginRegistry& registry, int blockTimeoutMs)
    : node_(node), registry_(registry), timeoutMs_(blockTimeoutMs)
{
}

PluginRack::Entry PluginRack::start(const std::string& key, const std::string& state, std::string& error)
{
    Entry e{key, nullptr};
    const auto* info = registry_.find(key);
    if (!info) {
        error = key + " is not installed (rescan plugins if you just added it)";
        return e;
    }
    plugins::SandboxOptions o;
    o.helperPath = plugins::findHostExecutable();
    o.blockTimeoutMs = timeoutMs_;
    auto p = std::make_shared<plugins::SandboxedPlugin>(o);
    if (!p->load(info->format, info->id, info->path, error) || !node_.attachPlugin(p, error)) {
        error = info->name + ": " + error;
        return e;
    }
    if (!state.empty())
        if (const auto blob = plugins::base64Decode(state); !blob || !p->loadState(*blob, error))
            error = info->name + " did not accept its saved settings";
    e.plugin = std::move(p);
    return e;
}

std::vector<PluginRack::Problem> PluginRack::sync(const core::Project& project)
{
    std::vector<Problem> problems;
    std::set<std::string> used;
    forEachPlugin(project, [&](const std::string& id, const std::string& key, const std::string& state) {
        used.insert(id);
        if (const auto it = running_.find(id); it != running_.end() && it->second.key == key)
            return;
        std::string error;
        running_[id] = start(key, state, error);
        if (!error.empty())
            problems.push_back({id, error});
    });
    std::erase_if(running_, [&](const auto& kv) { return !used.contains(kv.first); });
    return problems;
}

bool PluginRack::needsLoading(const core::Project& project) const
{
    bool needed = false;
    forEachPlugin(project, [&](const std::string& id, const std::string& key, const std::string&) {
        const auto it = running_.find(id);
        needed = needed || it == running_.end() || it->second.key != key;
    });
    return needed;
}

std::shared_ptr<plugins::SandboxedPlugin> PluginRack::find(const std::string& id) const
{
    const auto it = running_.find(id);
    return it == running_.end() ? nullptr : it->second.plugin;
}

void PluginRack::captureState(core::Project& project) const
{
    forEachPlugin(project, [&](const std::string& id, const std::string&, std::string& state) {
        if (const auto p = find(id); p && p->state() == plugins::SandboxState::Running)
            if (const auto blob = p->saveState())
                state = plugins::base64Encode(*blob);
    });
}

} // namespace freestudio::studio
