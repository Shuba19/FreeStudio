#include "beatloom/io/AudioBackend.hpp"

#include <jack/jack.h>

#include <span>

namespace beatloom::io {

namespace {

class JackBackend final : public AudioBackend {
public:
    explicit JackBackend(std::string clientName) : clientName_(std::move(clientName)) {}
    ~JackBackend() override { stop(); }

    bool start(engine::AudioGraph& graph) override
    {
        graph_ = &graph;
        client_ = jack_client_open(clientName_.c_str(), JackNoStartServer, nullptr);
        if (!client_)
            return false;
        outL_ = jack_port_register(client_, "out_L", JACK_DEFAULT_AUDIO_TYPE, JackPortIsOutput, 0);
        outR_ = jack_port_register(client_, "out_R", JACK_DEFAULT_AUDIO_TYPE, JackPortIsOutput, 0);
        graph.prepare(sampleRate(), jack_get_buffer_size(client_));
        jack_set_process_callback(client_, &JackBackend::onProcess, this);
        if (jack_activate(client_) != 0)
            return false;
        // Auto-connect to the first two physical playback ports.
        if (const char** ports = jack_get_ports(client_, nullptr, nullptr, JackPortIsPhysical | JackPortIsInput)) {
            if (ports[0]) jack_connect(client_, jack_port_name(outL_), ports[0]);
            if (ports[0] && ports[1]) jack_connect(client_, jack_port_name(outR_), ports[1]);
            jack_free(ports);
        }
        return true;
    }

    void stop() override
    {
        if (client_) {
            jack_deactivate(client_);
            jack_client_close(client_);
            client_ = nullptr;
        }
    }

    double sampleRate() const override { return client_ ? jack_get_sample_rate(client_) : 48000.0; }
    std::string name() const override { return "jack"; }

private:
    static int onProcess(jack_nframes_t frames, void* self) noexcept
    {
        auto* b = static_cast<JackBackend*>(self);
        auto* l = static_cast<float*>(jack_port_get_buffer(b->outL_, frames));
        auto* r = static_cast<float*>(jack_port_get_buffer(b->outR_, frames));
        b->graph_->process(std::span<float>(l, frames), std::span<float>(r, frames));
        return 0;
    }

    std::string clientName_;
    engine::AudioGraph* graph_ = nullptr;
    jack_client_t* client_ = nullptr;
    jack_port_t* outL_ = nullptr;
    jack_port_t* outR_ = nullptr;
};

} // namespace

std::unique_ptr<AudioBackend> makeJackBackend(const std::string& clientName)
{
    return std::make_unique<JackBackend>(clientName);
}

} // namespace beatloom::io
