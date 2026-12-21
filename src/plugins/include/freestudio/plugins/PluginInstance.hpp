#pragma once

#include "freestudio/plugins/PluginInfo.hpp"

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace freestudio::plugins {

struct ParamInfo {
    std::uint32_t id = 0;     // CLAP param id, LV2 port index or VST3 ParamID
    std::string name;
    double minValue = 0.0;
    double maxValue = 1.0;
    double defaultValue = 0.0;
    bool stepped = false;
};

/// A short MIDI message at a frame offset inside the current block.
struct MidiEvent {
    std::uint32_t frame = 0;
    std::uint8_t bytes[3]{};
};

struct ParamChange {
    std::uint32_t frame = 0;
    std::uint32_t id = 0;
    double value = 0.0;
};

/// Everything a plugin sees for one block. Buffers are non-interleaved and owned by the caller.
/// Hosts treat the plugin as stereo in, stereo out; mono plugins get left only (a guess that
/// keeps v1 simple, see the design doc).
struct ProcessBlock {
    std::uint32_t frames = 0;
    const float* const* inputs = nullptr;  // 2 channels, may be null for instruments
    float* const* outputs = nullptr;       // 2 channels
    const MidiEvent* midi = nullptr;
    std::uint32_t midiCount = 0;
    const ParamChange* params = nullptr;
    std::uint32_t paramCount = 0;
    bool transportPlaying = false;
    double tempoBpm = 120.0;
};

/// One loaded plugin, whatever its format. Lives inside the sandbox host process
/// (freestudio-plugin-host); the DAW talks to it through SandboxedPlugin.
///
/// Threading follows CLAP's model, which is the strictest of the three formats:
/// activate/deactivate/state/params run on the host's main thread, process() on its audio thread.
class PluginInstance {
public:
    virtual ~PluginInstance() = default;

    [[nodiscard]] virtual const PluginInfo& info() const = 0;
    virtual bool activate(double sampleRate, std::uint32_t maxFrames, std::string& error) = 0;
    virtual void deactivate() = 0;
    /// Real-time safe.
    virtual void process(const ProcessBlock& block) noexcept = 0;

    [[nodiscard]] virtual std::vector<ParamInfo> parameters() const = 0;
    /// Current value as last seen by the host; for the UI, not real-time safe.
    [[nodiscard]] virtual std::optional<double> parameterValue(std::uint32_t id) const = 0;

    /// Opaque state blob, as written to the project's plugin-state/ folder.
    virtual std::optional<std::string> saveState() = 0;
    virtual bool loadState(const std::string& blob) = 0;

    /// Main-thread housekeeping (CLAP on_main_thread callbacks, LV2 worker replies). Cheap if idle.
    virtual void idle() {}
};

/// Loads a plugin in the current process. Only the sandbox host calls this; the DAW never
/// loads third-party code in its own address space.
std::unique_ptr<PluginInstance> loadPlugin(PluginFormat format, const std::string& id, const std::string& path,
                                           std::string& error);

} // namespace freestudio::plugins
