#include "Studio.hpp"

#include "freestudio/io/WavWriter.hpp"
#include "freestudio/midi/PadMode.hpp"
#include "freestudio/plugins/PluginScanner.hpp"
#include "freestudio/studio/ProjectFile.hpp"
#include "freestudio/studio/Render.hpp"
#include "freestudio/studio/Templates.hpp"

#include <QCursor>
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QSettings>
#include <QStandardPaths>

#include <algorithm>
#include <cmath>
#include <optional>

namespace freestudio::app {

namespace {
constexpr std::size_t kMaxUndo = 200;

QString configFile(const char* name)
{
    return QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation) + "/freestudio/" + name;
}
} // namespace

QString qs(const std::string& s) { return QString::fromStdString(s); }

Studio::Studio(QObject* parent) : QObject(parent)
{
    auto node = std::make_unique<studio::StudioNode>();
    node_ = node.get();
    graph_.addNode(std::move(node));
    graph_.send({engine::EngineCommand::Type::Play, 0.0f});   // the node has its own transport

    registry_.loadCache(plugins::PluginRegistry::defaultCachePath());
    registry_.loadPrefs(plugins::PluginRegistry::defaultPrefsPath());
    rack_ = std::make_unique<studio::PluginRack>(*node_, registry_, 10);

    QFile map(configFile("midi-map.json"));
    if (map.open(QIODevice::ReadOnly))
        if (const auto json = midi::json::parse(map.readAll().toStdString()))
            if (auto learned = midi::MidiLearn::fromJson(*json))
                learn_ = std::move(*learned);

    devices_.setListener([this](const io::AudioDeviceManager::Event& e) {   // called on the watcher thread
        using Type = io::AudioDeviceManager::Event::Type;
        const auto text = e.type == Type::DeviceLost    ? QString("Audio device lost. Waiting for it to come back.")
                          : e.type == Type::Reconnected ? QString("Audio device is back.")
                                                        : QString();
        QMetaObject::invokeMethod(this, [this, text] {
            if (!text.isEmpty())
                Q_EMIT message(text);
            Q_EMIT devicesChanged();
        }, Qt::QueuedConnection);
    });

    load(studio::demoBeat(), {});
    openAudio(io::loadAudioConfig(io::defaultAudioSettingsPath()).value_or(io::AudioConfig{}), false);
    openMidi();
    if (auto s = bank_.get("builtin:vox"))
        node_->deck.load(std::move(s));

    connect(&timer_, &QTimer::timeout, this, &Studio::onTick);
    timer_.setTimerType(Qt::PreciseTimer);
    timer_.start(16);
    if (registry_.plugins().empty())
        scanPlugins(false);
}

Studio::~Studio()
{
    timer_.stop();
    if (midi_)
        midi_->close();
    devices_.setListener({});
    devices_.stopWatching();
    devices_.close();
    if (scanner_.joinable())
        scanner_.join();
    rack_.reset();
}

// ------------------------------------------------------------------ project

void Studio::edit(const QString& label, const std::function<void(core::Project&)>& change, const QString& merge)
{
    core::Project before = project_;
    change(project_);
    if (project_ == before)
        return;
    const bool merges = !merge.isEmpty() && !undo_.empty() && undo_.back().merge == merge && redo_.empty() &&
                        lastEdit_.isValid() && lastEdit_.elapsed() < 1200;
    if (!merges) {
        undo_.push_back({label, merge, std::move(before)});
        if (undo_.size() > kMaxUndo)
            undo_.erase(undo_.begin());
    }
    redo_.clear();
    lastEdit_.start();
    modified_ = true;
    changed();
}

void Studio::changed()
{
    clampSelection();
    node_->syncRigs(project_);   // now, because panels draw the live pedalboards
    if (!dirty_) {
        dirty_ = true;
        QTimer::singleShot(0, this, &Studio::flush);   // several edits in one event become one snapshot
    }
    Q_EMIT projectChanged();
}

