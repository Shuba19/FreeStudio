// VST3 hosting, built on the MIT-licensed VST3 interface headers only (no SDK hosting
// library). Runs only inside freestudio-plugin-host: the scan helper and the sandbox.
//
// Covers what FL Studio users' plugins need to make sound in FreeStudio: native Linux
// .vst3 bundles, and Windows .vst3 plugins bridged by yabridge (which look like native
// Linux bundles to us). Plugin editors (IPlugView) are the next step.
#include "freestudio/plugins/Vst3Host.hpp"

#include "pluginterfaces/base/ibstream.h"
#include "pluginterfaces/base/ipluginbase.h"
#include "pluginterfaces/vst/ivstattributes.h"
#include "pluginterfaces/vst/ivstaudioprocessor.h"
#include "pluginterfaces/vst/ivstcomponent.h"
#include "pluginterfaces/vst/ivsteditcontroller.h"
#include "pluginterfaces/vst/ivstevents.h"
#include "pluginterfaces/vst/ivsthostapplication.h"
#include "pluginterfaces/vst/ivstmessage.h"
#include "pluginterfaces/vst/ivstparameterchanges.h"
#include "pluginterfaces/vst/ivstprocesscontext.h"

#include <atomic>
#include <cstring>
#include <dlfcn.h>
#include <filesystem>
#include <list>
#include <map>
#include <mutex>
#include <unordered_map>

namespace fs = std::filesystem;
using namespace Steinberg;
using namespace Steinberg::Vst;

namespace freestudio::plugins {

namespace {

// ---- strings --------------------------------------------------------------

std::string utf16ToUtf8(const char16* s, std::size_t max)
{
    std::string out;
    for (std::size_t i = 0; i < max && s[i]; ++i) {
        std::uint32_t c = static_cast<std::uint16_t>(s[i]);
        if (c >= 0xD800 && c < 0xDC00 && i + 1 < max && s[i + 1]) {
            const std::uint32_t lo = static_cast<std::uint16_t>(s[i + 1]);
            if (lo >= 0xDC00 && lo < 0xE000) {
                c = 0x10000 + ((c - 0xD800) << 10) + (lo - 0xDC00);
                ++i;
            }
        }
        if (c < 0x80) {
            out += static_cast<char>(c);
        } else if (c < 0x800) {
            out += static_cast<char>(0xC0 | (c >> 6));
            out += static_cast<char>(0x80 | (c & 0x3F));
        } else if (c < 0x10000) {
            out += static_cast<char>(0xE0 | (c >> 12));
            out += static_cast<char>(0x80 | ((c >> 6) & 0x3F));
            out += static_cast<char>(0x80 | (c & 0x3F));
        } else {
            out += static_cast<char>(0xF0 | (c >> 18));
            out += static_cast<char>(0x80 | ((c >> 12) & 0x3F));
            out += static_cast<char>(0x80 | ((c >> 6) & 0x3F));
            out += static_cast<char>(0x80 | (c & 0x3F));
        }
    }
    return out;
}

void asciiToUtf16(const char* in, char16* out, std::size_t max)
{
    std::size_t i = 0;
    for (; in[i] && i + 1 < max; ++i)
        out[i] = static_cast<char16>(static_cast<unsigned char>(in[i]));
    out[i] = 0;
}

std::string cidToString(const TUID cid)
{
    // Same 32-hex-digit spelling as moduleinfo.json, so both scans give the same key.
    char buf[33];
    FUID::fromTUID(cid).toString(buf);
    return buf;
}

bool cidFromString(const std::string& s, TUID out)
{
    FUID f;
    if (!f.fromString(s.c_str()))
        return false;
    f.toTUID(out);
    return true;
}

// ---- a minimal FUnknown implementation ------------------------------------

/// Reference counting for host-side objects. Objects created on the stack or as members
/// are never deleted through release(); heap objects handed to plugins are.
template <typename Self>
struct RefCounted {
    std::atomic<uint32> refs{1};
    bool heap = false;
    uint32 add() { return ++refs; }
    uint32 rel(Self* self)
    {
        const uint32 r = --refs;
        if (r == 0 && heap)
            delete self;
        return r;
    }
};

#define FS_FUNKNOWN_METHODS                                                                 \
    uint32 PLUGIN_API addRef() override { return rc.add(); }                               \
    uint32 PLUGIN_API release() override { return rc.rel(this); }

// ---- attribute list and message (some plugins need the host to create these) ----

class HostAttributeList final : public IAttributeList {
public:
    RefCounted<HostAttributeList> rc;
    tresult PLUGIN_API queryInterface(const TUID iid, void** obj) override
    {
        if (FUnknownPrivate::iidEqual(iid, IAttributeList::iid) || FUnknownPrivate::iidEqual(iid, FUnknown::iid)) {
            addRef();
            *obj = static_cast<IAttributeList*>(this);
            return kResultOk;
        }
        *obj = nullptr;
        return kNoInterface;
    }
    FS_FUNKNOWN_METHODS

