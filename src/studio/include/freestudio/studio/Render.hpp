#pragma once

#include "freestudio/core/Project.hpp"
#include "freestudio/plugins/PluginRegistry.hpp"
#include "freestudio/studio/StudioNode.hpp"

#include <functional>
#include <string>
#include <vector>

namespace freestudio::studio {

struct RenderResult {
    std::vector<float> left, right;
    double sampleRate = 48000.0;
    std::vector<std::string> warnings;
    bool cancelled = false;
};

/// Renders the song (or one pass of a pattern) as fast as possible, plus `tailSeconds` for reverb
/// to ring out. Uses its own engine, so live playback is not disturbed. `progress` gets 0..1 and
/// returns false to cancel. `threads` as in StudioNode::setThreads(); it does not change the result.
[[nodiscard]] RenderResult renderProject(const core::Project& project, PlayOptions options, SampleBank& bank,
                                         const plugins::PluginRegistry& registry, double sampleRate = 48000.0,
                                         double tailSeconds = 3.0, const std::function<bool(double)>& progress = {},
                                         int threads = 0);

} // namespace freestudio::studio
