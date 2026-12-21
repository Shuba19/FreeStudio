#include "freestudio/io/AudioBackend.hpp"
#include "IoInternal.hpp"

#include <pthread.h>
#include <sched.h>

#include <algorithm>
#include <chrono>
#include <thread>

namespace freestudio::io {

namespace detail {

bool makeCurrentThreadRealtime(int priority) noexcept
{
    sched_param p{};
    p.sched_priority = std::clamp(priority, sched_get_priority_min(SCHED_FIFO), sched_get_priority_max(SCHED_FIFO));
    return pthread_setschedparam(pthread_self(), SCHED_FIFO, &p) == 0;
}

} // namespace detail

namespace {

/// Runs the callback from a timer thread. Lets the app run with no sound card
/// (and keeps the transport going when a card is unplugged), and gives tests a
/// virtual loopback cable.
class DummyBackend final : public AudioBackend {
public:
    explicit DummyBackend(DummyOptions o) : opts_(o) {}
    ~DummyBackend() override { close(); }

    BackendKind kind() const override { return BackendKind::Dummy; }
    std::string name() const override { return "dummy"; }

    std::vector<DeviceInfo> listDevices() override
    {
        DeviceInfo d;
        d.id = "dummy";
        d.name = "No audio device (silent clock)";
        d.backend = BackendKind::Dummy;
        d.maxInputs = 2;
        d.maxOutputs = 64;
        d.sampleRates = commonSampleRates();
        d.bufferSizes = commonBufferSizes();
        d.isDefault = true;
        return {d};
    }

    bool open(const AudioConfig& config) override
    {
        close();
        actual_ = config;
        actual_.backend = BackendKind::Dummy;
        actual_.outputDevice = "dummy";
        actual_.inputDevice = actual_.inputChannels.empty() ? "" : "dummy";
        actual_.sampleRate = nearestRate(commonSampleRates(), config.sampleRate);
        actual_.bufferSize = std::clamp<std::uint32_t>(config.bufferSize, 16, 8192);
        setState(BackendState::Open);
        return true;
    }

    bool start(AudioIoCallback& cb) override
    {
        if (state() != BackendState::Open)
            return fail("dummy: not open");
        const auto frames = actual_.bufferSize;
        const auto nOut = actual_.outputChannelCount();
        const auto nIn = static_cast<std::uint32_t>(actual_.inputChannels.size());
        out_.resize(nOut, frames);
        in_.resize(nIn, frames);
        delayLine_.assign(loopDelay() + frames, 0.0f);
        time_ = 0;
        cb.prepare(actual_.sampleRate, frames, nIn, nOut);
        running_.store(true);
        setState(BackendState::Running);
        thread_ = std::thread([this, &cb] { run(cb); });
        return true;
    }

    void stop() override
    {
        running_.store(false);
        if (thread_.joinable())
            thread_.join();
        if (state() == BackendState::Running)
            setState(BackendState::Open);
    }

    void close() override
    {
        stop();
        setState(BackendState::Closed);
    }

    LatencyInfo latency() const override
    {
        auto l = AudioBackend::latency();
        if (opts_.loopbackDelayFrames > 0 && !actual_.inputChannels.empty()) {
            // Report the cable as output latency so input+output = the true round trip.
            l.inputFrames = 0;
            l.outputFrames = static_cast<std::uint32_t>(loopDelay());
        }
        return l;
    }

private:
    void run(AudioIoCallback& cb)
    {
        realtime_.store(opts_.realTimePacing && detail::makeCurrentThreadRealtime());
        const auto frames = actual_.bufferSize;
        const auto period = std::chrono::duration<double>(frames / actual_.sampleRate);
        auto next = std::chrono::steady_clock::now();
        const AudioBlock block{in_.ptrs.data(), in_.channels(), out_.ptrs.data(), out_.channels(), frames};

        while (running_.load(std::memory_order_relaxed)) {
            fillInputsFromLoopback(frames);
            cb.process(block);
            feedLoopback(frames);
            if (opts_.realTimePacing) {
                next += std::chrono::duration_cast<std::chrono::steady_clock::duration>(period);
                std::this_thread::sleep_until(next);
            } else {
                std::this_thread::yield();
            }
        }
    }

    // Virtual cable: input at time t is output channel `loopbackFromOutput` at t - delay.
    // The delay is at least one block, as on real duplex hardware.
    [[nodiscard]] std::uint64_t loopDelay() const noexcept
    {
        return std::max<std::uint64_t>(opts_.loopbackDelayFrames, actual_.bufferSize);
    }

    void fillInputsFromLoopback(std::uint32_t frames) noexcept
    {
        if (in_.channels() == 0)
            return;
        const auto size = delayLine_.size();
        const auto delay = loopDelay();
        for (std::uint32_t i = 0; i < frames; ++i) {
            const auto t = time_ + i;
            const float s = (opts_.loopbackDelayFrames > 0 && t >= delay) ? delayLine_[(t - delay) % size] : 0.0f;
            for (std::uint32_t c = 0; c < in_.channels(); ++c)
                in_.ptrs[c][i] = s;
        }
    }

    void feedLoopback(std::uint32_t frames) noexcept
    {
        const auto size = delayLine_.size();
        const auto src = std::min(opts_.loopbackFromOutput, out_.channels() - 1);
        for (std::uint32_t i = 0; i < frames; ++i)
            delayLine_[(time_ + i) % size] = out_.ptrs[src][i];
        time_ += frames;
    }

    DummyOptions opts_;
    detail::PlanarBuffers out_, in_;
    std::vector<float> delayLine_;
    std::uint64_t time_ = 0;
    std::atomic<bool> running_{false};
    std::thread thread_;
};

} // namespace

std::unique_ptr<AudioBackend> makeDummyBackend(DummyOptions options)
{
    return std::make_unique<DummyBackend>(options);
}

} // namespace freestudio::io
