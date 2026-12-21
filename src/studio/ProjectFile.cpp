#include "freestudio/studio/ProjectFile.hpp"

#include "freestudio/midi/Json.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <sstream>

namespace freestudio::studio {

namespace fs = std::filesystem;
using midi::json::Value;

namespace {

std::string hexColor(std::uint32_t c)
{
    char buf[8];
    std::snprintf(buf, sizeof buf, "#%06x", c & 0xFFFFFFu);
    return buf;
}

std::uint32_t colorFrom(const Value& v, std::uint32_t fallback)
{
    const auto s = v.asString();
    if (s.size() != 7 || s[0] != '#' || s.find_first_not_of("0123456789abcdefABCDEF", 1) != std::string::npos)
        return fallback;
    return static_cast<std::uint32_t>(std::stoul(s.substr(1), nullptr, 16));
}

/// Floats come from a file anyone can edit: keep them finite and in range.
float num(const Value& v, float fallback, float lo, float hi)
{
    const double d = v.asNumber(fallback);
    return std::isfinite(d) ? static_cast<float>(std::clamp(d, static_cast<double>(lo), static_cast<double>(hi))) : fallback;
}

core::Ticks ticks(const Value& v, core::Ticks fallback = 0)
{
    constexpr double kMax = 1e12;   // far beyond any song, well inside the integer range
    const double d = v.asNumber(static_cast<double>(fallback));
    return std::isfinite(d) ? static_cast<core::Ticks>(std::clamp(d, 0.0, kMax)) : fallback;
}

/// Rounds to 5 decimals, so 0.8f reads as 0.8 in the file.
double tidy(float f) { return std::round(static_cast<double>(f) * 1e5) / 1e5; }

bool writeFile(const fs::path& path, const std::string& text)
{
    const fs::path tmp = path.string() + ".tmp";   // a crash while saving never damages the old file
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        out << text;
        out.flush();
        if (!out)
            return false;
    }
    std::error_code ec;
    fs::rename(tmp, path, ec);
    return !ec;
}

} // namespace