void Studio::flush()
{
    if (!dirty_)
        return;
    if (rack_->needsLoading(project_)) {
        QGuiApplication::setOverrideCursor(QCursor(Qt::WaitCursor));
        const auto problems = rack_->sync(project_);
        QGuiApplication::restoreOverrideCursor();
        for (const auto& p : problems)
            Q_EMIT message(qs(p.message));
        Q_EMIT projectChanged();
    } else {
        (void)rack_->sync(project_);   // drops plugins that are no longer used
    }
    options_.patternId = patternId_;
    dirty_ = !node_->publish(project_, options_, bank_, [this](const std::string& id) { return rack_->find(id); });
}

/// Strip numbers mean something else now: a microphone must not land on a stranger's channel.
void Studio::resetRouting()
{
    if (liveInsert() >= core::kFixedInserts || static_cast<std::size_t>(std::max(0, liveInsert())) >= project_.mixer.size())
        setLiveInsert(-1);
    if (node_->deckInsert.load() >= core::kFixedInserts)
        node_->deckInsert.store(8);
}

void Studio::undo()
{
    if (undo_.empty())
        return;
    auto step = std::move(undo_.back());
    undo_.pop_back();
    std::swap(step.project, project_);
    if (step.project.mixer.size() != project_.mixer.size())
        resetRouting();
    redo_.push_back(std::move(step));
    modified_ = true;
    changed();
    Q_EMIT selectionChanged();
}

void Studio::redo()
{
    if (redo_.empty())
        return;
    auto step = std::move(redo_.back());
    redo_.pop_back();
    std::swap(step.project, project_);
    if (step.project.mixer.size() != project_.mixer.size())
        resetRouting();
    undo_.push_back(std::move(step));
    modified_ = true;
    changed();
    Q_EMIT selectionChanged();
}

void Studio::load(core::Project p, const QString& folder)
{
    project_ = std::move(p);
    resetRouting();
    folder_ = folder;
    undo_.clear();
    redo_.clear();
    recorded_.clear();
    modified_ = false;
    channel_ = 0;
    // Start on a strip that has effects, so the pedalboard has something to show.
    insert_ = 1;
    for (std::size_t i = 1; i < core::kReverbInsert && i < project_.mixer.size(); ++i)
        if (!project_.mixer[i].rig.empty() || !project_.mixer[i].plugins.empty()) {
            insert_ = static_cast<int>(i);
            break;
        }
    patternId_ = project_.patterns.front().id;
    node_->stop();
    node_->seek(0);
    changed();
    node_->setKeyboardChannel(channel_);
    Q_EMIT selectionChanged();
}

void Studio::newProject() { load(studio::starterKit(), {}); }
void Studio::openDemo() { load(studio::demoBeat(), {}); }

bool Studio::open(const QString& folder)
{
    std::string error;
    auto p = studio::loadProject(folder.toStdString(), &error);
    if (!p) {
        Q_EMIT message(qs(error));
        return false;
    }
    QStringList missing;
    const auto check = [&](const std::string& s) {
        if (!s.empty() && !bank_.get(s))
            missing << qs(studio::sampleDisplayName(s));
    };
    for (const auto& c : p->channels)
        check(c.sample);
    for (const auto& c : p->playlist)
        check(c.sample);
    load(std::move(*p), folder);
    if (!missing.isEmpty())
        Q_EMIT message("Missing or unreadable samples: " + missing.join(", "));
    return true;
}

bool Studio::save(const QString& folder)
{
    std::string error;
    rack_->captureState(project_);
    if (!studio::saveProject(project_, folder.toStdString(), &error)) {
        Q_EMIT message("Not saved: " + qs(error));
        return false;
    }
    folder_ = folder;
    modified_ = false;
    changed();
    return true;
}

QString Studio::title() const
{
    if (folder_.isEmpty())
        return "Untitled beat";
    auto name = QFileInfo(folder_).fileName();
    if (name.endsWith(studio::kProjectSuffix))
        name.chop(static_cast<int>(qstrlen(studio::kProjectSuffix)));
    return name;
}

