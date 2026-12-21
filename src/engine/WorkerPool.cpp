#include "freestudio/engine/WorkerPool.hpp"

#include <pthread.h>
#include <sched.h>
#include <semaphore.h>
#include <sys/syscall.h>
#include <unistd.h>

#if FREESTUDIO_HAVE_DBUS
#include <dbus/dbus.h>
#endif

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <string>
#include <thread>

namespace freestudio::engine {

namespace {

using Clock = std::chrono::steady_clock;
constexpr auto kWorkerSpin = std::chrono::microseconds(20);   // bridges two jobs of the same block
constexpr auto kCallerSpin = std::chrono::microseconds(50);
/// A real-time thread that never sleeps gets killed under rtkit's limits, so stop spinning by then.
constexpr auto kMaxAwake = std::chrono::milliseconds(10);
constexpr std::uint32_t kNotTried = ~0u;

void pause() noexcept
{
#if defined(__x86_64__) || defined(__i386__)
    __builtin_ia32_pause();
#elif defined(__aarch64__)
    __asm__ __volatile__("yield");
#endif
}

/// Policy and priority of the calling thread in one number; 0 = an ordinary thread.
std::uint32_t currentScheduling() noexcept
{
    sched_param p{};
    const int policy = sched_getscheduler(0);
    if (policy < 0 || sched_getparam(0, &p) != 0)
        return 0;
    return static_cast<std::uint32_t>(policy & ~SCHED_RESET_ON_FORK) << 8 | static_cast<std::uint32_t>(p.sched_priority);
}

/// Asks the desktop's rtkit service, which is how PipeWire gets real-time priority for users
/// outside the audio group. Blocks; never on the audio thread.
bool askRtkit([[maybe_unused]] std::uint32_t priority) noexcept
{
#if FREESTUDIO_HAVE_DBUS
    DBusConnection* bus = dbus_bus_get_private(DBUS_BUS_SYSTEM, nullptr);
    if (!bus)
        return false;
    dbus_connection_set_exit_on_disconnect(bus, FALSE);
    bool ok = false;
    if (DBusMessage* call = dbus_message_new_method_call("org.freedesktop.RealtimeKit1", "/org/freedesktop/RealtimeKit1",
                                                         "org.freedesktop.RealtimeKit1", "MakeThreadRealtime")) {
        const auto thread = static_cast<dbus_uint64_t>(syscall(SYS_gettid));
        const dbus_uint32_t prio = priority;
        if (dbus_message_append_args(call, DBUS_TYPE_UINT64, &thread, DBUS_TYPE_UINT32, &prio, DBUS_TYPE_INVALID))
            if (DBusMessage* reply = dbus_connection_send_with_reply_and_block(bus, call, 1000, nullptr)) {
                ok = true;
                dbus_message_unref(reply);
            }
        dbus_message_unref(call);
    }
    dbus_connection_close(bus);
    dbus_connection_unref(bus);
    return ok;
#else
    return false;
#endif
}

bool adoptScheduling(std::uint32_t wanted) noexcept
{
    if (currentScheduling() == wanted)
        return true;
    sched_param p{};
    p.sched_priority = static_cast<int>(wanted & 0xFF);
    const int policy = static_cast<int>(wanted >> 8);
    if (pthread_setschedparam(pthread_self(), policy, &p) == 0)
        return true;
    return (policy == SCHED_FIFO || policy == SCHED_RR) && askRtkit(wanted & 0xFF);
}

} // namespace

struct WorkerPool::Worker {
    Worker() { sem_init(&wake, 0, 0); }
    ~Worker() { sem_destroy(&wake); }