std::string projectToJson(const core::Project& p)
{
    Value root{Value::Object{}};
    root.set("format", core::Project::kFormat);
    root.set("version", core::Project::kFormatVersion);
    root.set("tempo", p.tempoBpm);
    root.set("swing", p.swing);
    root.set("loop", Value::Array{static_cast<double>(p.loopStart), static_cast<double>(p.loopEnd)});

    Value::Array channels;
    for (const auto& c : p.channels) {
        Value v{Value::Object{}};
        v.set("id", c.id);
        v.set("name", c.name);
        v.set("device", c.deviceUri);
        if (!c.sample.empty())
            v.set("sample", c.sample);
        if (!c.pluginState.empty())
            v.set("pluginState", c.pluginState);
        v.set("color", hexColor(c.color));
        v.set("volume", tidy(c.volume));
        v.set("pan", tidy(c.pan));
        v.set("pitch", tidy(c.pitch));
        v.set("decay", tidy(c.decay));
        v.set("tone", tidy(c.tone));
        v.set("oneShot", c.oneShot);
        v.set("muted", c.muted);
        v.set("pianoRoll", c.pianoRoll);
        v.set("choke", c.chokeGroup);
        v.set("insert", c.insert);
        channels.push_back(std::move(v));
    }
    root.set("channels", std::move(channels));

    Value::Array patterns;
    for (const auto& pat : p.patterns) {
        Value v{Value::Object{}};
        v.set("id", pat.id);
        v.set("name", pat.name);
        v.set("length", static_cast<double>(pat.length));
        Value::Array lanes;
        for (const auto& lane : pat.lanes) {
            if (lane.notes.empty())
                continue;
            Value l{Value::Object{}};
            l.set("channel", lane.channelId);
            Value::Array notes;   // [start, length, key, velocity] and a trailing 1 for slides
            for (const auto& n : lane.notes) {
                Value::Array a{static_cast<double>(n.start), static_cast<double>(n.length), static_cast<int>(n.key),
                               tidy(n.velocity)};
                if (n.slide)
                    a.emplace_back(1);
                notes.emplace_back(std::move(a));
            }
            l.set("notes", std::move(notes));
            lanes.push_back(std::move(l));
        }
        v.set("lanes", std::move(lanes));
        patterns.push_back(std::move(v));
    }
    root.set("patterns", std::move(patterns));

    Value::Array tracks;
    for (const auto& t : p.tracks) {
        Value v{Value::Object{}};
        v.set("name", t.name);
        v.set("color", hexColor(t.color));
        v.set("muted", t.muted);
        v.set("solo", t.solo);
        if (t.kind != core::TrackKind::Pattern) {
            v.set("kind", t.kind == core::TrackKind::Midi ? "midi" : "audio");
            v.set("insert", t.insert);
        }
        if (t.kind == core::TrackKind::Midi)
            v.set("channel", t.channelId);
        tracks.push_back(std::move(v));
    }
    root.set("tracks", std::move(tracks));

    Value::Array clips;
    for (const auto& c : p.playlist) {
        Value v{Value::Object{}};
        if (c.sample.empty())
            v.set("pattern", c.patternId);
        else
            v.set("sample", c.sample);
        v.set("track", c.track);
        v.set("start", static_cast<double>(c.start));
        v.set("length", static_cast<double>(c.length));
        if (c.offset != 0)
            v.set("offset", static_cast<double>(c.offset));
        if (c.fadeIn != 0)
            v.set("fadeIn", static_cast<double>(c.fadeIn));
        if (c.fadeOut != 0)
            v.set("fadeOut", static_cast<double>(c.fadeOut));
        if (c.reversed)
            v.set("reversed", true);
        clips.push_back(std::move(v));
    }
    root.set("playlist", std::move(clips));

    Value::Array mixer;
    for (const auto& m : p.mixer) {
        Value v{Value::Object{}};
        v.set("name", m.name);
        v.set("color", hexColor(m.color));
        for (const auto& info : core::stripParams())
            v.set(info.id, tidy(m.*info.field));
        v.set("muted", m.muted);
        v.set("solo", m.solo);
        if (!m.rig.empty())
            if (auto rig = midi::json::parse(m.rig))
                v.set("rig", std::move(*rig));
        Value::Array plugins;
        for (const auto& s : m.plugins) {
            Value slot{Value::Object{}};
            slot.set("id", s.id);
            slot.set("plugin", s.key);
            slot.set("name", s.name);
            slot.set("state", s.state);
            slot.set("bypassed", s.bypassed);
            plugins.push_back(std::move(slot));
        }
        if (!plugins.empty())
            v.set("plugins", std::move(plugins));
        Value::Array automation;
        for (const auto& lane : m.automation) {
            Value l{Value::Object{}};
            l.set("param", core::info(lane.param).id);
            if (!lane.enabled)
                l.set("off", true);
            Value::Array points;
            for (const auto& pt : lane.points)
                points.emplace_back(Value::Array{static_cast<double>(pt.tick), tidy(pt.value)});
            l.set("points", std::move(points));
            automation.push_back(std::move(l));
        }
        if (!automation.empty())
            v.set("automation", std::move(automation));
        mixer.push_back(std::move(v));
    }
    root.set("mixer", std::move(mixer));
    return root.dump(1);
}