    tresult PLUGIN_API setInt(AttrID id, int64 v) override { ints_[id] = v; return kResultOk; }
    tresult PLUGIN_API getInt(AttrID id, int64& v) override
    {
        auto it = ints_.find(id);
        if (it == ints_.end()) return kResultFalse;
        v = it->second;
        return kResultOk;
    }
    tresult PLUGIN_API setFloat(AttrID id, double v) override { floats_[id] = v; return kResultOk; }
    tresult PLUGIN_API getFloat(AttrID id, double& v) override
    {
        auto it = floats_.find(id);
        if (it == floats_.end()) return kResultFalse;
        v = it->second;
        return kResultOk;
    }
    tresult PLUGIN_API setString(AttrID id, const TChar* s) override
    {
        std::u16string v;
        for (; s && *s; ++s)
            v += static_cast<char16_t>(*s);
        strings_[id] = v;
        return kResultOk;
    }
    tresult PLUGIN_API getString(AttrID id, TChar* out, uint32 sizeInBytes) override
    {
        auto it = strings_.find(id);
        if (it == strings_.end() || sizeInBytes < sizeof(TChar)) return kResultFalse;
        const std::size_t n = std::min<std::size_t>(it->second.size(), sizeInBytes / sizeof(TChar) - 1);
        for (std::size_t i = 0; i < n; ++i)
            out[i] = static_cast<TChar>(it->second[i]);
        out[n] = 0;
        return kResultOk;
    }
    tresult PLUGIN_API setBinary(AttrID id, const void* data, uint32 size) override
    {
        binaries_[id].assign(static_cast<const char*>(data), size);
        return kResultOk;
    }
    tresult PLUGIN_API getBinary(AttrID id, const void*& data, uint32& size) override
    {
        auto it = binaries_.find(id);
        if (it == binaries_.end()) return kResultFalse;
        data = it->second.data();
        size = static_cast<uint32>(it->second.size());
        return kResultOk;
    }

private:
    std::map<std::string, int64> ints_;
    std::map<std::string, double> floats_;
    std::map<std::string, std::u16string> strings_;
    std::map<std::string, std::string> binaries_;
};

class HostMessage final : public IMessage {
public:
    RefCounted<HostMessage> rc;
    tresult PLUGIN_API queryInterface(const TUID iid, void** obj) override
    {
        if (FUnknownPrivate::iidEqual(iid, IMessage::iid) || FUnknownPrivate::iidEqual(iid, FUnknown::iid)) {
            addRef();
            *obj = static_cast<IMessage*>(this);
            return kResultOk;
        }
        *obj = nullptr;
        return kNoInterface;
    }
    FS_FUNKNOWN_METHODS
    FIDString PLUGIN_API getMessageID() override { return id_.c_str(); }
    void PLUGIN_API setMessageID(FIDString id) override { id_ = id ? id : ""; }
    IAttributeList* PLUGIN_API getAttributes() override { return &attrs_; }

private:
    std::string id_;
    HostAttributeList attrs_;  // owned by the message, never deleted through release()
};

// ---- host application -----------------------------------------------------

class HostApplication final : public IHostApplication {
public:
    RefCounted<HostApplication> rc;
    tresult PLUGIN_API queryInterface(const TUID iid, void** obj) override
    {
        if (FUnknownPrivate::iidEqual(iid, IHostApplication::iid) || FUnknownPrivate::iidEqual(iid, FUnknown::iid)) {
            addRef();
            *obj = static_cast<IHostApplication*>(this);
            return kResultOk;
        }
        *obj = nullptr;
        return kNoInterface;
    }
    FS_FUNKNOWN_METHODS
    tresult PLUGIN_API getName(String128 name) override
    {
        asciiToUtf16("FreeStudio", name, 128);
        return kResultOk;
    }
    tresult PLUGIN_API createInstance(TUID cid, TUID iid, void** obj) override
    {
        if (FUnknownPrivate::iidEqual(cid, IMessage::iid) && FUnknownPrivate::iidEqual(iid, IMessage::iid)) {
            auto* m = new HostMessage();
            m->rc.heap = true;
            *obj = static_cast<IMessage*>(m);
            return kResultOk;
        }
        if (FUnknownPrivate::iidEqual(cid, IAttributeList::iid) && FUnknownPrivate::iidEqual(iid, IAttributeList::iid)) {
            auto* a = new HostAttributeList();
            a->rc.heap = true;
            *obj = static_cast<IAttributeList*>(a);
            return kResultOk;
        }
        *obj = nullptr;
        return kResultFalse;
    }
};

HostApplication& hostApp()
{
    static HostApplication app;
    return app;
}

// ---- memory stream for state ----------------------------------------------

class MemoryStream final : public IBStream {
public:
    RefCounted<MemoryStream> rc;
    std::string data;
    std::size_t pos = 0;

