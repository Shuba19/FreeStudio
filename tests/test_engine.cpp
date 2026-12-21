#include "freestudio/engine/AudioGraph.hpp"
#include "freestudio/engine/SpscQueue.hpp"
#include "freestudio/engine/WorkerPool.hpp"
#include "freestudio/io/AudioBackend.hpp"
#include "check.hpp"

#include <pthread.h>
#include <sched.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <memory>
#include <thread>

using namespace freestudio;

namespace {

void waitForWorkers(const engine::WorkerPool& pool, int usable)
{
    for (int i = 0; i < 2000 && pool.usableThreads() != usable; ++i)
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    CHECK(pool.usableThreads() == usable);
}

/// Every task runs exactly once per job, never two on one thread, whatever the workers' timing.
void poolRunsEachTaskOnce(int threads)
{
    engine::WorkerPool pool(threads);
    CHECK(pool.threads() == threads);
    waitForWorkers(pool, threads);
    std::array<int, 40> done{};
    std::array<std::atomic<int>, engine::WorkerPool::kMaxThreads> inside{};
    std::atomic<int> wrong{0};
    constexpr int kJobs = 20000;
    int expected = 0;
    for (int job = 0; job < kJobs; ++job) {
        const auto count = static_cast<std::uint32_t>(job % 41);
        expected += count > 7;
        pool.run(count, [&](std::uint32_t task, int thread) {
            if (thread < 0 || thread >= threads || task >= count || inside[static_cast<std::size_t>(thread)].fetch_add(1) != 0)
                ++wrong;
            ++done[task];   // plain int: run() itself has to order one job before the next
            inside[static_cast<std::size_t>(thread)].fetch_sub(1);
        });
        if (job % 1000 == 0)
            std::this_thread::sleep_for(std::chrono::microseconds(200));   // let the workers fall asleep
    }
    CHECK(wrong == 0);
    CHECK(done[7] == expected);
}

/// Slow tasks really overlap: all of them wait until every thread has arrived.
void poolRunsInParallel()
{
    engine::WorkerPool pool(3);
    waitForWorkers(pool, 3);
    bool together = false;
    for (int attempt = 0; attempt < 5 && !together; ++attempt) {
        std::atomic<int> arrived{0}, met{0};
        pool.run(3, [&](std::uint32_t, int) {
            ++arrived;
            const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(1);
            while (arrived < 3 && std::chrono::steady_clock::now() < until)
                std::this_thread::yield();
            met += arrived == 3;
        });
        together = met == 3;
    }
    CHECK(together);
}

/// Workers take on the audio thread's priority and give it up again with it.
void poolFollowsPriority()
{
    engine::WorkerPool pool(2);
    waitForWorkers(pool, 2);
    std::thread audio([&] {
        sched_param p{};
        p.sched_priority = 10;
        if (pthread_setschedparam(pthread_self(), SCHED_FIFO, &p) != 0) {
            std::puts("real-time priority not allowed here, skipping that part");
            return;
        }
        pool.run(2, [](std::uint32_t, int) {});
        waitForWorkers(pool, 2);
        std::atomic<int> realtime{0};
        pool.run(2, [&](std::uint32_t, int) {
            realtime += (sched_getscheduler(0) & ~SCHED_RESET_ON_FORK) == SCHED_FIFO;
        });
        CHECK(realtime == 2);
    });
    audio.join();
    pool.run(2, [](std::uint32_t, int) {});
    waitForWorkers(pool, 2);
}

} // namespace

int main()
{
    for (const int threads : {1, 2, 4, 7})
        poolRunsEachTaskOnce(threads);
    poolRunsInParallel();
    poolFollowsPriority();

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
