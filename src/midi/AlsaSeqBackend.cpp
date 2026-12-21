#include "freestudio/midi/MidiBackend.hpp"

#include <alsa/asoundlib.h>
#include <poll.h>

#include <atomic>
#include <chrono>
#include <mutex>
#include <thread>
#include <vector>

namespace freestudio::midi {

namespace {

std::uint64_t nowNs()
{
    return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(
                                          std::chrono::steady_clock::now().time_since_epoch())
                                          .count());
}

bool parseAddr(const std::string& id, snd_seq_addr_t& addr)
{
    int c = -1, p = -1;
    if (std::sscanf(id.c_str(), "%d:%d", &c, &p) != 2 || c < 0 || p < 0 || c > 255 || p > 255) return false;
    addr.client = static_cast<unsigned char>(c);
    addr.port = static_cast<unsigned char>(p);
    return true;
}

std::string addrId(int client, int port) { return std::to_string(client) + ":" + std::to_string(port); }

class AlsaSeqBackend final : public MidiBackend {
public:
    ~AlsaSeqBackend() override { close(); }

    bool open(const std::string& clientName) override
    {
        if (seq_) return true;
        if (snd_seq_open(&seq_, "default", SND_SEQ_OPEN_DUPLEX, SND_SEQ_NONBLOCK) < 0) {
            seq_ = nullptr;
            return false;
        }
        snd_seq_set_client_name(seq_, clientName.c_str());
        inPort_ = snd_seq_create_simple_port(seq_, "in", SND_SEQ_PORT_CAP_WRITE | SND_SEQ_PORT_CAP_SUBS_WRITE,
                                             SND_SEQ_PORT_TYPE_MIDI_GENERIC | SND_SEQ_PORT_TYPE_APPLICATION);
        outPort_ = snd_seq_create_simple_port(seq_, "out", SND_SEQ_PORT_CAP_READ | SND_SEQ_PORT_CAP_SUBS_READ,
                                              SND_SEQ_PORT_TYPE_MIDI_GENERIC | SND_SEQ_PORT_TYPE_APPLICATION);
        if (inPort_ < 0 || outPort_ < 0) {
            close();
            return false;
        }
        // Port start/exit announcements drive hotplug.
        snd_seq_connect_from(seq_, inPort_, SND_SEQ_CLIENT_SYSTEM, SND_SEQ_PORT_SYSTEM_ANNOUNCE);
        snd_midi_event_new(64, &decoder_);
        snd_midi_event_new(64, &encoder_);
        snd_midi_event_no_status(decoder_, 1);   // full status bytes, no running status
        running_ = true;
        thread_ = std::thread([this] { run(); });
        return true;
    }

    void close() override
    {
        running_ = false;
        if (thread_.joinable()) thread_.join();
        if (decoder_) { snd_midi_event_free(decoder_); decoder_ = nullptr; }
        if (encoder_) { snd_midi_event_free(encoder_); encoder_ = nullptr; }
        if (seq_) { snd_seq_close(seq_); seq_ = nullptr; }
    }

    std::vector<MidiPortInfo> ports() override
    {
        std::vector<MidiPortInfo> out;
        if (!seq_) return out;
        std::lock_guard lock(mutex_);
        snd_seq_client_info_t* cinfo;
        snd_seq_port_info_t* pinfo;
        snd_seq_client_info_alloca(&cinfo);
        snd_seq_port_info_alloca(&pinfo);
        snd_seq_client_info_set_client(cinfo, -1);
        const int self = snd_seq_client_id(seq_);
        while (snd_seq_query_next_client(seq_, cinfo) >= 0) {
            const int client = snd_seq_client_info_get_client(cinfo);
            if (client == SND_SEQ_CLIENT_SYSTEM || client == self) continue;
            snd_seq_port_info_set_client(pinfo, client);
            snd_seq_port_info_set_port(pinfo, -1);
            while (snd_seq_query_next_port(seq_, pinfo) >= 0) {
                const unsigned caps = snd_seq_port_info_get_capability(pinfo);
                const unsigned type = snd_seq_port_info_get_type(pinfo);
                if (caps & SND_SEQ_PORT_CAP_NO_EXPORT) continue;
                MidiPortInfo p;
                p.id = addrId(client, snd_seq_port_info_get_port(pinfo));
                p.name = snd_seq_port_info_get_name(pinfo);
                p.clientName = snd_seq_client_info_get_name(cinfo);
                p.canRead = (caps & SND_SEQ_PORT_CAP_READ) && (caps & SND_SEQ_PORT_CAP_SUBS_READ);
                p.canWrite = (caps & SND_SEQ_PORT_CAP_WRITE) && (caps & SND_SEQ_PORT_CAP_SUBS_WRITE);
                p.hardware = (type & (SND_SEQ_PORT_TYPE_HARDWARE | SND_SEQ_PORT_TYPE_PORT)) != 0;
                if (p.canRead || p.canWrite) out.push_back(std::move(p));
            }
        }
        return out;
    }