std::optional<core::Project> projectFromJson(const std::string& text, std::string* error)
{
    const auto fail = [&](std::string why) {
        if (error)
            *error = std::move(why);
        return std::nullopt;
    };
    midi::json::ParseError pe;
    const auto parsed = midi::json::parse(text, &pe);
    if (!parsed)
        return fail("project.json is damaged: " + pe.message + " at byte " + std::to_string(pe.offset));
    const Value& root = *parsed;
    if (root["format"].asString() != core::Project::kFormat)
        return fail("this is not a FreeStudio project");
    if (root["version"].asInt() > core::Project::kFormatVersion)
        return fail("this project was saved by a newer version of FreeStudio");

    core::Project p;
    p.tempoBpm = std::clamp(root["tempo"].asNumber(140.0), 20.0, 400.0);
    p.swing = std::clamp(root["swing"].asNumber(50.0), 50.0, 75.0);
    if (const auto& loop = root["loop"].asArray(); loop.size() == 2) {
        p.loopStart = ticks(loop[0]);
        p.loopEnd = ticks(loop[1]);
    }
    for (const auto& v : root["channels"].asArray()) {
        core::Channel c;
        c.id = v["id"].asString();
        if (c.id.empty())
            c.id = core::newId();
        c.name = v["name"].asString("Channel");
        c.deviceUri = v["device"].asString("freestudio:sampler");
        c.sample = v["sample"].asString();
        c.pluginState = v["pluginState"].asString();
        c.color = colorFrom(v["color"], c.color);
        c.volume = num(v["volume"], 0.8f, 0, 1);
        c.pan = num(v["pan"], 0, -1, 1);
        c.pitch = num(v["pitch"], 0, -48, 48);
        c.decay = num(v["decay"], 0.5f, 0, 1);
        c.tone = num(v["tone"], 0.5f, 0, 1);
        c.oneShot = v["oneShot"].asBool(true);
        c.muted = v["muted"].asBool();
        c.pianoRoll = v["pianoRoll"].asBool();
        c.chokeGroup = std::clamp(v["choke"].asInt(), 0, 16);
        c.insert = v["insert"].asInt();   // checked once the mixer is known
        p.channels.push_back(std::move(c));
    }
    for (const auto& v : root["patterns"].asArray()) {
        core::Pattern pat;
        pat.id = v["id"].asString();
        if (pat.id.empty())
            pat.id = core::newId();
        pat.name = v["name"].asString("Pattern");
        pat.length = std::max(core::kStepTicks, ticks(v["length"], core::kBarTicks));
        for (const auto& l : v["lanes"].asArray()) {
            core::Pattern::Lane lane{l["channel"].asString(), {}};
            for (const auto& a : l["notes"].asArray()) {
                const auto& f = a.asArray();
                if (f.size() < 4)
                    continue;
                lane.notes.push_back({ticks(f[0]), std::max<core::Ticks>(1, ticks(f[1])),
                                      static_cast<std::uint8_t>(std::clamp(f[2].asInt(60), 0, 127)), num(f[3], 0.8f, 0, 1),
                                      f.size() > 4 && f[4].asInt() != 0});
            }
            pat.lanes.push_back(std::move(lane));
        }
        p.patterns.push_back(std::move(pat));
    }
    if (p.patterns.empty())
        p.patterns.push_back({core::newId(), "Pattern 1", core::kBarTicks, {}});
    for (const auto& v : root["tracks"].asArray()) {
        core::PlaylistTrack t;
        t.name = v["name"].asString("Track");
        t.color = colorFrom(v["color"], t.color);
        t.muted = v["muted"].asBool();
        t.solo = v["solo"].asBool();
        const auto kind = v["kind"].asString();
        t.kind = kind == "midi" ? core::TrackKind::Midi : kind == "audio" ? core::TrackKind::Audio : core::TrackKind::Pattern;
        if (t.kind != core::TrackKind::Pattern)
            t.insert = v["insert"].asInt(-1);
        if (t.kind == core::TrackKind::Midi)
            t.channelId = v["channel"].asString();
        p.tracks.push_back(std::move(t));
    }
    for (const auto& v : root["playlist"].asArray()) {
        core::Clip c;
        c.patternId = v["pattern"].asString();
        c.track = std::max(0, v["track"].asInt());
        c.start = ticks(v["start"]);
        c.length = ticks(v["length"]);
        c.sample = v["sample"].asString();
        c.offset = ticks(v["offset"]);
        c.fadeIn = ticks(v["fadeIn"]);
        c.fadeOut = ticks(v["fadeOut"]);
        c.reversed = v["reversed"].asBool();
        p.playlist.push_back(std::move(c));
    }
    for (const auto& v : root["mixer"].asArray()) {
        if (p.mixer.size() == static_cast<std::size_t>(core::kMaxInserts))
            break;
        core::MixerInsert m;
        m.name = v["name"].asString("Insert");
        m.color = colorFrom(v["color"], m.color);
        for (const auto& info : core::stripParams())
            m.*info.field = num(v[info.id], info.fallback, info.min, info.max);
        for (const auto& l : v["automation"].asArray()) {
            const auto param = core::stripParamFromId(l["param"].asString());
            if (!param || m.lane(*param))
                continue;
            const auto& info = core::info(*param);
            core::AutomationLane lane{*param, !l["off"].asBool(), {}};
            for (const auto& a : l["points"].asArray())
                if (const auto& f = a.asArray(); f.size() == 2)
                    lane.points.push_back({ticks(f[0]), num(f[1], info.fallback, info.min, info.max)});
            std::stable_sort(lane.points.begin(), lane.points.end(), [](const auto& x, const auto& y) { return x.tick < y.tick; });
            m.automation.push_back(std::move(lane));
        }
        m.muted = v["muted"].asBool();
        m.solo = v["solo"].asBool();
        if (v["rig"].isObject())
            m.rig = v["rig"].dump();
        for (const auto& s : v["plugins"].asArray())
            m.plugins.push_back({s["id"].asString(core::newId()), s["plugin"].asString(), s["name"].asString(),
                                 s["state"].asString(), s["bypassed"].asBool()});
        p.mixer.push_back(std::move(m));
    }
    while (p.mixer.size() < static_cast<std::size_t>(core::kFixedInserts)) {
        core::MixerInsert m;
        m.name = "Insert " + std::to_string(p.mixer.size());
        p.mixer.push_back(std::move(m));
    }
    const int strips = static_cast<int>(p.mixer.size());
    for (auto& c : p.channels)
        c.insert = std::clamp(c.insert, 0, strips - 1);
    for (auto& t : p.tracks)
        if (t.kind != core::TrackKind::Pattern)
            t.insert = t.insert >= core::kFixedInserts && t.insert < strips ? t.insert : 0;
    return p;
}

