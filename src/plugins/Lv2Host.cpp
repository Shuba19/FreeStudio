// LV2 hosting through lilv. Runs only inside freestudio-plugin-host and the scan helper.
#include "freestudio/plugins/Lv2Host.hpp"

#include <lilv/lilv.h>
#include <lv2/atom/atom.h>
#include <lv2/atom/util.h>
#include <lv2/buf-size/buf-size.h>
#include <lv2/core/lv2.h>
#include <lv2/midi/midi.h>
#include <lv2/options/options.h>
#include <lv2/parameters/parameters.h>
#include <lv2/urid/urid.h>

#include <cmath>
#include <cstring>
#include <map>
#include <mutex>

namespace freestudio::plugins {

namespace {

// ---- URID map (one per process) ------------------------------------------

struct UridMap {
    std::mutex mutex;
    std::map<std::string, LV2_URID> ids;
    std::vector<std::string> uris{""};  // index 0 is reserved

    LV2_URID map(const char* uri)
    {
        std::lock_guard lock(mutex);
        auto [it, inserted] = ids.try_emplace(uri, static_cast<LV2_URID>(uris.size()));
        if (inserted)
            uris.emplace_back(uri);
        return it->second;
    }
    const char* unmap(LV2_URID id)
    {
        std::lock_guard lock(mutex);
        return id < uris.size() ? uris[id].c_str() : nullptr;
    }
};

UridMap& uridMap()
{
    static UridMap m;
    return m;
}

LV2_URID mapUri(LV2_URID_Map_Handle, const char* uri) { return uridMap().map(uri); }
const char* unmapUri(LV2_URID_Unmap_Handle, LV2_URID id) { return uridMap().unmap(id); }

LV2_URID_Map gMap{nullptr, &mapUri};
LV2_URID_Unmap gUnmap{nullptr, &unmapUri};

LilvWorld* world()
{
    static LilvWorld* w = [] {
        auto* lw = lilv_world_new();
        lilv_world_load_all(lw);
        return lw;
    }();
    return w;
}

std::string str(const LilvNode* n) { return n ? lilv_node_as_string(n) : ""; }

std::string takeStr(LilvNode* n)
{
    std::string s = str(n);
    lilv_node_free(n);
    return s;
}

struct Uris {
    LilvNode* audio = lilv_new_uri(world(), LILV_URI_AUDIO_PORT);
    LilvNode* control = lilv_new_uri(world(), LILV_URI_CONTROL_PORT);
    LilvNode* input = lilv_new_uri(world(), LILV_URI_INPUT_PORT);
    LilvNode* output = lilv_new_uri(world(), LILV_URI_OUTPUT_PORT);
    LilvNode* atom = lilv_new_uri(world(), LV2_ATOM__AtomPort);
    LilvNode* midiEvent = lilv_new_uri(world(), LV2_MIDI__MidiEvent);
    LilvNode* instrument = lilv_new_uri(world(), LV2_CORE__InstrumentPlugin);
    LilvNode* analyser = lilv_new_uri(world(), LV2_CORE__AnalyserPlugin);
    LilvNode* toggled = lilv_new_uri(world(), LV2_CORE__toggled);
    LilvNode* integer = lilv_new_uri(world(), LV2_CORE__integer);
    LilvNode* enumeration = lilv_new_uri(world(), LV2_CORE__enumeration);
    LilvNode* notOnGui = lilv_new_uri(world(), "http://lv2plug.in/ns/ext/port-props#notOnGUI");
};

const Uris& uris()
{
    static Uris u;
    return u;
}

PluginInfo describe(const LilvPlugin* p)
{
    const auto& u = uris();
    PluginInfo info;
    info.format = PluginFormat::Lv2;
    info.id = str(lilv_plugin_get_uri(p));
    info.name = takeStr(lilv_plugin_get_name(p));
    info.vendor = takeStr(lilv_plugin_get_author_name(p));
    const LilvPluginClass* cls = lilv_plugin_get_class(p);
    info.category = str(lilv_plugin_class_get_label(cls));
    if (char* path = lilv_file_uri_parse(str(lilv_plugin_get_bundle_uri(p)).c_str(), nullptr)) {
        info.path = path;
        lilv_free(path);
    }
    info.audioInputs = lilv_plugin_get_num_ports_of_class(p, u.audio, u.input, nullptr);
    info.audioOutputs = lilv_plugin_get_num_ports_of_class(p, u.audio, u.output, nullptr);
    for (uint32_t i = 0, n = lilv_plugin_get_num_ports(p); i < n; ++i) {
        const LilvPort* port = lilv_plugin_get_port_by_index(p, i);
        if (lilv_port_is_a(p, port, u.atom) && lilv_port_is_a(p, port, u.input) &&
            lilv_port_supports_event(p, port, u.midiEvent))
            info.hasMidiInput = true;
    }
    const LilvNode* clsUri = lilv_plugin_class_get_uri(cls);
    if (lilv_node_equals(clsUri, u.instrument) || (info.hasMidiInput && info.audioInputs == 0))
        info.kind = PluginKind::Instrument;
    else if (lilv_node_equals(clsUri, u.analyser))
        info.kind = PluginKind::Analyzer;
    else if (info.audioOutputs > 0)
        info.kind = PluginKind::Effect;
    else if (info.hasMidiInput)
        info.kind = PluginKind::NoteEffect;
    return info;
}

// ---- the instance ---------------------------------------------------------

constexpr std::uint32_t kAtomCapacity = 8192;

class Lv2Instance final : public PluginInstance {
public:
    Lv2Instance(const LilvPlugin* plugin, PluginInfo info) : plugin_(plugin), info_(std::move(info))
    {
        const auto& u = uris();
        const auto n = lilv_plugin_get_num_ports(plugin_);
        ports_.resize(n);
        std::vector<float> mins(n), maxs(n), defs(n);
        lilv_plugin_get_port_ranges_float(plugin_, mins.data(), maxs.data(), defs.data());
        for (uint32_t i = 0; i < n; ++i) {
            const LilvPort* lp = lilv_plugin_get_port_by_index(plugin_, i);
            Port& p = ports_[i];
            p.isInput = lilv_port_is_a(plugin_, lp, u.input);
            if (lilv_port_is_a(plugin_, lp, u.audio)) {
                p.type = Port::Audio;
                (p.isInput ? audioIns_ : audioOuts_).push_back(i);
            } else if (lilv_port_is_a(plugin_, lp, u.control)) {
                p.type = Port::Control;
                p.value = std::isnan(defs[i]) ? (std::isnan(mins[i]) ? 0.0f : mins[i]) : defs[i];
                p.min = std::isnan(mins[i]) ? 0.0f : mins[i];
                p.max = std::isnan(maxs[i]) ? 1.0f : maxs[i];
                p.def = p.value;
                p.symbol = str(lilv_port_get_symbol(plugin_, lp));
                p.name = takeStr(lilv_port_get_name(plugin_, lp));
                p.stepped = lilv_port_has_property(plugin_, lp, u.toggled) ||
                            lilv_port_has_property(plugin_, lp, u.integer) ||
                            lilv_port_has_property(plugin_, lp, u.enumeration);
                p.hidden = lilv_port_has_property(plugin_, lp, u.notOnGui);
            } else if (lilv_port_is_a(plugin_, lp, u.atom)) {
                p.type = Port::Atom;
                p.atom.assign(kAtomCapacity / sizeof(std::uint64_t), 0);
                if (p.isInput && lilv_port_supports_event(plugin_, lp, u.midiEvent) && midiIn_ < 0)
                    midiIn_ = static_cast<int>(i);
            } else {
                p.type = Port::Other;  // CV and unknown ports get a silent scratch buffer
            }
        }
        midiType_ = gMap.map(gMap.handle, LV2_MIDI__MidiEvent);
        seqType_ = gMap.map(gMap.handle, LV2_ATOM__Sequence);
        chunkType_ = gMap.map(gMap.handle, LV2_ATOM__Chunk);
        frameTimeType_ = gMap.map(gMap.handle, LV2_ATOM__frameTime);
    }

