#pragma once

#include "freestudio/core/Project.hpp"
#include "freestudio/engine/AudioGraph.hpp"
#include "freestudio/io/AudioDeviceManager.hpp"
#include "freestudio/io/AudioSettings.hpp"
#include "freestudio/midi/MidiBackend.hpp"
#include "freestudio/midi/MidiLearn.hpp"
#include "freestudio/plugins/PluginRegistry.hpp"
#include "freestudio/studio/PluginRack.hpp"
#include "freestudio/studio/SampleBank.hpp"
#include "freestudio/studio/StudioNode.hpp"

#include <QElapsedTimer>
#include <QObject>
#include <QString>
#include <QTimer>

#include <functional>
#include <memory>
#include <thread>
#include <vector>

namespace freestudio::app {

/// The application behind the window: the open project, its undo history, the engine that plays
/// it, audio and MIDI devices, and what is selected. Panels read from it and change the project
/// only through edit(). Lives on the UI thread.
class Studio final : public QObject {
    Q_OBJECT
public:
    explicit Studio(QObject* parent = nullptr);
    ~Studio() override;

    // --- project ---
    [[nodiscard]] const core::Project& project() const { return project_; }
    /// Applies a change, records it for undo and sends it to the engine. Edits with the same
    /// non-empty `merge` key in quick succession (a knob drag) become one undo step.
    void edit(const QString& label, const std::function<void(core::Project&)>& change, const QString& merge = {});
    void undo();
    void redo();
    [[nodiscard]] QString undoLabel() const { return undo_.empty() ? QString() : undo_.back().label; }
    [[nodiscard]] QString redoLabel() const { return redo_.empty() ? QString() : redo_.back().label; }

    void newProject();
    void openDemo();
    bool open(const QString& folder);
    bool save(const QString& folder);
    [[nodiscard]] QString folder() const { return folder_; }
    [[nodiscard]] QString title() const;
    [[nodiscard]] bool modified() const { return modified_; }

    // --- selection ---
    [[nodiscard]] int channelIndex() const { return channel_; }
    [[nodiscard]] const core::Channel* channel() const;
    void selectChannel(int index);
    [[nodiscard]] const core::Pattern& pattern() const;
    [[nodiscard]] int patternIndex() const;
    void selectPattern(int index);
    [[nodiscard]] int insert() const { return insert_; }
    void selectInsert(int index);

    // --- common edits, shared by panels, menus and drag and drop ---
    void addSampler(const std::string& source);
    void addSynth(const std::string& deviceUri);
    void addPluginChannel(const plugins::PluginInfo& info);
    void addPluginEffect(const plugins::PluginInfo& info);
    void replaceSample(int channel, const std::string& source);
    void removeChannel(int index);
    void duplicateChannel(int index);
    void moveChannel(int from, int to);
    int addPattern(bool copyCurrent = false);
    void removePattern(int index);
    void editPattern(const QString& label, const std::function<void(core::Pattern&)>& change, const QString& merge = {});
    void editChannel(int index, const QString& label, const std::function<void(core::Channel&)>& change, const QString& merge = {});
    void editInsert(int index, const QString& label, const std::function<void(core::MixerInsert&)>& change, const QString& merge = {});
    /// Turns a mixer pot or fader. Moving one that is automated switches its lane off.
    void setStripParam(int insert, core::StripParam param, double value, const QString& merge = {});
    /// What the pot shows: the automation at the playhead in song mode, else its own setting.
    [[nodiscard]] double stripValue(int insert, core::StripParam param) const;
    /// Adds an automation lane that starts as a flat line at the current value.
    void automate(int insert, core::StripParam param);

    /// Inserts a track at a position (negative = last) and selects its channel and strip.
    /// Returns its index, or -1 when the mixer is full.
    int addTrack(core::TrackKind kind, int at = -1, const QString& name = {});
    void removeTrack(int index);
    /// Puts another instrument on a channel; its notes stay. `uri` is a built-in or a plugin key.
    void setInstrument(int channel, const std::string& uri, const QString& name);
    /// Changes an insert's pedalboard structure or settings.
    void editRig(int insert, const QString& label, const std::function<void(rig::Pedalboard&)>& change, const QString& merge = {});

