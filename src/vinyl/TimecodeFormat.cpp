#include "freestudio/vinyl/TimecodeFormat.hpp"

#include <algorithm>
#include <array>
#include <bit>

namespace freestudio::vinyl {

namespace {

constexpr std::uint32_t parity(std::uint32_t v) noexcept { return std::popcount(v) & 1u; }

// Parameters from xwax's timecoder.c (GPL-3), which reads these records today.
// Not yet verified against physical records in FreeStudio: treat as a first guess.
constexpr std::array kFormats{
    TimecodeFormat{"serato_2a", "Serato 2nd Ed., side A", 1000, 20, 0x59017, 0x361e4, 712000, 707000},
    TimecodeFormat{"serato_2b", "Serato 2nd Ed., side B", 1000, 20, 0x8f3c6, 0x4f0d8, 922000, 917000},
    TimecodeFormat{"serato_cd", "Serato CD", 1000, 20, 0xd8b40, 0x34d54, 950000, 940000},
    TimecodeFormat{"traktor_a", "Traktor Scratch, side A", 2000, 23, 0x134503, 0x041040, 1500000, 1480000,
                   true, true, true},
    TimecodeFormat{"traktor_b", "Traktor Scratch, side B", 2000, 23, 0x32066c, 0x041040, 2110000, 2090000,
                   true, true, true},
    TimecodeFormat{"mixvibes_v2", "MixVibes V2", 1300, 20, 0x22c90, 0x00008, 950000, 923000,
                   false, false, true},
    TimecodeFormat{"mixvibes_7inch", "MixVibes 7\"", 1300, 20, 0x22c90, 0x00008, 312000, 310000,
                   false, false, true},
    TimecodeFormat{"pioneer_a", "Pioneer RekordBox DVS Control Vinyl, side A", 1000, 20, 0x78370, 0x7933a,
                   635000, 614000, false, true, false},
    TimecodeFormat{"pioneer_b", "Pioneer RekordBox DVS Control Vinyl, side B", 1000, 20, 0xf7012, 0x2ef1c,
                   918500, 913000, false, true, false},
};

} // namespace

std::uint32_t TimecodeFormat::forward(std::uint32_t code) const noexcept
{
    const std::uint32_t in = parity(code & (taps | 1u));
    return (code >> 1) | (in << (bits - 1));
}

std::uint32_t TimecodeFormat::reverse(std::uint32_t code) const noexcept
{
    const std::uint32_t in = parity(code & ((taps >> 1) | (1u << (bits - 1))));
    return ((code << 1) & mask()) | in;
}

std::span<const TimecodeFormat> timecodeFormats() { return kFormats; }

const TimecodeFormat* findTimecodeFormat(std::string_view id)
{
    for (const auto& f : kFormats)
        if (f.id == id)
            return &f;
    return nullptr;
}

std::shared_ptr<const TimecodeLookup> TimecodeLookup::build(const TimecodeFormat& format)
{
    std::shared_ptr<TimecodeLookup> t(new TimecodeLookup(format));
    t->codes_.resize(format.length);
    t->sorted_.resize(format.length);
    std::uint32_t code = format.seed;
    for (std::uint32_t i = 0; i < format.length; ++i) {
        t->codes_[i] = code;
        t->sorted_[i] = {code, i};
        code = format.forward(code);
    }
    std::sort(t->sorted_.begin(), t->sorted_.end());
    const auto dup = std::adjacent_find(t->sorted_.begin(), t->sorted_.end(),
                                        [](auto& a, auto& b) { return a.first == b.first; });
    if (dup != t->sorted_.end())
        return nullptr;
    return t;
}

std::optional<std::uint32_t> TimecodeLookup::lookup(std::uint32_t code) const noexcept
{
    const auto it = std::lower_bound(sorted_.begin(), sorted_.end(), code,
                                     [](const auto& e, std::uint32_t c) { return e.first < c; });
    if (it == sorted_.end() || it->first != code)
        return std::nullopt;
    return it->second;
}

} // namespace freestudio::vinyl