// ------------------------------------------------------------------ selection

void Studio::clampSelection()
{
    channel_ = std::clamp(channel_, 0, std::max(0, static_cast<int>(project_.channels.size()) - 1));
    insert_ = std::clamp(insert_, 0, static_cast<int>(project_.mixer.size()) - 1);
    if (!project_.pattern(patternId_))
        patternId_ = project_.patterns.front().id;
}

const core::Channel* Studio::channel() const
{
    return static_cast<std::size_t>(channel_) < project_.channels.size() ? &project_.channels[static_cast<std::size_t>(channel_)]
                                                                         : nullptr;
}

void Studio::selectChannel(int index)
{
    channel_ = index;
    clampSelection();
    if (const auto* c = channel())
        insert_ = c->insert;
    node_->setKeyboardChannel(channel_);
    Q_EMIT selectionChanged();
}

const core::Pattern& Studio::pattern() const
{
    const auto* p = project_.pattern(patternId_);
    return p ? *p : project_.patterns.front();
}

int Studio::patternIndex() const { return static_cast<int>(&pattern() - project_.patterns.data()); }

void Studio::selectPattern(int index)
{
    if (index < 0 || index >= static_cast<int>(project_.patterns.size()))
        return;
    patternId_ = project_.patterns[static_cast<std::size_t>(index)].id;
    changed();
    Q_EMIT selectionChanged();
}

void Studio::selectInsert(int index)
{
    insert_ = index;
    clampSelection();
    Q_EMIT selectionChanged();
}

// ------------------------------------------------------------------ common edits

void Studio::addSampler(const std::string& source)
{
    std::string error;
    if (!bank_.get(source, &error)) {
        Q_EMIT message("Could not load " + qs(studio::sampleDisplayName(source)) + ": " + qs(error));
        return;
    }
    edit("Add " + qs(studio::sampleDisplayName(source)), [&](core::Project& p) {
        p.channels.push_back(studio::samplerChannel(source, studio::paletteColor(p.channels.size()), 5));
    });
    selectChannel(static_cast<int>(project_.channels.size()) - 1);
}

void Studio::addSynth(const std::string& deviceUri)
{
    core::Channel c;
    c.id = core::newId();
    c.deviceUri = deviceUri;
    c.name = deviceUri == "freestudio:808" ? "808" : "Pluck";
    c.color = studio::paletteColor(project_.channels.size());
    c.insert = deviceUri == "freestudio:808" ? 3 : 6;
    c.volume = 0.68f;
    c.oneShot = false;
    c.pianoRoll = true;
    edit("Add " + qs(c.name), [&](core::Project& p) { p.channels.push_back(c); });
    selectChannel(static_cast<int>(project_.channels.size()) - 1);
}

void Studio::addPluginChannel(const plugins::PluginInfo& info)
{
    core::Channel c;
    c.id = core::newId();
    c.deviceUri = info.key();
    c.name = info.name;
    c.color = studio::paletteColor(project_.channels.size());
    c.insert = 6;
    c.oneShot = false;
    c.pianoRoll = true;
    edit("Add " + qs(info.name), [&](core::Project& p) { p.channels.push_back(c); });
    selectChannel(static_cast<int>(project_.channels.size()) - 1);
}

void Studio::addPluginEffect(const plugins::PluginInfo& info)
{
    editInsert(insert_, "Add " + qs(info.name),
               [&](core::MixerInsert& m) { m.plugins.push_back({core::newId(), info.key(), info.name, {}, false}); });
}

void Studio::replaceSample(int index, const std::string& source)
{
    std::string error;
    if (!bank_.get(source, &error)) {
        Q_EMIT message("Could not load " + qs(studio::sampleDisplayName(source)) + ": " + qs(error));
        return;
    }
    editChannel(index, "Replace sample", [&](core::Channel& c) {
        c.deviceUri = "freestudio:sampler";
        c.sample = source;
        c.name = studio::sampleDisplayName(source);
    });
}

