// Native PipeWire backend. Shares the card with every other app (browser, Discord,
// other DAWs), follows the default device and survives sample-rate changes.
// We ask the graph for our quantum (node.latency) and rate (node.rate); with
// `exclusive` we force them while we run, which other apps then follow.
//
// Playback and capture are two pw_streams. Captured audio goes through a small FIFO
// to the playback callback, which runs the engine. Both streams are driven by the same
// graph clock when they sit on the same card, so the FIFO only absorbs scheduling order.

#include "freestudio/io/AudioBackend.hpp"
#include "IoInternal.hpp"

#include <pipewire/extensions/metadata.h>
#include <pipewire/pipewire.h>
#include <spa/param/audio/format-utils.h>
#include <spa/utils/json.h>
#include <spa/utils/result.h>

#include <algorithm>
#include <cstring>
#include <map>
#include <mutex>
#include <string>

namespace freestudio::io {

namespace {

void ensurePwInit()
{
    static std::once_flag once;
    std::call_once(once, [] { pw_init(nullptr, nullptr); });
}

std::string prop(const spa_dict* props, const char* key)
{
    const char* v = props ? spa_dict_lookup(props, key) : nullptr;
    return v ? v : "";
}

// ------------------------------------------------------------------ enumeration

/// One-shot scan of the graph: audio sinks/sources and the "default" metadata.
class Scanner {
public:
    std::vector<DeviceInfo> run()
    {
        ensurePwInit();
        loop_ = pw_main_loop_new(nullptr);
        if (!loop_)
            return {};
        context_ = pw_context_new(pw_main_loop_get_loop(loop_), nullptr, 0);
        core_ = context_ ? pw_context_connect(context_, nullptr, 0) : nullptr;
        if (core_) {
            static const pw_core_events coreEvents = [] {
                pw_core_events e{};
                e.version = PW_VERSION_CORE_EVENTS;
                e.done = &Scanner::onDone;
                e.error = &Scanner::onError;
                return e;
            }();
            pw_core_add_listener(core_, &coreListener_, &coreEvents, this);
            registry_ = pw_core_get_registry(core_, PW_VERSION_REGISTRY, 0);
            static const pw_registry_events regEvents = [] {
                pw_registry_events e{};
                e.version = PW_VERSION_REGISTRY_EVENTS;
                e.global = &Scanner::onGlobal;
                return e;
            }();
            pw_registry_add_listener(registry_, &registryListener_, &regEvents, this);
            pending_ = pw_core_sync(core_, PW_ID_CORE, 0);
            pw_main_loop_run(loop_);
        }
        return finish();
    }

private:
    struct NodeEntry {
        Scanner* owner = nullptr;
        pw_proxy* proxy = nullptr;
        spa_hook listener{};
        DeviceInfo info;
        std::string mediaClass;
    };

    std::vector<DeviceInfo> finish()
    {
        std::vector<DeviceInfo> out;
        for (auto& [id, n] : nodes_) {
            n.info.isDefault = (n.info.id == defaultSink_ || n.info.id == defaultSource_);
            out.push_back(n.info);
            spa_hook_remove(&n.listener);
            pw_proxy_destroy(n.proxy);
        }
        if (metadata_) {
            spa_hook_remove(&metadataListener_);
            pw_proxy_destroy(metadata_);
        }
        if (registry_) {
            spa_hook_remove(&registryListener_);
            pw_proxy_destroy(reinterpret_cast<pw_proxy*>(registry_));
        }
        if (core_) {
            spa_hook_remove(&coreListener_);
            pw_core_disconnect(core_);
        }
        if (context_)
            pw_context_destroy(context_);
        if (loop_)
            pw_main_loop_destroy(loop_);
        std::sort(out.begin(), out.end(), [](const DeviceInfo& a, const DeviceInfo& b) { return a.name < b.name; });
        return out;
    }