    // --- transport ---
    void togglePlay();
    void stop();
    void seek(double ticks);
    void setSongMode(bool song);
    [[nodiscard]] bool songMode() const { return options_.songMode; }
    void setRecording(bool on);
    [[nodiscard]] bool recording() const { return recording_; }
    void setMetronome(bool on);
    [[nodiscard]] bool metronome() const { return options_.metronome; }
    void setLoop(bool on);
    [[nodiscard]] bool loop() const { return options_.loop; }
    [[nodiscard]] bool playing() const { return node_->playing(); }
    /// Position inside what is shown: pattern ticks in pattern mode, song ticks in song mode.
    [[nodiscard]] double position() const { return node_->position(); }
    /// Where the current pattern's playhead is, or -1 when it is not sounding.
    [[nodiscard]] double patternPosition() const;

    // --- devices ---
    studio::StudioNode& node() { return *node_; }
    studio::SampleBank& bank() { return bank_; }
    io::AudioDeviceManager& audio() { return devices_; }
    void openAudio(const io::AudioConfig& config, bool remember);
    /// Opens inputs 1 and 2 unless two inputs are open (the turntable needs them).
    void needInputs();
    /// Plays the sound card input through an insert's effects; -1 stops. Not saved with the
    /// project: opening someone's beat must never open the microphone.
    void setLiveInsert(int insert);
    [[nodiscard]] int liveInsert() const { return node_->liveInsert.load(); }
    /// Opens another input for live playing.
    void pickInput(const rig::InputChoice& choice);
    [[nodiscard]] QString midiName() const { return midiName_; }

    plugins::PluginRegistry& registry() { return registry_; }
    void saveRegistryChoices();
    void scanPlugins(bool force);
    [[nodiscard]] bool scanning() const { return scanning_; }
    std::shared_ptr<plugins::SandboxedPlugin> plugin(const std::string& id) const { return rack_->find(id); }

    /// The next MIDI control that moves will drive `target`; empty cancels.
    void learnMidi(const QString& target);
    void forgetMidi(const QString& target);
    [[nodiscard]] QString learning() const { return learning_; }

    /// Renders to a 32-bit float WAV. Returns an error message, or empty on success.
    QString exportWav(const QString& path, bool song, double sampleRate, const std::function<bool(double)>& progress);

Q_SIGNALS:
    void projectChanged();     ///< Any edit, undo or load.
    void selectionChanged();
    void transportChanged();
    void devicesChanged();
    void pluginsChanged();
    void tick();               ///< About 30 times a second, for meters and playheads.
    void automationAdded(int insert);
    void message(const QString& text);

private:
    struct Step {
        QString label, merge;
        core::Project project;
    };
    void changed();
    void resetRouting();
    void load(core::Project p, const QString& folder);
    void clampSelection();
    void flush();
    void onTick();
    void record(const studio::StudioNode::LiveNote& n);
    void commitRecorded(bool all);
    void openMidi();
    void connectMidiPorts();
    void applyControl(const QString& target, double value);
    void saveMidiMap();

    core::Project project_;
    std::vector<Step> undo_, redo_;
    QElapsedTimer lastEdit_;
    QString folder_;
    bool modified_ = false;
    int channel_ = 0, insert_ = 1;
    std::string patternId_;

    studio::SampleBank bank_;
    plugins::PluginRegistry registry_;
    studio::StudioNode* node_ = nullptr;   // owned by graph_
    engine::AudioGraph graph_;
    std::unique_ptr<studio::PluginRack> rack_;
    std::unique_ptr<io::GraphCallback> callback_;
    io::AudioDeviceManager devices_;
    studio::PlayOptions options_;
    bool dirty_ = false;

    struct Recorded {
        std::string channel, pattern;
        core::Note note;
        double tick = 0.0;
        QElapsedTimer age;
        bool held = true, melodic = false;
    };
    std::vector<Recorded> recorded_;
    bool recording_ = false;

    std::unique_ptr<midi::MidiBackend> midi_;
    midi::ProfileLibrary profiles_;
    engine::SpscQueue<midi::MidiMessage, 1024> learnIn_;
    midi::MidiLearn learn_;
    QString learning_, midiName_;

    std::thread scanner_;
    bool scanning_ = false;
    QTimer timer_;
    int ticks_ = 0;
};

[[nodiscard]] QString qs(const std::string& s);

} // namespace freestudio::app