    tresult PLUGIN_API queryInterface(const TUID iid, void** obj) override
    {
        if (FUnknownPrivate::iidEqual(iid, IBStream::iid) || FUnknownPrivate::iidEqual(iid, FUnknown::iid)) {
            addRef();
            *obj = static_cast<IBStream*>(this);
            return kResultOk;
        }
        *obj = nullptr;
        return kNoInterface;
    }
    FS_FUNKNOWN_METHODS
    tresult PLUGIN_API read(void* buffer, int32 numBytes, int32* numBytesRead) override
    {
        const auto n = std::min<std::size_t>(numBytes < 0 ? 0 : static_cast<std::size_t>(numBytes), data.size() - pos);
        std::memcpy(buffer, data.data() + pos, n);
        pos += n;
        if (numBytesRead)
            *numBytesRead = static_cast<int32>(n);
        return kResultOk;
    }
    tresult PLUGIN_API write(void* buffer, int32 numBytes, int32* numBytesWritten) override
    {
        if (numBytes < 0)
            return kInvalidArgument;
        const auto n = static_cast<std::size_t>(numBytes);
        if (pos + n > data.size())
            data.resize(pos + n);
        std::memcpy(data.data() + pos, buffer, n);
        pos += n;
        if (numBytesWritten)
            *numBytesWritten = numBytes;
        return kResultOk;
    }
    tresult PLUGIN_API seek(int64 offset, int32 mode, int64* result) override
    {
        int64 base = mode == kIBSeekSet ? 0 : mode == kIBSeekCur ? static_cast<int64>(pos) : static_cast<int64>(data.size());
        const int64 np = base + offset;
        if (np < 0)
            return kInvalidArgument;
        pos = static_cast<std::size_t>(np);
        if (pos > data.size())
            data.resize(pos);
        if (result)
            *result = np;
        return kResultOk;
    }
    tresult PLUGIN_API tell(int64* p) override
    {
        if (p)
            *p = static_cast<int64>(pos);
        return kResultOk;
    }
};

// ---- process-time lists (preallocated, no allocation in process) ----------

class EventList final : public IEventList {
public:
    RefCounted<EventList> rc;
    static constexpr int32 kMax = 1024;
    Event events[kMax]{};
    int32 count = 0;
    tresult PLUGIN_API queryInterface(const TUID iid, void** obj) override
    {
        if (FUnknownPrivate::iidEqual(iid, IEventList::iid) || FUnknownPrivate::iidEqual(iid, FUnknown::iid)) {
            addRef();
            *obj = static_cast<IEventList*>(this);
            return kResultOk;
        }
        *obj = nullptr;
        return kNoInterface;
    }
    FS_FUNKNOWN_METHODS
    int32 PLUGIN_API getEventCount() override { return count; }
    tresult PLUGIN_API getEvent(int32 index, Event& e) override
    {
        if (index < 0 || index >= count) return kInvalidArgument;
        e = events[index];
        return kResultOk;
    }
    tresult PLUGIN_API addEvent(Event& e) override
    {
        if (count >= kMax) return kResultFalse;
        events[count++] = e;
        return kResultOk;
    }
};

class ParamQueue final : public IParamValueQueue {
public:
    RefCounted<ParamQueue> rc;
    static constexpr int32 kMaxPoints = 64;
    ParamID id = 0;
    int32 offsets[kMaxPoints]{};
    ParamValue values[kMaxPoints]{};
    int32 count = 0;
    tresult PLUGIN_API queryInterface(const TUID iid, void** obj) override
    {
        if (FUnknownPrivate::iidEqual(iid, IParamValueQueue::iid) || FUnknownPrivate::iidEqual(iid, FUnknown::iid)) {
            addRef();
            *obj = static_cast<IParamValueQueue*>(this);
            return kResultOk;
        }
        *obj = nullptr;
        return kNoInterface;
    }
    FS_FUNKNOWN_METHODS
    ParamID PLUGIN_API getParameterId() override { return id; }
    int32 PLUGIN_API getPointCount() override { return count; }
    tresult PLUGIN_API getPoint(int32 index, int32& sampleOffset, ParamValue& value) override
    {
        if (index < 0 || index >= count) return kInvalidArgument;
        sampleOffset = offsets[index];
        value = values[index];
        return kResultOk;
    }
    tresult PLUGIN_API addPoint(int32 sampleOffset, ParamValue value, int32& index) override
    {
        // Points must be in time order; a point at the same offset replaces the last one.
        if (count > 0 && offsets[count - 1] == sampleOffset) {
            values[count - 1] = value;
            index = count - 1;
            return kResultOk;
        }
        if (count >= kMaxPoints) return kResultFalse;
        offsets[count] = sampleOffset;
        values[count] = value;
        index = count++;
        return kResultOk;
    }
};

class ParamChanges final : public IParameterChanges {
public:
    RefCounted<ParamChanges> rc;
    static constexpr int32 kMax = 256;
    ParamQueue queues[kMax];
    int32 count = 0;
    tresult PLUGIN_API queryInterface(const TUID iid, void** obj) override
    {
        if (FUnknownPrivate::iidEqual(iid, IParameterChanges::iid) || FUnknownPrivate::iidEqual(iid, FUnknown::iid)) {
            addRef();
            *obj = static_cast<IParameterChanges*>(this);
            return kResultOk;
        }
        *obj = nullptr;
        return kNoInterface;
    }
    FS_FUNKNOWN_METHODS
    int32 PLUGIN_API getParameterCount() override { return count; }
    IParamValueQueue* PLUGIN_API getParameterData(int32 index) override
    {
        return index >= 0 && index < count ? &queues[index] : nullptr;
    }
    IParamValueQueue* PLUGIN_API addParameterData(const ParamID& id, int32& index) override
    {
        for (int32 i = 0; i < count; ++i)
            if (queues[i].id == id) {
                index = i;
                return &queues[i];
            }
        if (count >= kMax) return nullptr;
        queues[count].id = id;
        queues[count].count = 0;
        index = count;
        return &queues[count++];
    }
    void clear()
    {
        for (int32 i = 0; i < count; ++i)
            queues[i].count = 0;
        count = 0;
    }
};

// ---- module loading -------------------------------------------------------

using GetFactoryProc = IPluginFactory*(PLUGIN_API*)();
using ModuleEntryProc = bool (*)(void*);

struct Vst3Module {
    void* handle = nullptr;
    IPluginFactory* factory = nullptr;
};

/// The shared object inside a bundle: Contents/<arch>-linux/<name>.so. A plain file
/// with a .vst3 extension (pre-3.6.10 layout) is the shared object itself.
std::string binaryPath(const std::string& bundle)
{
    std::error_code ec;
    if (fs::is_regular_file(bundle, ec))
        return bundle;
#if defined(__aarch64__)
    const char* arch = "aarch64-linux";
#elif defined(__x86_64__)
    const char* arch = "x86_64-linux";
#else
    const char* arch = "i386-linux";
#endif
    const fs::path dir = fs::path(bundle) / "Contents" / arch;
    const fs::path named = dir / (fs::path(bundle).stem().string() + ".so");
    if (fs::exists(named, ec))
        return named.string();
    for (const auto& e : fs::directory_iterator(dir, ec))
        if (e.path().extension() == ".so")
            return e.path().string();
    return {};
}

Vst3Module* openModule(const std::string& bundle, std::string& error)
{
    static std::mutex mutex;
    static std::list<std::pair<std::string, Vst3Module>> modules;  // kept loaded for the process lifetime
    std::lock_guard lock(mutex);
    for (auto& [p, m] : modules)
        if (p == bundle)
            return &m;
    const std::string so = binaryPath(bundle);
    if (so.empty()) {
        error = "no Linux binary in the bundle (a Windows-only plugin? bridge it with yabridge)";
        return nullptr;
    }
    void* h = dlopen(so.c_str(), RTLD_NOW | RTLD_LOCAL);
    if (!h) {
        error = std::string("dlopen failed: ") + dlerror();
        return nullptr;
    }
    if (auto entry = reinterpret_cast<ModuleEntryProc>(dlsym(h, "ModuleEntry")); entry && !entry(h)) {
        error = "ModuleEntry() returned false";
        dlclose(h);
        return nullptr;
    }
    auto getFactory = reinterpret_cast<GetFactoryProc>(dlsym(h, "GetPluginFactory"));
    IPluginFactory* factory = getFactory ? getFactory() : nullptr;
    if (!factory) {
        error = "no GetPluginFactory()";
        dlclose(h);
        return nullptr;
    }
    // The factory reference is kept, never released: modules stay loaded until the host process
    // exits, and releasing during static destruction could run plugin code after its own teardown.
    return &modules.emplace_back(bundle, Vst3Module{h, factory}).second;
}

struct ClassEntry {
    TUID cid;
    PluginInfo info;
};

std::vector<ClassEntry> listClasses(Vst3Module* m, const std::string& bundle)
{
    std::vector<ClassEntry> out;
    PFactoryInfo fi{};
    m->factory->getFactoryInfo(&fi);
    IPluginFactory2* f2 = nullptr;
    m->factory->queryInterface(IPluginFactory2::iid, reinterpret_cast<void**>(&f2));
    const int32 n = m->factory->countClasses();
    for (int32 i = 0; i < n; ++i) {
        PClassInfo ci{};
        if (m->factory->getClassInfo(i, &ci) != kResultOk || std::strcmp(ci.category, kVstAudioEffectClass) != 0)
            continue;
        ClassEntry e;
        std::memcpy(e.cid, ci.cid, sizeof(TUID));
        PluginInfo& info = e.info;
        info.format = PluginFormat::Vst3;
        info.id = cidToString(ci.cid);
        info.name = ci.name;
        info.vendor = fi.vendor;
        info.path = bundle;
        PClassInfo2 c2{};
        if (f2 && f2->getClassInfo2(i, &c2) == kResultOk) {
            info.category = c2.subCategories;
            if (c2.vendor[0])
                info.vendor = c2.vendor;
            info.version = c2.version;
        }
        info.kind = kindFromVst3SubCategories(info.category);
        info.hasMidiInput = info.kind == PluginKind::Instrument;
        info.audioInputs = info.kind == PluginKind::Instrument ? 0 : 2;
        info.audioOutputs = 2;
        out.push_back(std::move(e));
    }
    if (f2)
        f2->release();
    return out;
}

// ---- the instance ---------------------------------------------------------

class Vst3Instance;

class ComponentHandler final : public IComponentHandler {
public:
    RefCounted<ComponentHandler> rc;
    Vst3Instance* owner = nullptr;
    tresult PLUGIN_API queryInterface(const TUID iid, void** obj) override
    {
        if (FUnknownPrivate::iidEqual(iid, IComponentHandler::iid) || FUnknownPrivate::iidEqual(iid, FUnknown::iid)) {
            addRef();
            *obj = static_cast<IComponentHandler*>(this);
            return kResultOk;
        }
        *obj = nullptr;
        return kNoInterface;
    }
    FS_FUNKNOWN_METHODS
    tresult PLUGIN_API beginEdit(ParamID) override { return kResultOk; }
    tresult PLUGIN_API performEdit(ParamID id, ParamValue v) override;
    tresult PLUGIN_API endEdit(ParamID) override { return kResultOk; }
    tresult PLUGIN_API restartComponent(int32) override { return kResultOk; }
};

class Vst3Instance final : public PluginInstance {
public:
    Vst3Instance(PluginInfo info, IComponent* component, IEditController* controller, bool separateController)
        : info_(std::move(info)), component_(component), controller_(controller), separate_(separateController)
    {
        component_->queryInterface(IAudioProcessor::iid, reinterpret_cast<void**>(&processor_));
        handler_.owner = this;
        if (controller_) {
            controller_->setComponentHandler(&handler_);
            if (separate_) {
                // Processor and controller talk through connection points (messages).
                component_->queryInterface(IConnectionPoint::iid, reinterpret_cast<void**>(&cpComponent_));
                controller_->queryInterface(IConnectionPoint::iid, reinterpret_cast<void**>(&cpController_));
                if (cpComponent_ && cpController_) {
                    cpComponent_->connect(cpController_);
                    cpController_->connect(cpComponent_);
                }
                MemoryStream s;
                if (component_->getState(&s) == kResultOk && !s.data.empty()) {
                    s.pos = 0;
                    controller_->setComponentState(&s);
                }
            }
            const int32 n = controller_->getParameterCount();
            for (int32 i = 0; i < n; ++i) {
                ParameterInfo pi{};
                if (controller_->getParameterInfo(i, pi) == kResultOk)
                    paramIndex_[pi.id] = static_cast<std::size_t>(i);
            }
            paramCache_ = std::make_unique<std::atomic<double>[]>(static_cast<std::size_t>(n) + 1);
            for (int32 i = 0; i < n; ++i)
                paramCache_[static_cast<std::size_t>(i)] = -1.0;  // unknown: ask the controller
        }
        // Instruments report no audio input buses; refine the scan's guess.
        if (processor_) {
            info_.audioInputs = component_->getBusCount(kAudio, kInput) > 0 ? 2 : 0;
            info_.hasMidiInput = component_->getBusCount(kEvent, kInput) > 0;
            if (info_.kind == PluginKind::Unknown)
                info_.kind = info_.audioInputs == 0 && info_.hasMidiInput ? PluginKind::Instrument : PluginKind::Effect;
        }
    }

