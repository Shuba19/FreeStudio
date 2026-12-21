#include "freestudio/midi/PadMode.hpp"

#include <algorithm>
#include <cmath>

namespace freestudio::midi {

namespace {
constexpr core::Ticks kRateTicks[kRepeatRateCount] = {960, 480, 320, 240, 160, 120, 80};
constexpr const char* kRateNames[kRepeatRateCount] = {"1/4", "1/8", "1/8T", "1/16", "1/16T", "1/32", "1/32T"};
// A grid line closer than this fraction of the repeat rate after a press is skipped,
// so a press just before the grid does not flam. Tuning guess; adjust by ear.
constexpr double kFlamGuard = 1.0 / 3.0;
} // namespace

core::Ticks repeatRateTicks(RepeatRate r) noexcept { return kRateTicks[static_cast<int>(r)]; }
const char* toString(RepeatRate r) noexcept { return kRateNames[static_cast<int>(r)]; }

bool repeatRateFromString(std::string_view s, RepeatRate& out) noexcept
{
    for (int i = 0; i < kRepeatRateCount; ++i)
        if (s == kRateNames[i]) {
            out = static_cast<RepeatRate>(i);
            return true;
        }
    return false;
}

// ---------------------------------------------------------------- PadMode

PadMode::PadMode()
{
    for (int b = 0; b < kPadBanks; ++b)
        for (int p = 0; p < kPadsPerBank; ++p) {
            auto& s = slot(b, p);
            s.channel = static_cast<std::int16_t>(b * kPadsPerBank + p);
            s.key = static_cast<std::uint8_t>(std::min(127, 36 + b * kPadsPerBank + p));
        }
    // GM closed hat (42), pedal hat (44) and open hat (46) choke each other.
    slot(0, 6).chokeGroup = 1;
    slot(0, 8).chokeGroup = 1;
    slot(0, 10).chokeGroup = 1;
}

std::size_t PadMode::index(int bank, int pad) noexcept
{
    bank = std::clamp(bank, 0, kPadBanks - 1);
    pad = std::clamp(pad, 0, kPadsPerBank - 1);
    return static_cast<std::size_t>(bank * kPadsPerBank + pad);
}

void PadMode::setBank(int bank) noexcept { bank_ = std::clamp(bank, 0, kPadBanks - 1); }

void PadMode::setRepeatSwing(float percent) noexcept { swing_ = std::clamp(percent, 50.0f, 75.0f); }

void PadMode::setSixteenLevels(bool on, int sourceBank, int sourcePad, LevelsParam param) noexcept
{
    levels_ = on;
    levelsBank_ = std::clamp(sourceBank, 0, kPadBanks - 1);
    levelsPad_ = std::clamp(sourcePad, 0, kPadsPerBank - 1);
    levelsParam_ = param;
}

float PadMode::shape(float v) const noexcept
{
    v = std::clamp(v, 0.0f, 1.0f);
    return curve_ == 1.0f ? v : std::pow(v, curve_);
}

TickPos PadMode::gridTime(long long step) const noexcept
{
    const auto r = static_cast<double>(repeatRateTicks(rate_));
    double t = static_cast<double>(step) * r;
    if (step % 2 != 0)   // every second hit is pushed late by the swing amount
        t += (2.0 * r * static_cast<double>(swing_) / 100.0) - r;
    return t;
}

void PadMode::stopSound(int pad, TickPos at, PadEvents& out) noexcept
{
    auto& h = held_[static_cast<std::size_t>(pad)];
    if (!h.sounding) return;
    out.push({PadEvent::Type::NoteOff, at, h.channel, h.key, 0.0f, h.bank, static_cast<std::uint8_t>(pad), false});
    h.sounding = false;
}

void PadMode::fire(int pad, float velocity, TickPos at, bool repeat, PadEvents& out) noexcept
{
    auto& h = held_[static_cast<std::size_t>(pad)];
    if (h.channel < 0) return;
    stopSound(pad, at, out);
    if (h.choke != 0) {
        for (int other = 0; other < kPadsPerBank; ++other) {
            auto& o = held_[static_cast<std::size_t>(other)];
            if (other == pad || !o.sounding || o.choke != h.choke) continue;
            out.push({PadEvent::Type::Choke, at, o.channel, o.key, 0.0f, o.bank, static_cast<std::uint8_t>(other), false});
            o.sounding = false;
        }
    }
    out.push({PadEvent::Type::NoteOn, at, h.channel, h.key, velocity, h.bank, static_cast<std::uint8_t>(pad), repeat});
    h.sounding = true;
    h.lastFire = at;
}

void PadMode::press(int pad, float velocity, TickPos now, PadEvents& out, int bankOverride) noexcept
{
    if (pad < 0 || pad >= kPadsPerBank) return;
    auto& h = held_[static_cast<std::size_t>(pad)];

    // Pressing a latched, repeating pad again stops it.
    if (h.latched && !h.down) {
        h.latched = false;
        stopSound(pad, now, out);
        return;
    }

    const int bank = bankOverride >= 0 ? std::clamp(bankOverride, 0, kPadBanks - 1) : bank_;
    float vel = fullLevel_ ? 1.0f : shape(velocity);
    PadSlot s = slot(bank, pad);
    if (levels_) {
        s = slot(levelsBank_, levelsPad_);
        if (levelsParam_ == LevelsParam::Velocity) {
            vel = static_cast<float>(pad + 1) / static_cast<float>(kPadsPerBank);
        } else {
            // Pad 1 is 8 semitones down, pad 9 is the original pitch, pad 16 is 7 up (guess at MPC layout).
            s.key = static_cast<std::uint8_t>(std::clamp(static_cast<int>(s.key) + pad - 8, 0, 127));
        }
    } else {
        lastPad_ = pad;
        lastBank_ = bank;
    }

    h.down = true;
    h.velocity = vel;
    h.pressure = -1.0f;
    h.pressedAt = now;
    h.channel = s.channel;
    h.key = s.key;
    h.choke = s.chokeGroup;
    h.bank = static_cast<std::uint8_t>(bank);
    h.latched = repeat_ && latch_;
    fire(pad, vel, now, false, out);
}

void PadMode::release(int pad, TickPos now, PadEvents& out) noexcept
{
    if (pad < 0 || pad >= kPadsPerBank) return;
    auto& h = held_[static_cast<std::size_t>(pad)];
    if (!h.down) return;
    h.down = false;
    if (!h.latched) stopSound(pad, now, out);
}

void PadMode::pressure(int pad, float amount) noexcept
{
    if (pad < 0 || pad >= kPadsPerBank) return;
    auto& h = held_[static_cast<std::size_t>(pad)];
    if (h.down) h.pressure = std::clamp(amount, 0.0f, 1.0f);
}

void PadMode::setNoteRepeat(bool on, TickPos now, PadEvents& out) noexcept
{
    repeat_ = on;
    if (on) return;
    for (int p = 0; p < kPadsPerBank; ++p) {
        auto& h = held_[static_cast<std::size_t>(p)];
        if (h.latched) {
            h.latched = false;
            if (!h.down) stopSound(p, now, out);
        }
    }
}

void PadMode::advance(TickPos from, TickPos to, PadEvents& out) noexcept
{
    if (!repeat_ || to <= from) return;
    const auto rate = static_cast<double>(repeatRateTicks(rate_));
    for (int p = 0; p < kPadsPerBank; ++p) {
        auto& h = held_[static_cast<std::size_t>(p)];
        if (!(h.down || h.latched) || h.channel < 0) continue;
        long long step = static_cast<long long>(std::floor(from / rate)) - 1;
        for (TickPos t = gridTime(step); t < to; t = gridTime(++step)) {
            if (t < from || t <= h.lastFire) continue;
            if (t - h.pressedAt < rate * kFlamGuard) continue;
            const float vel = fullLevel_ ? 1.0f : (h.pressure >= 0.0f ? shape(h.pressure) : h.velocity);
            fire(p, vel, t, true, out);
        }
    }
}

void PadMode::allNotesOff(TickPos now, PadEvents& out) noexcept
{
    for (int p = 0; p < kPadsPerBank; ++p) {
        auto& h = held_[static_cast<std::size_t>(p)];
        h.down = false;
        h.latched = false;
        stopSound(p, now, out);
    }
}

bool PadMode::padActive(int pad) const noexcept
{
    if (pad < 0 || pad >= kPadsPerBank) return false;
    const auto& h = held_[static_cast<std::size_t>(pad)];
    return h.down || h.latched;
}

// ---------------------------------------------------------------- PadController

PadController::PadController(const ControllerProfile& profile)
{
    for (auto& row : noteToPad_) row.fill(-1);
    thruHeld_.fill(-1);
    ledSent_.fill(0xFF);

    anyChannel_ = profile.padChannel == kAnyChannel;
    hwBanks_ = static_cast<int>(std::min<std::size_t>(profile.padNotes.size(), kPadBanks));
    const std::size_t table = anyChannel_ ? 16 : static_cast<std::size_t>(profile.padChannel);
    for (int b = 0; b < hwBanks_; ++b)
        for (int p = 0; p < kPadsPerBank; ++p) {
            const auto note = profile.padNotes[static_cast<std::size_t>(b)][static_cast<std::size_t>(p)];
            padNotes_[static_cast<std::size_t>(b)][static_cast<std::size_t>(p)] = note;
            auto& cell = noteToPad_[table][note];
            if (cell < 0) cell = static_cast<std::int8_t>(b * kPadsPerBank + p);   // first mapping wins
        }

    for (const auto& c : profile.controls) {
        if (c.role == ControlRole::Generic || roleCount_ == roles_.size()) continue;
        roles_[roleCount_++] = {c.source, c.role};
    }
    polyPressure_ = profile.padsSendPolyPressure;
    channelPressure_ = profile.padsSendChannelPressure;
    leds_ = profile.leds;
}

bool PadController::handle(const MidiMessage& m, TickPos now, PadEvents& out) noexcept
{
    using K = MidiMessage::Kind;
    const auto kind = m.kind();

    // Role controls come first: a note-repeat button may share a note with nothing else.
    for (std::size_t i = 0; i < roleCount_; ++i) {
        const auto& r = roles_[i];
        if (!r.source.matches(m)) continue;
        const bool on = kind == K::ControlChange ? m.data2() >= 64 : m.isNoteOn();
        const bool edge = kind == K::ControlChange ? true : m.isNoteOn();
        switch (r.role) {
        case ControlRole::NoteRepeat: pads_.setNoteRepeat(on, now, out); break;
        case ControlRole::NoteRepeatLatch:
            if (edge && on) {
                pads_.setRepeatLatch(!pads_.repeatLatch());
                pads_.setNoteRepeat(pads_.repeatLatch(), now, out);
            }
            break;
        case ControlRole::FullLevel: if (edge && on) pads_.setFullLevel(!pads_.fullLevel()); break;
        case ControlRole::SixteenLevels:
            if (edge && on)
                pads_.setSixteenLevels(!pads_.sixteenLevels(), pads_.lastPadBank(), pads_.lastPad(),
                                       PadMode::LevelsParam::Velocity);
            break;
        case ControlRole::BankA: if (edge && on) pads_.setBank(0); break;
        case ControlRole::BankB: if (edge && on) pads_.setBank(1); break;
        case ControlRole::BankC: if (edge && on) pads_.setBank(2); break;
        case ControlRole::BankD: if (edge && on) pads_.setBank(3); break;
        case ControlRole::BankNext: if (edge && on) pads_.setBank((pads_.bank() + 1) % kPadBanks); break;
        case ControlRole::BankPrev: if (edge && on) pads_.setBank((pads_.bank() + kPadBanks - 1) % kPadBanks); break;
        case ControlRole::RepeatRate:
            if (kind == K::ControlChange)
                pads_.setRepeatRate(static_cast<RepeatRate>(std::min(kRepeatRateCount - 1, m.data2() * kRepeatRateCount / 128)));
            break;
        case ControlRole::Generic: break;
        }
        return true;
    }

    auto lookup = [&](std::uint8_t note) -> int {
        const std::size_t table = anyChannel_ ? 16 : m.channel();
        return noteToPad_[table][note & 0x7F];
    };

    if (kind == K::NoteOn || kind == K::NoteOff) {
        const int idx = lookup(m.data1());
        if (idx >= 0) {
            const int hwBank = idx / kPadsPerBank;
            const int pad = idx % kPadsPerBank;
            if (m.isNoteOn())
                pads_.press(pad, static_cast<float>(m.data2()) / 127.0f, now, out, hwBanks_ > 1 ? hwBank : -1);
            else
                pads_.release(pad, now, out);
            return true;
        }
        // Not a pad: keyboard thru to the selected channel.
        if (thruChannel_ < 0) return false;
        const auto key = m.data1();
        if (m.isNoteOn()) {
            out.push({PadEvent::Type::NoteOn, now, thruChannel_, key, static_cast<float>(m.data2()) / 127.0f, 0, 0xFF, false});
            thruHeld_[key] = static_cast<std::int8_t>(thruChannel_ & 0x7F);
        } else if (thruHeld_[key] >= 0) {
            out.push({PadEvent::Type::NoteOff, now, thruHeld_[key], key, 0.0f, 0, 0xFF, false});
            thruHeld_[key] = -1;
        }
        return true;
    }

    if (kind == K::PolyPressure && polyPressure_) {
        const int idx = lookup(m.data1());
        if (idx >= 0) {
            pads_.pressure(idx % kPadsPerBank, static_cast<float>(m.data2()) / 127.0f);
            return true;
        }
    }
    if (kind == K::ChannelPressure && channelPressure_) {
        // Channel pressure has no note: apply it to every held pad.
        for (int p = 0; p < kPadsPerBank; ++p) pads_.pressure(p, static_cast<float>(m.data1()) / 127.0f);
        return true;
    }
    return false;
}

std::size_t PadController::collectLedUpdates(std::span<MidiMessage> out) noexcept
{
    if (!leds_.enabled) return 0;
    const int bank = pads_.bank();
    if (bank != ledBank_) {
        ledBank_ = bank;
        ledSent_.fill(0xFF);
    }
    // LEDs light on the note of the hardware bank that is showing; with one hardware
    // bank that is bank 0's notes whatever the software bank is.
    const auto& notes = padNotes_[static_cast<std::size_t>(hwBanks_ > 1 ? std::min(bank, hwBanks_ - 1) : 0)];
    std::size_t n = 0;
    for (int p = 0; p < kPadsPerBank && n < out.size(); ++p) {
        std::uint8_t v = leds_.off;
        if (pads_.padActive(p)) v = leds_.playing;
        else if (pads_.slot(bank, p).channel >= 0) v = leds_.assigned;
        auto& sent = ledSent_[static_cast<std::size_t>(p)];
        if (sent == v) continue;
        sent = v;
        out[n++] = MidiMessage::noteOn(static_cast<std::uint8_t>(leds_.channel), notes[static_cast<std::size_t>(p)], v);
    }
    return n;
}

// ---------------------------------------------------------------- recording

void recordHit(core::Pattern& pattern, const std::string& channelId, TickPos tick, std::uint8_t key,
               float velocity, const QuantiseSettings& q, core::Ticks length)
{
    if (pattern.length <= 0) return;
    const auto patLen = static_cast<double>(pattern.length);
    double t = std::fmod(tick, patLen);
    if (t < 0) t += patLen;
    if (q.enabled && q.grid > 0) {
        const auto g = static_cast<double>(q.grid);
        const double snapped = std::round(t / g) * g;
        t += (snapped - t) * static_cast<double>(std::clamp(q.strength, 0.0f, 1.0f));
    }
    auto start = static_cast<core::Ticks>(std::llround(t));
    if (start >= pattern.length) start -= pattern.length;   // snapped onto the loop point

    auto lane = std::find_if(pattern.lanes.begin(), pattern.lanes.end(),
                             [&](const core::Pattern::Lane& l) { return l.channelId == channelId; });
    if (lane == pattern.lanes.end()) {
        pattern.lanes.push_back({channelId, {}});
        lane = std::prev(pattern.lanes.end());
    }
    for (auto& n : lane->notes)
        if (n.start == start && n.key == key) {
            n.velocity = std::max(n.velocity, velocity);
            return;
        }
    lane->notes.push_back({start, length, key, velocity});
    std::sort(lane->notes.begin(), lane->notes.end(),
              [](const core::Note& a, const core::Note& b) { return a.start < b.start; });
}

} // namespace freestudio::midi
