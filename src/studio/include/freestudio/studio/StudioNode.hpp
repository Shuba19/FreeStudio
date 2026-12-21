#pragma once

#include "freestudio/core/Project.hpp"
#include "freestudio/engine/AudioGraph.hpp"
#include "freestudio/engine/SpscQueue.hpp"
#include "freestudio/engine/WorkerPool.hpp"
#include "freestudio/midi/PadMode.hpp"
#include "freestudio/plugins/SandboxedPlugin.hpp"
#include "freestudio/rig/LiveInput.hpp"
#include "freestudio/rig/Pedalboard.hpp"
#include "freestudio/studio/Deck.hpp"
#include "freestudio/studio/SampleBank.hpp"

#include <array>
#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace freestudio::studio {

/// What to play, next to the project itself.
struct PlayOptions {
    bool songMode = false;       ///< false = loop one pattern, true = play the playlist.
    std::string patternId;       ///< Pattern mode: which one.
    bool loop = true;            ///< Song mode: start over at the end.
    bool metronome = false;
};

/// Finds the running plugin for a channel or slot ID; nullptr if there is none.
using PluginLookup = std::function<std::shared_ptr<plugins::SandboxedPlugin>(const std::string& id)>;

/// The key a step button or a pad plays on this channel.
[[nodiscard]] std::uint8_t defaultKey(const core::Channel& channel) noexcept;

/// Plays a core::Project: sequencer, channel voices, pads, scratch deck and mixer in one graph node.
///
/// Threads: the UI thread owns the project and calls publish() after each edit, which compiles an
/// immutable snapshot and hands it over through a lock-free queue. Transport and notes go
/// through a command queue. One MIDI thread may call pushMidi(). process() runs on the audio
/// thread and never locks, allocates or frees. prepare() may run on the device watcher thread;
/// it and the rig editing calls share a mutex the audio thread never touches. Inside process(),
/// mixer strips are computed in parallel on a WorkerPool; the result is the same bit for bit.
class StudioNode final : public engine::Node {
public:
    static constexpr int kMaxChannels = 128;

    StudioNode();
    ~StudioNode() override;
    StudioNode(const StudioNode&) = delete;
    StudioNode& operator=(const StudioNode&) = delete;

    /// How many threads compute the mixer, the audio thread included. 0 = automatic, 1 = no helpers
    /// (what a new node starts with). Only while process() is not being called.
    void setThreads(int threads);
    [[nodiscard]] const engine::WorkerPool& workers() const noexcept { return *workers_; }

    // --- UI thread: project -------------------------------------------------------------
    /// Returns false when too many snapshots are in flight; call again from the next timer tick.
    bool publish(const core::Project& project, const PlayOptions& options, SampleBank& bank,
                 const PluginLookup& plugins = {});
    /// Loads each insert's rig from the project where it changed since the last call.
    void syncRigs(const core::Project& project);
    /// Runs `edit` on an insert's pedalboard and returns the rig as JSON for the project.
    std::string editRig(int insert, const std::function<void(rig::Pedalboard&)>& edit);
    /// Read access for the UI. Structure may only change through editRig() and syncRigs().
    [[nodiscard]] rig::Pedalboard& rig(int insert) { return *boards_[static_cast<std::size_t>(insert)]; }
    /// Makes sure a plugin is activated now and again whenever the sample rate changes.
    bool attachPlugin(const std::shared_ptr<plugins::SandboxedPlugin>& plugin, std::string& error);
    /// Frees what the audio thread has finished with. Call every ~50 ms.
    void collectGarbage();

    // --- UI thread: transport and playing -------------------------------------------------
    void play() { send({Command::Type::Play}); }
    /// Stops and returns to where playback started.
    void stop() { send({Command::Type::Stop}); }
    void seek(double ticks) { send({Command::Type::Seek, 0, 0, 0.0f, ticks}); }
    void noteOn(int channel, int key, float velocity) { send({Command::Type::NoteOn, channel, key, velocity}); }
    void noteOff(int channel, int key) { send({Command::Type::NoteOff, channel, key}); }
    /// Plays a sample straight to the master (browser preview). nullptr stops it.
    void preview(std::shared_ptr<const Sample> sample);
    void padPress(int pad, float velocity) { send({Command::Type::PadPress, pad, 0, velocity}); }
    void padRelease(int pad) { send({Command::Type::PadRelease, pad}); }
    void setPadBank(int bank) { send({Command::Type::PadBank, bank}); }
    void setNoteRepeat(bool on) { send({Command::Type::NoteRepeat, on}); }
    void setRepeatRate(midi::RepeatRate r) { send({Command::Type::RepeatRate, static_cast<int>(r)}); }
    void setSixteenLevels(bool on) { send({Command::Type::Levels, on}); }
    /// Keys from a MIDI keyboard play this channel.
    void setKeyboardChannel(int channel) { send({Command::Type::KeyboardChannel, channel}); }
    /// Swaps the controller profile; pad settings start over.
    void setController(const midi::ControllerProfile& profile);

