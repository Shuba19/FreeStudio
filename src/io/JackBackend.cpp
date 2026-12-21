// JACK backend. Talks to jackd, or to PipeWire through its JACK API (pipewire-jack),
// so on most current distros this works with no extra setup.
// The server owns the card: the sample rate is the server's, the buffer size can be
// asked for, and our ports are wired to the card's physical ports by index.

#include "freestudio/io/AudioBackend.hpp"
#include "IoInternal.hpp"

#include <jack/jack.h>

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <string>

namespace freestudio::io {

namespace {

// libjack prints "Cannot connect to server socket" for every probe when no server runs.
// Keep stderr clean unless FREESTUDIO_JACK_VERBOSE is set.
void quietJack()
{
    static const bool once = [] {
        if (!std::getenv("FREESTUDIO_JACK_VERBOSE")) {
            jack_set_error_function([](const char*) {});
            jack_set_info_function([](const char*) {});
        }
        return true;
    }();
    (void)once;
}

struct JackPorts {
    std::vector<std::string> playback; // physical inputs of the card = our outputs go here
    std::vector<std::string> capture;
};

JackPorts physicalPorts(jack_client_t* c)
{
    JackPorts p;
    auto collect = [c](unsigned long flags, std::vector<std::string>& out) {
        if (const char** ports = jack_get_ports(c, nullptr, JACK_DEFAULT_AUDIO_TYPE, flags)) {
            for (int i = 0; ports[i]; ++i)
                out.emplace_back(ports[i]);
            jack_free(ports);
        }
    };
    collect(JackPortIsPhysical | JackPortIsInput, p.playback);
    collect(JackPortIsPhysical | JackPortIsOutput, p.capture);
    return p;
}

class JackBackend final : public AudioBackend {
public:
    ~JackBackend() override { close(); }

    BackendKind kind() const override { return BackendKind::Jack; }
    std::string name() const override { return "jack"; }

    std::vector<DeviceInfo> listDevices() override
    {
        // JACK exposes one device: the server and the card it drives.
        jack_client_t* c = client_;
        bool temp = false;
        if (!c) {
            c = jack_client_open("freestudio-probe", JackNoStartServer, nullptr);
            temp = true;
        }
        if (!c)
            return {};
        const auto ports = physicalPorts(c);
        DeviceInfo d;
        d.id = "jack";
        d.name = "JACK server";
        d.backend = BackendKind::Jack;
        d.maxOutputs = static_cast<std::uint32_t>(ports.playback.size());
        d.maxInputs = static_cast<std::uint32_t>(ports.capture.size());
        d.currentRate = jack_get_sample_rate(c);
        d.sampleRates = {d.currentRate};   // fixed by the server
        d.bufferSizes = commonBufferSizes();
        d.isDefault = true;
        if (temp)
            jack_client_close(c);
        return {d};
    }

    bool open(const AudioConfig& config) override
    {
        close();
        actual_ = config;
        actual_.backend = BackendKind::Jack;
        actual_.outputDevice = "jack";
        actual_.inputDevice = config.inputChannels.empty() ? "" : "jack";

        jack_status_t status{};
        client_ = jack_client_open(config.clientName.c_str(), JackNoStartServer, &status);
        if (!client_) {
            setState(BackendState::Error);
            return fail("jack: no server running (start jackd, or install pipewire-jack)");
        }
        if (jack_get_buffer_size(client_) != config.bufferSize &&
            jack_set_buffer_size(client_, config.bufferSize) != 0) {
            // Not fatal: other clients may hold the server at its current size.
        }
        actual_.sampleRate = jack_get_sample_rate(client_);
        realtime_.store(jack_is_realtime(client_) != 0);
        actual_.bufferSize = jack_get_buffer_size(client_);
        actual_.periods = 0;

        physical_ = physicalPorts(client_);
        const auto nOut = actual_.outputChannelCount();
        if (!physical_.playback.empty() && nOut > physical_.playback.size()) {
            // Keep going: ports beyond the card stay unconnected; the user sees why.
            error_ = "jack: the card has " + std::to_string(physical_.playback.size()) + " outputs";
        }
        for (std::uint32_t c = 0; c < nOut; ++c) {
            const auto portName = "out_" + std::to_string(c + 1);
            outPorts_.push_back(jack_port_register(client_, portName.c_str(), JACK_DEFAULT_AUDIO_TYPE, JackPortIsOutput, 0));
        }
        for (auto ch : actual_.inputChannels) {
            const auto portName = "in_" + std::to_string(ch + 1);
            inPorts_.push_back(jack_port_register(client_, portName.c_str(), JACK_DEFAULT_AUDIO_TYPE, JackPortIsInput, 0));
        }
        if (std::any_of(outPorts_.begin(), outPorts_.end(), [](auto* p) { return !p; }) ||
            std::any_of(inPorts_.begin(), inPorts_.end(), [](auto* p) { return !p; })) {
            close();
            setState(BackendState::Error);
            return fail("jack: could not register ports");
        }

        jack_set_process_callback(client_, &JackBackend::onProcess, this);
        jack_set_xrun_callback(client_, &JackBackend::onXrun, this);
        jack_set_buffer_size_callback(client_, &JackBackend::onBufferSize, this);
        jack_on_shutdown(client_, &JackBackend::onShutdown, this);
        setState(BackendState::Open);
        return true;
    }

