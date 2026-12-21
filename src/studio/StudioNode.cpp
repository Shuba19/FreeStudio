#include "freestudio/studio/StudioNode.hpp"

#include "Strip.hpp"
#include "Voices.hpp"
#include "freestudio/rig/ChainPreset.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <numbers>
#include <numeric>

namespace freestudio::studio {

using core::kMaxInserts;
using core::StripParam;

namespace {

constexpr std::uint32_t kNoGain = ~0u;
/// Mixer work per block, in seconds, below which waking other threads costs more than it saves.
constexpr float kWorthSharing = 150e-6f;

float secondsSince(std::chrono::steady_clock::time_point begin) noexcept
{
    return std::chrono::duration<float>(std::chrono::steady_clock::now() - begin).count();
}

struct Gain {
    float l = 0.0f, r = 0.0f;
};

Gain gainOf(float volume, float pan, bool silent) noexcept
{
    if (silent)
        return {};
    const float g = core::faderGain(volume);
    return {g * std::min(1.0f, 1.0f - pan), g * std::min(1.0f, 1.0f + pan)};
}

/// Equal-power fade: x runs 0..1 from silence to full.
float fadeShape(double x) noexcept
{
    return static_cast<float>(std::sin(std::clamp(x, 0.0, 1.0) * std::numbers::pi / 2.0));
}

/// Swing moves every second 1/16 later, and stretches what lies between so nothing reorders.
double swung(core::Ticks t, double swing) noexcept
{
    constexpr double pair = 2.0 * core::kStepTicks;
    const double x = static_cast<double>(t);
    const double base = std::floor(x / pair) * pair, in = x - base;
    const double mid = pair * std::clamp(swing, 50.0, 75.0) / 100.0;
    return base + (in < core::kStepTicks ? in * mid / core::kStepTicks
                                         : mid + (in - core::kStepTicks) * (pair - mid) / core::kStepTicks);
}

} // namespace

std::uint8_t defaultKey(const core::Channel& channel) noexcept
{
    return channel.deviceUri == "freestudio:808" ? 36 : 60;
}

// ------------------------------------------------------------------ snapshot

struct StudioNode::Snapshot {
    struct Channel {
        VoiceSetup setup;
        std::shared_ptr<const Sample> sample;
        std::shared_ptr<plugins::SandboxedPlugin> plugin;
        Gain gain;
        int insert = 0;
        std::uint8_t key = 60;
    };
    struct Note {
        double start = 0.0, length = 0.0;
        std::int16_t channel = 0;
        std::uint8_t key = 60;
        bool slide = false;
        float velocity = 0.8f;
    };
    struct Pattern {
        double length = 0.0;
        std::vector<Note> notes;   // sorted by start
    };
    struct Clip {
        int pattern = -1;
        std::shared_ptr<const Sample> audio;
        double start = 0.0, end = 0.0;
        double origin = 0.0;   // timeline position of the pattern's or file's beginning
        int insert = 0;
        double fadeIn = 0.0, fadeOut = 0.0;   // ticks
        bool softStart = false;               // begins inside the sound: a tiny fade hides the cut
        bool reversed = false;
    };
    struct Insert {
        std::array<float, core::kStripParamCount> values{};
        std::vector<core::AutomationLane> lanes;   // only the ones that play
        bool silent = false, sends = false;
        std::vector<std::shared_ptr<plugins::SandboxedPlugin>> plugins;

        [[nodiscard]] std::array<float, core::kStripParamCount> at(double tick) const noexcept
        {
            auto v = values;
            for (const auto& l : lanes)
                v[static_cast<std::size_t>(l.param)] = l.at(tick, v[static_cast<std::size_t>(l.param)]);
            return v;
        }
    };

    double ticksPerSecond = 1.0, bpm = 120.0, swing = 50.0;
    bool songMode = false, loop = true, metronome = false;
    int pattern = -1;
    double from = 0.0, to = 0.0;     // what the transport runs through
    std::size_t layout = 0;          // changes when channel indices shift
    std::vector<Channel> channels;
    std::vector<Pattern> patterns;
    std::vector<Clip> clips;
    std::vector<Insert> inserts;     // as many as the project has strips, at least the fixed ones
    bool independent = true;         // no plugin sits in two places, so strips may run at the same time
};

struct StudioNode::State {
    struct PluginNote {
        bool active = false;
        std::int16_t channel = 0;
        std::uint8_t key = 0;
        std::int32_t offIn = kHeld;
    };

    VoicePool voices;
    std::unique_ptr<midi::PadController> pads;
    midi::PadEvents padEvents;
    int keyboardChannel = -1;

    bool playing = false;
    double position = 0.0, startedAt = 0.0;
    double clock = 0.0;   // never jumps back, so note repeat keeps its grid

    std::array<Gain, kMaxChannels> channelGain{};
    std::array<StripInput, kMaxInserts> stripInput;
    std::array<Gain, kMaxInserts> insertGain{};
    std::array<SendMatrix, kMaxInserts> reverb{}, delay{};       // at the end of the last block
    std::array<SendMatrix, kMaxInserts> reverbTo{}, delayTo{};   // at the end of this one
    std::array<std::array<std::vector<float>, 2>, kMaxInserts> buses;
    std::size_t strips = 0;   // how many the last block had
    std::array<std::array<std::vector<float>, 2>, engine::WorkerPool::kMaxThreads> scratch;   // one per thread
    std::array<float, kMaxInserts> cost{};   // seconds each strip took in the last block
    float work = 0.0f;                       // their sum, held at recent peaks

    std::array<PluginNote, 128> pluginNotes{};
    std::array<plugins::MidiEvent, 512> pluginMidi{};
    std::array<std::int16_t, 512> pluginMidiChannel{};
    std::size_t pluginMidiCount = 0;

