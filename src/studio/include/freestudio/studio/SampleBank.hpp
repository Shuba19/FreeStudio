#pragma once

#include <map>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace freestudio::studio {

/// Audio in memory. Immutable once built, so the audio thread can read it without locks.
struct Sample {
    std::vector<float> left, right;
    double sampleRate = 48000.0;
    [[nodiscard]] double seconds() const { return static_cast<double>(left.size()) / sampleRate; }
};

/// A sound that ships inside the program, synthesized on first use.
struct BuiltinSound {
    std::string_view uri;    // "builtin:kick"
    std::string_view name;   // "Kick"
    std::string_view group;  // browser folder
};

/// Loads samples once and keeps them for the session. Keeping them means a sounding voice can
/// never lose its audio when its channel is deleted. Control threads only.
class SampleBank {
public:
    static std::span<const BuiltinSound> builtins();

    /// `source` is a "builtin:" URI or a WAV path. Returns nullptr and fills `error` on failure.
    std::shared_ptr<const Sample> get(const std::string& source, std::string* error = nullptr);

private:
    std::map<std::string, std::shared_ptr<const Sample>> loaded_;
};

/// Short name for a sample source: "Kick", or the file name without its extension.
[[nodiscard]] std::string sampleDisplayName(const std::string& source);

} // namespace freestudio::studio
