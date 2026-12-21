#include "freestudio/studio/Render.hpp"

#include "freestudio/studio/PluginRack.hpp"

#include <algorithm>

namespace freestudio::studio {

RenderResult renderProject(const core::Project& project, PlayOptions options, SampleBank& bank,
                           const plugins::PluginRegistry& registry, double sampleRate, double tailSeconds,
                           const std::function<bool(double)>& progress, int threads)
{
    constexpr std::uint32_t kBlock = 256;
    RenderResult out;
    out.sampleRate = sampleRate;
    options.metronome = false;
    options.loop = true;   // play the whole length, then stop below

    core::Project song = project;
    song.loopStart = song.loopEnd = 0;
    StudioNode node;
    node.setThreads(threads);
    PluginRack rack(node, registry, 5000);   // nothing has to keep up with a sound card here
    node.prepare(sampleRate, kBlock);
    for (const auto& p : rack.sync(song))
        out.warnings.push_back(p.message);
    node.syncRigs(song);
    node.publish(song, options, bank, [&](const std::string& id) { return rack.find(id); });

    core::Ticks length = song.songLength();
    if (!options.songMode) {
        const auto* p = song.pattern(options.patternId);
        length = p ? p->length : 0;
    }
    if (length <= 0) {
        out.warnings.emplace_back("there is nothing to render");
        return out;
    }
    const auto body = static_cast<std::size_t>(song.ticksToSeconds(length) * sampleRate);
    const auto total = body + static_cast<std::size_t>(std::max(0.0, tailSeconds) * sampleRate);
    out.left.assign(total, 0.0f);
    out.right.assign(total, 0.0f);

    node.play();
    bool stopped = false;
    for (std::size_t pos = 0; pos < total;) {
        auto n = std::min<std::size_t>(kBlock, total - pos);
        if (!stopped && pos < body)
            n = std::min(n, body - pos);   // end the block exactly where the song ends
        if (!stopped && pos >= body) {
            // Empty the song instead of stopping, so held notes and echoes ring out.
            core::Project silent = song;
            silent.playlist.clear();
            for (auto& p : silent.patterns)
                p.lanes.clear();
            node.publish(silent, options, bank, [&](const std::string& id) { return rack.find(id); });
            stopped = true;
        }
        engine::ProcessContext ctx{sampleRate, static_cast<std::uint32_t>(n)};
        node.process(ctx, std::span(out.left.data() + pos, n), std::span(out.right.data() + pos, n));
        pos += n;
        if ((pos / kBlock) % 64 == 0) {
            node.collectGarbage();
            if (progress && !progress(static_cast<double>(pos) / static_cast<double>(total))) {
                out.cancelled = true;
                return out;
            }
        }
    }
    return out;
}

} // namespace freestudio::studio
