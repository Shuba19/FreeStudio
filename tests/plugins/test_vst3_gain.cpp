// Minimal VST3 effect for the tests, written against the interface headers only:
// stereo gain with one parameter (normalized 0..1, gain = 2 x value) and state.
// One object is component, processor and controller at once ("single component"),
// which hosts must support; a separate controller is exercised by the DPF plugins
// when they are installed.
#include "pluginterfaces/base/ibstream.h"
#include "pluginterfaces/base/ipluginbase.h"
#include "pluginterfaces/vst/ivstaudioprocessor.h"
#include "pluginterfaces/vst/ivstcomponent.h"
#include "pluginterfaces/vst/ivsteditcontroller.h"
#include "pluginterfaces/vst/ivstparameterchanges.h"

#include <atomic>
#include <cstring>

using namespace Steinberg;
using namespace Steinberg::Vst;

namespace {

// 32 hex digits: "FS" "test" "gain" ...
const TUID kCid = INLINE_UID(0x46535445, 0x53544741, 0x494E3030, 0x30303031);

void toU16(const char* in, char16* out, int max)
{
    int i = 0;
    for (; in[i] && i + 1 < max; ++i)
        out[i] = static_cast<char16>(in[i]);
    out[i] = 0;
}

class Gain final : public IComponent, public IAudioProcessor, public IEditController {
public:
    tresult PLUGIN_API queryInterface(const TUID iid, void** obj) override
    {
        if (FUnknownPrivate::iidEqual(iid, IComponent::iid) || FUnknownPrivate::iidEqual(iid, IPluginBase::iid) ||
            FUnknownPrivate::iidEqual(iid, FUnknown::iid))
            *obj = static_cast<IComponent*>(this);
        else if (FUnknownPrivate::iidEqual(iid, IAudioProcessor::iid))
            *obj = static_cast<IAudioProcessor*>(this);
        else if (FUnknownPrivate::iidEqual(iid, IEditController::iid))
            *obj = static_cast<IEditController*>(this);
        else {
            *obj = nullptr;
            return kNoInterface;
        }
        addRef();
        return kResultOk;
    }
    uint32 PLUGIN_API addRef() override { return ++refs_; }
    uint32 PLUGIN_API release() override
    {
        const uint32 r = --refs_;
        if (r == 0)
            delete this;
        return r;
    }

    // IPluginBase (shared by component and controller)
    tresult PLUGIN_API initialize(FUnknown*) override { return kResultOk; }
    tresult PLUGIN_API terminate() override { return kResultOk; }

    // IComponent
    tresult PLUGIN_API getControllerClassId(TUID) override { return kNotImplemented; }
    tresult PLUGIN_API setIoMode(IoMode) override { return kResultOk; }
    int32 PLUGIN_API getBusCount(MediaType type, BusDirection) override { return type == kAudio ? 1 : 0; }
    tresult PLUGIN_API getBusInfo(MediaType type, BusDirection dir, int32 index, BusInfo& bus) override
    {
        if (type != kAudio || index != 0)
            return kInvalidArgument;
        bus.mediaType = kAudio;
        bus.direction = dir;
        bus.channelCount = 2;
        toU16(dir == kInput ? "In" : "Out", bus.name, 128);
        bus.busType = kMain;
        bus.flags = BusInfo::kDefaultActive;
        return kResultOk;
    }
    tresult PLUGIN_API getRoutingInfo(RoutingInfo&, RoutingInfo&) override { return kNotImplemented; }
    tresult PLUGIN_API activateBus(MediaType, BusDirection, int32, TBool) override { return kResultOk; }
    tresult PLUGIN_API setActive(TBool) override { return kResultOk; }
    tresult PLUGIN_API setState(IBStream* s) override
    {
        double v = 0;
        int32 got = 0;
        if (s->read(&v, sizeof v, &got) != kResultOk || got != sizeof v)
            return kResultFalse;
        value_ = v;
        return kResultOk;
    }
    tresult PLUGIN_API getState(IBStream* s) override
    {
        double v = value_;
        return s->write(&v, sizeof v, nullptr);
    }

