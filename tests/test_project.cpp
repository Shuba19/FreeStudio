#include "freestudio/core/Project.hpp"
#include "check.hpp"

#include <cmath>

using namespace freestudio::core;

int main()
{
    Pattern p;
    CHECK(p.toggleStep("kick", 0));
    CHECK(p.toggleStep("kick", 4));
    CHECK(p.lanes.size() == 1);
    CHECK(p.lanes[0].notes.size() == 2);
    CHECK(p.lanes[0].notes[1].start == 4 * kStepTicks);
    CHECK(!p.toggleStep("kick", 0)); // toggling again removes the note
    CHECK(p.lanes[0].notes.size() == 1);

    Project proj;
    proj.tempoBpm = 120.0;
    CHECK(std::abs(proj.ticksToSeconds(kPpq) - 0.5) < 1e-9); // one beat at 120 BPM
    TEST_MAIN_END();
}