    static void onGlobal(void* data, uint32_t id, uint32_t, const char* type, uint32_t, const spa_dict* props)
    {
        auto* s = static_cast<Scanner*>(data);
        if (std::strcmp(type, PW_TYPE_INTERFACE_Node) == 0) {
            const auto cls = prop(props, PW_KEY_MEDIA_CLASS);
            // Includes ".../Virtual" variants (null sinks, loopbacks, filter chains).
            auto is = [&cls](const char* prefix) { return cls.rfind(prefix, 0) == 0; };
            if (!is("Audio/Sink") && !is("Audio/Source") && !is("Audio/Duplex"))
                return;
            auto& n = s->nodes_[id];
            n.owner = s;
            n.mediaClass = cls;
            n.proxy = static_cast<pw_proxy*>(pw_registry_bind(s->registry_, id, type, PW_VERSION_NODE, 0));
            static const pw_node_events nodeEvents = [] {
                pw_node_events e{};
                e.version = PW_VERSION_NODE_EVENTS;
                e.info = &Scanner::onNodeInfo;
                return e;
            }();
            pw_proxy_add_object_listener(n.proxy, &n.listener, &nodeEvents, &n);
        } else if (std::strcmp(type, PW_TYPE_INTERFACE_Metadata) == 0 &&
                   prop(props, PW_KEY_METADATA_NAME) == "default" && !s->metadata_) {
            s->metadata_ = static_cast<pw_proxy*>(pw_registry_bind(s->registry_, id, type, PW_VERSION_METADATA, 0));
            static const pw_metadata_events mdEvents = [] {
                pw_metadata_events e{};
                e.version = PW_VERSION_METADATA_EVENTS;
                e.property = &Scanner::onMetadata;
                return e;
            }();
            pw_proxy_add_object_listener(s->metadata_, &s->metadataListener_, &mdEvents, s);
        }
    }

    static void onNodeInfo(void* data, const pw_node_info* info)
    {
        auto* n = static_cast<NodeEntry*>(data);
        const spa_dict* p = info->props;
        auto& d = n->info;
        d.backend = BackendKind::PipeWire;
        d.id = prop(p, PW_KEY_NODE_NAME);
        d.name = prop(p, PW_KEY_NODE_DESCRIPTION);
        if (d.name.empty())
            d.name = d.id;
        std::uint32_t ch = 0;
        if (auto c = prop(p, "audio.channels"); !c.empty())
            ch = static_cast<std::uint32_t>(std::stoul(c));
        if (ch == 0)
            ch = 2; // guess: virtual nodes often omit audio.channels
        const bool source = n->mediaClass.rfind("Audio/Source", 0) == 0;
        const bool sink = n->mediaClass.rfind("Audio/Sink", 0) == 0;
        if (!source)
            d.maxOutputs = ch;
        if (!sink)
            d.maxInputs = ch;
        if (auto r = prop(p, "audio.rate"); !r.empty())
            d.currentRate = std::stod(r);
        // PipeWire resamples, so any common rate works; the graph rate is the efficient one.
        d.sampleRates = commonSampleRates();
        d.bufferSizes = commonBufferSizes();
    }

    static int onMetadata(void* data, uint32_t, const char* key, const char*, const char* value)
    {
        auto* s = static_cast<Scanner*>(data);
        if (!key || !value)
            return 0;
        // value is JSON like {"name":"alsa_output.usb-Focusrite..."}
        auto nameFromJson = [](const char* json) {
            spa_json it[2];
            char k[64], v[512];
            spa_json_init(&it[0], json, std::strlen(json));
            if (spa_json_enter_object(&it[0], &it[1]) <= 0)
                return std::string();
            while (spa_json_get_string(&it[1], k, sizeof k) > 0) {
                if (std::strcmp(k, "name") == 0 && spa_json_get_string(&it[1], v, sizeof v) > 0)
                    return std::string(v);
                spa_json_next(&it[1], nullptr);
            }
            return std::string();
        };
        if (std::strcmp(key, "default.audio.sink") == 0)
            s->defaultSink_ = nameFromJson(value);
        else if (std::strcmp(key, "default.audio.source") == 0)
            s->defaultSource_ = nameFromJson(value);
        return 0;
    }

    static void onDone(void* data, uint32_t id, int seq)
    {
        auto* s = static_cast<Scanner*>(data);
        if (id != PW_ID_CORE || seq != s->pending_)
            return;
        if (++s->round_ == 1)
            s->pending_ = pw_core_sync(s->core_, PW_ID_CORE, 0); // wait for node info + metadata
        else
            pw_main_loop_quit(s->loop_);
    }

    static void onError(void* data, uint32_t id, int, int, const char*)
    {
        auto* s = static_cast<Scanner*>(data);
        if (id == PW_ID_CORE)
            pw_main_loop_quit(s->loop_);
    }

    pw_main_loop* loop_ = nullptr;
    pw_context* context_ = nullptr;
    pw_core* core_ = nullptr;
    pw_registry* registry_ = nullptr;
    pw_proxy* metadata_ = nullptr;
    spa_hook coreListener_{}, registryListener_{}, metadataListener_{};
    int pending_ = 0;
    int round_ = 0;
    std::map<uint32_t, NodeEntry> nodes_;
    std::string defaultSink_, defaultSource_;
};

// ------------------------------------------------------------------ streaming

class PipeWireBackend final : public AudioBackend {
public:
    ~PipeWireBackend() override { close(); }