void Studio::removeChannel(int index)
{
    if (const int t = project_.trackOfChannel(project_.channels[static_cast<std::size_t>(index)].id); t >= 0) {
        Q_EMIT message("This is the instrument of track \"" + qs(project_.tracks[static_cast<std::size_t>(t)].name) + "\". Delete the track to remove it.");
        return;
    }
    edit("Delete channel", [&](core::Project& p) {
        const auto id = p.channels[static_cast<std::size_t>(index)].id;
        p.channels.erase(p.channels.begin() + index);
        for (auto& pat : p.patterns)
            std::erase_if(pat.lanes, [&](const auto& l) { return l.channelId == id; });
    });
    selectChannel(std::min(index, static_cast<int>(project_.channels.size()) - 1));
}

void Studio::duplicateChannel(int index)
{
    edit("Duplicate channel", [&](core::Project& p) {
        auto copy = p.channels[static_cast<std::size_t>(index)];
        const auto from = copy.id;
        copy.id = core::newId();
        copy.name += " copy";
        for (auto& pat : p.patterns)
            if (const auto* l = pat.lane(from)) {
                auto notes = l->notes;   // laneFor() below may move the lanes
                pat.laneFor(copy.id).notes = std::move(notes);
            }
        p.channels.insert(p.channels.begin() + index + 1, std::move(copy));
    });
    selectChannel(index + 1);
}

void Studio::moveChannel(int from, int to)
{
    to = std::clamp(to, 0, static_cast<int>(project_.channels.size()) - 1);
    if (from == to)
        return;
    edit("Move channel", [&](core::Project& p) {
        auto c = std::move(p.channels[static_cast<std::size_t>(from)]);
        p.channels.erase(p.channels.begin() + from);
        p.channels.insert(p.channels.begin() + to, std::move(c));
    });
    selectChannel(to);
}

int Studio::addPattern(bool copyCurrent)
{
    core::Pattern n = pattern();
    if (!copyCurrent)
        n.lanes.clear();
    n.id = core::newId();
    n.name = copyCurrent ? n.name + " copy" : "Pattern " + std::to_string(project_.patterns.size() + 1);
    edit(copyCurrent ? "Duplicate pattern" : "New pattern", [&](core::Project& p) { p.patterns.push_back(n); });
    const int index = static_cast<int>(project_.patterns.size()) - 1;
    selectPattern(index);
    return index;
}

void Studio::removePattern(int index)
{
    if (project_.patterns.size() < 2)
        return;
    edit("Delete pattern", [&](core::Project& p) {
        const auto id = p.patterns[static_cast<std::size_t>(index)].id;
        std::erase_if(p.playlist, [&](const core::Clip& c) { return c.sample.empty() && c.patternId == id; });
        p.patterns.erase(p.patterns.begin() + index);
    });
    Q_EMIT selectionChanged();
}

void Studio::editPattern(const QString& label, const std::function<void(core::Pattern&)>& change, const QString& merge)
{
    edit(label, [&](core::Project& p) {
        if (auto* pat = p.pattern(patternId_))
            change(*pat);
    }, merge);
}

void Studio::editChannel(int index, const QString& label, const std::function<void(core::Channel&)>& change, const QString& merge)
{
    edit(label, [&](core::Project& p) {
        if (index >= 0 && static_cast<std::size_t>(index) < p.channels.size())
            change(p.channels[static_cast<std::size_t>(index)]);
    }, merge);
}

void Studio::editInsert(int index, const QString& label, const std::function<void(core::MixerInsert&)>& change, const QString& merge)
{
    edit(label, [&](core::Project& p) {
        if (index >= 0 && static_cast<std::size_t>(index) < p.mixer.size())
            change(p.mixer[static_cast<std::size_t>(index)]);
    }, merge);
}

