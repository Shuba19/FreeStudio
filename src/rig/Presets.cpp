#include "freestudio/rig/Presets.hpp"

#include <array>

namespace freestudio::rig {

namespace {
constexpr std::array kPresets{
    BuiltinPreset{"glass-clean", R"({"format":"freestudio-rig","formatVersion":1,"name":"Glass Clean","outputGainDb":1,"chain":[
        {"device":"rig.pedal.velvet-squeeze","params":{"sustain":4,"level":5,"blend":60}},
        {"device":"rig.pedal.tidepool-chorus","params":{"rate":0.7,"depth":5,"mix":45}},
        {"device":"rig.amp.bluebird-clean","params":{"gain":4,"bass":5,"middle":4,"treble":6.5,"bright":1}},
        {"device":"rig.cab.open-112","params":{"mic":3}},
        {"device":"rig.pedal.glasshouse-verb","params":{"decay":6,"mix":28}}]})"},
    BuiltinPreset{"chime-jangle", R"({"format":"freestudio-rig","formatVersion":1,"name":"Chime Jangle","chain":[
        {"device":"rig.pedal.clean-lift","params":{"boost":6,"bright":0}},
        {"device":"rig.amp.crown-chime","params":{"gain":5,"bass":4,"middle":6,"treble":6.5,"presence":5}},
        {"device":"rig.cab.open-112","params":{"mic":4}},
        {"device":"rig.pedal.ember-echo","params":{"time":320,"feedback":3,"mix":22}}]})"},
    BuiltinPreset{"desert-crunch", R"({"format":"freestudio-rig","formatVersion":1,"name":"Desert Crunch","chain":[
        {"device":"rig.pedal.verdant-drive","params":{"drive":2.5,"tone":6,"level":7}},
        {"device":"rig.amp.union-crunch","params":{"gain":6.5,"bass":5,"middle":7,"treble":6,"presence":6}},
        {"device":"rig.cab.closed-412","params":{"mic":3,"thump":5}}]})"},
    BuiltinPreset{"modern-metal", R"({"format":"freestudio-rig","formatVersion":1,"name":"Modern Metal","chain":[
        {"device":"rig.pedal.hush-gate","params":{"threshold":-52,"release":60}},
        {"device":"rig.pedal.verdant-drive","params":{"drive":0,"tone":7,"level":8}},
        {"device":"rig.amp.obsidian-ht","params":{"gain":7.5,"bass":6,"middle":4.5,"treble":6,"presence":6,"character":3}},
        {"device":"rig.cab.closed-412","params":{"mic":2,"thump":6}}]})"},
    BuiltinPreset{"forge-chug", R"({"format":"freestudio-rig","formatVersion":1,"name":"Forge Chug","chain":[
        {"device":"rig.pedal.hush-gate","params":{"threshold":-50,"release":50}},
        {"device":"rig.amp.iron-forge","params":{"gain":8,"bass":6,"middle":3.5,"treble":6.5,"presence":6}},
        {"device":"rig.cab.closed-412","params":{"mic":3,"thump":7}}]})"},
    BuiltinPreset{"fuzz-lead", R"({"format":"freestudio-rig","formatVersion":1,"name":"Fuzz Lead","chain":[
        {"device":"rig.pedal.orbit-fuzz","params":{"fuzz":8,"bias":7,"tone":6,"volume":5}},
        {"device":"rig.amp.union-crunch","params":{"gain":4,"middle":6}},
        {"device":"rig.cab.closed-412","params":{"mic":4}},
        {"device":"rig.pedal.ember-echo","params":{"time":420,"feedback":4,"mix":30}},
        {"device":"rig.pedal.glasshouse-verb","params":{"decay":5,"mix":20}}]})"},
    BuiltinPreset{"ambient-swells", R"({"format":"freestudio-rig","formatVersion":1,"name":"Ambient Swells","outputGainDb":8,"chain":[
        {"device":"rig.pedal.spin-phase","params":{"speed":0.2,"depth":6,"feedback":3}},
        {"device":"rig.amp.bluebird-clean","params":{"gain":3.5,"treble":5.5}},
        {"device":"rig.cab.open-112","params":{"mic":5}},
        {"device":"rig.pedal.pulse-trem","params":{"rate":3,"depth":4,"shape":2}},
        {"device":"rig.pedal.ember-echo","params":{"time":600,"feedback":6,"tone":4,"mix":40}},
        {"device":"rig.pedal.glasshouse-verb","params":{"decay":9,"tone":5,"predelay":40,"mix":50}}]})"},
    BuiltinPreset{"worn-cassette", R"({"format":"freestudio-rig","formatVersion":1,"name":"Worn Cassette","chain":[
        {"device":"rig.amp.bluebird-clean","params":{"gain":4,"treble":5.5}},
        {"device":"rig.cab.open-112","params":{"mic":4}},
        {"device":"rig.pedal.fifth-dub","params":{"wow":5,"flutter":4,"saturate":5,"failure":3,"hiss":4,"generation":6,"mix":100}},
        {"device":"rig.pedal.glasshouse-verb","params":{"decay":4,"mix":18}}]})"},
};
} // namespace

std::span<const BuiltinPreset> builtinPresets() { return kPresets; }

const BuiltinPreset* findBuiltinPreset(std::string_view slug) noexcept
{
    for (const auto& p : kPresets)
        if (p.slug == slug)
            return &p;
    return nullptr;
}

} // namespace freestudio::rig