    BackendKind kind() const override { return BackendKind::PipeWire; }
    std::string name() const override { return "pipewire"; }

    std::vector<DeviceInfo> listDevices() override { return Scanner{}.run(); }

    bool open(const AudioConfig& config) override
    {
        close();
        ensurePwInit();
        actual_ = config;
        actual_.backend = BackendKind::PipeWire;
        actual_.periods = 0;
        if (!actual_.inputChannels.empty() && actual_.inputDevice.empty())
            actual_.inputDevice = actual_.outputDevice;

        loop_ = pw_thread_loop_new("freestudio-pw", nullptr);
        if (!loop_ || pw_thread_loop_start(loop_) != 0)
            return failClose("pipewire: could not start the event loop");
        pw_thread_loop_lock(loop_);
        // A quick connection check, so open() fails cleanly when no daemon runs.
        context_ = pw_context_new(pw_thread_loop_get_loop(loop_), nullptr, 0);
        core_ = context_ ? pw_context_connect(context_, nullptr, 0) : nullptr;
        pw_thread_loop_unlock(loop_);
        if (!core_)
            return failClose("pipewire: no daemon running");
        setState(BackendState::Open);
        return true;
    }

    bool start(AudioIoCallback& cb) override
    {
        if (state() != BackendState::Open)
            return fail("pipewire: not open");
        callback_ = &cb;
        maxFrames_ = std::max<std::uint32_t>(actual_.bufferSize, 8192); // the graph may pick a larger quantum
        const auto nOut = actual_.outputChannelCount();
        const auto nIn = static_cast<std::uint32_t>(actual_.inputChannels.size());
        out_.resize(nOut, maxFrames_);
        in_.resize(nIn, maxFrames_);
        capScratch_.resize(nIn, maxFrames_);
        ring_.resize(nIn, maxFrames_ * 4);
        cb.prepare(actual_.sampleRate, maxFrames_, nIn, nOut);

        pw_thread_loop_lock(loop_);
        const bool ok = createStream(playback_, true, nOut) &&
                        (nIn == 0 || createStream(capture_, false, actual_.inputChannelCount()));
        pw_thread_loop_unlock(loop_);
        if (!ok) {
            stop();
            return false;
        }
        setState(BackendState::Running);
        return true;
    }

    void stop() override
    {
        if (!loop_)
            return;
        pw_thread_loop_lock(loop_);
        destroyStream(capture_);
        destroyStream(playback_);
        pw_thread_loop_unlock(loop_);
        if (state() == BackendState::Running || state() == BackendState::DeviceLost)
            setState(BackendState::Open);
    }

    void close() override
    {
        stop();
        if (loop_) {
            pw_thread_loop_lock(loop_);
            if (core_)
                pw_core_disconnect(core_);
            if (context_)
                pw_context_destroy(context_);
            pw_thread_loop_unlock(loop_);
            pw_thread_loop_stop(loop_);
            pw_thread_loop_destroy(loop_);
        }
        core_ = nullptr;
        context_ = nullptr;
        loop_ = nullptr;
        setState(BackendState::Closed);
    }

    LatencyInfo latency() const override
    {
        LatencyInfo l = AudioBackend::latency();
        l.bufferFrames = quantum_.load(std::memory_order_relaxed);
        if (l.bufferFrames == 0)
            l.bufferFrames = actual_.bufferSize;
        auto delayFrames = [this](pw_stream* s) -> std::uint32_t {
            pw_time t{};
            if (!s || pw_stream_get_time_n(s, &t, sizeof t) < 0 || t.rate.denom == 0)
                return 0;
            // delay is in t.rate units (1/graph rate); convert to our rate.
            const double secs = static_cast<double>(t.delay) * t.rate.num / t.rate.denom;
            return static_cast<std::uint32_t>(std::max(0.0, secs * actual_.sampleRate)) +
                   static_cast<std::uint32_t>(t.buffered);
        };
        l.outputFrames = l.bufferFrames + delayFrames(playback_.stream);
        l.inputFrames = capture_.stream ? l.bufferFrames + delayFrames(capture_.stream) : 0;
        return l;
    }

private:
    struct Stream {
        PipeWireBackend* owner = nullptr;
        pw_stream* stream = nullptr;
        spa_hook listener{};
        std::uint32_t channels = 0;
        bool playback = true;
    };

