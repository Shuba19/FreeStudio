// CLAP hosting. Runs only inside freestudio-plugin-host (the sandbox) and the scan helper.
#include "freestudio/plugins/ClapHost.hpp"

#include <clap/clap.h>

#include <atomic>
#include <cstdio>
#include <cstring>
#include <dlfcn.h>
#include <list>
#include <mutex>

namespace freestudio::plugins {

namespace {

/// Shared objects stay loaded for the life of the process: CLAP requires init() once and
/// deinit() once per load, and the sandbox runs one plugin per process anyway.
struct ClapModule {
    void* handle = nullptr;
    const clap_plugin_entry* entry = nullptr;
};

ClapModule* openModule(const std::string& path, std::string& error)
{
    static std::mutex mutex;
    static std::list<std::pair<std::string, ClapModule>> modules;
    std::lock_guard lock(mutex);
    for (auto& [p, m] : modules)
        if (p == path)
            return &m;
    void* handle = dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL);
    if (!handle) {
        error = std::string("dlopen failed: ") + dlerror();
        return nullptr;
    }
    auto* entry = static_cast<const clap_plugin_entry*>(dlsym(handle, "clap_entry"));
    if (!entry) {
        error = "no clap_entry symbol";
        dlclose(handle);
        return nullptr;
    }
    if (!clap_version_is_compatible(entry->clap_version)) {
        error = "incompatible CLAP version";
        dlclose(handle);
        return nullptr;
    }
    if (!entry->init(path.c_str())) {
        error = "clap_entry.init() returned false";
        dlclose(handle);
        return nullptr;
    }
    return &modules.emplace_back(path, ClapModule{handle, entry}).second;
}

const clap_plugin_factory* factoryOf(ClapModule* m)
{
    return static_cast<const clap_plugin_factory*>(m->entry->get_factory(CLAP_PLUGIN_FACTORY_ID));
}

// ---- host callbacks -------------------------------------------------------

class ClapInstance;

const void* hostGetExtension(const clap_host* host, const char* id);
void hostRequestRestart(const clap_host*) {}
void hostRequestProcess(const clap_host*) {}
void hostRequestCallback(const clap_host* host);

void logImpl(const clap_host*, clap_log_severity severity, const char* msg)
{
    if (severity >= CLAP_LOG_WARNING)
        std::fprintf(stderr, "[clap] %s\n", msg);
}
const clap_host_log kHostLog{logImpl};

void paramsRescan(const clap_host*, clap_param_rescan_flags) {}
void paramsClear(const clap_host*, clap_id, clap_param_clear_flags) {}
void paramsRequestFlush(const clap_host*) {}
const clap_host_params kHostParams{paramsRescan, paramsClear, paramsRequestFlush};

void stateMarkDirty(const clap_host*) {}
const clap_host_state kHostState{stateMarkDirty};

const void* hostGetExtension(const clap_host*, const char* id)
{
    if (std::strcmp(id, CLAP_EXT_LOG) == 0) return &kHostLog;
    if (std::strcmp(id, CLAP_EXT_PARAMS) == 0) return &kHostParams;
    if (std::strcmp(id, CLAP_EXT_STATE) == 0) return &kHostState;
    return nullptr;
}

// ---- event lists ----------------------------------------------------------

union AnyEvent {
    clap_event_header header;
    clap_event_note note;
    clap_event_midi midi;
    clap_event_param_value param;
};

constexpr std::uint32_t kMaxEvents = 1024;

struct InputEvents {
    clap_input_events list{};
    AnyEvent* events = nullptr;
    std::uint32_t count = 0;