    ~Vst3Instance() override
    {
        deactivate();
        if (cpComponent_ && cpController_) {
            cpComponent_->disconnect(cpController_);
            cpController_->disconnect(cpComponent_);
        }
        if (cpComponent_) cpComponent_->release();
        if (cpController_) cpController_->release();
        if (controller_) {
            controller_->setComponentHandler(nullptr);
            if (separate_)
                controller_->terminate();
            controller_->release();
        }
        if (processor_) processor_->release();
        component_->terminate();
        component_->release();
    }

    const PluginInfo& info() const override { return info_; }

    bool activate(double sampleRate, std::uint32_t maxFrames, std::string& error) override
    {
        std::lock_guard lock(mutex_);
        deactivateLocked();
        if (!processor_) {
            error = "plugin has no audio processor";
            return false;
        }
        const int32 nIn = component_->getBusCount(kAudio, kInput);
        const int32 nOut = component_->getBusCount(kAudio, kOutput);
        // Ask for stereo main buses; mono or other layouts are accepted as the plugin reports them.
        std::vector<SpeakerArrangement> inArr(static_cast<std::size_t>(nIn), SpeakerArr::kStereo);
        std::vector<SpeakerArrangement> outArr(static_cast<std::size_t>(nOut), SpeakerArr::kStereo);
        processor_->setBusArrangements(inArr.data(), nIn, outArr.data(), nOut);

        auto setup = [&](BusDirection dir, int32 n, std::vector<AudioBusBuffers>& buses,
                         std::vector<std::vector<std::vector<float>>>& storage, std::vector<std::vector<float*>>& ptrs) {
            buses.assign(static_cast<std::size_t>(n), AudioBusBuffers{});
            storage.assign(static_cast<std::size_t>(n), {});
            ptrs.assign(static_cast<std::size_t>(n), {});
            for (int32 b = 0; b < n; ++b) {
                BusInfo bi{};
                component_->getBusInfo(kAudio, dir, b, bi);
                SpeakerArrangement arr = 0;
                processor_->getBusArrangement(dir, b, arr);
                int32 ch = SpeakerArr::getChannelCount(arr);
                if (ch <= 0)
                    ch = bi.channelCount;
                // Activate main buses only; aux (sidechain) buses stay off but still get buffers.
                component_->activateBus(kAudio, dir, b, bi.busType == kMain);
                auto& st = storage[static_cast<std::size_t>(b)];
                st.assign(static_cast<std::size_t>(ch), std::vector<float>(maxFrames, 0.0f));
                for (auto& c : st)
                    ptrs[static_cast<std::size_t>(b)].push_back(c.data());
                buses[static_cast<std::size_t>(b)].numChannels = ch;
                buses[static_cast<std::size_t>(b)].channelBuffers32 = ptrs[static_cast<std::size_t>(b)].data();
            }
        };
        setup(kInput, nIn, inBuses_, inStore_, inPtrs_);
        setup(kOutput, nOut, outBuses_, outStore_, outPtrs_);
        if (component_->getBusCount(kEvent, kInput) > 0)
            component_->activateBus(kEvent, kInput, 0, true);

        ProcessSetup ps{kRealtime, kSample32, static_cast<int32>(maxFrames), sampleRate};
        if (processor_->canProcessSampleSize(kSample32) != kResultOk) {
            error = "plugin cannot process 32-bit float audio";
            return false;
        }
        if (processor_->setupProcessing(ps) != kResultOk) {
            error = "setupProcessing failed";
            return false;
        }
        if (component_->setActive(true) != kResultOk) {
            error = "setActive(true) failed";
            return false;
        }
        processor_->setProcessing(true);
        sampleRate_ = sampleRate;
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
        for (std::size_t bus = 0; bus < inBuses_.size(); ++bus)
            for (std::size_t c = 0; c < inStore_[bus].size(); ++c) {
                float* dst = inStore_[bus][c].data();
                if (bus == 0 && b.inputs && c < 2)
                    std::memcpy(dst, b.inputs[c], b.frames * sizeof(float));
                else
                    std::memset(dst, 0, b.frames * sizeof(float));
            }
        // Plugin may leave outputs untouched when silent: clear them first.
        for (auto& bus : outStore_)
            for (auto& c : bus)
                std::memset(c.data(), 0, b.frames * sizeof(float));

        events_.count = 0;
        for (std::uint32_t i = 0; i < b.midiCount && events_.count < EventList::kMax; ++i) {
            const auto& m = b.midi[i];
            const std::uint8_t status = m.bytes[0] & 0xF0;
            Event e{};
            e.busIndex = 0;
            e.sampleOffset = static_cast<int32>(m.frame);
            if (status == 0x90 && m.bytes[2] > 0) {
                e.type = Event::kNoteOnEvent;
                e.noteOn.channel = static_cast<int16>(m.bytes[0] & 0x0F);
                e.noteOn.pitch = m.bytes[1];
                e.noteOn.velocity = m.bytes[2] / 127.0f;
                e.noteOn.noteId = -1;
            } else if (status == 0x80 || status == 0x90) {
                e.type = Event::kNoteOffEvent;
                e.noteOff.channel = static_cast<int16>(m.bytes[0] & 0x0F);
                e.noteOff.pitch = m.bytes[1];
                e.noteOff.velocity = m.bytes[2] / 127.0f;
                e.noteOff.noteId = -1;
            } else if (status == 0xA0) {
                e.type = Event::kPolyPressureEvent;
                e.polyPressure.channel = static_cast<int16>(m.bytes[0] & 0x0F);
                e.polyPressure.pitch = m.bytes[1];
                e.polyPressure.pressure = m.bytes[2] / 127.0f;
                e.polyPressure.noteId = -1;
            } else {
                continue;  // CC, pitch bend and aftertouch map to parameters in VST3 (IMidiMapping), next step
            }
            events_.addEvent(e);
        }

        inParams_.clear();
        outParams_.clear();
        int32 idx = 0;
        for (std::uint32_t i = 0; i < b.paramCount; ++i) {
            if (auto* q = inParams_.addParameterData(b.params[i].id, idx)) {
                q->addPoint(static_cast<int32>(b.params[i].frame), b.params[i].value, idx);
                cacheParam(b.params[i].id, b.params[i].value);
            }
        }
        drainEdits();

        ProcessContext ctx{};
        ctx.sampleRate = sampleRate_;
        ctx.projectTimeSamples = static_cast<TSamples>(steadyTime_);
        ctx.tempo = b.tempoBpm;
        ctx.timeSigNumerator = 4;
        ctx.timeSigDenominator = 4;
        ctx.state = ProcessContext::kTempoValid | ProcessContext::kTimeSigValid | (b.transportPlaying ? ProcessContext::kPlaying : 0);

        ProcessData data{};
        data.processMode = kRealtime;
        data.symbolicSampleSize = kSample32;
        data.numSamples = static_cast<int32>(b.frames);
        data.numInputs = static_cast<int32>(inBuses_.size());
        data.numOutputs = static_cast<int32>(outBuses_.size());
        data.inputs = inBuses_.empty() ? nullptr : inBuses_.data();
        data.outputs = outBuses_.empty() ? nullptr : outBuses_.data();
        data.inputParameterChanges = &inParams_;
        data.outputParameterChanges = &outParams_;
        data.inputEvents = &events_;
        data.outputEvents = nullptr;
        data.processContext = &ctx;
        processor_->process(data);
        steadyTime_ += b.frames;

        for (int32 i = 0; i < outParams_.count; ++i) {
            auto& q = outParams_.queues[i];
            if (q.count > 0)
                cacheParam(q.id, q.values[q.count - 1]);
        }

        for (std::uint32_t c = 0; c < 2; ++c) {
            if (outStore_.empty() || outStore_[0].empty()) {
                std::memset(b.outputs[c], 0, b.frames * sizeof(float));
                continue;
            }
            const auto& bus = outStore_[0];
            std::memcpy(b.outputs[c], bus[std::min<std::size_t>(c, bus.size() - 1)].data(), b.frames * sizeof(float));
        }
    }

