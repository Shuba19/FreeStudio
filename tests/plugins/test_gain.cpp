// Minimal CLAP effect used by the tests: stereo gain with one parameter and state.
// Compile definitions turn it into misbehaving variants for the sandbox tests:
//   BL_CRASH_IN_INIT       segfaults while the scanner loads it
//   BL_HANG_IN_INIT        never returns from clap_entry.init
//   BL_CRASH_AFTER_BLOCKS  segfaults in process() after N blocks
//   BL_HANG_AFTER_BLOCKS   stops returning from process() after N blocks
#include <clap/clap.h>

#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstring>
#include <thread>

#ifndef BL_PLUGIN_ID
#define BL_PLUGIN_ID "org.freestudio.test.gain"
#endif

namespace {

const char* kFeatures[] = {CLAP_PLUGIN_FEATURE_AUDIO_EFFECT, CLAP_PLUGIN_FEATURE_UTILITY, nullptr};

const clap_plugin_descriptor kDesc = {
    CLAP_VERSION_INIT, BL_PLUGIN_ID, "Test Gain", "FreeStudio Tests", "", "", "", "1.0.0", "Gain for tests", kFeatures};

struct Gain {
    clap_plugin plugin;
    const clap_host* host;
    std::atomic<double> gain{1.0};  // read by the main thread (params, state), written in process()
    long blocks = 0;
};

Gain* self(const clap_plugin* p) { return static_cast<Gain*>(p->plugin_data); }

// ---- audio ports: one stereo in, one stereo out ----
uint32_t portsCount(const clap_plugin*, bool) { return 1; }
bool portsGet(const clap_plugin*, uint32_t index, bool isInput, clap_audio_port_info* info)
{
    if (index != 0)
        return false;
    info->id = isInput ? 0 : 1;
    std::strncpy(info->name, isInput ? "In" : "Out", sizeof info->name);
    info->flags = CLAP_AUDIO_PORT_IS_MAIN;
    info->channel_count = 2;
    info->port_type = CLAP_PORT_STEREO;
    info->in_place_pair = CLAP_INVALID_ID;
    return true;
}
const clap_plugin_audio_ports kPorts{portsCount, portsGet};

// ---- params: id 0, linear gain 0..2 ----
uint32_t paramsCount(const clap_plugin*) { return 1; }
bool paramsInfo(const clap_plugin*, uint32_t index, clap_param_info* info)
{
    if (index != 0)
        return false;
    std::memset(info, 0, sizeof *info);
    info->id = 0;
    info->flags = CLAP_PARAM_IS_AUTOMATABLE;
    std::strncpy(info->name, "Gain", sizeof info->name);
    info->min_value = 0.0;
    info->max_value = 2.0;
    info->default_value = 1.0;
    return true;
}
bool paramsValue(const clap_plugin* p, clap_id id, double* out)
{
    if (id != 0)
        return false;
    *out = self(p)->gain;
    return true;
}
bool paramsToText(const clap_plugin*, clap_id, double v, char* buf, uint32_t size)
{
    std::snprintf(buf, size, "%.2f", v);
    return true;
}
bool paramsFromText(const clap_plugin*, clap_id, const char*, double*) { return false; }
void applyEvents(Gain* g, const clap_input_events* in)
{
    for (uint32_t i = 0, n = in->size(in); i < n; ++i) {
        const auto* h = in->get(in, i);
        if (h->space_id == CLAP_CORE_EVENT_SPACE_ID && h->type == CLAP_EVENT_PARAM_VALUE) {
            const auto* e = reinterpret_cast<const clap_event_param_value*>(h);
            if (e->param_id == 0)
                g->gain = e->value;
        }
    }
}
void paramsFlush(const clap_plugin* p, const clap_input_events* in, const clap_output_events*) { applyEvents(self(p), in); }
const clap_plugin_params kParams{paramsCount, paramsInfo, paramsValue, paramsToText, paramsFromText, paramsFlush};

// ---- state: the gain as 8 raw bytes ----
bool stateSave(const clap_plugin* p, const clap_ostream* s)
{
    const double g = self(p)->gain;
    return s->write(s, &g, sizeof g) == sizeof g;
}
bool stateLoad(const clap_plugin* p, const clap_istream* s)
{
    double g = 0;
    if (s->read(s, &g, sizeof g) != sizeof g)
        return false;
    self(p)->gain = g;
    return true;
}
const clap_plugin_state kState{stateSave, stateLoad};

// ---- plugin ----
bool init(const clap_plugin*) { return true; }
void destroy(const clap_plugin* p) { delete self(p); }
bool activate(const clap_plugin*, double, uint32_t, uint32_t) { return true; }
void deactivate(const clap_plugin*) {}
bool startProcessing(const clap_plugin*) { return true; }
void stopProcessing(const clap_plugin*) {}
void reset(const clap_plugin*) {}

clap_process_status process(const clap_plugin* p, const clap_process* proc)
{
    Gain* g = self(p);
    ++g->blocks;
#ifdef BL_CRASH_AFTER_BLOCKS
    if (g->blocks > BL_CRASH_AFTER_BLOCKS)
        std::raise(SIGSEGV);
#endif
#ifdef BL_HANG_AFTER_BLOCKS
    if (g->blocks > BL_HANG_AFTER_BLOCKS)
        while (true)
            std::this_thread::sleep_for(std::chrono::seconds(1));
#endif
    applyEvents(g, proc->in_events);
    const auto gain = static_cast<float>(g->gain);
    for (uint32_t c = 0; c < 2; ++c)
        for (uint32_t i = 0; i < proc->frames_count; ++i)
            proc->audio_outputs[0].data32[c][i] = proc->audio_inputs[0].data32[c][i] * gain;
    return CLAP_PROCESS_CONTINUE;
}

const void* getExtension(const clap_plugin*, const char* id)
{
    if (!std::strcmp(id, CLAP_EXT_AUDIO_PORTS)) return &kPorts;
    if (!std::strcmp(id, CLAP_EXT_PARAMS)) return &kParams;
    if (!std::strcmp(id, CLAP_EXT_STATE)) return &kState;
    return nullptr;
}
void onMainThread(const clap_plugin*) {}

// ---- factory and entry ----
uint32_t factoryCount(const clap_plugin_factory*) { return 1; }
const clap_plugin_descriptor* factoryDesc(const clap_plugin_factory*, uint32_t i) { return i == 0 ? &kDesc : nullptr; }
const clap_plugin* factoryCreate(const clap_plugin_factory*, const clap_host* host, const char* id)
{
    if (std::strcmp(id, kDesc.id) != 0)
        return nullptr;
    auto* g = new Gain{};
    g->host = host;
    g->plugin = {&kDesc, g, init, destroy, activate, deactivate, startProcessing, stopProcessing, reset, process,
                 getExtension, onMainThread};
    return &g->plugin;
}
const clap_plugin_factory kFactory{factoryCount, factoryDesc, factoryCreate};

bool entryInit(const char*)
{
#ifdef BL_CRASH_IN_INIT
    std::raise(SIGSEGV);
#endif
#ifdef BL_HANG_IN_INIT
    while (true)
        std::this_thread::sleep_for(std::chrono::seconds(1));
#endif
    return true;
}
void entryDeinit() {}
const void* entryFactory(const char* id) { return !std::strcmp(id, CLAP_PLUGIN_FACTORY_ID) ? &kFactory : nullptr; }

} // namespace

extern "C" CLAP_EXPORT const clap_plugin_entry clap_entry = {CLAP_VERSION_INIT, entryInit, entryDeinit, entryFactory};
