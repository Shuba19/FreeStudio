#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace freestudio::vinyl {

/// Description of a timecode vinyl / CD format.
///
/// Every format we know of uses the same idea: a stereo sine carrier with the two
/// channels 90 degrees apart (so direction can be told), and one data bit per carrier
/// cycle, carried as the peak amplitude of the "primary" channel. The bits form a
/// maximal-length LFSR sequence, so any `bits` consecutive bits name one place on the record.
///
/// Parameters for the commercial formats are the ones the xwax project publishes
/// (timecoder.c, GPL-3). They have not been checked against a real record here.
struct TimecodeFormat {
    std::string_view id;          ///< e.g. "serato_2a"
    std::string_view description; ///< e.g. "Serato 2nd Ed., side A"
    unsigned carrierHz = 1000;    ///< carrier cycles per second at 33 1/3 rpm = position resolution
    unsigned bits = 20;           ///< LFSR width
    std::uint32_t seed = 0;       ///< code at cycle 0
    std::uint32_t taps = 0;       ///< LFSR feedback taps
    std::uint32_t length = 0;     ///< cycles on the record
    std::uint32_t safe = 0;       ///< last cycle before the run-out area
    bool primaryIsLeft = false;   ///< default primary channel is the right one
    bool invertPolarity = false;  ///< bits are read on the negative peak of the primary
    bool invertPhase = false;     ///< forward rotation has the secondary leading instead of lagging

    [[nodiscard]] std::uint32_t mask() const noexcept { return (bits >= 32) ? 0xffffffffu : ((1u << bits) - 1u); }
    [[nodiscard]] double lengthSeconds() const noexcept { return double(length) / carrierHz; }

    /// Next code when the record moves forward one cycle. New bit enters at the MSB.
    [[nodiscard]] std::uint32_t forward(std::uint32_t code) const noexcept;
    /// Previous code. Inverse of forward().
    [[nodiscard]] std::uint32_t reverse(std::uint32_t code) const noexcept;
    /// The data bit carried by the cycle whose code is `code` (its MSB).
    [[nodiscard]] bool bitOf(std::uint32_t code) const noexcept { return (code >> (bits - 1)) & 1u; }
};

/// Built-in formats. The first one is the default.
std::span<const TimecodeFormat> timecodeFormats();
const TimecodeFormat* findTimecodeFormat(std::string_view id);

/// Maps a code to its cycle index on the record. Built once off the audio thread
/// (a few MB, tens of milliseconds), then shared read-only. lookup() is real-time safe.
class TimecodeLookup {
public:
    /// Builds the table. Returns nullptr if the LFSR repeats before `length`
    /// (which would mean the format parameters are wrong).
    static std::shared_ptr<const TimecodeLookup> build(const TimecodeFormat& format);

    [[nodiscard]] const TimecodeFormat& format() const noexcept { return format_; }
    [[nodiscard]] std::optional<std::uint32_t> lookup(std::uint32_t code) const noexcept;
    /// Code at cycle `index` (for the signal generator and tests).
    [[nodiscard]] std::uint32_t codeAt(std::uint32_t index) const noexcept { return codes_[index]; }

private:
    explicit TimecodeLookup(const TimecodeFormat& f) : format_(f) {}
    TimecodeFormat format_;
    std::vector<std::uint32_t> codes_;                          // index -> code
    std::vector<std::pair<std::uint32_t, std::uint32_t>> sorted_; // (code, index) sorted by code
};

} // namespace freestudio::vinyl