    ~Lv2Instance() override
    {
        deactivate();
        if (instance_)
            lilv_instance_free(instance_);
    }

    const PluginInfo& info() const override { return info_; }

    bool activate(double sampleRate, std::uint32_t maxFrames, std::string& error) override
    {
        std::lock_guard lock(mutex_);
        deactivateLocked();
        if (instance_) {
            lilv_instance_free(instance_);
            instance_ = nullptr;
        }
        maxFrames_ = static_cast<int32_t>(maxFrames);
        minFrames_ = 1;
        sampleRateF_ = static_cast<float>(sampleRate);
        const LV2_URID intType = gMap.map(gMap.handle, LV2_ATOM__Int);
        const LV2_URID floatType = gMap.map(gMap.handle, LV2_ATOM__Float);
        options_[0] = {LV2_OPTIONS_INSTANCE, 0, gMap.map(gMap.handle, LV2_BUF_SIZE__maxBlockLength), sizeof(int32_t),
                       intType, &maxFrames_};
        options_[1] = {LV2_OPTIONS_INSTANCE, 0, gMap.map(gMap.handle, LV2_BUF_SIZE__minBlockLength), sizeof(int32_t),
                       intType, &minFrames_};
        options_[2] = {LV2_OPTIONS_INSTANCE, 0, gMap.map(gMap.handle, LV2_PARAMETERS__sampleRate), sizeof(float),
                       floatType, &sampleRateF_};
        options_[3] = {LV2_OPTIONS_INSTANCE, 0, 0, 0, 0, nullptr};

        mapFeature_ = {LV2_URID__map, &gMap};
        unmapFeature_ = {LV2_URID__unmap, &gUnmap};
        optionsFeature_ = {LV2_OPTIONS__options, options_};
        boundedFeature_ = {LV2_BUF_SIZE__boundedBlockLength, nullptr};
        features_ = {&mapFeature_, &unmapFeature_, &optionsFeature_, &boundedFeature_, nullptr};

        instance_ = lilv_plugin_instantiate(plugin_, sampleRate, features_.data());
        if (!instance_) {
            error = "lilv_plugin_instantiate failed (the plugin may need a host feature we lack, such as the worker)";
            return false;
        }
        scratchIn_.assign(maxFrames, 0.0f);
        scratchOut_.assign(maxFrames, 0.0f);
        for (std::size_t i = 0; i < ports_.size(); ++i) {
            auto& p = ports_[i];
            const auto idx = static_cast<uint32_t>(i);
            switch (p.type) {
            case Port::Control: lilv_instance_connect_port(instance_, idx, &p.value); break;
            case Port::Atom: lilv_instance_connect_port(instance_, idx, p.atom.data()); break;
            case Port::Audio:
                p.audio.assign(maxFrames, 0.0f);
                lilv_instance_connect_port(instance_, idx, p.audio.data());
                break;
            case Port::Other:
                lilv_instance_connect_port(instance_, idx, p.isInput ? scratchIn_.data() : scratchOut_.data());
                break;
            }
        }
        lilv_instance_activate(instance_);
        active_ = true;
        return true;
    }