    // IAudioProcessor
    tresult PLUGIN_API setBusArrangements(SpeakerArrangement*, int32, SpeakerArrangement*, int32) override { return kResultOk; }
    tresult PLUGIN_API getBusArrangement(BusDirection, int32 index, SpeakerArrangement& arr) override
    {
        if (index != 0)
            return kInvalidArgument;
        arr = SpeakerArr::kStereo;
        return kResultOk;
    }
    tresult PLUGIN_API canProcessSampleSize(int32 size) override { return size == kSample32 ? kResultOk : kResultFalse; }
    uint32 PLUGIN_API getLatencySamples() override { return 0; }
    tresult PLUGIN_API setupProcessing(ProcessSetup&) override { return kResultOk; }
    tresult PLUGIN_API setProcessing(TBool) override { return kResultOk; }
    tresult PLUGIN_API process(ProcessData& d) override
    {
        if (auto* changes = d.inputParameterChanges)
            for (int32 i = 0; i < changes->getParameterCount(); ++i) {
                auto* q = changes->getParameterData(i);
                int32 offset = 0;
                ParamValue v = 0;
                if (q && q->getParameterId() == 0 && q->getPoint(q->getPointCount() - 1, offset, v) == kResultOk)
                    value_ = v;
            }
        if (d.numInputs < 1 || d.numOutputs < 1)
            return kResultOk;
        const float g = static_cast<float>(2.0 * value_);
        for (int32 c = 0; c < 2; ++c)
            for (int32 i = 0; i < d.numSamples; ++i)
                d.outputs[0].channelBuffers32[c][i] = d.inputs[0].channelBuffers32[c][i] * g;
        return kResultOk;
    }
    uint32 PLUGIN_API getTailSamples() override { return 0; }

    // IEditController
    tresult PLUGIN_API setComponentState(IBStream* s) override { return setState(s); }
    tresult PLUGIN_API getParamStringByValue(ParamID, ParamValue, String128) override { return kResultFalse; }
    tresult PLUGIN_API getParamValueByString(ParamID, TChar*, ParamValue&) override { return kResultFalse; }
    int32 PLUGIN_API getParameterCount() override { return 1; }
    tresult PLUGIN_API getParameterInfo(int32 index, ParameterInfo& info) override
    {
        if (index != 0)
            return kInvalidArgument;
        std::memset(&info, 0, sizeof info);
        info.id = 0;
        toU16("Gain", info.title, 128);
        info.defaultNormalizedValue = 0.5;
        info.flags = ParameterInfo::kCanAutomate;
        return kResultOk;
    }
    ParamValue PLUGIN_API normalizedParamToPlain(ParamID, ParamValue v) override { return 2.0 * v; }
    ParamValue PLUGIN_API plainParamToNormalized(ParamID, ParamValue v) override { return v / 2.0; }
    ParamValue PLUGIN_API getParamNormalized(ParamID) override { return value_; }
    tresult PLUGIN_API setParamNormalized(ParamID, ParamValue v) override
    {
        value_ = v;
        return kResultOk;
    }
    tresult PLUGIN_API setComponentHandler(IComponentHandler*) override { return kResultOk; }
    IPlugView* PLUGIN_API createView(FIDString) override { return nullptr; }

private:
    std::atomic<uint32> refs_{1};
    std::atomic<double> value_{0.5};
};

class Factory final : public IPluginFactory2 {
public:
    tresult PLUGIN_API queryInterface(const TUID iid, void** obj) override
    {
        if (FUnknownPrivate::iidEqual(iid, IPluginFactory2::iid) || FUnknownPrivate::iidEqual(iid, IPluginFactory::iid) ||
            FUnknownPrivate::iidEqual(iid, FUnknown::iid)) {
            *obj = this;
            return kResultOk;
        }
        *obj = nullptr;
        return kNoInterface;
    }
    uint32 PLUGIN_API addRef() override { return 1; }
    uint32 PLUGIN_API release() override { return 1; }
    tresult PLUGIN_API getFactoryInfo(PFactoryInfo* info) override
    {
        *info = PFactoryInfo("FreeStudio Tests", "", "", PFactoryInfo::kUnicode);
        return kResultOk;
    }
    int32 PLUGIN_API countClasses() override { return 1; }
    tresult PLUGIN_API getClassInfo(int32 index, PClassInfo* info) override
    {
        if (index != 0)
            return kInvalidArgument;
        *info = PClassInfo(kCid, PClassInfo::kManyInstances, kVstAudioEffectClass, "Test VST3 Gain");
        return kResultOk;
    }
    tresult PLUGIN_API getClassInfo2(int32 index, PClassInfo2* info) override
    {
        if (index != 0)
            return kInvalidArgument;
        *info = PClassInfo2(kCid, PClassInfo::kManyInstances, kVstAudioEffectClass, "Test VST3 Gain", 0, "Fx|Tools",
                            "FreeStudio Tests", "1.0.0", kVstVersionString);
        return kResultOk;
    }
    tresult PLUGIN_API createInstance(FIDString cid, FIDString iid, void** obj) override
    {
        if (!FUnknownPrivate::iidEqual(cid, kCid)) {
            *obj = nullptr;
            return kResultFalse;
        }
        auto* g = new Gain();
        const tresult r = g->queryInterface(iid, obj);
        g->release();
        return r;
    }
};

Factory gFactory;

} // namespace

extern "C" {
SMTG_EXPORT_SYMBOL bool ModuleEntry(void*) { return true; }
SMTG_EXPORT_SYMBOL bool ModuleExit() { return true; }
SMTG_EXPORT_SYMBOL IPluginFactory* PLUGIN_API GetPluginFactory() { return &gFactory; }
}
