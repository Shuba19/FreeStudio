#include "freestudio/midi/MidiLearn.hpp"

#include <algorithm>
#include <cmath>

namespace freestudio::midi {

namespace {
constexpr float kPickupWindow = 2.0f / 127.0f;   // how close an absolute knob must come to grab the value

float clamp01(float v) { return std::clamp(v, 0.0f, 1.0f); }

const char* typeName(SourceType t)
{
    switch (t) {
    case SourceType::CC: return "cc";
    case SourceType::Note: return "note";
    case SourceType::PitchBend: return "pitchbend";
    case SourceType::ChannelPressure: return "pressure";
    }
    return "cc";
}
} // namespace

void MidiLearn::arm(std::string target, EncoderMode mode) { armed_ = Armed{std::move(target), mode}; }

int MidiLearn::decodeRelative(EncoderMode mode, std::uint8_t raw) noexcept
{
    const int v = raw & 0x7F;
    switch (mode) {
    case EncoderMode::Absolute: return v;
    case EncoderMode::RelativeTwos: return v < 64 ? v : v - 128;
    case EncoderMode::RelativeOffset: return v - 64;
    case EncoderMode::RelativeSignBit: return v < 64 ? v : -(v - 64);
    }
    return 0;
}

void MidiLearn::add(MidiMapping m)
{
    // One control drives one target, and one target listens to one control.
    auto clash = [&](const Entry& e) { return e.mapping.source == m.source || e.mapping.target == m.target; };
    entries_.erase(std::remove_if(entries_.begin(), entries_.end(), clash), entries_.end());
    entries_.push_back({std::move(m), {}});
    mappings_.clear();
    for (const auto& e : entries_) mappings_.push_back(e.mapping);
}

bool MidiLearn::removeTarget(const std::string& target)
{
    const auto n = entries_.size();
    entries_.erase(std::remove_if(entries_.begin(), entries_.end(),
                                  [&](const Entry& e) { return e.mapping.target == target; }),
                   entries_.end());
    mappings_.clear();
    for (const auto& e : entries_) mappings_.push_back(e.mapping);
    return entries_.size() != n;
}

void MidiLearn::setCurrentValue(const std::string& target, float value)
{
    for (auto& e : entries_)
        if (e.mapping.target == target) {
            e.state.current = clamp01(value);
            e.state.known = true;
            e.state.pickedUp = false;   // the knob must catch up again
        }
}

std::optional<float> MidiLearn::apply(Entry& e, const MidiMessage& m)
{
    auto& map = e.mapping;
    auto& st = e.state;
    const float lo = map.min, hi = map.max;
    auto scaled = [&](float norm) { return lo + (hi - lo) * clamp01(norm); };

    switch (map.source.type) {
    case SourceType::Note:
        // Notes act as momentary buttons: press = max, release = min.
        return m.isNoteOn() ? hi : lo;
    case SourceType::PitchBend:
        return scaled(static_cast<float>(m.pitchBend()) / 16383.0f);
    case SourceType::ChannelPressure:
        return scaled(static_cast<float>(m.data1()) / 127.0f);
    case SourceType::CC:
        break;
    }

    if (map.mode != EncoderMode::Absolute) {
        const int delta = decodeRelative(map.mode, m.data2());
        const float range = hi - lo;
        float pos = range != 0.0f ? (st.current - lo) / range : 0.0f;
        pos = clamp01(pos + static_cast<float>(delta) * map.sensitivity);
        st.current = scaled(pos);
        st.known = true;
        return st.current;
    }

    const float target = scaled(static_cast<float>(m.data2()) / 127.0f);
    if (map.softTakeover && st.known && !st.pickedUp) {
        const float window = kPickupWindow * std::fabs(hi - lo);
        if (std::fabs(target - st.current) > window) {
            // Not caught up yet. Also accept a crossing between two messages.
            const bool crossed = (st.lastRaw >= 0) && ((st.lastRawValue - st.current) * (target - st.current) < 0.0f);
            st.lastRaw = m.data2();
            st.lastRawValue = target;
            if (!crossed) return std::nullopt;
        }
        st.pickedUp = true;
    }
    st.current = target;
    st.known = true;
    return target;
}

MidiLearn::Result MidiLearn::handle(const MidiMessage& m, const ControllerProfile* profile)
{
    Result r;
    const auto src = sourceOf(m);
    if (!src) return r;

    if (armed_) {
        // Note-offs and centred pitch-bend springs are not deliberate gestures.
        const bool gesture = !(src->type == SourceType::Note && !m.isNoteOn());
        if (gesture) {
            MidiMapping map;
            map.source = *src;
            map.target = armed_->target;
            map.mode = armed_->mode;
            if (profile)
                if (const auto* c = profile->findControl(m)) {
                    if (src->type == SourceType::CC) map.mode = c->mode;
                }
            map.softTakeover = map.mode == EncoderMode::Absolute;
            armed_.reset();
            add(map);
            r.learned = map;
            // The learning move itself does not change the parameter.
            return r;
        }
    }

    for (auto& e : entries_)
        if (e.mapping.source.matches(m))
            if (const auto v = apply(e, m)) r.changes.push_back({e.mapping.target, *v});
    return r;
}

json::Value MidiLearn::toJson() const
{
    json::Value::Array arr;
    for (const auto& e : entries_) {
        const auto& m = e.mapping;
        json::Value o;
        o.set("target", m.target);
        o.set("type", typeName(m.source.type));
        o.set("channel", m.source.channel == kAnyChannel ? json::Value("any") : json::Value(m.source.channel + 1));
        if (m.source.type == SourceType::CC || m.source.type == SourceType::Note)
            o.set("number", static_cast<int>(m.source.number));
        if (m.mode != EncoderMode::Absolute) o.set("mode", std::string(toString(m.mode)));
        if (m.min != 0.0f) o.set("min", static_cast<double>(m.min));
        if (m.max != 1.0f) o.set("max", static_cast<double>(m.max));
        if (!m.softTakeover && m.mode == EncoderMode::Absolute) o.set("softTakeover", false);
        arr.push_back(std::move(o));
    }
    json::Value v;
    v.set("format", "freestudio-midimap");
    v.set("formatVersion", 1);
    v.set("mappings", std::move(arr));
    return v;
}

std::optional<MidiLearn> MidiLearn::fromJson(const json::Value& v, std::string* error)
{
    auto fail = [&](std::string msg) -> std::optional<MidiLearn> {
        if (error) *error = std::move(msg);
        return std::nullopt;
    };
    if (v["format"].asString() != "freestudio-midimap") return fail("format must be freestudio-midimap");
    MidiLearn learn;
    for (const auto& o : v["mappings"].asArray()) {
        MidiMapping m;
        m.target = o["target"].asString();
        if (m.target.empty()) return fail("mapping without target");
        const auto t = o["type"].asString("cc");
        if (t == "cc") m.source.type = SourceType::CC;
        else if (t == "note") m.source.type = SourceType::Note;
        else if (t == "pitchbend") m.source.type = SourceType::PitchBend;
        else if (t == "pressure") m.source.type = SourceType::ChannelPressure;
        else return fail("unknown type " + t);
        const auto& ch = o["channel"];
        if (ch.isString() && ch.asString() == "any") m.source.channel = kAnyChannel;
        else if (ch.isNumber() && ch.asInt() >= 1 && ch.asInt() <= 16) m.source.channel = ch.asInt() - 1;
        else return fail("bad channel for " + m.target);
        const int num = o["number"].asInt(0);
        if (num < 0 || num > 127) return fail("bad number for " + m.target);
        m.source.number = static_cast<std::uint8_t>(num);
        if (const auto mode = encoderModeFromString(o["mode"].asString("absolute"))) m.mode = *mode;
        else return fail("bad mode for " + m.target);
        m.min = static_cast<float>(o["min"].asNumber(0.0));
        m.max = static_cast<float>(o["max"].asNumber(1.0));
        m.softTakeover = o["softTakeover"].asBool(m.mode == EncoderMode::Absolute);
        learn.add(std::move(m));
    }
    return learn;
}

} // namespace freestudio::midi
