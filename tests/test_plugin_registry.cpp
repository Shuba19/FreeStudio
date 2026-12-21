// Plugin management without running any plugin code: records, registry, cache, VST3 metadata,
// presets and pack requirements.
#include "freestudio/plugins/PackPlugins.hpp"
#include "freestudio/plugins/PluginRegistry.hpp"
#include "freestudio/plugins/Vst3Scan.hpp"
#include "check.hpp"

#include <cstdio>
#include <filesystem>
#include <unistd.h>

using namespace freestudio::plugins;

static PluginInfo make(PluginFormat f, std::string id, std::string name, PluginKind kind, std::string path)
{
    PluginInfo p;
    p.format = f;
    p.id = std::move(id);
    p.name = std::move(name);
    p.vendor = "Vendor";
    p.kind = kind;
    p.path = std::move(path);
    return p;
}

int main()
{
    // Records survive tabs, newlines and backslashes in names.
    {
        auto p = make(PluginFormat::Clap, "com.x.verb", "Tab\there\nnew \\ line", PluginKind::Effect, "/a b/c.clap");
        p.audioInputs = 2;
        p.audioOutputs = 2;
        auto back = deserialize(serialize(p));
        CHECK(back.has_value());
        CHECK(back->name == p.name);
        CHECK(back->path == p.path);
        CHECK(back->kind == PluginKind::Effect);
        CHECK(back->audioInputs == 2);
        CHECK(p.key() == "clap:com.x.verb");
        auto k = parseKey("lv2:http://example.org/amp");
        CHECK(k && k->first == PluginFormat::Lv2 && k->second == "http://example.org/amp");
        CHECK(!parseKey("nope:x"));
        CHECK(!deserialize("garbage"));
    }

    // Windows plugins bridged by yabridge: tagged, searchable, round-trip through the cache.
    {
        auto p = make(PluginFormat::Vst3, "0123456789ABCDEF0123456789ABCDEF", "Serum", PluginKind::Instrument,
                      "/home/u/.vst3/yabridge/Serum.vst3");
        CHECK(isYabridgePath(p.path));
        CHECK(!isYabridgePath("/usr/lib/vst3/Kars.vst3"));
        p.bridge = "yabridge";
        auto back = deserialize(serialize(p));
        CHECK(back && back->bridge == "yabridge");
        // A cache line written before the bridge field existed still loads.
        auto old = serialize(make(PluginFormat::Clap, "a.b", "Old", PluginKind::Effect, "/x.clap"));
        old = old.substr(0, old.rfind('\t'));
        auto oldBack = deserialize(old);
        CHECK(oldBack && oldBack->bridge.empty());
        PluginRegistry r;
        r.replaceForPath(PluginFormat::Vst3, p.path, {p}, 1);
        CHECK(r.search(BrowserQuery{"windows", {}, {}, false, false}).size() == 1);
    }

    PluginRegistry reg;
    reg.replaceForPath(PluginFormat::Clap, "/p/synths.clap",
                       {make(PluginFormat::Clap, "com.x.bass", "Bass Monster", PluginKind::Instrument, "/p/synths.clap"),
                        make(PluginFormat::Clap, "com.x.lead", "acid Lead", PluginKind::Instrument, "/p/synths.clap")},
                       111);
    reg.replaceForPath(PluginFormat::Lv2, "/usr/lib/lv2/verb.lv2",
                       {make(PluginFormat::Lv2, "urn:verb", "Room Reverb", PluginKind::Effect, "/usr/lib/lv2/verb.lv2")}, 0);
    reg.recordFailure({PluginFormat::Clap, "/p/broken.clap", "crashed (signal 11, SIGSEGV)"}, 222);

    // Search: words match name/vendor/category, case-insensitive; sorted by name, favorites first.
    {
        auto all = reg.search({});
        CHECK(all.size() == 3);
        CHECK(all[0]->name == "acid Lead");
        CHECK(reg.search(BrowserQuery{"bass", {}, {}, false, false}).size() == 1);
        CHECK(reg.search(BrowserQuery{"vendor reverb", {}, {}, false, false}).size() == 1);
        BrowserQuery q;
        q.kind = PluginKind::Instrument;
        CHECK(reg.search(q).size() == 2);
        q = {};
        q.format = PluginFormat::Lv2;
        CHECK(reg.search(q).size() == 1);

        reg.setFavorite("lv2:urn:verb", true);
        CHECK(reg.search({})[0]->name == "Room Reverb");
        reg.setBlocked("clap:com.x.bass", true);
        CHECK(reg.search({}).size() == 2);
        q = {};
        q.includeBlocked = true;
        CHECK(reg.search(q).size() == 3);
    }

    // Duplicate ids: the first path scanned wins.
    reg.replaceForPath(PluginFormat::Clap, "/usr/lib/clap/synths.clap",
                       {make(PluginFormat::Clap, "com.x.bass", "Bass Monster (system)", PluginKind::Instrument,
                             "/usr/lib/clap/synths.clap")},
                       5);
    CHECK(reg.find("clap:com.x.bass")->path == "/p/synths.clap");

    // Rescanning a path replaces its plugins and clears an old failure.
    reg.replaceForPath(PluginFormat::Clap, "/p/broken.clap",
                       {make(PluginFormat::Clap, "com.x.fixed", "Fixed", PluginKind::Effect, "/p/broken.clap")}, 333);
    CHECK(reg.failures().empty());
    CHECK(reg.stampFor(PluginFormat::Clap, "/p/broken.clap") == 333);
    reg.recordFailure({PluginFormat::Clap, "/p/broken.clap", "timed out"}, 444);
    CHECK(reg.find("clap:com.x.fixed") == nullptr);
    CHECK(reg.failures().size() == 1);

    // Files that disappeared are dropped.
    reg.removeMissing(PluginFormat::Clap, {"/p/synths.clap"});
    CHECK(reg.find("clap:com.x.bass") != nullptr);
    CHECK(reg.failures().empty());
    CHECK(!reg.stampFor(PluginFormat::Clap, "/usr/lib/clap/synths.clap"));

    // Cache and prefs round trip.
    {
        const auto dir = std::filesystem::temp_directory_path() / ("bl-reg-" + std::to_string(getpid()));
        const auto cache = (dir / "cache.tsv").string();
        const auto prefs = (dir / "prefs.tsv").string();
        reg.recordFailure({PluginFormat::Vst3, "/v/old.vst3", "no moduleinfo.json"}, 9);
        CHECK(reg.saveCache(cache));
        CHECK(reg.savePrefs(prefs));
        PluginRegistry r2;
        CHECK(r2.loadCache(cache));
        CHECK(r2.loadPrefs(prefs));
        CHECK(r2.plugins().size() == reg.plugins().size());
        CHECK(r2.failures().size() == 1);
        CHECK(r2.stampFor(PluginFormat::Clap, "/p/synths.clap") == 111);
        CHECK(r2.isFavorite("lv2:urn:verb"));
        CHECK(r2.isBlocked("clap:com.x.bass"));
        std::filesystem::remove_all(dir);
    }

    // VST3 discovery from moduleinfo.json (trailing commas and comments as found in the wild).
    {
        const char* json = R"({
          "Name": "Demo", "Version": "1.0.0",
          "Factory Info": { "Vendor": "Demo Audio", "URL": "", "E-Mail": "", "Flags": { "Unicode": true, }, },
          // comment
          "Classes": [
            { "CID": "0123456789ABCDEF0123456789ABCDEF", "Category": "Audio Module Class",
              "Name": "Demo Synth", "Version": "1.0.0", "Sub Categories": ["Instrument", "Synth"], },
            { "CID": "FFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFF", "Category": "Component Controller Class", "Name": "Demo Synth Ctrl" },
            { "CID": "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA", "Category": "Audio Module Class",
              "Name": "Demo \"Delay\"", "Vendor": "Other", "Sub Categories": ["Fx", "Delay"] },
          ],
        })";
        std::string err;
        auto list = parseVst3ModuleInfo(json, "/v/Demo.vst3", err);
        CHECK(err.empty());
        CHECK(list.size() == 2);
        CHECK(list[0].kind == PluginKind::Instrument);
        CHECK(list[0].vendor == "Demo Audio");
        CHECK(list[1].name == "Demo \"Delay\"");
        CHECK(list[1].vendor == "Other");
        CHECK(list[1].kind == PluginKind::Effect);
        CHECK(list[1].key() == "vst3:AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA");
        CHECK(parseVst3ModuleInfo("{ nope", "/x", err).empty() && !err.empty());
    }

    // Presets and base64.
    {
        for (const std::string& s : std::vector<std::string>{"", "a", "ab", "abc", "abcd", std::string("\0\xff\x10", 3)})
            CHECK(base64Decode(base64Encode(s)) == s);
        CHECK(!base64Decode("abc"));
        PluginPreset p{"clap:com.x.lead", "acid Lead", "Squelch\tlead", std::string("\x01\x02\0state", 8)};
        auto back = readPreset(writePreset(p));
        CHECK(back.has_value());
        CHECK(back->state == p.state);
        CHECK(back->name == p.name);
        CHECK(!readPreset("freestudio-preset\t1\nplugin\tbad\nstate\t\n"));

        auto m = presetManifest(p, "squelch.fspreset");
        CHECK(m.type == freestudio::packages::PackType::Preset);
        CHECK(m.plugins.size() == 1 && m.plugins[0].format == "clap" && m.plugins[0].id == "com.x.lead");
    }

    // Pack requirements for the import dialog.
    {
        freestudio::packages::PackManifest m;
        m.plugins = {{"clap", "com.x.lead", false}, {"lv2", "urn:missing", true}};
        auto st = checkRequirements(m, reg);
        CHECK(st.size() == 2);
        CHECK(st[0].installed != nullptr);
        CHECK(st[1].installed == nullptr);
        CHECK(canImport(st));  // the missing one is optional
        m.plugins.push_back({"clap", "com.x.bass", false});  // installed but blocked
        st = checkRequirements(m, reg);
        CHECK(st[2].blocked);
        CHECK(!canImport(st));
        m.plugins = {{"vst3", "0123", false}};
        CHECK(!canImport(checkRequirements(m, reg)));
    }
    TEST_MAIN_END();
}
