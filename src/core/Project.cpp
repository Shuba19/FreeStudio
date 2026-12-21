#include "freestudio/core/Project.hpp"

#include <algorithm>

namespace freestudio::core {

bool Pattern::toggleStep(const std::string& channelId, int step)
{
    const Ticks start = static_cast<Ticks>(step) * kStepTicks;

    auto lane = std::find_if(lanes.begin(), lanes.end(),
                             [&](const Lane& l) { return l.channelId == channelId; });
    if (lane == lanes.end()) {
        lanes.push_back(Lane{channelId, {}});
        lane = std::prev(lanes.end());
    }

    auto& notes = lane->notes;
    auto hit = std::find_if(notes.begin(), notes.end(),
                            [&](const Note& n) { return n.start == start; });
    if (hit != notes.end()) {
        notes.erase(hit);
        return false;
    }
    notes.push_back(Note{start, kStepTicks, 60, 0.8f});
    return true;
}

double Project::ticksToSeconds(Ticks t) const
{
    return static_cast<double>(t) / static_cast<double>(kPpq) * 60.0 / tempoBpm;
}

} // namespace freestudio::core