    static uint32_t size(const clap_input_events* l) { return static_cast<const InputEvents*>(l->ctx)->count; }
    static const clap_event_header* get(const clap_input_events* l, uint32_t i)
    {
        auto* self = static_cast<const InputEvents*>(l->ctx);
        return i < self->count ? &self->events[i].header : nullptr;
    }
};

bool outputTryPush(const clap_output_events*, const clap_event_header*) { return true; }

// ---- streams --------------------------------------------------------------

struct WriteCtx { std::string* out; };
int64_t streamWrite(const clap_ostream* s, const void* buf, uint64_t size)
{
    auto* ctx = static_cast<WriteCtx*>(s->ctx);
    ctx->out->append(static_cast<const char*>(buf), size);
    return static_cast<int64_t>(size);
}
struct ReadCtx { const std::string* in; std::size_t pos; };
int64_t streamRead(const clap_istream* s, void* buf, uint64_t size)
{
    auto* ctx = static_cast<ReadCtx*>(s->ctx);
    const auto n = std::min<std::size_t>(size, ctx->in->size() - ctx->pos);
    std::memcpy(buf, ctx->in->data() + ctx->pos, n);
    ctx->pos += n;
    return static_cast<int64_t>(n);
}

// ---- the instance ---------------------------------------------------------

class ClapInstance final : public PluginInstance {
public:
    ClapInstance(PluginInfo info, const clap_plugin* plugin, clap_host* host)
        : info_(std::move(info)), plugin_(plugin), host_(host)
    {
        params_ = static_cast<const clap_plugin_params*>(plugin_->get_extension(plugin_, CLAP_EXT_PARAMS));
        state_ = static_cast<const clap_plugin_state*>(plugin_->get_extension(plugin_, CLAP_EXT_STATE));
        audioPorts_ = static_cast<const clap_plugin_audio_ports*>(plugin_->get_extension(plugin_, CLAP_EXT_AUDIO_PORTS));
        notePorts_ = static_cast<const clap_plugin_note_ports*>(plugin_->get_extension(plugin_, CLAP_EXT_NOTE_PORTS));
        events_.resize(kMaxEvents);
        inEvents_.events = events_.data();
        inEvents_.list.ctx = &inEvents_;
        inEvents_.list.size = &InputEvents::size;
        inEvents_.list.get = &InputEvents::get;
        outEvents_.ctx = nullptr;
        outEvents_.try_push = &outputTryPush;
    }

    ~ClapInstance() override
    {
        deactivate();
        plugin_->destroy(plugin_);
        delete host_;
    }

    const PluginInfo& info() const override { return info_; }

    bool activate(double sampleRate, std::uint32_t maxFrames, std::string& error) override
    {
        deactivate();
        setupPorts(true, inPorts_, inBuffers_, inChannelPtrs_, maxFrames);
        setupPorts(false, outPorts_, outBuffers_, outChannelPtrs_, maxFrames);
        if (!plugin_->activate(plugin_, sampleRate, 1, maxFrames)) {
            error = "plugin refused to activate";
            return false;
        }
        active_ = true;
        processing_ = false;
        return true;
    }

    void deactivate() override
    {
        if (!active_)
            return;
        // Strictly, stop_processing belongs on the audio thread. The sandbox stops its audio
        // loop before calling this, so no thread is processing at this point.
        if (processing_)
            plugin_->stop_processing(plugin_);
        processing_ = false;
        plugin_->deactivate(plugin_);
        active_ = false;
    }

    void process(const ProcessBlock& b) noexcept override
    {
        if (!active_)
            return;
        if (!processing_) {
            if (!plugin_->start_processing(plugin_))
                return;
            processing_ = true;
        }

        // Main ports get the caller's buffers; extra ports (sidechains, aux outs) get scratch.
        for (std::size_t p = 0; p < inPorts_.size(); ++p) {
            auto& port = inPorts_[p];
            for (std::uint32_t c = 0; c < port.channel_count; ++c) {
                float* scratch = inBuffers_[p][c].data();
                if (p == 0 && b.inputs && c < 2)
                    std::memcpy(scratch, b.inputs[c], b.frames * sizeof(float));
                else
                    std::memset(scratch, 0, b.frames * sizeof(float));
            }
        }

        buildEvents(b);

        clap_process proc{};
        proc.steady_time = static_cast<int64_t>(steadyTime_);
        proc.frames_count = b.frames;
        proc.transport = nullptr;
        proc.audio_inputs = inPorts_.data();
        proc.audio_inputs_count = static_cast<uint32_t>(inPorts_.size());
        proc.audio_outputs = outPorts_.data();
        proc.audio_outputs_count = static_cast<uint32_t>(outPorts_.size());
        proc.in_events = &inEvents_.list;
        proc.out_events = &outEvents_;
        plugin_->process(plugin_, &proc);
        steadyTime_ += b.frames;

        // Copy the main output port back to the caller. Mono plugins feed both sides.
        if (!outPorts_.empty()) {
            const auto& port = outPorts_[0];
            for (std::uint32_t c = 0; c < 2; ++c) {
                const std::uint32_t src = port.channel_count == 0 ? 0 : std::min(c, port.channel_count - 1);
                if (port.channel_count == 0)
                    std::memset(b.outputs[c], 0, b.frames * sizeof(float));
                else
                    std::memcpy(b.outputs[c], outBuffers_[0][src].data(), b.frames * sizeof(float));
            }
        } else {
            for (std::uint32_t c = 0; c < 2; ++c)
                std::memset(b.outputs[c], 0, b.frames * sizeof(float));
        }
    }