    sem_t wake;
    std::atomic<bool> asleep{false};
    std::atomic<std::uint32_t> granted{kNotTried};   // the scheduling it runs with; equals wanted_ when usable
    std::thread thread;
};

int WorkerPool::automaticThreads() noexcept
{
    return std::clamp(static_cast<int>(std::thread::hardware_concurrency()) - 1, 1, 8);
}

WorkerPool::WorkerPool(int threads)
{
    const int total = threads == 0 ? automaticThreads() : std::clamp(threads, 1, kMaxThreads);
    for (int i = 1; i < total; ++i)
        workers_.push_back(std::make_unique<Worker>());
    for (int i = 1; i < total; ++i) {
        auto& w = *workers_[static_cast<std::size_t>(i - 1)];
        w.thread = std::thread([this, &w, i] { work(w, i); });
        pthread_setname_np(w.thread.native_handle(), ("fs-audio-" + std::to_string(i)).c_str());
    }
}

WorkerPool::~WorkerPool()
{
    quit_ = true;
    for (auto& w : workers_)
        sem_post(&w->wake);
    for (auto& w : workers_)
        w->thread.join();
}

int WorkerPool::usableThreads() const noexcept
{
    const auto wanted = wanted_.load(std::memory_order_relaxed);
    return 1 + static_cast<int>(std::count_if(workers_.begin(), workers_.end(), [&](const auto& w) {
               return w->granted.load(std::memory_order_relaxed) == wanted;
           }));
}

/// Takes the next task of the current job. The generation in the same word keeps a worker that
/// was held up from taking a task of a job that is long over.
bool WorkerPool::claim(std::uint32_t& task) noexcept
{
    auto job = job_.load(std::memory_order_acquire);
    while (true) {
        const auto next = static_cast<std::uint32_t>(job >> 16 & 0xFFFF);
        if (next >= (job & 0xFFFF))
            return false;
        if (job_.compare_exchange_weak(job, job + (1u << 16), std::memory_order_acq_rel, std::memory_order_acquire)) {
            task = next;
            return true;
        }
    }
}

bool WorkerPool::finishOne() noexcept { return unfinished_.fetch_sub(1, std::memory_order_acq_rel) == 1; }

/// Notices when the audio thread is a new one or has changed priority, and has the workers follow.
/// Priority can arrive late (rtkit answers in the background), so it looks again now and then.
void WorkerPool::followCaller() noexcept
{
    const auto self = reinterpret_cast<std::uintptr_t>(pthread_self());
    if (self == caller_ && (++runs_ & 0xFF) != 0)
        return;
    caller_ = self;
    const auto now = currentScheduling();
    if (now == wanted_.load(std::memory_order_relaxed))
        return;
    wanted_.store(now, std::memory_order_release);
    for (auto& w : workers_)
        sem_post(&w->wake);
}

void WorkerPool::dispatch(std::uint32_t count, Body body, void* context) noexcept
{
    if (count == 0)
        return;
    if (!workers_.empty())
        followCaller();
    if (count == 1 || count > 0xFFFF || usableThreads() == 1) {
        for (std::uint32_t i = 0; i < count; ++i)
            body(context, i, 0);
        return;
    }

    body_ = body;
    context_ = context;
    std::fegetenv(&floatMode_);
    unfinished_.store(static_cast<std::int32_t>(count), std::memory_order_relaxed);
    job_.store(std::uint64_t{++generation_} << 32 | count, std::memory_order_seq_cst);

    const auto wanted = wanted_.load(std::memory_order_relaxed);
    std::uint32_t helpers = 0;
    for (auto& w : workers_) {
        if (helpers + 1 >= count)
            break;
        if (w->granted.load(std::memory_order_relaxed) != wanted)
            continue;
        ++helpers;
        if (w->asleep.exchange(false, std::memory_order_seq_cst))
            sem_post(&w->wake);
    }

    std::uint32_t task = 0;
    while (claim(task)) {
        body(context, task, 0);
        finishOne();
    }
    // What is left is running on a worker. Usually that is microseconds; a plugin can take longer.
    const auto giveUp = Clock::now() + kCallerSpin;
    for (auto left = unfinished_.load(std::memory_order_acquire); left != 0; left = unfinished_.load(std::memory_order_acquire)) {
        if (Clock::now() < giveUp)
            pause();
        else
            unfinished_.wait(left, std::memory_order_acquire);
    }
}

void WorkerPool::work(Worker& w, int index) noexcept
{
    std::uint32_t tried = kNotTried;
    while (!quit_.load(std::memory_order_relaxed)) {
        if (const auto wanted = wanted_.load(std::memory_order_acquire); wanted != tried) {
            tried = wanted;
            w.granted.store(adoptScheduling(wanted) ? wanted : kNotTried, std::memory_order_relaxed);
        }
        const auto woke = Clock::now();
        auto idleSince = woke;
        while (w.granted.load(std::memory_order_relaxed) == wanted_.load(std::memory_order_relaxed)) {
            std::uint32_t task = 0;
            if (claim(task)) {
                std::fesetenv(&floatMode_);
                body_(context_, task, index);
                if (finishOne())
                    unfinished_.notify_one();
                idleSince = Clock::now();
                continue;
            }
            const auto now = Clock::now();
            if (now - idleSince > kWorkerSpin || now - woke > kMaxAwake)
                break;
            pause();
        }
        // A job published just before this line goes on without us; the caller does it.
        w.asleep.store(true, std::memory_order_seq_cst);
        while (sem_wait(&w.wake) != 0 && errno == EINTR) {
        }
        w.asleep.store(false, std::memory_order_relaxed);
    }
}

} // namespace freestudio::engine