void Studio::setStripParam(int insert, core::StripParam param, double value, const QString& merge)
{
    const auto& info = core::info(param);
    const auto v = static_cast<float>(std::clamp(value, static_cast<double>(info.min), static_cast<double>(info.max)));
    bool switchedOff = false;
    editInsert(insert, info.name, [&](core::MixerInsert& m) {
        m.*info.field = v;
        if (auto* l = m.lane(param); l && l->enabled) {
            if (l->points.size() == 1) {
                l->points.front().value = v;
            } else if (l->points.size() > 1 && options_.songMode) {
                l->enabled = false;
                switchedOff = true;
            }
        }
    }, merge);
    if (switchedOff)
        Q_EMIT message(QString("Automation of %1 is off now. Turn it back on in the timeline.").arg(QString(info.name).toLower()));
}

double Studio::stripValue(int insert, core::StripParam param) const
{
    if (insert < 0 || static_cast<std::size_t>(insert) >= project_.mixer.size())
        return 0.0;
    const auto& m = project_.mixer[static_cast<std::size_t>(insert)];
    return static_cast<double>(options_.songMode ? m.valueAt(param, position()) : m.*core::info(param).field);
}

void Studio::automate(int insert, core::StripParam param)
{
    const auto& info = core::info(param);
    editInsert(insert, "Automate " + QString(info.name).toLower(), [&](core::MixerInsert& m) {
        if (auto* l = m.lane(param))
            l->enabled = true;
        else
            m.automation.push_back({param, true, {{0, m.*info.field}}});
    });
    Q_EMIT automationAdded(insert);
}

int Studio::addTrack(core::TrackKind kind, int at, const QString& name)
{
    const auto word = kind == core::TrackKind::Midi ? "MIDI " : kind == core::TrackKind::Audio ? "Audio " : "Track ";
    const auto count = std::count_if(project_.tracks.begin(), project_.tracks.end(), [&](const auto& t) { return t.kind == kind; });
    const auto title = name.isEmpty() ? word + std::to_string(count + 1) : name.toStdString();
    int index = -1;
    if (kind != core::TrackKind::Pattern && project_.mixer.size() >= static_cast<std::size_t>(core::kMaxInserts)) {
        Q_EMIT message(QString("The mixer is full: a project holds up to %1 channels.").arg(core::kMaxInserts));
        return -1;
    }
    edit("Insert " + qs(title), [&](core::Project& p) { index = p.addTrack(kind, title, studio::paletteColor(p.tracks.size()), at); });
    if (kind == core::TrackKind::Midi)
        selectChannel(static_cast<int>(project_.channels.size()) - 1);
    else if (kind == core::TrackKind::Audio)
        selectInsert(static_cast<int>(project_.mixer.size()) - 1);
    return index;
}

void Studio::removeTrack(int index)
{
    const int gone = index >= 0 && static_cast<std::size_t>(index) < project_.tracks.size() ? project_.tracks[static_cast<std::size_t>(index)].insert : -1;
    edit("Delete track", [&](core::Project& p) { p.removeTrack(index); });
    // The guitar and the turntable stay on their channel when the ones before it go.
    if (gone >= core::kFixedInserts) {
        if (const int live = liveInsert(); live >= gone)
            node_->liveInsert.store(live == gone ? -1 : live - 1);
        if (const int deck = node_->deckInsert.load(); deck >= gone)
            node_->deckInsert.store(deck == gone ? 8 : deck - 1);
    }
    selectChannel(channel_);
}

void Studio::setInstrument(int index, const std::string& uri, const QString& name)
{
    editChannel(index, "Change instrument", [&](core::Channel& c) {
        if (project_.trackOfChannel(c.id) < 0)
            c.name = name.toStdString();   // a track's channel keeps the track's name
        c.deviceUri = uri;
        c.pluginState.clear();
        c.sample.clear();
        c.oneShot = false;
        c.pianoRoll = true;
    });
}