    std::vector<ParamInfo> parameters() const override
    {
        std::vector<ParamInfo> out;
        if (!params_)
            return out;
        const auto n = params_->count(plugin_);
        for (uint32_t i = 0; i < n; ++i) {
            clap_param_info pi{};
            if (!params_->get_info(plugin_, i, &pi))
                continue;
            if (pi.flags & CLAP_PARAM_IS_HIDDEN)
                continue;
            out.push_back({pi.id, pi.name, pi.min_value, pi.max_value, pi.default_value,
                           (pi.flags & CLAP_PARAM_IS_STEPPED) != 0});
        }
        return out;
    }

    std::optional<double> parameterValue(std::uint32_t id) const override
    {
        double v = 0;
        if (params_ && params_->get_value(plugin_, id, &v))
            return v;
        return std::nullopt;
    }

    std::optional<std::string> saveState() override
    {
        if (!state_)
            return std::nullopt;
        std::string out;
        WriteCtx ctx{&out};
        clap_ostream s{&ctx, &streamWrite};
        if (!state_->save(plugin_, &s))
            return std::nullopt;
        return out;
    }

    bool loadState(const std::string& blob) override
    {
        if (!state_)
            return false;
        ReadCtx ctx{&blob, 0};
        clap_istream s{&ctx, &streamRead};
        return state_->load(plugin_, &s);
    }

    void idle() override
    {
        if (callbackRequested.exchange(false))
            plugin_->on_main_thread(plugin_);
    }

    std::atomic<bool> callbackRequested{false};

private:
    void setupPorts(bool input, std::vector<clap_audio_buffer>& ports,
                    std::vector<std::vector<std::vector<float>>>& buffers, std::vector<std::vector<float*>>& ptrs,
                    std::uint32_t maxFrames)
    {
        ports.clear();
        buffers.clear();
        ptrs.clear();
        std::vector<std::uint32_t> counts;
        if (audioPorts_) {
            const auto n = audioPorts_->count(plugin_, input);
            for (uint32_t i = 0; i < n; ++i) {
                clap_audio_port_info pi{};
                if (audioPorts_->get(plugin_, i, input, &pi))
                    counts.push_back(pi.channel_count);
            }
        }
        buffers.resize(counts.size());
        ptrs.resize(counts.size());
        for (std::size_t p = 0; p < counts.size(); ++p) {
            buffers[p].assign(counts[p], std::vector<float>(maxFrames, 0.0f));
            for (auto& ch : buffers[p])
                ptrs[p].push_back(ch.data());
        }
        for (std::size_t p = 0; p < counts.size(); ++p) {
            clap_audio_buffer ab{};
            ab.data32 = ptrs[p].data();
            ab.channel_count = counts[p];
            ports.push_back(ab);
        }
    }

    void buildEvents(const ProcessBlock& b) noexcept
    {
        std::uint32_t n = 0;
        for (std::uint32_t i = 0; i < b.midiCount && n < kMaxEvents; ++i) {
            const auto& m = b.midi[i];
            const std::uint8_t status = m.bytes[0] & 0xF0;
            AnyEvent& e = events_[n++];
            if (status == 0x90 || status == 0x80) {
                const bool on = status == 0x90 && m.bytes[2] > 0;
                e.note = {};
                e.note.header = {sizeof(clap_event_note), m.frame, CLAP_CORE_EVENT_SPACE_ID,
                                 static_cast<uint16_t>(on ? CLAP_EVENT_NOTE_ON : CLAP_EVENT_NOTE_OFF), 0};
                e.note.note_id = -1;
                e.note.port_index = 0;
                e.note.channel = static_cast<int16_t>(m.bytes[0] & 0x0F);
                e.note.key = m.bytes[1];
                e.note.velocity = m.bytes[2] / 127.0;
            } else {
                e.midi = {};
                e.midi.header = {sizeof(clap_event_midi), m.frame, CLAP_CORE_EVENT_SPACE_ID, CLAP_EVENT_MIDI, 0};
                e.midi.port_index = 0;
                std::memcpy(e.midi.data, m.bytes, 3);
            }
        }
        for (std::uint32_t i = 0; i < b.paramCount && n < kMaxEvents; ++i) {
            AnyEvent& e = events_[n++];
            e.param = {};
            e.param.header = {sizeof(clap_event_param_value), b.params[i].frame, CLAP_CORE_EVENT_SPACE_ID,
                              CLAP_EVENT_PARAM_VALUE, 0};
            e.param.param_id = b.params[i].id;
            e.param.cookie = nullptr;
            e.param.note_id = -1;
            e.param.port_index = -1;
            e.param.channel = -1;
            e.param.key = -1;
            e.param.value = b.params[i].value;
        }
        // CLAP requires events sorted by time. Insertion sort: stable, no allocation.
        for (std::uint32_t i = 1; i < n; ++i) {
            AnyEvent tmp = events_[i];
            std::uint32_t j = i;
            while (j > 0 && events_[j - 1].header.time > tmp.header.time) {
                events_[j] = events_[j - 1];
                --j;
            }
            events_[j] = tmp;
        }
        inEvents_.count = n;
    }

