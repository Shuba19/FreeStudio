#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

namespace freestudio::midi {

/// One short MIDI message (no SysEx). Trivially copyable, so it can cross
/// threads through engine::SpscQueue without allocating.
struct MidiMessage {
    enum class Kind : std::uint8_t {
        Invalid, NoteOff, NoteOn, PolyPressure, ControlChange, ProgramChange,
        ChannelPressure, PitchBend, Clock, Start, Continue, Stop, Other
    };

    std::array<std::uint8_t, 3> bytes{};
    std::uint8_t size = 0;
    std::uint16_t port = 0;        // which input port it came from (backend-specific index)
    std::uint64_t timeNs = 0;      // arrival time, monotonic clock; 0 if unknown

    [[nodiscard]] Kind kind() const noexcept;
    /// 0-based channel (0..15). Meaningless for system messages.
    [[nodiscard]] std::uint8_t channel() const noexcept { return bytes[0] & 0x0F; }
    [[nodiscard]] std::uint8_t data1() const noexcept { return bytes[1]; }
    [[nodiscard]] std::uint8_t data2() const noexcept { return bytes[2]; }
    /// Note-on with velocity 0 is a note-off by the MIDI spec.
    [[nodiscard]] bool isNoteOn() const noexcept { return kind() == Kind::NoteOn && bytes[2] > 0; }
    [[nodiscard]] bool isNoteOff() const noexcept
    {
        return kind() == Kind::NoteOff || (kind() == Kind::NoteOn && bytes[2] == 0);
    }
    /// 14-bit pitch bend value, 0..16383 (8192 is centre).
    [[nodiscard]] int pitchBend() const noexcept { return bytes[1] | (bytes[2] << 7); }

    static MidiMessage noteOn(std::uint8_t ch, std::uint8_t note, std::uint8_t vel) noexcept;
    static MidiMessage noteOff(std::uint8_t ch, std::uint8_t note) noexcept;
    static MidiMessage cc(std::uint8_t ch, std::uint8_t number, std::uint8_t value) noexcept;

    friend bool operator==(const MidiMessage& a, const MidiMessage& b) noexcept
    {
        return a.size == b.size && a.bytes == b.bytes;
    }
};

/// Turns a raw MIDI byte stream (rawmidi, USB, a file) into messages.
/// Handles running status, real-time bytes interleaved inside messages, and
/// skips SysEx. Real-time safe: no allocation.
class MidiParser {
public:
    /// Feed one byte. Returns true and fills `out` when a message completes.
    bool feed(std::uint8_t byte, MidiMessage& out) noexcept;

private:
    std::uint8_t status_ = 0;    // running status
    std::uint8_t data_[2]{};
    std::uint8_t have_ = 0;
    bool inSysex_ = false;
};

/// Number of data bytes that follow a status byte (0, 1 or 2), or -1 for SysEx/undefined.
int dataBytesFor(std::uint8_t status) noexcept;

} // namespace freestudio::midi
