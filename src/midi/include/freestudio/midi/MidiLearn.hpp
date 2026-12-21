#pragma once

#include "freestudio/midi/ControllerProfile.hpp"
#include "freestudio/midi/Json.hpp"
#include "freestudio/midi/MidiMessage.hpp"

#include <optional>
#include <string>
#include <vector>

namespace freestudio::midi {

/// One learned binding: a hardware control drives one parameter.
/// Targets are stable strings the app resolves, e.g. "mixer/3/volume",
/// "channel/<uuid>/pitch", "transport/play". The engine never sees strings.
struct MidiMapping {
    MidiSource source;
    std::string target;
    EncoderMode mode = EncoderMode::Absolute;
    float min = 0.0f;              // value range the control sweeps, in normalised 0..1 units
    float max = 1.0f;
    float sensitivity = 1.0f / 128.0f;  // per encoder tick, for relative modes
    bool softTakeover = true;      // absolute controls must "pick up" the current value first
};

/// A normalised parameter change produced by a mapping (0..1, already scaled by min/max).
struct ParamChange {
    std::string target;
    float value = 0.0f;
};

/// MIDI learn: arm a target, move a control, done. Runs on the control thread
/// (it owns strings), not the audio thread; resulting ParamChanges go to the engine
/// through the command queue.
class MidiLearn {
public:
    /// The next CC, note, pitch bend or pressure message binds to `target`.
    void arm(std::string target, EncoderMode mode = EncoderMode::Absolute);
    void cancel() { armed_.reset(); }
    [[nodiscard]] bool armed() const { return armed_.has_value(); }

    struct Result {
        std::optional<MidiMapping> learned;      // set when this message completed a learn
        std::vector<ParamChange> changes;        // parameter changes to apply
    };

    /// Feed every incoming message. If a profile is given, its encoder mode for the
    /// control is used when learning (so relative knobs learn correctly).
    Result handle(const MidiMessage& m, const ControllerProfile* profile = nullptr);

    /// Tell the map the parameter's current value, e.g. after the user moved it with
    /// the mouse, so soft takeover and relative encoders start from the right place.
    void setCurrentValue(const std::string& target, float value);

    void add(MidiMapping m);
    bool removeTarget(const std::string& target);
    [[nodiscard]] const std::vector<MidiMapping>& mappings() const { return mappings_; }

    /// Saved per controller in the project and shareable inside a controller pack.
    [[nodiscard]] json::Value toJson() const;
    static std::optional<MidiLearn> fromJson(const json::Value& v, std::string* error = nullptr);

    /// Applies an encoder mode to a raw 7-bit value: delta in ticks for relative
    /// modes, or the absolute position 0..127.
    static int decodeRelative(EncoderMode mode, std::uint8_t raw) noexcept;

private:
    struct State {
        float current = 0.0f;      // last known parameter value (normalised, after min/max)
        bool pickedUp = false;
        bool known = false;
        int lastRaw = -1;          // previous raw CC, to catch a fast knob crossing the value
        float lastRawValue = 0.0f;
    };
    struct Entry {
        MidiMapping mapping;
        State state;
    };
    struct Armed {
        std::string target;
        EncoderMode mode;
    };

    std::optional<float> apply(Entry& e, const MidiMessage& m);

    std::vector<MidiMapping> mappings_;   // public view, kept in sync with entries_
    std::vector<Entry> entries_;
    std::optional<Armed> armed_;
};

} // namespace freestudio::midi