void Studio::editRig(int insert, const QString& label, const std::function<void(rig::Pedalboard&)>& change, const QString& merge)
{
    node_->syncRigs(project_);
    const auto json = node_->editRig(insert, change);
    editInsert(insert, label, [&](core::MixerInsert& m) { m.rig = json; }, merge);
}

// ------------------------------------------------------------------ transport

void Studio::togglePlay()
{
    if (playing())
        stop();
    else
        node_->play();
    Q_EMIT transportChanged();
}

void Studio::stop()
{
    commitRecorded(true);
    node_->stop();
    Q_EMIT transportChanged();
}

void Studio::seek(double ticks) { node_->seek(ticks); }

void Studio::setSongMode(bool song)
{
    options_.songMode = song;
    changed();
    Q_EMIT transportChanged();
}

void Studio::setRecording(bool on)
{
    recording_ = on;
    if (!on)
        commitRecorded(true);
    Q_EMIT transportChanged();
    if (on && options_.songMode)
        Q_EMIT message("Recording goes into the current pattern: switch to PATTERN to use it.");
}

void Studio::setMetronome(bool on)
{
    options_.metronome = on;
    changed();
    Q_EMIT transportChanged();
}

void Studio::setLoop(bool on)
{
    options_.loop = on;
    changed();
    Q_EMIT transportChanged();
}

double Studio::patternPosition() const
{
    if (!playing())
        return -1.0;
    const double pos = position();
    if (!options_.songMode)
        return pos;
    for (const auto& c : project_.playlist) {
        const double from = static_cast<double>(c.start);
        if (c.sample.empty() && c.patternId == patternId_ && pos >= from && pos < from + static_cast<double>(project_.clipLength(c)))
            return std::fmod(pos - from + static_cast<double>(c.offset), static_cast<double>(pattern().length));
    }
    return -1.0;
}

// ------------------------------------------------------------------ recording

void Studio::record(const studio::StudioNode::LiveNote& n)
{
    if (!recording_ || !n.playing || options_.songMode || static_cast<std::size_t>(n.channel) >= project_.channels.size())
        return;
    const auto& c = project_.channels[static_cast<std::size_t>(n.channel)];
    if (n.on) {
        Recorded r;
        r.channel = c.id;
        r.pattern = patternId_;
        r.note.key = n.key;
        r.note.velocity = n.velocity;
        r.tick = n.tick;
        r.melodic = !c.oneShot;
        r.held = r.melodic;
        r.age.start();
        recorded_.push_back(r);
        return;
    }
    for (auto& r : recorded_)
        if (r.held && r.channel == c.id && r.note.key == n.key) {
            r.held = false;
            const double seconds = static_cast<double>(r.age.elapsed()) / 1000.0;
            const auto ticks = static_cast<core::Ticks>(seconds * project_.tempoBpm / 60.0 * core::kPpq);
            r.note.length = std::max<core::Ticks>(core::kStepTicks, (ticks + core::kStepTicks / 2) / core::kStepTicks * core::kStepTicks);
        }
}

void Studio::commitRecorded(bool all)
{
    if (recorded_.empty())
        return;
    // Wait until the playhead is past the quantised start, or the note would sound twice.
    const double stepMs = 60000.0 / project_.tempoBpm / 4.0;
    std::vector<Recorded> ready;
    std::erase_if(recorded_, [&](const Recorded& r) {
        if (!all && (r.held || static_cast<double>(r.age.elapsed()) < stepMs))
            return false;
        ready.push_back(r);
        return true;
    });
    if (ready.empty())
        return;
    edit("Record", [&](core::Project& p) {
        for (const auto& r : ready)
            if (auto* pat = p.pattern(r.pattern))
                midi::recordHit(*pat, r.channel, r.tick, r.note.key, r.note.velocity, {}, r.note.length);
    }, "record");
}

// ------------------------------------------------------------------ devices

