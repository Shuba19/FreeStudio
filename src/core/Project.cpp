#include "freestudio/core/Project.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <random>
#include <utility>

namespace freestudio::core {

bool Pattern::toggleStep(const std::string& channelId, int step, std::uint8_t key)
{
    const Ticks start = static_cast<Ticks>(step) * kStepTicks;

    auto& notes = laneFor(channelId).notes;
    auto hit = std::find_if(notes.begin(), notes.end(),
                            [&](const Note& n) { return n.start == start; });
    if (hit != notes.end()) {
        notes.erase(hit);
        return false;
    }
    notes.push_back(Note{start, kStepTicks, key, 0.8f});
    return true;
}

const Pattern::Lane* Pattern::lane(const std::string& channelId) const
{
    const auto it = std::find_if(lanes.begin(), lanes.end(), [&](const Lane& l) { return l.channelId == channelId; });
    return it == lanes.end() ? nullptr : &*it;
}

Pattern::Lane& Pattern::laneFor(const std::string& channelId)
{
    const auto it = std::find_if(lanes.begin(), lanes.end(), [&](const Lane& l) { return l.channelId == channelId; });
    if (it != lanes.end())
        return *it;
    lanes.push_back(Lane{channelId, {}});
    return lanes.back();
}

float faderDb(float position) noexcept
{
    // 60 dB per decade of position: 0.8 -> 0 dB, 1.0 -> +5.8 dB, 0.4 -> -18 dB.
    return position <= 0.001f ? -120.0f : 60.0f * std::log10(position / 0.8f);
}

float faderGain(float position) noexcept
{
    return position <= 0.001f ? 0.0f : std::pow(10.0f, faderDb(position) / 20.0f);
}

std::string newId()
{
    static std::mt19937_64 rng{std::random_device{}()};
    const std::uint64_t a = (rng() & ~0xF000ull) | 0x4000ull;
    const std::uint64_t b = (rng() & ~(3ull << 62)) | (2ull << 62);
    char out[37];
    std::snprintf(out, sizeof out, "%08llx-%04llx-%04llx-%04llx-%012llx", static_cast<unsigned long long>(a >> 32),
                  static_cast<unsigned long long>((a >> 16) & 0xFFFF), static_cast<unsigned long long>(a & 0xFFFF),
                  static_cast<unsigned long long>(b >> 48), static_cast<unsigned long long>(b & 0xFFFFFFFFFFFFull));
    return out;
}

namespace {
template <typename V>
auto* findById(V& items, const std::string& id)
{
    const auto it = std::find_if(items.begin(), items.end(), [&](const auto& x) { return x.id == id; });
    return it == items.end() ? nullptr : &*it;
}
} // namespace

const Channel* Project::channel(const std::string& id) const { return findById(channels, id); }
Channel* Project::channel(const std::string& id) { return findById(channels, id); }
const Pattern* Project::pattern(const std::string& id) const { return findById(patterns, id); }
Pattern* Project::pattern(const std::string& id) { return findById(patterns, id); }

Ticks Project::clipLength(const Clip& clip) const
{
    if (clip.length > 0)
        return clip.length;
    const auto* p = pattern(clip.patternId);
    return p ? p->length : kBarTicks;
}

Ticks Project::songLength() const
{
    Ticks end = 0;
    for (const auto& c : playlist)
        end = std::max(end, c.start + clipLength(c));
    return (end + kBarTicks - 1) / kBarTicks * kBarTicks;
}

int Project::addTrack(TrackKind kind, std::string name, std::uint32_t color, int at)
{
    PlaylistTrack t;
    t.name = std::move(name);
    t.color = color;
    t.kind = kind;
    if (kind != TrackKind::Pattern) {
        if (mixer.size() < static_cast<std::size_t>(kFixedInserts) || mixer.size() >= static_cast<std::size_t>(kMaxInserts))
            return -1;
        MixerInsert strip;
        strip.name = t.name;
        strip.color = color;
        t.insert = static_cast<int>(mixer.size());
        mixer.push_back(std::move(strip));
    }
    if (kind == TrackKind::Midi) {
        Channel c;
        c.id = t.channelId = newId();
        c.name = t.name;
        c.deviceUri = "freestudio:pluck";
        c.color = color;
        c.insert = t.insert;
        c.oneShot = false;
        c.pianoRoll = true;
        channels.push_back(std::move(c));
    }
    if (at < 0 || static_cast<std::size_t>(at) > tracks.size())
        at = static_cast<int>(tracks.size());
    for (auto& c : playlist)
        c.track += c.track >= at ? 1 : 0;
    tracks.insert(tracks.begin() + at, std::move(t));
    return at;
}

void Project::removeTrack(int index)
{
    if (index < 0 || static_cast<std::size_t>(index) >= tracks.size())
        return;
    const auto gone = tracks[static_cast<std::size_t>(index)];
    std::vector<std::string> played;
    for (const auto& c : playlist)
        if (c.track == index && c.sample.empty())
            played.push_back(c.patternId);
    std::erase_if(playlist, [&](const Clip& c) { return c.track == index; });
    for (auto& c : playlist)
        c.track -= c.track > index ? 1 : 0;
    tracks.erase(tracks.begin() + index);

    if (gone.kind == TrackKind::Midi) {
        std::erase_if(channels, [&](const Channel& c) { return c.id == gone.channelId; });
        for (auto& p : patterns)
            std::erase_if(p.lanes, [&](const auto& l) { return l.channelId == gone.channelId; });
        for (const auto& id : played) {   // its note clips, unless they are used elsewhere
            const auto* p = pattern(id);
            const bool used = std::any_of(playlist.begin(), playlist.end(), [&](const Clip& c) { return c.patternId == id; });
            if (p && !used && patterns.size() > 1 &&
                std::all_of(p->lanes.begin(), p->lanes.end(), [](const auto& l) { return l.notes.empty(); }))
                std::erase_if(patterns, [&](const Pattern& x) { return x.id == id; });
        }
    }
    if (gone.insert >= kFixedInserts && static_cast<std::size_t>(gone.insert) < mixer.size()) {
        mixer.erase(mixer.begin() + gone.insert);
        for (auto& c : channels)
            c.insert = c.insert == gone.insert ? 0 : c.insert - (c.insert > gone.insert ? 1 : 0);
        for (auto& t : tracks)
            t.insert -= t.insert > gone.insert ? 1 : 0;
    }
}

int Project::addMidiClip(int track, Ticks start, Ticks length)
{
    const auto& t = tracks[static_cast<std::size_t>(track)];
    Pattern p;
    p.id = newId();
    const auto count = std::count_if(playlist.begin(), playlist.end(), [&](const Clip& c) { return c.track == track; });
    p.name = t.name + " " + std::to_string(count + 1);
    p.length = std::max(kStepTicks, length);
    p.lanes.push_back({t.channelId, {}});
    Clip c;
    c.patternId = p.id;
    c.track = track;
    c.start = start;
    c.length = p.length;
    patterns.push_back(std::move(p));
    playlist.push_back(std::move(c));
    return static_cast<int>(playlist.size()) - 1;
}

bool Project::accepts(int track, const Clip& clip) const
{
    if (track < 0 || static_cast<std::size_t>(track) >= tracks.size())
        return false;
    const auto kind = tracks[static_cast<std::size_t>(track)].kind;
    return kind == TrackKind::Pattern || (kind == TrackKind::Audio) == !clip.sample.empty();
}

void Project::trim(Clip& c, Ticks start, Ticks end) const
{
    const Ticks oldEnd = c.start + clipLength(c);
    if (!c.sample.empty()) {   // `offset` is the first part of the file used; reversed clips end on it
        if (c.reversed) {
            end = std::min(end, oldEnd + c.offset);
            c.offset -= end - oldEnd;
        } else {
            start = std::max(start, c.start - c.offset);
            c.offset += start - c.start;
        }
    } else if (const auto* p = pattern(c.patternId); p && p->length > 0) {
        c.offset = ((c.offset + start - c.start) % p->length + p->length) % p->length;
    }
    c.start = start;
    c.length = std::max<Ticks>(1, end - start);
    c.fadeIn = std::min(c.fadeIn, c.length);
    c.fadeOut = std::min(c.fadeOut, c.length - c.fadeIn);
}

bool Project::slice(int index, Ticks at)
{
    if (index < 0 || static_cast<std::size_t>(index) >= playlist.size())
        return false;
    auto& a = playlist[static_cast<std::size_t>(index)];
    const Ticks end = a.start + clipLength(a);
    if (at <= a.start || at >= end)
        return false;
    Clip b = a;
    a.fadeOut = b.fadeIn = 0;
    trim(a, a.start, at);
    trim(b, at, end);
    playlist.push_back(std::move(b));
    return true;
}

int Project::trackOfChannel(const std::string& channelId) const
{
    for (std::size_t i = 0; i < tracks.size(); ++i)
        if (tracks[i].kind == TrackKind::Midi && tracks[i].channelId == channelId)
            return static_cast<int>(i);
    return -1;
}

std::span<const StripParamInfo> stripParams() noexcept
{
    using P = StripParam;
    using M = MixerInsert;
    static constexpr std::array<StripParamInfo, kStripParamCount> kParams{{
        {P::Gain, "gain", "Gain", -24, 24, 0, &M::gain},
        {P::Drive, "drive", "Saturation", 0, 1, 0, &M::drive},
        {P::Filter, "filter", "Filter", -1, 1, 0, &M::filter},
        {P::Pan, "pan", "Pan", -1, 1, 0, &M::pan},
        {P::Volume, "volume", "Volume", 0, 1, 0.8f, &M::volume},
        {P::ReverbSend, "reverb", "Send to reverb", 0, 1, 0, &M::reverbSend},
        {P::ReverbPan, "reverbPan", "Reverb send pan", -1, 1, 0, &M::reverbPan},
        {P::DelaySend, "delay", "Send to delay", 0, 1, 0, &M::delaySend},
        {P::DelayPan, "delayPan", "Delay send pan", -1, 1, 0, &M::delayPan},
    }};
    return kParams;
}

std::optional<StripParam> stripParamFromId(std::string_view id) noexcept
{
    for (const auto& p : stripParams())
        if (id == p.id)
            return p.param;
    return std::nullopt;
}

float AutomationLane::at(double tick, float fallback) const noexcept
{
    if (points.empty())
        return fallback;
    const auto next = std::upper_bound(points.begin(), points.end(), tick,
                                       [](double t, const AutomationPoint& p) { return t < static_cast<double>(p.tick); });
    if (next == points.begin())
        return next->value;
    const auto& a = *(next - 1);
    if (next == points.end())
        return a.value;
    const double span = static_cast<double>(next->tick - a.tick);
    return a.value + (next->value - a.value) * static_cast<float>((tick - static_cast<double>(a.tick)) / span);
}

const AutomationLane* MixerInsert::lane(StripParam p) const
{
    const auto it = std::find_if(automation.begin(), automation.end(), [p](const auto& l) { return l.param == p; });
    return it == automation.end() ? nullptr : &*it;
}

AutomationLane* MixerInsert::lane(StripParam p) { return const_cast<AutomationLane*>(std::as_const(*this).lane(p)); }

float MixerInsert::valueAt(StripParam p, double tick) const noexcept
{
    const float fixed = this->*info(p).field;
    const auto* l = lane(p);
    return l && l->enabled ? l->at(tick, fixed) : fixed;
}

double Project::ticksToSeconds(Ticks t) const
{
    return static_cast<double>(t) / static_cast<double>(kPpq) * 60.0 / tempoBpm;
}

} // namespace freestudio::core
