#include "freestudio/core/Project.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <random>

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

double Project::ticksToSeconds(Ticks t) const
{
    return static_cast<double>(t) / static_cast<double>(kPpq) * 60.0 / tempoBpm;
}

} // namespace freestudio::core