    std::vector<ParamInfo> parameters() const override
    {
        std::vector<ParamInfo> out;
        if (!controller_)
            return out;
        const int32 n = controller_->getParameterCount();
        for (int32 i = 0; i < n; ++i) {
            ParameterInfo pi{};
            if (controller_->getParameterInfo(i, pi) != kResultOk)
                continue;
            if ((pi.flags & ParameterInfo::kIsReadOnly) || (pi.flags & ParameterInfo::kIsHidden))
                continue;
            // VST3 parameters are normalized 0..1 on the wire; that is what the host sends.
            out.push_back({pi.id, utf16ToUtf8(pi.title, 128), 0.0, 1.0, pi.defaultNormalizedValue, pi.stepCount > 0});
        }
        return out;
    }

    std::optional<double> parameterValue(std::uint32_t id) const override
    {
        if (!controller_)
            return std::nullopt;
        auto it = paramIndex_.find(id);
        if (it == paramIndex_.end())
            return std::nullopt;
        const double cached = paramCache_[it->second].load();
        if (cached >= 0.0)
            return cached;
        return controller_->getParamNormalized(id);
    }

    // State blob: "FSV3", u32 component size, component bytes, u32 controller size, controller bytes.
    std::optional<std::string> saveState() override
    {
        std::lock_guard lock(mutex_);
        MemoryStream comp, ctrl;
        if (component_->getState(&comp) != kResultOk)
            return std::nullopt;
        if (controller_ && separate_)
            controller_->getState(&ctrl);
        std::string out = "FSV3";
        auto put32 = [&](std::uint32_t v) {
            for (int i = 0; i < 4; ++i)
                out += static_cast<char>((v >> (8 * i)) & 0xFF);
        };
        put32(static_cast<std::uint32_t>(comp.data.size()));
        out += comp.data;
        put32(static_cast<std::uint32_t>(ctrl.data.size()));
        out += ctrl.data;
        return out;
    }