    PluginInfo info_;
    const clap_plugin* plugin_;
    clap_host* host_;
    const clap_plugin_params* params_ = nullptr;
    const clap_plugin_state* state_ = nullptr;
    const clap_plugin_audio_ports* audioPorts_ = nullptr;
    const clap_plugin_note_ports* notePorts_ = nullptr;

    std::vector<clap_audio_buffer> inPorts_, outPorts_;
    std::vector<std::vector<std::vector<float>>> inBuffers_, outBuffers_;
    std::vector<std::vector<float*>> inChannelPtrs_, outChannelPtrs_;
    std::vector<AnyEvent> events_;
    InputEvents inEvents_;
    clap_output_events outEvents_{};
    std::uint64_t steadyTime_ = 0;
    bool active_ = false;
    bool processing_ = false;
};

void hostRequestCallback(const clap_host* host)
{
    if (auto* inst = static_cast<ClapInstance*>(host->host_data))
        inst->callbackRequested = true;
}

clap_host* makeHost()
{
    auto* h = new clap_host{};
    h->clap_version = CLAP_VERSION;
    h->host_data = nullptr;
    h->name = "FreeStudio";
    h->vendor = "FreeStudio contributors";
    h->url = "https://github.com/freestudio";  // placeholder until the project has a home
    h->version = "0.0.1";
    h->get_extension = &hostGetExtension;
    h->request_restart = &hostRequestRestart;
    h->request_process = &hostRequestProcess;
    h->request_callback = &hostRequestCallback;
    return h;
}

PluginInfo infoFromDescriptor(const clap_plugin_descriptor* d, const std::string& path)
{
    PluginInfo info;
    info.format = PluginFormat::Clap;
    info.id = d->id ? d->id : "";
    info.name = d->name ? d->name : info.id;
    info.vendor = d->vendor ? d->vendor : "";
    info.version = d->version ? d->version : "";
    info.path = path;
    std::vector<std::string> features;
    std::string category;
    for (auto f = d->features; f && *f; ++f) {
        features.emplace_back(*f);
        if (!category.empty())
            category += '|';
        category += *f;
    }
    info.category = category;
    info.kind = kindFromClapFeatures(features);
    info.hasMidiInput = info.kind == PluginKind::Instrument || info.kind == PluginKind::NoteEffect;
    info.audioInputs = info.kind == PluginKind::Instrument ? 0 : 2;  // refined on instantiation
    info.audioOutputs = 2;
    return info;
}

} // namespace

std::vector<PluginInfo> scanClapFile(const std::string& path, std::string& error)
{
    std::vector<PluginInfo> out;
    auto* m = openModule(path, error);
    if (!m)
        return out;
    auto* factory = factoryOf(m);
    if (!factory) {
        error = "no plugin factory";
        return out;
    }
    const auto n = factory->get_plugin_count(factory);
    for (uint32_t i = 0; i < n; ++i)
        if (auto* d = factory->get_plugin_descriptor(factory, i); d && d->id)
            out.push_back(infoFromDescriptor(d, path));
    return out;
}

std::unique_ptr<PluginInstance> loadClapPlugin(const std::string& id, const std::string& path, std::string& error)
{
    auto* m = openModule(path, error);
    if (!m)
        return nullptr;
    auto* factory = factoryOf(m);
    if (!factory) {
        error = "no plugin factory";
        return nullptr;
    }
    const clap_plugin_descriptor* desc = nullptr;
    for (uint32_t i = 0, n = factory->get_plugin_count(factory); i < n; ++i)
        if (auto* d = factory->get_plugin_descriptor(factory, i); d && d->id && id == d->id)
            desc = d;
    if (!desc) {
        error = "plugin id not found in " + path;
        return nullptr;
    }
    clap_host* host = makeHost();
    const clap_plugin* plugin = factory->create_plugin(factory, host, id.c_str());
    if (!plugin) {
        delete host;
        error = "create_plugin failed";
        return nullptr;
    }
    if (!plugin->init(plugin)) {
        plugin->destroy(plugin);
        delete host;
        error = "plugin init failed";
        return nullptr;
    }
    auto inst = std::make_unique<ClapInstance>(infoFromDescriptor(desc, path), plugin, host);
    host->host_data = inst.get();
    return inst;
}

} // namespace freestudio::plugins
