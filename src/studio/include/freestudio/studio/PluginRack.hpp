#pragma once

#include "freestudio/core/Project.hpp"
#include "freestudio/plugins/PluginRegistry.hpp"
#include "freestudio/plugins/SandboxedPlugin.hpp"

#include <map>
#include <memory>
#include <string>
#include <vector>

namespace freestudio::studio {

class StudioNode;

/// The running plugins of a project: one sandboxed process per plugin channel and effect slot.
/// UI thread only. Loading starts a process and can take a moment.
class PluginRack {
public:
    struct Problem {
        std::string id;        // channel or slot
        std::string message;
    };

    PluginRack(StudioNode& node, const plugins::PluginRegistry& registry, int blockTimeoutMs = 20);

    /// Starts what the project needs and is not running yet, and drops what it no longer uses.
    /// A plugin that fails is reported once and stays silent until restart().
    std::vector<Problem> sync(const core::Project& project);
    /// True when sync() would have to start something.
    [[nodiscard]] bool needsLoading(const core::Project& project) const;
    [[nodiscard]] std::shared_ptr<plugins::SandboxedPlugin> find(const std::string& id) const;
    /// Copies each running plugin's state into the project, before saving or exporting.
    void captureState(core::Project& project) const;

private:
    struct Entry {
        std::string key;
        std::shared_ptr<plugins::SandboxedPlugin> plugin;   // null when loading failed
    };
    Entry start(const std::string& key, const std::string& state, std::string& error);

    StudioNode& node_;
    const plugins::PluginRegistry& registry_;
    int timeoutMs_;
    std::map<std::string, Entry> running_;
};

} // namespace freestudio::studio
