#include "freestudio/midi/MidiMessage.hpp"

namespace freestudio::midi {

MidiMessage::Kind MidiMessage::kind() const noexcept
{
    if (size == 0)
        return Kind::Invalid;
    const std::uint8_t s = bytes[0];
    switch (s & 0xF0) {
    case 0x80: return Kind::NoteOff;
    case 0x90: return Kind::NoteOn;
    case 0xA0: return Kind::PolyPressure;
    case 0xB0: return Kind::ControlChange;
    case 0xC0: return Kind::ProgramChange;
    case 0xD0: return Kind::ChannelPressure;
    case 0xE0: return Kind::PitchBend;
    default: break;
    }
    switch (s) {
    case 0xF8: return Kind::Clock;
    case 0xFA: return Kind::Start;
    case 0xFB: return Kind::Continue;
    case 0xFC: return Kind::Stop;
    default: return Kind::Other;
    }
}

MidiMessage MidiMessage::noteOn(std::uint8_t ch, std::uint8_t note, std::uint8_t vel) noexcept
{
    MidiMessage m;
    m.bytes = {static_cast<std::uint8_t>(0x90 | (ch & 0x0F)), static_cast<std::uint8_t>(note & 0x7F),
               static_cast<std::uint8_t>(vel & 0x7F)};
    m.size = 3;
    return m;
}

MidiMessage MidiMessage::noteOff(std::uint8_t ch, std::uint8_t note) noexcept
{
    MidiMessage m;
    m.bytes = {static_cast<std::uint8_t>(0x80 | (ch & 0x0F)), static_cast<std::uint8_t>(note & 0x7F), 0};
    m.size = 3;
    return m;
}

MidiMessage MidiMessage::cc(std::uint8_t ch, std::uint8_t number, std::uint8_t value) noexcept
{
    MidiMessage m;
    m.bytes = {static_cast<std::uint8_t>(0xB0 | (ch & 0x0F)), static_cast<std::uint8_t>(number & 0x7F),
               static_cast<std::uint8_t>(value & 0x7F)};
    m.size = 3;
    return m;
}

int dataBytesFor(std::uint8_t status) noexcept
{
    if (status < 0xF0) {
        const auto hi = status & 0xF0;
        return (hi == 0xC0 || hi == 0xD0) ? 1 : 2;
    }
    switch (status) {
    case 0xF1: case 0xF3: return 1;  // MTC quarter frame, song select
    case 0xF2: return 2;             // song position
    case 0xF0: case 0xF4: case 0xF5: return -1;
    default: return 0;               // tune request, EOX, real-time
    }
}

bool MidiParser::feed(std::uint8_t byte, MidiMessage& out) noexcept
{
    if (byte >= 0xF8) {               // real-time: may appear anywhere, never breaks running status
        if (byte == 0xF9 || byte == 0xFD)
            return false;             // undefined
        out = MidiMessage{};
        out.bytes[0] = byte;
        out.size = 1;
        return true;
    }
    if (byte & 0x80) {                // status byte
        if (byte == 0xF0) { inSysex_ = true; status_ = 0; return false; }
        if (byte == 0xF7) { inSysex_ = false; return false; }
        inSysex_ = false;
        have_ = 0;
        const int n = dataBytesFor(byte);
        if (n < 0) { status_ = 0; return false; }
        if (n == 0) {                 // e.g. tune request
            status_ = 0;
            out = MidiMessage{};
            out.bytes[0] = byte;
            out.size = 1;
            return true;
        }
        status_ = byte;
        return false;
    }
    // data byte
    if (inSysex_ || status_ == 0)
        return false;
    data_[have_++] = byte;
    const int need = dataBytesFor(status_);
    if (have_ < need)
        return false;
    out = MidiMessage{};
    out.bytes = {status_, data_[0], need == 2 ? data_[1] : std::uint8_t{0}};
    out.size = static_cast<std::uint8_t>(1 + need);
    have_ = 0;
    if (status_ >= 0xF0)              // system common has no running status
        status_ = 0;
    return true;
}

} // namespace freestudio::midi