    bool loadState(const std::string& blob) override
    {
        std::lock_guard lock(mutex_);
        if (blob.size() < 12 || blob.compare(0, 4, "FSV3") != 0)
            return false;
        std::size_t p = 4;
        auto get32 = [&](std::uint32_t& v) {
            if (p + 4 > blob.size())
                return false;
            v = 0;
            for (int i = 0; i < 4; ++i)
                v |= static_cast<std::uint32_t>(static_cast<unsigned char>(blob[p + static_cast<std::size_t>(i)])) << (8 * i);
            p += 4;
            return true;
        };
        std::uint32_t n = 0;
        if (!get32(n) || p + n > blob.size())
            return false;
        MemoryStream comp;
        comp.data = blob.substr(p, n);
        p += n;
        if (component_->setState(&comp) != kResultOk)
            return false;
        if (controller_) {
            comp.pos = 0;
            if (!comp.data.empty())
                controller_->setComponentState(&comp);
            std::uint32_t m = 0;
            if (separate_ && get32(m) && m > 0 && p + m <= blob.size()) {
                MemoryStream ctrl;
                ctrl.data = blob.substr(p, m);
                controller_->setState(&ctrl);
            }
            for (std::size_t i = 0; i < paramIndex_.size(); ++i)
                paramCache_[i] = -1.0;
        }
        return true;
    }

