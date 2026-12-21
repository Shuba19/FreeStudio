#include "freestudio/engine/AudioGraph.hpp"
#include "freestudio/engine/SpscQueue.hpp"
#include "freestudio/io/AudioBackend.hpp"
#include "check.hpp"

#include <algorithm>
#include <cmath>
#include <memory>

using namespace freestudio;

int main()
{
    // SPSC queue: FIFO order and capacity - 1 usable slots.
    engine::SpscQueue<int, 4> q;
    CHECK(q.push(1));
    CHECK(q.push(2));
    CHECK(q.push(3));
    CHECK(!q.push(4));
    CHECK(q.pop().value() == 1);
    CHECK(q.pop().value() == 2);
    CHECK(q.pop().value() == 3);
    CHECK(!q.pop().has_value());

    // Silent while stopped.
    {
        engine::AudioGraph g;
        g.addNode(std::make_unique<engine::SineNode>(440.0, 0.5f));
        io::OfflineBackend b(48000.0, 128, 4800);
        b.start(g);
        CHECK(std::all_of(b.left().begin(), b.left().end(), [](float s) { return s == 0.0f; }));
    }

    // Plays a sine with the expected peak once Play is sent.
    {
        engine::AudioGraph g;
        g.addNode(std::make_unique<engine::SineNode>(440.0, 0.5f));
        g.send({engine::EngineCommand::Type::Play, 0.0f});
        io::OfflineBackend b(48000.0, 128, 4800);
        b.start(g);
        const auto peak = *std::max_element(b.left().begin(), b.left().end());
        CHECK(std::abs(peak - 0.5f) < 0.01f);
        CHECK(b.left() == b.right());
    }
    TEST_MAIN_END();
}