void Studio::openAudio(const io::AudioConfig& config, bool remember)
{
    devices_.stopWatching();
    devices_.close();
    node_->setThreads(static_cast<int>(config.threads));   // safe here: no audio thread is running
    callback_ = std::make_unique<io::GraphCallback>(graph_, config.masterLeft, config.masterRight);
    if (!devices_.open(config, *callback_))
        Q_EMIT message("No audio: " + qs(devices_.lastError()));
    devices_.startWatching(std::chrono::milliseconds(2000));
    if (remember && !io::saveAudioConfig(io::defaultAudioSettingsPath(), config))
        Q_EMIT message("Audio works, but the settings could not be saved.");
    Q_EMIT devicesChanged();
}

void Studio::needInputs()
{
    auto config = devices_.wantedConfig();
    if (config.inputChannels.size() >= 2)
        return;
    config.inputChannels = {0, 1};
    openAudio(config, true);
}

void Studio::setLiveInsert(int insert)
{
    if (insert >= 0) {
        if (auto config = devices_.wantedConfig(); config.inputChannels.empty()) {
            config.inputChannels = {0};
            openAudio(config, true);
        }
        Q_EMIT message("Live input is on. Use headphones: a microphone near speakers can howl.");
    }
    node_->liveInsert.store(insert);
    Q_EMIT devicesChanged();
}

void Studio::pickInput(const rig::InputChoice& choice)
{
    openAudio(rig::applyInputChoice(devices_.wantedConfig(), choice), true);
}

void Studio::openMidi()
{
#ifdef FREESTUDIO_HAVE_ALSA
    profiles_.loadDefaultLocations();
    midi_ = midi::makeAlsaSeqBackend();
    if (!midi_->open("freestudio")) {
        midi_.reset();
        return;
    }
    midi_->setMessageHandler([this](const midi::MidiMessage& m) {   // MIDI thread
        node_->pushMidi(m);
        learnIn_.push(m);
    });
    midi_->setHotplugHandler([this](const midi::MidiPortInfo&, bool) {
        QMetaObject::invokeMethod(this, [this] { connectMidiPorts(); }, Qt::QueuedConnection);
    });
    connectMidiPorts();
#endif
}

void Studio::connectMidiPorts()
{
    if (!midi_)
        return;
    QStringList names;
    std::optional<midi::ControllerProfile> profile;
    for (const auto& p : midi_->ports()) {
        if (!p.canRead || p.clientName == "Midi Through" || p.clientName.starts_with("freestudio") || p.clientName == "PipeWire-System")
            continue;
        midi_->connectInput(p.id);
        names << qs(p.clientName);
        const auto* match = profiles_.match(p.matchName());
        if (match && !profile) {
            profile = *match;
            if (p.canWrite)
                midi_->connectOutput(p.id);
        }
    }
    names.removeDuplicates();
    const auto name = names.join(", ");
    if (name != midiName_) {
        midiName_ = name;
        node_->setController(profile.value_or(midi::genericPadProfile()));
        Q_EMIT devicesChanged();
    }
}

void Studio::learnMidi(const QString& target)
{
    learning_ = target;
    if (target.isEmpty())
        learn_.cancel();
    else
        learn_.arm(target.toStdString());
}

void Studio::forgetMidi(const QString& target)
{
    learning_.clear();
    learn_.cancel();
    learn_.removeTarget(target.toStdString());
    saveMidiMap();
}

void Studio::saveMidiMap()
{
    const auto path = configFile("midi-map.json");
    QDir().mkpath(QFileInfo(path).path());
    QFile f(path);
    if (f.open(QIODevice::WriteOnly | QIODevice::Truncate))
        f.write(QByteArray::fromStdString(learn_.toJson().dump()));
}

