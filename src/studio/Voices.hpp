#pragma once
// Private to the studio module: the sound generators behind channel-rack channels.

#include "freestudio/studio/SampleBank.hpp"

#include <array>
#include <cstdint>

namespace freestudio::studio {

enum class Instrument : std::uint8_t { Sampler, Bass808, Pluck, Plugin };

inline constexpr std::int32_t kHeld = -1;   ///< Note length when a finger is still on the key.

struct NoteStart {
    std::int16_t channel = 0;
    std::uint8_t key = 60;
    float velocity = 0.8f;
    bool slide = false;
    std::uint32_t frame = 0;          ///< Offset inside the current block.
    std::int32_t lengthFrames = kHeld;
};

/// What a voice needs to know about its channel. Same lifetime as the engine snapshot.
struct VoiceSetup {
    Instrument instrument = Instrument::Sampler;
    const Sample* sample = nullptr;   ///< Owned by the SampleBank for the whole session.
    float pitch = 0.0f, decay = 0.5f, tone = 0.5f;
    bool oneShot = true;
    int chokeGroup = 0;
};

/// A fixed pool of voices. Real-time safe throughout.
class VoicePool {
public:
    static constexpr std::size_t kVoices = 96;

    void prepare(double sampleRate) noexcept;
    void start(const NoteStart& n, const VoiceSetup& setup) noexcept;
    /// Ends held notes of a channel and key; key < 0 ends all of them.
    void release(int channel, int key, std::uint32_t frame) noexcept;
    /// Fades every matching voice out in a few ms. channel < 0 = everything.
    void cut(int channel, std::uint32_t frame, int exceptChannel = -1) noexcept;
    void cutGroup(int group, int exceptChannel, std::uint32_t frame) noexcept;

    /// Adds the voices of one channel, with a gain ramp across the block. Returns true if any sounded.
    /// Different channels may render on different threads at the same time.
    bool render(int channel, float* left, float* right, std::uint32_t frames, const float gainFrom[2],
                const float gainTo[2]) noexcept;
    [[nodiscard]] bool anyActive() const noexcept;

private:
    struct Voice {
        bool active = false;
        Instrument instrument = Instrument::Sampler;
        std::int16_t channel = 0;
        std::uint8_t key = 60;
        int group = 0;
        std::uint32_t age = 0;
        std::uint32_t startIn = 0;     // frames until it sounds
        std::int32_t offIn = kHeld;    // frames until release, kHeld = until told
        std::int32_t cutIn = -1;       // frames until the fast fade, -1 = none
        bool oneShot = true;
        float velocity = 0.0f;
        float env = 0.0f, envStep = 1.0f, release = 1.0f, cut = 1.0f;
        bool releasing = false, cutting = false;
        const Sample* sample = nullptr;
        double pos = 0.0, step = 1.0;
        // synths
        double phase[2]{};
        double hz = 0.0, hzTarget = 0.0;
        std::int32_t slideIn = -1;
        double slideHz = 0.0;
        std::int32_t slideOff = kHeld;
        std::uint8_t slideKey = 0;
        float pitchEnv = 0.0f, filterEnv = 0.0f, tone = 0.5f;
        float low[2]{}, band[2]{};
    };

    Voice& allocate() noexcept;
    [[nodiscard]] float perSample(float seconds) const noexcept;

    std::array<Voice, kVoices> voices_{};
    double sampleRate_ = 48000.0;
    std::uint32_t counter_ = 0;
};

} // namespace freestudio::studio
