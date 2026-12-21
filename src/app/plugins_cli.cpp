// `freestudio-cli plugins ...`: plugin management from the terminal, and a smoke test for the
// sandbox until the Qt plugin browser exists.
#include "plugins_cli.hpp"
#include "plugins_live.hpp"

#include "freestudio/engine/AudioGraph.hpp"
#include "freestudio/io/AudioBackend.hpp"
#include "freestudio/io/WavWriter.hpp"
#include "freestudio/plugins/PluginNode.hpp"
#include "freestudio/plugins/PluginRegistry.hpp"
#include "freestudio/plugins/PluginScanner.hpp"
#include "freestudio/plugins/SandboxedPlugin.hpp"

#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

using namespace freestudio;
using namespace freestudio::plugins;

namespace {

void usage()
{
    std::puts("usage: freestudio-cli plugins scan [--force]\n"
              "       freestudio-cli plugins list [words...] [--format lv2|clap|vst3] [--kind instrument|effect] [--favorites]\n"
              "       freestudio-cli plugins failures\n"
              "       freestudio-cli plugins favorite|unfavorite|block|unblock <format:id>\n"
              "       freestudio-cli plugins params <format:id>\n"
              "       freestudio-cli plugins render-fx <format:id> <out.wav> [seconds] [paramId=value ...]\n"
              "       freestudio-cli plugins render-inst <instrument format:id> <out.wav> [<effect format:id> ...]\n"
              "       freestudio-cli plugins play <format:id> [<effect format:id> ...] [seconds] [options]  (live; `plugins play` for help)\n"
              "       freestudio-cli plugins doctor     (Windows plugins from FL Studio: Wine and yabridge check)");
}

struct Store {
    PluginRegistry reg;
    std::string cache = PluginRegistry::defaultCachePath();
    std::string prefs = PluginRegistry::defaultPrefsPath();
    Store()
    {
        reg.loadCache(cache);
        reg.loadPrefs(prefs);
    }
};

int cmdScan(bool force)
{
    Store s;
    ScanOptions opt;
    opt.helperPath = findHostExecutable();
    opt.force = force;
    opt.progress = [](const std::string& p) { std::fprintf(stderr, "scanning %s\n", p.c_str()); };
    const auto r = scanPlugins(s.reg, opt);
    s.reg.saveCache(s.cache);
    std::printf("%d plugins, %d files scanned, %d unchanged, %d failed\n", r.plugins, r.scanned, r.unchanged, r.failed);
    for (const auto& f : s.reg.failures())
        std::printf("  failed: [%s] %s: %s\n", std::string(toString(f.format)).c_str(), f.path.c_str(), f.reason.c_str());
    return 0;
}

int cmdList(int argc, char** argv)
{
    Store s;
    BrowserQuery q;
    for (int i = 0; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--format" && i + 1 < argc)
            q.format = parseFormat(argv[++i]);
        else if (a == "--kind" && i + 1 < argc)
            q.kind = parseKind(argv[++i]);
        else if (a == "--favorites")
            q.favoritesOnly = true;
        else
            q.text += a + " ";
    }
    const auto list = s.reg.search(q);
    for (const auto* p : list)
        std::printf("%s %-40s %-24s %-11s %s%s\n", s.reg.isFavorite(p->key()) ? "*" : " ", p->name.c_str(),
                    p->vendor.c_str(), std::string(toString(p->kind)).c_str(), p->key().c_str(),
                    p->bridge.empty() ? "" : "  [Windows, yabridge]");
    std::printf("%zu plugins\n", list.size());
    return 0;
}

std::unique_ptr<SandboxedPlugin> open(const Store& s, const std::string& key, double sr, std::uint32_t block, int timeoutMs)
{
    const PluginInfo* info = s.reg.find(key);
    if (!info) {
        std::fprintf(stderr, "unknown plugin %s (run `plugins scan` first)\n", key.c_str());
        return nullptr;
    }
    SandboxOptions o;
    o.helperPath = findHostExecutable();
    o.blockTimeoutMs = timeoutMs;
    auto sp = std::make_unique<SandboxedPlugin>(o);
    std::string err;
    if (!sp->load(info->format, info->id, info->path, err) || !sp->activate(sr, block, err)) {
        std::fprintf(stderr, "could not load %s: %s\n", key.c_str(), err.c_str());
        return nullptr;
    }
    return sp;
}

int cmdParams(const std::string& key)
{
    Store s;
    auto sp = open(s, key, 48000, 256, 1000);
    if (!sp)
        return 1;
    std::string err;
    for (const auto& p : sp->parameters(err))
        std::printf("%6u  %-32s  %g .. %g (default %g)%s\n", p.id, p.name.c_str(), p.minValue, p.maxValue,
                    p.defaultValue, p.stepped ? " stepped" : "");
    return 0;
}

int cmdRenderFx(int argc, char** argv)
{
    if (argc < 2) {
        usage();
        return 1;
    }
    Store s;
    const double sr = 48000.0;
    // Offline: nothing has to keep up with a sound card, so allow slow plugins plenty of time.
    auto sp = open(s, argv[0], sr, 256, 5000);
    if (!sp)
        return 1;
    const double seconds = argc >= 3 && std::strchr(argv[2], '=') == nullptr ? std::stod(argv[2]) : 2.0;
    for (int i = 2; i < argc; ++i)
        if (const char* eq = std::strchr(argv[i], '='))
            sp->setParameter(static_cast<std::uint32_t>(std::stoul(std::string(argv[i], static_cast<std::size_t>(eq - argv[i])))), std::stod(eq + 1));

    engine::AudioGraph graph;
    graph.addNode(std::make_unique<PluginChainNode>(std::make_unique<engine::SineNode>(220.0, 0.3f),
                                                    std::vector<SandboxedPlugin*>{sp.get()}));
    graph.send({engine::EngineCommand::Type::Play, 0.0f});
    io::OfflineBackend backend(sr, 256, static_cast<std::uint64_t>(seconds * sr));
    backend.start(graph);
    if (sp->state() != SandboxState::Running)
        std::fprintf(stderr, "warning: plugin %s during render: %s\n", std::string(toString(sp->state())).c_str(),
                     sp->failureReason().c_str());
    if (!io::writeWavStereoFloat(argv[1], backend.left(), backend.right(), static_cast<int>(sr))) {
        std::fprintf(stderr, "could not write %s\n", argv[1]);
        return 1;
    }
    std::printf("rendered %.1f s through %s to %s\n", seconds, argv[0], argv[1]);
    return 0;
}

int cmdPref(const std::string& what, const std::string& key)
{
    Store s;
    if (what == "favorite" || what == "unfavorite")
        s.reg.setFavorite(key, what == "favorite");
    else
        s.reg.setBlocked(key, what == "block");
    return s.reg.savePrefs(s.prefs) ? 0 : 1;
}

} // namespace

int runPluginsCommand(int argc, char** argv)
{
    if (argc < 1) {
        usage();
        return 1;
    }
    const std::string sub = argv[0];
    if (sub == "scan")
        return cmdScan(argc > 1 && std::string(argv[1]) == "--force");
    if (sub == "list")
        return cmdList(argc - 1, argv + 1);
    if (sub == "failures") {
        Store s;
        for (const auto& f : s.reg.failures())
            std::printf("[%s] %s: %s\n", std::string(toString(f.format)).c_str(), f.path.c_str(), f.reason.c_str());
        return 0;
    }
    if ((sub == "favorite" || sub == "unfavorite" || sub == "block" || sub == "unblock") && argc == 2)
        return cmdPref(sub, argv[1]);
    if (sub == "params" && argc == 2)
        return cmdParams(argv[1]);
    if (sub == "play")
        return pluginsPlay(argc - 1, argv + 1);
    if (sub == "render-inst")
        return pluginsRenderInst(argc - 1, argv + 1);
    if (sub == "doctor")
        return pluginsDoctor();
    if (sub == "render-fx")
        return cmdRenderFx(argc - 1, argv + 1);
    usage();
    return 1;
}
