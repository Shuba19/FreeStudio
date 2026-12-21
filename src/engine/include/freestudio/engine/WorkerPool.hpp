#pragma once

#include <atomic>
#include <cfenv>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <type_traits>
#include <vector>

namespace freestudio::engine {

/// Threads that help the audio thread with work that splits into independent tasks.
///
/// run() is real-time safe: no locks, no allocation. The calling thread takes tasks too, so a
/// worker that wakes late costs speed and never correctness. Workers copy the caller's real-time
/// priority, directly or through rtkit. One that cannot get it sits out, because the audio thread
/// must never wait for a thread that ordinary programs can push aside.
class WorkerPool {
public:
    static constexpr int kMaxThreads = 16;

    /// How many threads "automatic" means here: all cores but one, which stays free for the window.
    [[nodiscard]] static int automaticThreads() noexcept;

    /// `threads` counts the caller, so 1 starts none. 0 = automatic.
    explicit WorkerPool(int threads);
    ~WorkerPool();   // not while run() is running
    WorkerPool(const WorkerPool&) = delete;
    WorkerPool& operator=(const WorkerPool&) = delete;

    [[nodiscard]] int threads() const noexcept { return static_cast<int>(workers_.size()) + 1; }
    /// The caller plus the workers that run at its priority. Any thread.
    [[nodiscard]] int usableThreads() const noexcept;

    /// Calls body(task, thread) once for each task in [0, count), in any order, and returns when
    /// all are done. `thread` is below threads() and no two tasks run on the same one at a time;
    /// the caller is 0. One caller at a time.
    template <typename F>
    void run(std::uint32_t count, F&& body) noexcept
    {
        dispatch(count, [](void* b, std::uint32_t task, int thread) noexcept {
            (*static_cast<std::remove_reference_t<F>*>(b))(task, thread);
        }, const_cast<void*>(static_cast<const void*>(&body)));
    }

private:
    using Body = void (*)(void*, std::uint32_t, int) noexcept;
    struct Worker;

    void dispatch(std::uint32_t count, Body body, void* context) noexcept;
    bool claim(std::uint32_t& task) noexcept;
    bool finishOne() noexcept;
    void followCaller() noexcept;
    void work(Worker& w, int index) noexcept;

    // The current job. Written by the caller only while no task is left unfinished.
    Body body_ = nullptr;
    void* context_ = nullptr;
    std::fenv_t floatMode_{};                  // workers compute with the caller's denormal handling
    alignas(64) std::atomic<std::uint64_t> job_{0};         // generation:32 | next task:16 | task count:16
    alignas(64) std::atomic<std::int32_t> unfinished_{0};
    alignas(64) std::atomic<std::uint32_t> wanted_{0};      // the caller's policy and priority
    std::atomic<bool> quit_{false};

    std::uint32_t generation_ = 0, runs_ = 0;
    std::uintptr_t caller_ = 0;
    std::vector<std::unique_ptr<Worker>> workers_;
};

} // namespace freestudio::engine