    bool failClose(std::string msg)
    {
        close();
        setState(BackendState::Error);
        return fail(std::move(msg));
    }

    bool createStream(Stream& s, bool playback, std::uint32_t channels)
    {
        s.owner = this;
        s.playback = playback;
        s.channels = channels;
        const auto rate = static_cast<std::uint32_t>(actual_.sampleRate);
        const auto quantum = std::to_string(actual_.bufferSize) + "/" + std::to_string(rate);
        pw_properties* props = pw_properties_new(
            PW_KEY_MEDIA_TYPE, "Audio",
            PW_KEY_MEDIA_CATEGORY, playback ? "Playback" : "Capture",
            PW_KEY_MEDIA_ROLE, "Production",
            PW_KEY_APP_NAME, "FreeStudio",
            PW_KEY_NODE_NAME, (actual_.clientName + (playback ? "-out" : "-in")).c_str(),
            PW_KEY_NODE_LATENCY, quantum.c_str(),
            PW_KEY_NODE_RATE, ("1/" + std::to_string(rate)).c_str(),
            // Tell us when the device goes away instead of quietly moving us elsewhere.
            PW_KEY_NODE_DONT_RECONNECT, "true",
            nullptr);
        const auto& target = playback ? actual_.outputDevice : actual_.inputDevice;
        if (!target.empty())
            pw_properties_set(props, PW_KEY_TARGET_OBJECT, target.c_str());
        if (actual_.exclusive) {
            pw_properties_setf(props, PW_KEY_NODE_FORCE_QUANTUM, "%u", actual_.bufferSize);
            pw_properties_setf(props, PW_KEY_NODE_FORCE_RATE, "%u", rate);
        }
        // Devices with more than two channels (Audio/Sink with AUX positions) are opened
        // as a plain channel list so channel N is the card's channel N.
        if (channels > 2)
            pw_properties_set(props, "channelmix.disable", "true");

        s.stream = pw_stream_new(core_, playback ? "freestudio-playback" : "freestudio-capture", props);
        if (!s.stream)
            return fail("pipewire: could not create stream");

        static const pw_stream_events playEvents = makeEvents(&PipeWireBackend::onPlaybackProcess);
        static const pw_stream_events capEvents = makeEvents(&PipeWireBackend::onCaptureProcess);
        pw_stream_add_listener(s.stream, &s.listener, playback ? &playEvents : &capEvents, &s);

        std::uint8_t buffer[1024];
        spa_pod_builder b = SPA_POD_BUILDER_INIT(buffer, sizeof buffer);
        spa_audio_info_raw info{};
        info.format = SPA_AUDIO_FORMAT_F32;
        info.rate = rate;
        info.channels = channels;
        for (std::uint32_t c = 0; c < channels && c < SPA_AUDIO_MAX_CHANNELS; ++c)
            info.position[c] = channels == 2 ? static_cast<std::uint32_t>(c == 0 ? SPA_AUDIO_CHANNEL_FL : SPA_AUDIO_CHANNEL_FR)
                                             : static_cast<std::uint32_t>(SPA_AUDIO_CHANNEL_AUX0) + c;
        const spa_pod* params[1] = {spa_format_audio_raw_build(&b, SPA_PARAM_EnumFormat, &info)};

        const auto flags = static_cast<pw_stream_flags>(PW_STREAM_FLAG_AUTOCONNECT | PW_STREAM_FLAG_MAP_BUFFERS |
                                                        PW_STREAM_FLAG_RT_PROCESS);
        if (pw_stream_connect(s.stream, playback ? PW_DIRECTION_OUTPUT : PW_DIRECTION_INPUT, PW_ID_ANY, flags,
                              params, 1) < 0)
            return fail("pipewire: could not connect stream");
        return true;
    }

    void destroyStream(Stream& s)
    {
        if (s.stream) {
            spa_hook_remove(&s.listener);
            pw_stream_destroy(s.stream);
            s.stream = nullptr;
        }
    }

    static pw_stream_events makeEvents(void (*process)(void*))
    {
        pw_stream_events e{};
        e.version = PW_VERSION_STREAM_EVENTS;
        e.process = process;
        e.state_changed = &PipeWireBackend::onStateChanged;
        return e;
    }