    void deactivate() override
    {
        std::lock_guard lock(mutex_);
        deactivateLocked();
    }

    void process(const ProcessBlock& b) noexcept override
    {
        std::unique_lock lock(mutex_, std::try_to_lock);
        if (!lock.owns_lock() || !active_) {
            for (int c = 0; c < 2; ++c)
                std::memset(b.outputs[c], 0, b.frames * sizeof(float));
            return;
        }
        // Parameter changes apply at the start of the block (LV2 control ports are not sample accurate).
        for (std::uint32_t i = 0; i < b.paramCount; ++i)
            if (b.params[i].id < ports_.size() && ports_[b.params[i].id].type == Port::Control)
                ports_[b.params[i].id].value = static_cast<float>(b.params[i].value);

        for (std::size_t k = 0; k < audioIns_.size(); ++k) {
            auto& buf = ports_[audioIns_[k]].audio;
            if (b.inputs && k < 2)
                std::memcpy(buf.data(), b.inputs[k], b.frames * sizeof(float));
            else
                std::memset(buf.data(), 0, b.frames * sizeof(float));
        }
        for (std::size_t i = 0; i < ports_.size(); ++i) {
            auto& p = ports_[i];
            if (p.type != Port::Atom)
                continue;
            auto* seq = reinterpret_cast<LV2_Atom_Sequence*>(p.atom.data());
            if (p.isInput) {
                seq->atom.type = seqType_;
                seq->atom.size = sizeof(LV2_Atom_Sequence_Body);
                seq->body.unit = frameTimeType_;
                seq->body.pad = 0;
                if (static_cast<int>(i) == midiIn_)
                    appendMidi(seq, b);
            } else {
                seq->atom.type = chunkType_;
                seq->atom.size = kAtomCapacity - sizeof(LV2_Atom);
            }
        }

        lilv_instance_run(instance_, b.frames);

        for (std::uint32_t c = 0; c < 2; ++c) {
            if (audioOuts_.empty()) {
                std::memset(b.outputs[c], 0, b.frames * sizeof(float));
                continue;
            }
            const auto src = audioOuts_[std::min<std::size_t>(c, audioOuts_.size() - 1)];
            std::memcpy(b.outputs[c], ports_[src].audio.data(), b.frames * sizeof(float));
        }
    }