bool saveProject(core::Project& project, const fs::path& folder, std::string* error)
{
    std::error_code ec;
    const fs::path samples = folder / "samples";
    fs::create_directories(samples, ec);
    if (ec) {
        if (error)
            *error = "could not create " + folder.string() + ": " + ec.message();
        return false;
    }

    core::Project next = project, onDisk = project;   // `next` keeps absolute paths, `onDisk` relative ones
    const auto collect = [&](std::string& path, std::string& stored) {
        if (path.empty() || path.starts_with("builtin:"))
            return true;
        const fs::path source(path);
        fs::path target = samples / source.filename();
        if (!fs::equivalent(source, target, ec) || ec) {
            for (int i = 2; fs::exists(target); ++i) {   // same name, different file: number the copy
                if (fs::file_size(target, ec) == fs::file_size(source, ec)) {
                    std::ifstream a(target, std::ios::binary), b(source, std::ios::binary);
                    if (std::equal(std::istreambuf_iterator<char>(a), {}, std::istreambuf_iterator<char>(b)))
                        break;
                }
                target = samples / (source.stem().string() + " " + std::to_string(i) + source.extension().string());
            }
            if (!fs::exists(target)) {
                fs::copy_file(source, target, ec);
                if (ec) {
                    if (error)
                        *error = "could not copy " + path + ": " + ec.message();
                    return false;
                }
            }
        }
        path = target.string();
        stored = "samples/" + target.filename().string();
        return true;
    };
    for (std::size_t i = 0; i < next.channels.size(); ++i)
        if (!collect(next.channels[i].sample, onDisk.channels[i].sample))
            return false;
    for (std::size_t i = 0; i < next.playlist.size(); ++i)
        if (!collect(next.playlist[i].sample, onDisk.playlist[i].sample))
            return false;

    if (!writeFile(folder / "project.json", projectToJson(onDisk) + "\n")) {
        if (error)
            *error = "could not write " + (folder / "project.json").string();
        return false;
    }
    project = std::move(next);
    return true;
}

std::optional<core::Project> loadProject(const fs::path& folder, std::string* error)
{
    std::ifstream in(folder / "project.json", std::ios::binary);
    if (!in) {
        if (error)
            *error = "there is no project.json in " + folder.string();
        return std::nullopt;
    }
    std::ostringstream text;
    text << in.rdbuf();
    auto p = projectFromJson(text.str(), error);
    if (!p)
        return std::nullopt;
    const auto resolve = [&](std::string& path) {
        if (!path.empty() && !path.starts_with("builtin:") && fs::path(path).is_relative())
            path = (fs::absolute(folder) / path).string();
    };
    for (auto& c : p->channels)
        resolve(c.sample);
    for (auto& c : p->playlist)
        resolve(c.sample);
    return p;
}

} // namespace freestudio::studio