    bool start(AudioIoCallback& cb) override
    {
        if (state() != BackendState::Open)
            return fail("jack: not open");
        // Size scratch for the largest buffer the server may switch to while we run.
        const std::uint32_t maxFrames = std::max<std::uint32_t>(actual_.bufferSize, 8192);
        outPtrs_.assign(outPorts_.size(), nullptr);
        inPtrs_.assign(inPorts_.size(), nullptr);
        cb.prepare(actual_.sampleRate, maxFrames, static_cast<std::uint32_t>(inPorts_.size()),
                   static_cast<std::uint32_t>(outPorts_.size()));
        callback_ = &cb;
        if (jack_activate(client_) != 0)
            return fail("jack: activate failed");
        setState(BackendState::Running);

        // Wire our ports to the card by index: out_N -> Nth physical playback port.
        for (std::size_t c = 0; c < outPorts_.size() && c < physical_.playback.size(); ++c)
            jack_connect(client_, jack_port_name(outPorts_[c]), physical_.playback[c].c_str());
        for (std::size_t k = 0; k < inPorts_.size(); ++k) {
            const auto ch = actual_.inputChannels[k];
            if (ch < physical_.capture.size())
                jack_connect(client_, physical_.capture[ch].c_str(), jack_port_name(inPorts_[k]));
        }
        return true;
    }

    void stop() override
    {
        if (client_ && state() == BackendState::Running) {
            jack_deactivate(client_);
            setState(BackendState::Open);
        }
    }

    void close() override
    {
        stop();
        if (client_ && !serverGone_.load())
            jack_client_close(client_);
        client_ = nullptr;
        serverGone_.store(false);
        outPorts_.clear();
        inPorts_.clear();
        callback_ = nullptr;
        setState(BackendState::Closed);
    }

    LatencyInfo latency() const override
    {
        LatencyInfo l = AudioBackend::latency();
        if (!client_ || serverGone_.load())
            return l;
        // The server reports each physical port's latency (buffering + driver + converters).
        auto range = [this](const std::string& port, jack_latency_callback_mode_t mode) -> std::uint32_t {
            jack_port_t* p = jack_port_by_name(client_, port.c_str());
            if (!p)
                return 0;
            jack_latency_range_t r{};
            jack_port_get_latency_range(p, mode, &r);
            return r.max;
        };
        if (!physical_.playback.empty())
            l.outputFrames = std::max(l.bufferFrames, range(physical_.playback.front(), JackPlaybackLatency));
        if (!inPorts_.empty() && !physical_.capture.empty())
            l.inputFrames = std::max(l.bufferFrames, range(physical_.capture.front(), JackCaptureLatency));
        return l;
    }

private:
    static int onProcess(jack_nframes_t frames, void* self) noexcept
    {
        auto* b = static_cast<JackBackend*>(self);
        for (std::size_t c = 0; c < b->outPorts_.size(); ++c)
            b->outPtrs_[c] = static_cast<float*>(jack_port_get_buffer(b->outPorts_[c], frames));
        for (std::size_t c = 0; c < b->inPorts_.size(); ++c)
            b->inPtrs_[c] = static_cast<const float*>(jack_port_get_buffer(b->inPorts_[c], frames));
        b->callback_->process(AudioBlock{b->inPtrs_.data(), static_cast<std::uint32_t>(b->inPtrs_.size()),
                                         b->outPtrs_.data(), static_cast<std::uint32_t>(b->outPtrs_.size()),
                                         frames});
        return 0;
    }

    static int onXrun(void* self) noexcept
    {
        static_cast<JackBackend*>(self)->xruns_.fetch_add(1, std::memory_order_relaxed);
        return 0;
    }

    static int onBufferSize(jack_nframes_t frames, void* self) noexcept
    {
        // Another client or the user changed the server buffer; record it for the UI.
        static_cast<JackBackend*>(self)->actual_.bufferSize = frames;
        return 0;
    }

    static void onShutdown(void* self) noexcept
    {
        auto* b = static_cast<JackBackend*>(self);
        b->serverGone_.store(true);
        b->setState(BackendState::DeviceLost);
    }

    jack_client_t* client_ = nullptr;
    JackPorts physical_;
    std::vector<jack_port_t*> outPorts_, inPorts_;
    std::vector<float*> outPtrs_;
    std::vector<const float*> inPtrs_;
    AudioIoCallback* callback_ = nullptr;
    std::atomic<bool> serverGone_{false};
};

} // namespace

std::unique_ptr<AudioBackend> makeJackBackend()
{
    quietJack();
    return std::make_unique<JackBackend>();
}

bool detail::jackAvailable()
{
    quietJack();
    jack_client_t* c = jack_client_open("freestudio-probe", JackNoStartServer, nullptr);
    if (!c)
        return false;
    jack_client_close(c);
    return true;
}

} // namespace freestudio::io