    const Sample* preview = nullptr;
    double previewPos = 0.0;
    double clickPhase = 0.0;
    float clickEnv = 0.0f;
    double clickHz = 1000.0;
    std::uint32_t clickIn = kNoGain;

    float scopePeak = 0.0f;
    std::uint32_t scopeCount = 0;
    float load = 0.0f;
};

// ------------------------------------------------------------------ control side

StudioNode::StudioNode() : workers_(std::make_unique<engine::WorkerPool>(1)), state_(std::make_unique<State>())
{
    for (auto& b : boards_)
        b = std::make_unique<rig::Pedalboard>();
    state_->pads = std::make_unique<midi::PadController>(midi::genericPadProfile());
    for (int b = 0; b < midi::kPadBanks; ++b)
        for (int p = 0; p < midi::kPadsPerBank; ++p)
            state_->pads->pads().slot(b, p) = {-1, 60, 0};
}

StudioNode::~StudioNode()
{
    while (auto s = pending_.pop())
        delete *s;
    while (auto s = retired_.pop())
        delete *s;
    while (auto c = commands_.pop())
        if (c->type == Command::Type::Controller)
            delete static_cast<midi::PadController*>(c->pointer);
    while (auto c = retiredControllers_.pop())
        delete *c;
    delete current_;
}

void StudioNode::setThreads(int threads)
{
    const int total = threads == 0 ? engine::WorkerPool::automaticThreads() : threads;
    if (total != workers_->threads())
        workers_ = std::make_unique<engine::WorkerPool>(total);
}

bool StudioNode::publish(const core::Project& project, const PlayOptions& options, SampleBank& bank,
                         const PluginLookup& findPlugin)
{
    collectGarbage();
    if (inFlight_ >= 32)
        return false;

    auto s = std::make_unique<Snapshot>();
    s->bpm = std::clamp(project.tempoBpm, 20.0, 400.0);
    s->ticksPerSecond = static_cast<double>(core::kPpq) * s->bpm / 60.0;
    s->swing = project.swing;
    s->songMode = options.songMode;
    s->loop = options.loop;
    s->metronome = options.metronome;

    const int strips = std::clamp(static_cast<int>(project.mixer.size()), core::kFixedInserts, kMaxInserts);
    bool solo = false;
    for (std::size_t i = 1; i < std::min<std::size_t>(project.mixer.size(), kMaxInserts); ++i)
        solo = solo || project.mixer[i].solo;
    const auto channelCount = std::min<std::size_t>(project.channels.size(), kMaxChannels);
    std::size_t layout = channelCount;
    for (std::size_t i = 0; i < channelCount; ++i) {
        const auto& c = project.channels[i];
        layout = layout * 31 + std::hash<std::string>{}(c.id);
        Snapshot::Channel out;
        if (c.deviceUri == "freestudio:808") {
            out.setup.instrument = Instrument::Bass808;
        } else if (c.deviceUri == "freestudio:pluck") {
            out.setup.instrument = Instrument::Pluck;
        } else if (c.deviceUri == "freestudio:sampler") {
            out.sample = c.sample.empty() ? nullptr : bank.get(c.sample);
            out.setup.sample = out.sample.get();
        } else {
            out.setup.instrument = Instrument::Plugin;
            if (findPlugin)
                out.plugin = findPlugin(c.id);
        }
        out.setup.pitch = c.pitch;
        out.setup.decay = c.decay;
        out.setup.tone = c.tone;
        out.setup.oneShot = c.oneShot;
        out.setup.chokeGroup = c.chokeGroup;
        out.gain = gainOf(c.volume, c.pan, c.muted);
        out.insert = std::clamp(c.insert, 0, strips - 1);
        out.key = defaultKey(c);
        s->channels.push_back(std::move(out));
    }
    s->layout = layout;

    for (std::size_t pi = 0; pi < project.patterns.size(); ++pi) {
        const auto& p = project.patterns[pi];
        if (p.id == options.patternId)
            s->pattern = static_cast<int>(pi);
        Snapshot::Pattern out;
        out.length = static_cast<double>(std::max<core::Ticks>(p.length, core::kStepTicks));
        for (const auto& lane : p.lanes) {
            const auto it = std::find_if(project.channels.begin(), project.channels.begin() + static_cast<std::ptrdiff_t>(channelCount),
                                         [&](const core::Channel& c) { return c.id == lane.channelId; });
            const auto index = it - project.channels.begin();
            if (index >= static_cast<std::ptrdiff_t>(channelCount))
                continue;
            for (const auto& n : lane.notes) {
                if (n.start < 0 || n.start >= p.length)
                    continue;
                const double start = swung(n.start, project.swing);
                out.notes.push_back({start, std::max(1.0, swung(n.start + n.length, project.swing) - start),
                                     static_cast<std::int16_t>(index), n.key, n.slide, n.velocity});
            }
        }
        std::sort(out.notes.begin(), out.notes.end(), [](const auto& a, const auto& b) {
            return a.start != b.start ? a.start < b.start : a.slide < b.slide;
        });
        s->patterns.push_back(std::move(out));
    }

    const bool trackSolo = std::any_of(project.tracks.begin(), project.tracks.end(), [](const auto& t) { return t.solo; });
    for (const auto& c : project.playlist) {
        if (c.track >= 0 && static_cast<std::size_t>(c.track) < project.tracks.size()) {
            const auto& t = project.tracks[static_cast<std::size_t>(c.track)];
            if (t.muted || (trackSolo && !t.solo))
                continue;
        }
        Snapshot::Clip out;
        if (!c.sample.empty() && c.track >= 0 && static_cast<std::size_t>(c.track) < project.tracks.size())
            out.insert = std::clamp(project.tracks[static_cast<std::size_t>(c.track)].insert, 0, strips - 1);
        if (!c.sample.empty() && out.insert == 0 && solo)
            continue;   // it plays straight into the master, so a soloed strip has to silence it here
        out.start = static_cast<double>(c.start);
        out.origin = static_cast<double>(c.start - c.offset);
        out.end = static_cast<double>(c.start + project.clipLength(c));
        if (!c.sample.empty()) {
            out.audio = bank.get(c.sample);
            if (!out.audio)
                continue;
            out.fadeIn = static_cast<double>(std::max<core::Ticks>(0, c.fadeIn));
            out.fadeOut = static_cast<double>(std::max<core::Ticks>(0, c.fadeOut));
            out.reversed = c.reversed;
            out.softStart = c.reversed || c.offset > 0;
        } else {
            const auto it = std::find_if(project.patterns.begin(), project.patterns.end(),
                                         [&](const core::Pattern& p) { return p.id == c.patternId; });
            if (it == project.patterns.end())
                continue;
            out.pattern = static_cast<int>(it - project.patterns.begin());
        }
        s->clips.push_back(std::move(out));
    }

    if (options.songMode) {
        const bool region = options.loop && project.loopEnd > project.loopStart;
        s->from = region ? static_cast<double>(project.loopStart) : 0.0;
        s->to = static_cast<double>(region ? project.loopEnd : std::max(project.songLength(), core::kBarTicks));
    } else if (s->pattern >= 0) {
        s->to = s->patterns[static_cast<std::size_t>(s->pattern)].length;
    } else {
        s->to = static_cast<double>(core::kBarTicks);
    }

    s->inserts.resize(static_cast<std::size_t>(strips));
    static const core::MixerInsert kDefaultStrip;
    for (std::size_t i = 0; i < s->inserts.size(); ++i) {
        auto& out = s->inserts[i];
        const auto& m = i < project.mixer.size() ? project.mixer[i] : kDefaultStrip;
        const bool bus = i == 0 || i == core::kReverbInsert || i == core::kDelayInsert;
        for (const auto& info : core::stripParams())
            out.values[static_cast<std::size_t>(info.param)] = m.*info.field;
        if (options.songMode)
            for (const auto& l : m.automation)
                if (l.enabled && !l.points.empty())
                    out.lanes.push_back(l);
        out.silent = m.muted || (solo && !bus && !m.solo);
        out.sends = !bus;
        for (const auto& slot : m.plugins)
            if (auto p = findPlugin && !slot.bypassed ? findPlugin(slot.id) : nullptr)
                out.plugins.push_back(std::move(p));
    }

    std::vector<const plugins::SandboxedPlugin*> used;
    for (const auto& c : s->channels)
        if (c.plugin)
            used.push_back(c.plugin.get());
    for (const auto& i : s->inserts)
        for (const auto& p : i.plugins)
            used.push_back(p.get());
    std::sort(used.begin(), used.end());
    s->independent = std::adjacent_find(used.begin(), used.end()) == used.end();

    if (!pending_.push(s.get()))
        return false;
    (void)s.release();
    ++inFlight_;
    return true;
}

void StudioNode::syncRigs(const core::Project& project)
{
    std::lock_guard lock(control_);
    for (std::size_t i = 0; i < boards_.size(); ++i) {
        const std::string wanted = i < project.mixer.size() ? project.mixer[i].rig : std::string();
        if (wanted == rigJson_[i])
            continue;
        rigJson_[i] = wanted;
        if (wanted.empty())
            boards_[i]->clear();
        else if (const auto preset = rig::fromJson(wanted))
            (void)rig::apply(*preset, *boards_[i]);
    }
}

std::string StudioNode::editRig(int insert, const std::function<void(rig::Pedalboard&)>& edit)
{
    std::lock_guard lock(control_);
    const auto i = static_cast<std::size_t>(insert);
    edit(*boards_[i]);
    rigJson_[i] = boards_[i]->size() == 0 ? std::string() : rig::toJson(rig::capture(*boards_[i], "Insert"));
    return rigJson_[i];
}

bool StudioNode::attachPlugin(const std::shared_ptr<plugins::SandboxedPlugin>& plugin, std::string& error)
{
    std::lock_guard lock(control_);
    attached_.push_back(plugin);
    return !prepared_ || plugin->activate(sampleRate_, maxFrames_, error);
}

void StudioNode::collectGarbage()
{
    while (auto s = retired_.pop()) {
        delete *s;
        --inFlight_;
    }
    while (auto c = retiredControllers_.pop())
        delete *c;
    deck.collectGarbage();
    std::lock_guard lock(control_);
    for (auto& b : boards_)
        b->collectGarbage();
    std::erase_if(attached_, [](const auto& w) { return w.expired(); });
}

void StudioNode::preview(std::shared_ptr<const Sample> sample)
{
    Command c{Command::Type::Preview};
    c.pointer = const_cast<Sample*>(sample.get());
    if (sample)
        previews_.push_back(std::move(sample));   // the bank keeps it too; this covers other callers
    if (previews_.size() > 64)
        previews_.erase(previews_.begin());
    send(c);
}

void StudioNode::setController(const midi::ControllerProfile& profile)
{
    auto controller = std::make_unique<midi::PadController>(profile);
    for (int b = 0; b < midi::kPadBanks; ++b)
        for (int p = 0; p < midi::kPadsPerBank; ++p)
            controller->pads().slot(b, p) = {-1, 60, 0};
    Command c{Command::Type::Controller};
    c.pointer = controller.get();
    if (commands_.push(c))
        (void)controller.release();
}

StudioNode::PadStatus StudioNode::padStatus() const noexcept
{
    const auto v = tPads_.load(std::memory_order_relaxed);
    return {static_cast<std::uint16_t>(v & 0xFFFF), static_cast<int>((v >> 16) & 3), (v >> 18 & 1) != 0, (v >> 19 & 1) != 0};
}

void StudioNode::prepare(double sampleRate, std::uint32_t maxFrames)
{
    std::lock_guard lock(control_);
    const bool changed = !prepared_ || sampleRate != sampleRate_ || maxFrames != maxFrames_;
    sampleRate_ = sampleRate;
    maxFrames_ = maxFrames;
    prepared_ = true;
    auto& st = *state_;
    st.voices.prepare(sampleRate);
    for (auto& s : st.stripInput)
        s.prepare(sampleRate);
    for (auto& bus : st.buses)
        for (auto& side : bus)
            side.assign(maxFrames, 0.0f);
    for (auto& scratch : st.scratch)
        for (auto& side : scratch)
            side.assign(maxFrames, 0.0f);
    for (auto& b : boards_)
        b->prepare(sampleRate, maxFrames);
    deck.prepare(sampleRate);
    liveInput.prepare(sampleRate, maxFrames);
    if (changed)
        for (const auto& w : attached_)
            if (const auto p = w.lock()) {
                std::string ignored;   // a plugin that fails here shows up as not running
                p->activate(sampleRate, maxFrames, ignored);
            }
}

// ------------------------------------------------------------------ audio thread

void StudioNode::silence() noexcept
{
    auto& st = *state_;
    st.voices.cut(-1, 0);
    for (auto& n : st.pluginNotes)
        if (n.active)
            n.offIn = 0;
}

void StudioNode::startNote(int channel, int key, float velocity, bool slide, std::uint32_t frame,
                           std::int32_t lengthFrames) noexcept
{
    if (!current_ || channel < 0 || static_cast<std::size_t>(channel) >= current_->channels.size())
        return;
    auto& st = *state_;
    const auto& ch = current_->channels[static_cast<std::size_t>(channel)];
    tHits_[static_cast<std::size_t>(channel)].fetch_add(1, std::memory_order_relaxed);
    if (ch.setup.instrument != Instrument::Plugin) {
        st.voices.start({static_cast<std::int16_t>(channel), static_cast<std::uint8_t>(key), velocity, slide, frame,
                         lengthFrames}, ch.setup);
        return;
    }
    if (!ch.plugin || st.pluginMidiCount + 2 > st.pluginMidi.size())
        return;
    const auto note = static_cast<std::uint8_t>(std::clamp(key + static_cast<int>(std::lround(ch.setup.pitch)), 0, 127));
    State::PluginNote* slot = nullptr;
    for (auto& n : st.pluginNotes) {
        if (n.active && n.channel == channel && n.key == note) {   // retrigger: end the old one first
            n.active = false;
            st.pluginMidiChannel[st.pluginMidiCount] = static_cast<std::int16_t>(channel);
            st.pluginMidi[st.pluginMidiCount++] = {frame, {0x80, note, 0}};
        }
        if (!n.active && !slot)
            slot = &n;
    }
    if (!slot)
        return;
    *slot = {true, static_cast<std::int16_t>(channel), note,
             lengthFrames == kHeld ? kHeld : lengthFrames + static_cast<std::int32_t>(frame)};
    st.pluginMidiChannel[st.pluginMidiCount] = static_cast<std::int16_t>(channel);
    st.pluginMidi[st.pluginMidiCount++] = {
        frame, {0x90, note, static_cast<std::uint8_t>(std::clamp(static_cast<int>(velocity * 127.0f), 1, 127))}};
}

void StudioNode::endNote(int channel, int key, std::uint32_t frame) noexcept
{
    if (!current_ || channel < 0 || static_cast<std::size_t>(channel) >= current_->channels.size())
        return;
    auto& st = *state_;
    const auto& ch = current_->channels[static_cast<std::size_t>(channel)];
    st.voices.release(channel, key, frame);
    const int note = key + static_cast<int>(std::lround(ch.setup.pitch));
    for (auto& n : st.pluginNotes)
        if (n.active && n.channel == channel && n.key == note && n.offIn == kHeld)
            n.offIn = static_cast<std::int32_t>(frame);
}

void StudioNode::handleCommands() noexcept
{
    auto& st = *state_;
    auto& pads = st.pads->pads();
    while (auto cmd = commands_.pop()) {
        const auto& c = *cmd;
        switch (c.type) {
        case Command::Type::Play:
            if (!st.playing) {
                st.playing = true;
                if (current_ && (st.position >= current_->to || st.position < current_->from))
                    st.position = current_->from;
                st.startedAt = st.position;
                // Line the note-repeat grid up with the bar we start in.
                const double bar = static_cast<double>(core::kBarTicks);
                st.clock = std::ceil(st.clock / bar) * bar + std::fmod(st.position, bar);
            }
            break;
        case Command::Type::Stop:
            if (st.playing) {
                st.playing = false;
                st.position = st.startedAt;
                silence();
            } else {
                st.position = current_ ? current_->from : 0.0;
            }
            break;
        case Command::Type::Seek:
            st.position = st.startedAt = std::max(0.0, c.ticks);
            if (st.playing)
                silence();
            break;
        case Command::Type::NoteOn:
        case Command::Type::NoteOff: {
            const bool on = c.type == Command::Type::NoteOn;
            if (on)
                startNote(c.a, c.b, c.value, false, 0, kHeld);
            else
                endNote(c.a, c.b, 0);
            live_.push({on, static_cast<std::int16_t>(c.a), static_cast<std::uint8_t>(c.b), c.value, st.position, st.playing});
            break;
        }
        case Command::Type::Preview:
            st.preview = static_cast<const Sample*>(c.pointer);
            st.previewPos = 0.0;
            break;
        case Command::Type::PadPress: pads.press(c.a, c.value, st.clock, st.padEvents); break;
        case Command::Type::PadRelease: pads.release(c.a, st.clock, st.padEvents); break;
        case Command::Type::PadBank: pads.setBank(c.a); break;
        case Command::Type::NoteRepeat: pads.setNoteRepeat(c.a != 0, st.clock, st.padEvents); break;
        case Command::Type::RepeatRate: pads.setRepeatRate(static_cast<midi::RepeatRate>(c.a)); break;
        case Command::Type::Levels:
            pads.setSixteenLevels(c.a != 0, pads.lastPadBank(), pads.lastPad(), midi::PadMode::LevelsParam::Velocity);
            break;
        case Command::Type::KeyboardChannel:
            st.keyboardChannel = c.a;
            st.pads->setThruChannel(c.a);
            break;
        case Command::Type::Controller: {
            auto* next = static_cast<midi::PadController*>(c.pointer);
            for (int b = 0; b < midi::kPadBanks; ++b)
                for (int p = 0; p < midi::kPadsPerBank; ++p)
                    next->pads().slot(b, p) = pads.slot(b, p);
            next->setThruChannel(st.keyboardChannel);
            pads.allNotesOff(st.clock, st.padEvents);
            retiredControllers_.push(st.pads.release());
            st.pads.reset(next);
            return;   // `pads` now points at the old controller; the rest waits one block
        }
        }
    }
}

/// Starts the notes of one pattern whose time falls in [from, to). `offset` is where the pattern
/// starts on the timeline, `clipEnd` where the notes must stop.
void StudioNode::sequencePattern(const Snapshot& s, int pattern, double from, double to, double offset, double clipEnd,
                                 double blockStart) noexcept
{
    if (pattern < 0)
        return;
    const auto& p = s.patterns[static_cast<std::size_t>(pattern)];
    if (p.notes.empty())
        return;
    const double framesPerTick = sampleRate_ / s.ticksPerSecond;
    for (double pass = std::floor((from - offset) / p.length); offset + pass * p.length < to; pass += 1.0) {
        const double base = offset + pass * p.length;
        const auto first = std::lower_bound(p.notes.begin(), p.notes.end(), from - base,
                                            [](const Snapshot::Note& n, double t) { return n.start < t; });
        for (auto n = first; n != p.notes.end() && base + n->start < to; ++n) {
            const double at = base + n->start;
            if (at >= clipEnd)
                break;
            const auto frame = static_cast<std::uint32_t>(std::max(0.0, (at - blockStart) * framesPerTick));
            const double length = std::min(n->length, clipEnd - at);
            startNote(n->channel, n->key, n->velocity, n->slide, frame,
                      static_cast<std::int32_t>(std::max(1.0, length * framesPerTick)));
        }
    }
}

void StudioNode::sequence(std::uint32_t frames) noexcept
{
    auto& st = *state_;
    const Snapshot& s = *current_;
    const double ticksPerFrame = s.ticksPerSecond / sampleRate_;
    double left = frames * ticksPerFrame;
    double done = 0.0;   // ticks already covered in this block
    // At most a few passes: a loop is never shorter than one step.
    for (int guard = 0; left > 1e-9 && guard < 64; ++guard) {
        if (st.position >= s.to || (st.position < s.from && s.songMode))
            st.position = s.from;
        const double from = st.position, to = std::min(s.to, from + left);
        const double blockStart = from - done;   // where this block would have started without the jump
        if (s.songMode) {
            for (const auto& c : s.clips) {
                if (c.end <= from || c.start >= to)
                    continue;
                if (c.pattern >= 0)
                    sequencePattern(s, c.pattern, std::max(from, c.start), std::min(to, c.end), c.origin, c.end, blockStart);
                if (c.audio) {   // audio clips are read straight from the file position
                    auto& bus = st.buses[static_cast<std::size_t>(c.insert)];
                    const double perFrame = c.audio->sampleRate / sampleRate_;
                    const auto a = static_cast<std::uint32_t>(std::max(0.0, (std::max(from, c.start) - blockStart) / ticksPerFrame));
                    const auto b = std::min(frames, static_cast<std::uint32_t>((std::min(to, c.end) - blockStart) / ticksPerFrame + 0.5));
                    const double framesPerTick = 1.0 / ticksPerFrame;
                    // Frames into the file. A reversed clip reads the same part from its end.
                    const double origin = (blockStart - c.origin) * framesPerTick;
                    const double mirror = (c.start - c.origin + c.end - c.origin) * framesPerTick;
                    // Frames into and left of the clip, for the fades. 2 ms at a cut hides the click.
                    const double begin = (blockStart - c.start) * framesPerTick, length = (c.end - c.start) * framesPerTick;
                    const double soft = 0.002 * sampleRate_;
                    const double fadeIn = std::max(c.fadeIn * framesPerTick, c.softStart ? soft : 0.0);
                    const double fadeOut = std::max(c.fadeOut * framesPerTick, soft);
                    const double last = static_cast<double>(c.audio->left.size()) - 1.0;
                    for (std::uint32_t i = a; i < b; ++i) {
                        const double at = origin + i, pos = (c.reversed ? mirror - at : at) * perFrame;
                        if (pos < 0.0 || pos >= last)
                            continue;
                        const auto k = static_cast<std::size_t>(pos);
                        const auto t = static_cast<float>(pos - static_cast<double>(k));
                        const double in = begin + i, out = length - in;
                        float g = 1.0f;
                        if (in < fadeIn)
                            g *= fadeShape(in / fadeIn);
                        if (out < fadeOut)
                            g *= fadeShape(out / fadeOut);
                        bus[0][i] += g * (c.audio->left[k] + (c.audio->left[k + 1] - c.audio->left[k]) * t);
                        bus[1][i] += g * (c.audio->right[k] + (c.audio->right[k + 1] - c.audio->right[k]) * t);
                    }
                }
            }
        } else {
            sequencePattern(s, s.pattern, from, to, 0.0, s.to, blockStart);
        }
        if (s.metronome) {
            const double beat = std::ceil(from / core::kPpq - 1e-9) * core::kPpq;
            if (beat < to) {
                st.clickIn = static_cast<std::uint32_t>(std::max(0.0, (beat - blockStart) / ticksPerFrame));
                st.clickHz = std::fmod(beat, static_cast<double>(core::kBarTicks)) < 1.0 ? 1600.0 : 1050.0;
            }
        }
        done += to - from;
        left -= to - from;
        st.position = to;
        if (st.position >= s.to) {
            if (s.songMode && !s.loop) {
                st.playing = false;
                st.position = st.startedAt;
                return;
            }
            st.position = s.from;
        }
    }
}

void StudioNode::playPadEvents(double blockStart) noexcept
{
    auto& st = *state_;
    std::sort(st.padEvents.begin(), st.padEvents.end(), [](const auto& a, const auto& b) { return a.tick < b.tick; });
    const double framesPerTick = sampleRate_ / current_->ticksPerSecond;
    for (const auto& e : st.padEvents) {
        const double offset = std::max(0.0, e.tick - blockStart);
        const auto frame = std::min(maxFrames_ - 1, static_cast<std::uint32_t>(offset * framesPerTick));
        const bool on = e.type == midi::PadEvent::Type::NoteOn;
        if (on)
            startNote(e.channel, e.key, e.velocity, false, frame, kHeld);
        else if (e.type == midi::PadEvent::Type::NoteOff)
            endNote(e.channel, e.key, frame);
        else
            st.voices.cut(e.channel, frame);
        if (e.type != midi::PadEvent::Type::Choke)
            live_.push({on, e.channel, e.key, e.velocity, st.position + offset, st.playing});
    }
    st.padEvents.clear();
}

void StudioNode::mix(const engine::ProcessContext& ctx, std::span<float> left, std::span<float> right) noexcept
{
    auto& st = *state_;
    const Snapshot& s = *current_;
    const auto n = ctx.frames;

    const auto deckTo = static_cast<std::size_t>(std::clamp(deckInsert.load(std::memory_order_relaxed), 0,
                                                             static_cast<int>(s.inserts.size()) - 1));
    const int liveTo = liveInsert.load(std::memory_order_relaxed);
    const auto isBus = [](std::size_t i) { return i == 0 || i == core::kReverbInsert || i == core::kDelayInsert; };

    // play(), effects() and strip() touch only what belongs to their channel or strip, plus the
    // scratch buffer of the thread they are on, so different strips can run at the same time.
    // sum() writes to the shared buses and always runs here, in strip order.
    const auto play = [&](std::size_t i, float* const* scratch) {
        const auto& ch = s.channels[i];
        auto& bus = st.buses[static_cast<std::size_t>(ch.insert)];
        const float from[2] = {st.channelGain[i].l, st.channelGain[i].r}, to[2] = {ch.gain.l, ch.gain.r};
        st.channelGain[i] = ch.gain;
        if (!ch.plugin) {
            st.voices.render(static_cast<int>(i), bus[0].data(), bus[1].data(), n, from, to);
            return;
        }
        std::array<plugins::MidiEvent, 256> events;
        std::uint32_t count = 0;
        for (auto& note : st.pluginNotes) {
            if (note.channel != static_cast<std::int16_t>(i) || !note.active || note.offIn == kHeld)
                continue;
            if (note.offIn < static_cast<std::int32_t>(n)) {
                if (count < events.size())
                    events[count++] = {static_cast<std::uint32_t>(note.offIn), {0x80, note.key, 0}};
                note.active = false;
            } else {
                note.offIn -= static_cast<std::int32_t>(n);
            }
        }
        for (std::size_t e = 0; e < st.pluginMidiCount && count < events.size(); ++e)
            if (st.pluginMidiChannel[e] == static_cast<std::int16_t>(i))
                events[count++] = st.pluginMidi[e];
        std::stable_sort(events.begin(), events.begin() + count, [](const auto& a, const auto& b) { return a.frame < b.frame; });
        plugins::ProcessBlock block;
        block.frames = n;
        block.outputs = scratch;
        block.midi = events.data();
        block.midiCount = count;
        block.transportPlaying = st.playing;
        block.tempoBpm = s.bpm;
        ch.plugin->process(block);
        for (std::uint32_t k = 0; k < n; ++k) {
            const float t = static_cast<float>(k) / static_cast<float>(n);
            bus[0][k] += scratch[0][k] * (from[0] + (to[0] - from[0]) * t);
            bus[1][k] += scratch[1][k] * (from[1] + (to[1] - from[1]) * t);
        }
    };
    const auto effects = [&](std::size_t i, float* const* scratch) {
        auto& bus = st.buses[i];
        const auto& ins = s.inserts[i];
        float* l = bus[0].data();
        float* r = bus[1].data();
        const auto v = ins.at(st.position);
        const auto value = [&v](StripParam p) { return v[static_cast<std::size_t>(p)]; };
        st.stripInput[i].process(value(StripParam::Gain), value(StripParam::Drive), value(StripParam::Filter), l, r, n);
        boards_[i]->process(std::span(l, n), std::span(r, n));
        for (const auto& p : ins.plugins) {
            plugins::ProcessBlock block;
            block.frames = n;
            const float* in[2] = {l, r};
            block.inputs = in;
            block.outputs = scratch;
            block.transportPlaying = st.playing;
            block.tempoBpm = s.bpm;
            p->process(block);
            std::copy_n(scratch[0], n, l);
            std::copy_n(scratch[1], n, r);
        }
        const Gain from = st.insertGain[i], to = gainOf(value(StripParam::Volume), value(StripParam::Pan), ins.silent);
        st.insertGain[i] = to;
        st.reverbTo[i] = st.delayTo[i] = {};
        if (ins.sends) {
            st.reverbTo[i] = SendMatrix::of(value(StripParam::ReverbSend), value(StripParam::ReverbPan));
            st.delayTo[i] = SendMatrix::of(value(StripParam::DelaySend), value(StripParam::DelayPan));
        }
        float peakL = 0.0f, peakR = 0.0f;
        for (std::uint32_t k = 0; k < n; ++k) {
            const float t = static_cast<float>(k) / static_cast<float>(n);
            l[k] *= from.l + (to.l - from.l) * t;
            r[k] *= from.r + (to.r - from.r) * t;
            peakL = std::max(peakL, std::abs(l[k]));
            peakR = std::max(peakR, std::abs(r[k]));
        }
        const auto hold = [](std::atomic<float>& a, float v) {
            if (v > a.load(std::memory_order_relaxed))
                a.store(v, std::memory_order_relaxed);
        };
        hold(tPeaks_[i * 2], peakL);
        hold(tPeaks_[i * 2 + 1], peakR);
    };
    const auto strip = [&](std::size_t i, float* const* scratch) {
        for (std::size_t c = 0; c < s.channels.size(); ++c)
            if (static_cast<std::size_t>(s.channels[c].insert) == i)
                play(c, scratch);
        auto& bus = st.buses[i];
        if (i == deckTo)
            deck.process(ctx.inputLeft, ctx.inputRight, bus[0].data(), bus[1].data(), n);
        if (liveTo >= 0 && i == static_cast<std::size_t>(liveTo))
            liveInput.process(ctx, std::span(bus[0].data(), n), std::span(bus[1].data(), n));
        if (!isBus(i))   // those wait for what the others send them
            effects(i, scratch);
    };
    const auto sum = [&](std::size_t i) {
        const float* l = st.buses[i][0].data();
        const float* r = st.buses[i][1].data();
        const SendMatrix rev0 = st.reverb[i], del0 = st.delay[i], rev1 = st.reverbTo[i], del1 = st.delayTo[i];
        st.reverb[i] = rev1;
        st.delay[i] = del1;
        const bool toVerb = !rev0.silent() || !rev1.silent(), toEcho = !del0.silent() || !del1.silent();
        const auto send = [&](const SendMatrix& a, const SendMatrix& b, auto& into, std::uint32_t k, float t) {
            into[0][k] += l[k] * (a.ll + (b.ll - a.ll) * t) + r[k] * (a.lr + (b.lr - a.lr) * t);
            into[1][k] += l[k] * (a.rl + (b.rl - a.rl) * t) + r[k] * (a.rr + (b.rr - a.rr) * t);
        };
        auto& master = st.buses[0];
        auto& verb = st.buses[core::kReverbInsert];
        auto& echo = st.buses[core::kDelayInsert];
        for (std::uint32_t k = 0; k < n; ++k) {
            const float t = static_cast<float>(k) / static_cast<float>(n);
            if (toVerb)
                send(rev0, rev1, verb, k, t);
            if (toEcho)
                send(del0, del1, echo, k, t);
            master[0][k] += l[k];
            master[1][k] += r[k];
        }
    };

    // Strips that were not there before start clean instead of gliding from old settings.
    const auto count = s.inserts.size();
    for (auto i = st.strips; i < count; ++i) {
        st.stripInput[i].reset();
        st.insertGain[i] = {};
        st.reverb[i] = st.delay[i] = {};
        st.cost[i] = 0.0f;
    }
    st.strips = count;

    // The slowest strips of the last block go first, so none of them starts last and holds up the rest.
    std::array<std::uint8_t, kMaxInserts> all;
    const auto order = std::span(all).first(count);
    std::iota(order.begin(), order.end(), std::uint8_t{0});
    std::sort(order.begin(), order.end(), [&](auto a, auto b) { return st.cost[a] > st.cost[b]; });
    st.cost = {};
    const bool share = s.independent && st.work > kWorthSharing;
    const auto forEach = [&](std::span<const std::uint8_t> strips, const auto& f) {
        const auto one = [&](std::uint32_t task, int thread) {
            const auto begin = std::chrono::steady_clock::now();
            auto& own = st.scratch[static_cast<std::size_t>(thread)];
            float* const scratch[2] = {own[0].data(), own[1].data()};
            f(strips[task], scratch);
            st.cost[strips[task]] += secondsSince(begin);
        };
        const auto tasks = static_cast<std::uint32_t>(strips.size());
        if (share)
            workers_->run(tasks, one);
        else
            for (std::uint32_t i = 0; i < tasks; ++i)
                one(i, 0);
    };

    // Every strip, then the two send buses, then the master.
    static constexpr std::array<std::uint8_t, 2> kSendBuses{core::kReverbInsert, core::kDelayInsert};
    static constexpr std::array<std::uint8_t, 1> kMaster{0};
    forEach(order, strip);
    st.pluginMidiCount = 0;
    for (std::size_t i = 0; i < count; ++i)
        if (!isBus(i))
            sum(i);
    forEach(kSendBuses, effects);
    for (const auto i : kSendBuses)
        sum(i);
    forEach(kMaster, effects);
    st.work = std::max(std::accumulate(st.cost.begin(), st.cost.end(), 0.0f), st.work * 0.99f);

    auto& master = st.buses[0];
    for (std::uint32_t k = 0; k < n; ++k) {
        float l = master[0][k], r = master[1][k];
        if (st.preview) {
            const auto idx = static_cast<std::size_t>(st.previewPos);
            if (idx + 1 >= st.preview->left.size()) {
                st.preview = nullptr;
            } else {
                const auto t = static_cast<float>(st.previewPos - static_cast<double>(idx));
                l += 0.8f * (st.preview->left[idx] + (st.preview->left[idx + 1] - st.preview->left[idx]) * t);
                r += 0.8f * (st.preview->right[idx] + (st.preview->right[idx + 1] - st.preview->right[idx]) * t);
                st.previewPos += st.preview->sampleRate / sampleRate_;
            }
        }
        if (st.clickIn != kNoGain && st.clickIn-- == 0) {
            st.clickIn = kNoGain;
            st.clickEnv = 0.35f;
            st.clickPhase = 0.0;
        }
        if (st.clickEnv > 1e-4f) {
            st.clickPhase += 2.0 * std::numbers::pi * st.clickHz / sampleRate_;
            const float c = st.clickEnv * static_cast<float>(std::sin(st.clickPhase));
            l += c;
            r += c;
            st.clickEnv *= 1.0f - 60.0f / static_cast<float>(sampleRate_);
        }
        // Safety clip: transparent below -1.4 dBFS, rounds off anything hotter.
        const auto clip = [](float x) {
            const float a = std::abs(x);
            return a <= 0.85f ? x : std::copysign(0.85f + 0.15f * std::tanh((a - 0.85f) / 0.15f), x);
        };
        l = clip(l);
        r = clip(r);
        left[k] += l;
        right[k] += r;
        const float mono = 0.5f * (l + r);
        if (std::abs(mono) > std::abs(st.scopePeak))
            st.scopePeak = mono;
        if (++st.scopeCount >= 64) {
            scope_.push(st.scopePeak);
            st.scopePeak = 0.0f;
            st.scopeCount = 0;
        }
    }
}

void StudioNode::process(const engine::ProcessContext& ctx, std::span<float> left, std::span<float> right) noexcept
{
    const auto begin = std::chrono::steady_clock::now();
    auto& st = *state_;

    while (auto next = pending_.pop()) {
        if (current_) {
            if ((*next)->layout != current_->layout) {
                silence();   // channel numbers moved: old voices would play through the wrong strip
                for (std::size_t i = 0; i < (*next)->channels.size(); ++i)
                    st.channelGain[i] = (*next)->channels[i].gain;
                for (auto& n : st.pluginNotes)
                    n.active = false;
            }
            if ((*next)->songMode != current_->songMode) {
                st.position = st.startedAt = (*next)->from;
                silence();
            }
            retired_.push(current_);
        }
        current_ = *next;
        auto& pads = st.pads->pads();
        for (int b = 0; b < midi::kPadBanks; ++b)
            for (int p = 0; p < midi::kPadsPerBank; ++p) {
                const auto ch = static_cast<std::size_t>(b * midi::kPadsPerBank + p);
                const bool used = ch < current_->channels.size();
                pads.slot(b, p) = {static_cast<std::int16_t>(used ? static_cast<int>(ch) : -1),
                                   used ? current_->channels[ch].key : std::uint8_t{60}, 0};
            }
        pads.setRepeatSwing(static_cast<float>(current_->swing));
    }
    if (!current_)
        return;

    const auto frames = std::min(ctx.frames, maxFrames_);
    if (frames == 0)
        return;
    for (auto& bus : st.buses)
        for (auto& side : bus)
            std::fill_n(side.begin(), frames, 0.0f);

    handleCommands();
    const double blockTicks = frames * current_->ticksPerSecond / sampleRate_;
    const double clock = st.clock;
    while (auto m = midiIn_.pop())
        st.pads->handle(*m, clock, st.padEvents);
    st.pads->pads().advance(clock, clock + blockTicks, st.padEvents);
    playPadEvents(clock);
    if (st.playing)
        sequence(frames);
    st.clock = clock + blockTicks;

    engine::ProcessContext block = ctx;
    block.frames = frames;
    mix(block, left, right);

    std::uint32_t status = 0;
    const auto& pads = st.pads->pads();
    for (int p = 0; p < midi::kPadsPerBank; ++p)
        status |= pads.padActive(p) ? 1u << p : 0u;
    status |= static_cast<std::uint32_t>(pads.bank()) << 16;
    status |= pads.noteRepeat() ? 1u << 18 : 0u;
    status |= pads.sixteenLevels() ? 1u << 19 : 0u;
    tPads_.store(status, std::memory_order_relaxed);
    std::array<midi::MidiMessage, midi::kPadsPerBank> leds{};
    const auto count = st.pads->collectLedUpdates(leds);
    for (std::size_t i = 0; i < count; ++i)
        ledOut_.push(leds[i]);

    tPlaying_.store(st.playing, std::memory_order_relaxed);
    tPosition_.store(st.position, std::memory_order_relaxed);
    const std::chrono::duration<double> took = std::chrono::steady_clock::now() - begin;
    const auto load = static_cast<float>(took.count() * sampleRate_ / frames);
    st.load += (load - st.load) * 0.05f;
    tLoad_.store(st.load, std::memory_order_relaxed);
}

} // namespace freestudio::studio