    static void onStateChanged(void* data, pw_stream_state, pw_stream_state state, const char* error)
    {
        auto* s = static_cast<Stream*>(data);
        auto* self = s->owner;
        if (state == PW_STREAM_STATE_ERROR) {
            self->error_ = std::string("pipewire: ") + (error ? error : "stream error");
            self->setState(BackendState::DeviceLost);
        } else if (state == PW_STREAM_STATE_UNCONNECTED && self->state() == BackendState::Running) {
            self->setState(BackendState::DeviceLost); // target node removed (unplugged)
        }
    }

    // Capture: deinterleave the channels we want into the FIFO.
    static void onCaptureProcess(void* data) noexcept
    {
        auto* s = static_cast<Stream*>(data);
        auto* self = s->owner;
        pw_buffer* b = pw_stream_dequeue_buffer(s->stream);
        if (!b)
            return;
        spa_data& d = b->buffer->datas[0];
        if (d.data && d.chunk) {
            const std::uint32_t stride = s->channels * sizeof(float);
            auto frames = std::min<std::uint32_t>(d.chunk->size / stride, self->maxFrames_);
            const auto* in = static_cast<const float*>(SPA_PTROFF(d.data, d.chunk->offset, void));
            const auto& map = self->actual_.inputChannels;
            for (std::size_t k = 0; k < map.size(); ++k)
                for (std::uint32_t i = 0; i < frames; ++i)
                    self->capScratch_.ptrs[k][i] = map[k] < s->channels ? in[i * s->channels + map[k]] : 0.0f;
            if (self->ring_.write(self->capScratch_.ptrs.data(), frames) > 0)
                self->xruns_.fetch_add(1, std::memory_order_relaxed);
        }
        pw_stream_queue_buffer(s->stream, b);
    }

    // Playback: run the engine for the quantum the graph asks for.
    static void onPlaybackProcess(void* data) noexcept
    {
        auto* s = static_cast<Stream*>(data);
        auto* self = s->owner;
        pw_buffer* b = pw_stream_dequeue_buffer(s->stream);
        if (!b)
            return;
        spa_data& d = b->buffer->datas[0];
        if (!d.data) {
            pw_stream_queue_buffer(s->stream, b);
            return;
        }
        const std::uint32_t stride = s->channels * sizeof(float);
        auto frames = static_cast<std::uint32_t>(d.maxsize / stride);
        if (b->requested)
            frames = static_cast<std::uint32_t>(std::min<std::uint64_t>(b->requested, frames));
        frames = std::min(frames, self->maxFrames_);
        self->quantum_.store(frames, std::memory_order_relaxed);

        if (self->in_.channels() > 0) {
            self->ring_.trimTo(static_cast<std::uint64_t>(frames) * 2); // keep input latency bounded
            if (self->ring_.read(self->in_.ptrs.data(), frames) > 0 && self->capture_.stream)
                self->xruns_.fetch_add(1, std::memory_order_relaxed);
        }
        self->callback_->process(AudioBlock{self->in_.ptrs.data(), self->in_.channels(), self->out_.ptrs.data(),
                                            self->out_.channels(), frames});

        auto* out = static_cast<float*>(d.data);
        for (std::uint32_t i = 0; i < frames; ++i)
            for (std::uint32_t c = 0; c < s->channels; ++c)
                out[i * s->channels + c] = c < self->out_.channels() ? self->out_.ptrs[c][i] : 0.0f;
        d.chunk->offset = 0;
        d.chunk->stride = static_cast<int32_t>(stride);
        d.chunk->size = frames * stride;
        pw_stream_queue_buffer(s->stream, b);
    }

    pw_thread_loop* loop_ = nullptr;
    pw_context* context_ = nullptr;
    pw_core* core_ = nullptr;
    Stream playback_, capture_;
    AudioIoCallback* callback_ = nullptr;
    std::uint32_t maxFrames_ = 8192;
    std::atomic<std::uint32_t> quantum_{0};
    detail::PlanarBuffers out_, in_, capScratch_;
    detail::FrameRing ring_;
};

} // namespace

std::unique_ptr<AudioBackend> makePipeWireBackend() { return std::make_unique<PipeWireBackend>(); }

bool detail::pipewireAvailable()
{
    ensurePwInit();
    pw_main_loop* loop = pw_main_loop_new(nullptr);
    if (!loop)
        return false;
    pw_context* ctx = pw_context_new(pw_main_loop_get_loop(loop), nullptr, 0);
    pw_core* core = ctx ? pw_context_connect(ctx, nullptr, 0) : nullptr;
    const bool ok = core != nullptr;
    if (core)
        pw_core_disconnect(core);
    if (ctx)
        pw_context_destroy(ctx);
    pw_main_loop_destroy(loop);
    return ok;
}

} // namespace freestudio::io