    /// From the plugin's own editor (later) through IComponentHandler: forward to the processor.
    void queueEdit(ParamID id, ParamValue v)
    {
        std::lock_guard lock(editMutex_);
        if (edits_.size() < 256)
            edits_.push_back({id, v});
    }

private:
    void cacheParam(ParamID id, double v) noexcept
    {
        auto it = paramIndex_.find(id);  // read-only after construction: safe from the audio thread
        if (it != paramIndex_.end())
            paramCache_[it->second].store(v);
    }

    void drainEdits() noexcept
    {
        std::unique_lock lock(editMutex_, std::try_to_lock);
        if (!lock.owns_lock())
            return;
        int32 idx = 0;
        for (const auto& [id, v] : edits_)
            if (auto* q = inParams_.addParameterData(id, idx))
                q->addPoint(0, v, idx);
        edits_.clear();  // capacity kept: no allocation
    }

    void deactivateLocked()
    {
        if (!active_)
            return;
        processor_->setProcessing(false);
        component_->setActive(false);
        active_ = false;
    }

    PluginInfo info_;
    IComponent* component_;
    IEditController* controller_;
    bool separate_;
    IAudioProcessor* processor_ = nullptr;
    IConnectionPoint* cpComponent_ = nullptr;
    IConnectionPoint* cpController_ = nullptr;
    ComponentHandler handler_;