void Studio::applyControl(const QString& target, double v)
{
    const auto parts = target.split('/');
    const auto f = static_cast<float>(v);
    const auto merge = "midi/" + target;
    if (parts.size() == 3 && parts[0] == "mixer") {
        if (const auto param = core::stripParamFromId(parts[2].toStdString())) {
            const auto& info = core::info(*param);
            setStripParam(parts[1].toInt(), *param, static_cast<double>(info.min + (info.max - info.min) * f), merge);
        }
    } else if (parts.size() == 3 && parts[0] == "channel") {
        for (std::size_t i = 0; i < project_.channels.size(); ++i)
            if (qs(project_.channels[i].id) == parts[1])
                editChannel(static_cast<int>(i), "Channel " + parts[2], [&](core::Channel& c) {
                    if (parts[2] == "volume") c.volume = f;
                    else if (parts[2] == "pan") c.pan = f * 2 - 1;
                    else if (parts[2] == "pitch") c.pitch = std::round(f * 48 - 24);
                    else if (parts[2] == "decay") c.decay = f;
                    else if (parts[2] == "tone") c.tone = f;
                }, merge);
    } else if (target == "deck/gain") {
        node_->deck.gain = f;
    } else if (target == "deck/filter") {
        node_->deck.filter = f * 2 - 1;
    } else if (target == "transport/play" && v > 0.5) {
        togglePlay();
    } else if (target == "transport/record" && v > 0.5) {
        setRecording(!recording_);
    }
}

void Studio::saveRegistryChoices() { registry_.savePrefs(plugins::PluginRegistry::defaultPrefsPath()); }

void Studio::scanPlugins(bool force)
{
    if (scanning_)
        return;
    if (scanner_.joinable())
        scanner_.join();
    scanning_ = true;
    Q_EMIT pluginsChanged();
    scanner_ = std::thread([this, copy = registry_, force]() mutable {
        plugins::ScanOptions o;
        o.helperPath = plugins::findHostExecutable();
        o.force = force;
        const auto report = plugins::scanPlugins(copy, o);
        copy.saveCache(plugins::PluginRegistry::defaultCachePath());
        QMetaObject::invokeMethod(this, [this, result = std::move(copy), report] {
            registry_ = result;
            registry_.loadPrefs(plugins::PluginRegistry::defaultPrefsPath());
            scanning_ = false;
            Q_EMIT pluginsChanged();
            if (report.failed > 0)
                Q_EMIT message(QString("%1 plugins found, %2 could not be scanned.").arg(report.plugins).arg(report.failed));
        }, Qt::QueuedConnection);
    });
}

QString Studio::exportWav(const QString& path, bool song, double sampleRate, const std::function<bool(double)>& progress)
{
    core::Project p = project_;
    rack_->captureState(p);
    studio::PlayOptions o;
    o.songMode = song;
    o.patternId = patternId_;
    const auto r = studio::renderProject(p, o, bank_, registry_, sampleRate, 3.0, progress,
                                         static_cast<int>(devices_.wantedConfig().threads));
    if (r.cancelled)
        return "Export cancelled.";
    if (r.left.empty())
        return r.warnings.empty() ? "There is nothing to export." : qs(r.warnings.front());
    if (!io::writeWavStereoFloat(path.toStdString(), r.left, r.right, static_cast<int>(sampleRate)))
        return "Could not write " + path;
    for (const auto& w : r.warnings)
        Q_EMIT message("Exported without a plugin. " + qs(w));
    return {};
}

void Studio::onTick()
{
    node_->collectGarbage();
    flush();
    while (const auto n = node_->popLiveNote())
        record(*n);
    commitRecorded(false);
    while (const auto m = learnIn_.pop()) {
        const auto r = learn_.handle(*m);
        if (r.learned) {
            saveMidiMap();
            const auto target = learning_;
            learning_.clear();
            Q_EMIT message("Learned: that control now drives " + target);
        }
        for (const auto& c : r.changes)
            applyControl(qs(c.target), static_cast<double>(c.value));
    }
    if (midi_)
        while (const auto led = node_->popLed())
            midi_->send(*led);
    if (++ticks_ % 2 == 0)   // MIDI at 60 Hz, drawing at 30
        Q_EMIT tick();
}

} // namespace freestudio::app
