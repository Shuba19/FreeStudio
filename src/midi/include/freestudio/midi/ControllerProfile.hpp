#pragma once

#include "freestudio/midi/Json.hpp"
#include "freestudio/midi/MidiMessage.hpp"

#include <array>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace freestudio::midi {

inline constexpr int kPadsPerBank = 16;
inline constexpr int kPadBanks = 4;          // A to D
inline constexpr int kAnyChannel = -1;

/// How a knob or encoder reports movement.
enum class EncoderMode : std::uint8_t {
    Absolute,          // 0..127 is the position
    RelativeTwos,      // 1..63 = +n, 127..65 = -1..-63 (Akai, many others)
    RelativeOffset,    // 64 = no change, 65 = +1, 63 = -1 (binary offset)
    RelativeSignBit,   // 1..63 = +n, 65..127 = -1..-63
};

std::string_view toString(EncoderMode m);
std::optional<EncoderMode> encoderModeFromString(std::string_view s);

/// What a control on the device means to FreeStudio when it is not MIDI-learned.
/// "knob" and "fader" are plain controls for MIDI learn; the rest drive pad mode.
enum class ControlRole : std::uint8_t {
    Generic, NoteRepeat, NoteRepeatLatch, FullLevel, SixteenLevels,
    BankA, BankB, BankC, BankD, BankNext, BankPrev, RepeatRate,
};

std::string_view toString(ControlRole r);
std::optional<ControlRole> controlRoleFromString(std::string_view s);

enum class SourceType : std::uint8_t { CC, Note, PitchBend, ChannelPressure };

/// One addressable control on a device (also the source side of a MIDI-learn mapping).
struct MidiSource {
    SourceType type = SourceType::CC;
    int channel = 0;          // 0-based, or kAnyChannel
    std::uint8_t number = 0;  // CC or note number; unused for pitch bend and pressure

    [[nodiscard]] bool matches(const MidiMessage& m) const noexcept;
    friend bool operator==(const MidiSource&, const MidiSource&) = default;
};

/// Builds the source a message comes from, or nullopt for messages that are not controls.
std::optional<MidiSource> sourceOf(const MidiMessage& m) noexcept;

struct ControlSpec {
    std::string id;           // "knob1", "noteRepeat"...
    std::string label;        // as printed on the hardware
    MidiSource source;
    EncoderMode mode = EncoderMode::Absolute;
    ControlRole role = ControlRole::Generic;
};

/// How the hardware lights its pads. Values are sent back on the pad's note.
struct LedSpec {
    bool enabled = false;
    int channel = 0;          // 0-based
    std::uint8_t off = 0;
    std::uint8_t assigned = 1;   // pad has a sound
    std::uint8_t playing = 127;  // pad is held or repeating
};

/// A controller profile: one JSON file per controller model. Shareable as a pack.
struct ControllerProfile {
    static constexpr const char* kFormat = "freestudio-controller";
    static constexpr int kFormatVersion = 1;

    std::string id;                        // reverse-DNS, e.g. "com.akaipro.mpd218"
    std::string name;
    std::string vendor;
    std::vector<std::string> portMatch;    // case-insensitive substrings of the ALSA/PipeWire port name

    int padChannel = kAnyChannel;          // 0-based, or any
    /// Notes the pads send, one array of 16 per hardware bank, pad 1 = bottom-left,
    /// left to right then upwards (MPC order). Hardware bank N maps to FreeStudio bank N.
    std::vector<std::array<std::uint8_t, kPadsPerBank>> padNotes;
    bool padsSendPolyPressure = false;
    bool padsSendChannelPressure = false;

    std::vector<ControlSpec> controls;
    LedSpec leds;

    [[nodiscard]] bool matchesPort(std::string_view portName) const;
    [[nodiscard]] const ControlSpec* findControl(const MidiMessage& m) const;
};

struct ProfileError {
    std::string field;
    std::string message;
};

std::optional<ControllerProfile> profileFromJson(const json::Value& v, std::vector<ProfileError>& errors);
json::Value profileToJson(const ControllerProfile& p);
std::optional<ControllerProfile> loadProfile(const std::filesystem::path& file, std::vector<ProfileError>& errors);

/// The profile used when no file matches: 16 pads on GM drum notes 36-51, any channel.
ControllerProfile genericPadProfile();

/// All profiles found on disk, searched in order: $FREESTUDIO_CONTROLLER_DIR,
/// ~/.local/share/freestudio/controllers, and the source tree's profiles/controllers.
class ProfileLibrary {
public:
    /// Loads every *.json in `dir`. Later directories never replace an id already loaded,
    /// so a user's own copy wins over the bundled one. Returns the number loaded.
    int loadDirectory(const std::filesystem::path& dir, std::vector<std::string>* warnings = nullptr);
    void loadDefaultLocations(std::vector<std::string>* warnings = nullptr);
    void add(ControllerProfile p);

    /// Best profile for a port: the longest matching substring wins. Nullptr if none.
    [[nodiscard]] const ControllerProfile* match(std::string_view portName) const;
    [[nodiscard]] const ControllerProfile* byId(std::string_view id) const;
    [[nodiscard]] const std::vector<ControllerProfile>& all() const { return profiles_; }

    static std::vector<std::filesystem::path> defaultDirectories();

private:
    std::vector<ControllerProfile> profiles_;
};

} // namespace freestudio::midi