    std::vector<ParamInfo> parameters() const override
    {
        std::vector<ParamInfo> out;
        for (std::size_t i = 0; i < ports_.size(); ++i) {
            const auto& p = ports_[i];
            if (p.type == Port::Control && p.isInput && !p.hidden)
                out.push_back({static_cast<std::uint32_t>(i), p.name, p.min, p.max, p.def, p.stepped});
        }
        return out;
    }

    std::optional<double> parameterValue(std::uint32_t id) const override
    {
        if (id < ports_.size() && ports_[id].type == Port::Control)
            return ports_[id].value;
        return std::nullopt;
    }

    std::optional<std::string> saveState() override
    {
        std::lock_guard lock(mutex_);
        if (!instance_)
            return std::nullopt;
        LilvState* state = lilv_state_new_from_instance(plugin_, instance_, &gMap, nullptr, nullptr, nullptr, nullptr,
                                                        &Lv2Instance::getPortValue, this, 0, features_.data());
        if (!state)
            return std::nullopt;
        char* s = lilv_state_to_string(world(), &gMap, &gUnmap, state, "urn:freestudio:state", nullptr);
        lilv_state_free(state);
        if (!s)
            return std::nullopt;
        std::string out(s);
        lilv_free(s);
        return out;
    }

    bool loadState(const std::string& blob) override
    {
        std::lock_guard lock(mutex_);
        if (!instance_)
            return false;
        LilvState* state = lilv_state_new_from_string(world(), &gMap, blob.c_str());
        if (!state)
            return false;
        lilv_state_restore(state, instance_, &Lv2Instance::setPortValue, this, 0, features_.data());
        lilv_state_free(state);
        return true;
    }

private:
    struct Port {
        enum Type { Audio, Control, Atom, Other } type = Other;
        bool isInput = false;
        float value = 0, min = 0, max = 1, def = 0;
        bool stepped = false, hidden = false;
        std::string symbol, name;
        std::vector<float> audio;
        std::vector<std::uint64_t> atom;  // 8-byte aligned, as atoms require
    };