    int connectInput(const std::string& portId) override
    {
        snd_seq_addr_t a{};
        if (!seq_ || !parseAddr(portId, a)) return -1;
        std::lock_guard lock(mutex_);
        if (snd_seq_connect_from(seq_, inPort_, a.client, a.port) < 0) return -1;
        for (std::size_t i = 0; i < inputs_.size(); ++i)
            if (inputs_[i].client == a.client && inputs_[i].port == a.port) return static_cast<int>(i);
        inputs_.push_back(a);
        return static_cast<int>(inputs_.size() - 1);
    }

    bool disconnectInput(const std::string& portId) override
    {
        snd_seq_addr_t a{};
        if (!seq_ || !parseAddr(portId, a)) return false;
        std::lock_guard lock(mutex_);
        return snd_seq_disconnect_from(seq_, inPort_, a.client, a.port) >= 0;
    }

    bool connectOutput(const std::string& portId) override
    {
        snd_seq_addr_t a{};
        if (!seq_ || !parseAddr(portId, a)) return false;
        std::lock_guard lock(mutex_);
        return snd_seq_connect_to(seq_, outPort_, a.client, a.port) >= 0;
    }

    bool send(const MidiMessage& m) override
    {
        if (!seq_ || m.size == 0) return false;
        std::lock_guard lock(mutex_);
        snd_seq_event_t ev;
        snd_seq_ev_clear(&ev);
        snd_midi_event_reset_encode(encoder_);
        if (snd_midi_event_encode(encoder_, m.bytes.data(), m.size, &ev) <= 0 || ev.type == SND_SEQ_EVENT_NONE)
            return false;
        snd_seq_ev_set_source(&ev, static_cast<unsigned char>(outPort_));
        snd_seq_ev_set_subs(&ev);
        snd_seq_ev_set_direct(&ev);
        const int r = snd_seq_event_output_direct(seq_, &ev);
        return r >= 0;
    }

    void setMessageHandler(MessageHandler h) override
    {
        std::lock_guard lock(handlerMutex_);
        onMessage_ = std::move(h);
    }
    void setHotplugHandler(HotplugHandler h) override
    {
        std::lock_guard lock(handlerMutex_);
        onHotplug_ = std::move(h);
    }
    std::string name() const override { return "alsa-seq"; }

private:
    void run()
    {
        std::vector<pollfd> fds(static_cast<std::size_t>(snd_seq_poll_descriptors_count(seq_, POLLIN)));
        snd_seq_poll_descriptors(seq_, fds.data(), static_cast<unsigned>(fds.size()), POLLIN);
        while (running_) {
            if (poll(fds.data(), fds.size(), 100) <= 0) continue;
            snd_seq_event_t* ev = nullptr;
            while (running_) {
                int r;
                {
                    std::lock_guard lock(mutex_);
                    r = snd_seq_event_input(seq_, &ev);
                }
                if (r < 0 || !ev) break;   // -EAGAIN: drained; -ENOSPC: overrun, keep going next poll
                dispatch(*ev);
            }
        }
    }

    void dispatch(const snd_seq_event_t& ev)
    {
        if (ev.type == SND_SEQ_EVENT_PORT_START || ev.type == SND_SEQ_EVENT_PORT_EXIT) {
            HotplugHandler h;
            {
                std::lock_guard lock(handlerMutex_);
                h = onHotplug_;
            }
            if (!h) return;
            const auto id = addrId(ev.data.addr.client, ev.data.addr.port);
            MidiPortInfo info;
            info.id = id;
            if (ev.type == SND_SEQ_EVENT_PORT_START)
                for (auto& p : ports())
                    if (p.id == id) info = p;
            h(info, ev.type == SND_SEQ_EVENT_PORT_START);
            return;
        }
        if (ev.source.client == SND_SEQ_CLIENT_SYSTEM) return;

        unsigned char buf[16];
        long n;
        std::uint16_t port = 0;
        {
            std::lock_guard lock(mutex_);
            snd_midi_event_reset_decode(decoder_);
            n = snd_midi_event_decode(decoder_, buf, sizeof buf, &ev);
            for (std::size_t i = 0; i < inputs_.size(); ++i)
                if (inputs_[i].client == ev.source.client && inputs_[i].port == ev.source.port)
                    port = static_cast<std::uint16_t>(i);
        }
        if (n <= 0) return;   // SysEx bigger than the buffer, or not a MIDI event
        MidiMessage m;
        MidiParser parser;
        MessageHandler h;
        {
            std::lock_guard lock(handlerMutex_);
            h = onMessage_;
        }
        if (!h) return;
        for (long i = 0; i < n; ++i)
            if (parser.feed(buf[i], m)) {
                m.port = port;
                m.timeNs = nowNs();
                h(m);
            }
    }

    snd_seq_t* seq_ = nullptr;
    int inPort_ = -1;
    int outPort_ = -1;
    snd_midi_event_t* decoder_ = nullptr;
    snd_midi_event_t* encoder_ = nullptr;
    std::vector<snd_seq_addr_t> inputs_;
    std::mutex mutex_;          // guards seq_ calls and the coders (never held by the audio thread)
    std::mutex handlerMutex_;
    MessageHandler onMessage_;
    HotplugHandler onHotplug_;
    std::atomic<bool> running_{false};
    std::thread thread_;
};

} // namespace

std::unique_ptr<MidiBackend> makeAlsaSeqBackend() { return std::make_unique<AlsaSeqBackend>(); }

} // namespace freestudio::midi