    // --- MIDI thread ---
    bool pushMidi(const midi::MidiMessage& m) noexcept { return midiIn_.push(m); }

    // --- UI thread: feedback -----------------------------------------------------------------
    /// A note played by a person (pads, MIDI, keyboard), for recording.
    struct LiveNote {
        bool on = true;
        std::int16_t channel = 0;
        std::uint8_t key = 60;
        float velocity = 0.0f;
        double tick = 0.0;       ///< Position in the pattern or song.
        bool playing = false;
    };
    std::optional<LiveNote> popLiveNote() noexcept { return live_.pop(); }
    std::optional<midi::MidiMessage> popLed() noexcept { return ledOut_.pop(); }
    [[nodiscard]] bool playing() const noexcept { return tPlaying_.load(std::memory_order_relaxed); }
    [[nodiscard]] double position() const noexcept { return tPosition_.load(std::memory_order_relaxed); }
    /// Peak since the last call, side 0 = left.
    float takePeak(int insert, int side) noexcept
    {
        return tPeaks_[static_cast<std::size_t>(insert * 2 + side)].exchange(0.0f, std::memory_order_relaxed);
    }
    /// Counts the notes a channel has started, so the UI can flash on change.
    [[nodiscard]] std::uint32_t hits(int channel) const noexcept
    {
        return tHits_[static_cast<std::size_t>(channel)].load(std::memory_order_relaxed);
    }
    [[nodiscard]] float cpuLoad() const noexcept { return tLoad_.load(std::memory_order_relaxed); }
    std::optional<float> popScope() noexcept { return scope_.pop(); }
    struct PadStatus {
        std::uint16_t active = 0;   ///< Bit per pad.
        int bank = 0;
        bool noteRepeat = false, sixteenLevels = false;
    };
    [[nodiscard]] PadStatus padStatus() const noexcept;

    Deck deck;
    std::atomic<int> deckInsert{8};
    /// A guitar or microphone, played live through one insert's pedalboard and plugins.
    rig::LiveInputNode liveInput;
    std::atomic<int> liveInsert{-1};   ///< -1 = off.

    // --- engine::Node ---
    void prepare(double sampleRate, std::uint32_t maxFrames) override;
    void process(const engine::ProcessContext& ctx, std::span<float> left, std::span<float> right) noexcept override;

private:
    struct Snapshot;
    struct State;   // audio-thread state: voices and buffers

    struct Command {
        enum class Type : std::uint8_t {
            Play, Stop, Seek, NoteOn, NoteOff, Preview, PadPress, PadRelease, PadBank, NoteRepeat, RepeatRate,
            Levels, KeyboardChannel, Controller,
        };
        Type type = Type::Stop;
        int a = 0;
        int b = 0;
        float value = 0.0f;
        double ticks = 0.0;
        void* pointer = nullptr;
    };
    void send(const Command& c) { commands_.push(c); }

    void handleCommands() noexcept;
    void sequence(std::uint32_t frames) noexcept;
    void sequencePattern(const Snapshot& s, int pattern, double from, double to, double offset, double clipEnd,
                         double blockStart) noexcept;
    void startNote(int channel, int key, float velocity, bool slide, std::uint32_t frame, std::int32_t lengthFrames) noexcept;
    void endNote(int channel, int key, std::uint32_t frame) noexcept;
    void silence() noexcept;
    void playPadEvents(double blockStart) noexcept;
    void mix(const engine::ProcessContext& ctx, std::span<float> left, std::span<float> right) noexcept;

    // Shared
    engine::SpscQueue<Command, 1024> commands_;
    engine::SpscQueue<midi::MidiMessage, 1024> midiIn_;
    engine::SpscQueue<Snapshot*, 64> pending_, retired_;
    engine::SpscQueue<midi::PadController*, 16> retiredControllers_;
    engine::SpscQueue<LiveNote, 512> live_;
    engine::SpscQueue<midi::MidiMessage, 256> ledOut_;
    engine::SpscQueue<float, 1024> scope_;
    std::array<std::atomic<float>, core::kMaxInserts * 2> tPeaks_{};
    std::array<std::atomic<std::uint32_t>, kMaxChannels> tHits_{};
    std::atomic<double> tPosition_{0.0};
    std::atomic<bool> tPlaying_{false};
    std::atomic<float> tLoad_{0.0f};
    std::atomic<std::uint32_t> tPads_{0};

    // Control side
    std::mutex control_;   // never taken on the audio thread
    std::array<std::unique_ptr<rig::Pedalboard>, core::kMaxInserts> boards_;
    std::array<std::string, core::kMaxInserts> rigJson_;
    std::vector<std::weak_ptr<plugins::SandboxedPlugin>> attached_;
    std::vector<std::shared_ptr<const Sample>> previews_;
    int inFlight_ = 0;
    bool prepared_ = false;
    double sampleRate_ = 48000.0;
    std::uint32_t maxFrames_ = 0;

    // Audio side
    std::unique_ptr<engine::WorkerPool> workers_;
    Snapshot* current_ = nullptr;
    std::unique_ptr<State> state_;
};

} // namespace freestudio::studio