    void deactivateLocked()
    {
        if (active_ && instance_)
            lilv_instance_deactivate(instance_);
        active_ = false;
    }

    void appendMidi(LV2_Atom_Sequence* seq, const ProcessBlock& b) noexcept
    {
        for (std::uint32_t i = 0; i < b.midiCount; ++i) {
            struct {
                LV2_Atom_Event ev;
                std::uint8_t msg[3];
            } e{};
            e.ev.time.frames = b.midi[i].frame;
            e.ev.body.type = midiType_;
            const std::uint8_t status = b.midi[i].bytes[0] & 0xF0;
            e.ev.body.size = (status == 0xC0 || status == 0xD0) ? 2 : 3;
            std::memcpy(e.msg, b.midi[i].bytes, 3);
            if (!lv2_atom_sequence_append_event(seq, kAtomCapacity - sizeof(LV2_Atom), &e.ev))
                break;
        }
    }

    static const void* getPortValue(const char* symbol, void* user, uint32_t* size, uint32_t* type)
    {
        auto* self = static_cast<Lv2Instance*>(user);
        for (auto& p : self->ports_)
            if (p.type == Port::Control && p.isInput && p.symbol == symbol) {
                *size = sizeof(float);
                *type = gMap.map(gMap.handle, LV2_ATOM__Float);
                return &p.value;
            }
        *size = *type = 0;
        return nullptr;
    }

    static void setPortValue(const char* symbol, void* user, const void* value, uint32_t size, uint32_t type)
    {
        auto* self = static_cast<Lv2Instance*>(user);
        if (size != sizeof(float) || type != gMap.map(gMap.handle, LV2_ATOM__Float))
            return;
        for (auto& p : self->ports_)
            if (p.type == Port::Control && p.isInput && p.symbol == symbol)
                std::memcpy(&p.value, value, sizeof(float));
    }

    const LilvPlugin* plugin_;
    PluginInfo info_;
    LilvInstance* instance_ = nullptr;
    std::vector<Port> ports_;
    std::vector<std::size_t> audioIns_, audioOuts_;
    int midiIn_ = -1;
    std::vector<float> scratchIn_, scratchOut_;
    LV2_URID midiType_ = 0, seqType_ = 0, chunkType_ = 0, frameTimeType_ = 0;

    int32_t maxFrames_ = 0, minFrames_ = 1;
    float sampleRateF_ = 48000.0f;
    LV2_Options_Option options_[4]{};
    LV2_Feature mapFeature_{}, unmapFeature_{}, optionsFeature_{}, boundedFeature_{};
    std::vector<const LV2_Feature*> features_;
    std::mutex mutex_;  // held by the main thread during activate and state restore
    bool active_ = false;
};

} // namespace

bool lv2Available() { return true; }

std::vector<PluginInfo> scanLv2(std::string& error)
{
    std::vector<PluginInfo> out;
    const LilvPlugins* plugins = lilv_world_get_all_plugins(world());
    if (!plugins) {
        error = "lilv returned no plugin list";
        return out;
    }
    LILV_FOREACH(plugins, it, plugins)
    {
        const LilvPlugin* p = lilv_plugins_get(plugins, it);
        if (!lilv_plugin_verify(p))
            continue;
        out.push_back(describe(p));
    }
    return out;
}

std::unique_ptr<PluginInstance> loadLv2Plugin(const std::string& uri, std::string& error)
{
    LilvNode* node = lilv_new_uri(world(), uri.c_str());
    const LilvPlugin* p = lilv_plugins_get_by_uri(lilv_world_get_all_plugins(world()), node);
    lilv_node_free(node);
    if (!p) {
        error = "LV2 plugin not installed: " + uri;
        return nullptr;
    }
    return std::make_unique<Lv2Instance>(p, describe(p));
}

} // namespace freestudio::plugins