    std::vector<AudioBusBuffers> inBuses_, outBuses_;
    std::vector<std::vector<std::vector<float>>> inStore_, outStore_;
    std::vector<std::vector<float*>> inPtrs_, outPtrs_;
    EventList events_;
    ParamChanges inParams_, outParams_;
    std::unordered_map<ParamID, std::size_t> paramIndex_;
    std::unique_ptr<std::atomic<double>[]> paramCache_;
    std::mutex editMutex_;
    std::vector<std::pair<ParamID, ParamValue>> edits_;

    std::mutex mutex_;
    double sampleRate_ = 48000.0;
    std::uint64_t steadyTime_ = 0;
    bool active_ = false;
};

tresult PLUGIN_API ComponentHandler::performEdit(ParamID id, ParamValue v)
{
    if (owner)
        owner->queueEdit(id, v);
    return kResultOk;
}

} // namespace

std::vector<PluginInfo> scanVst3BundleByLoading(const std::string& bundle, std::string& error)
{
    std::vector<PluginInfo> out;
    auto* m = openModule(bundle, error);
    if (!m)
        return out;
    for (auto& c : listClasses(m, bundle))
        out.push_back(std::move(c.info));
    if (out.empty() && error.empty())
        error = "the bundle contains no audio processor classes";
    return out;
}

std::unique_ptr<PluginInstance> loadVst3Plugin(const std::string& id, const std::string& bundle, std::string& error)
{
    auto* m = openModule(bundle, error);
    if (!m)
        return nullptr;
    TUID cid{};
    if (!cidFromString(id, cid)) {
        error = "bad VST3 class id: " + id;
        return nullptr;
    }
    PluginInfo info;
    bool found = false;
    for (auto& c : listClasses(m, bundle))
        if (std::memcmp(c.cid, cid, sizeof(TUID)) == 0) {
            info = c.info;
            found = true;
        }
    if (!found) {
        error = "plugin id not found in " + bundle;
        return nullptr;
    }

    IComponent* component = nullptr;
    if (m->factory->createInstance(cid, IComponent::iid, reinterpret_cast<void**>(&component)) != kResultOk || !component) {
        error = "createInstance(IComponent) failed";
        return nullptr;
    }
    if (component->initialize(&hostApp()) != kResultOk) {
        component->release();
        error = "component initialize failed";
        return nullptr;
    }
    IEditController* controller = nullptr;
    bool separate = false;
    if (component->queryInterface(IEditController::iid, reinterpret_cast<void**>(&controller)) != kResultOk || !controller) {
        controller = nullptr;
        TUID ccid{};
        if (component->getControllerClassId(ccid) == kResultOk &&
            m->factory->createInstance(ccid, IEditController::iid, reinterpret_cast<void**>(&controller)) == kResultOk &&
            controller) {
            if (controller->initialize(&hostApp()) != kResultOk) {
                controller->release();
                controller = nullptr;
            } else {
                separate = true;
            }
        }
    }
    return std::make_unique<Vst3Instance>(std::move(info), component, controller, separate);
}

} // namespace freestudio::plugins
