// End to end: the scan helper and the sandbox host with real .clap files, including plugins
// that crash or hang. Uses LV2 too when the swh "amp" plugin is installed.
#include "freestudio/plugins/PluginNode.hpp"
#include "freestudio/plugins/PluginScanner.hpp"
#include "freestudio/plugins/SandboxedPlugin.hpp"
#include "check.hpp"

#include <chrono>
#include <cmath>
#include <filesystem>
#include <thread>

using namespace freestudio::plugins;
namespace fs = std::filesystem;

static const std::string kDir = BL_CLAP_DIR;

struct Block {
    std::vector<float> in[2], out[2];
    const float* inPtr[2];
    float* outPtr[2];
    explicit Block(std::uint32_t n, float value = 0.5f)
    {
        for (int c = 0; c < 2; ++c) {
            in[c].assign(n, value);
            out[c].assign(n, 0.0f);
            inPtr[c] = in[c].data();
            outPtr[c] = out[c].data();
        }
    }
    ProcessBlock block(std::uint32_t frames)
    {
        ProcessBlock b;
        b.frames = frames;
        b.inputs = inPtr;
        b.outputs = outPtr;
        return b;
    }
};

static SandboxOptions opts(int blockMs = 1000, int hangMs = 2000)
{
    SandboxOptions o;
    o.helperPath = BL_HOST_EXE;
    o.blockTimeoutMs = blockMs;
    o.hangTimeoutMs = hangMs;
    return o;
}

static bool waitFor(const SandboxedPlugin& p, SandboxState s, int ms)
{
    for (int i = 0; i < ms / 10; ++i) {
        if (p.state() == s)
            return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    return p.state() == s;
}

int main()
{
    // ---- scanning: good plugin found, crashing and hanging ones recorded, DAW survives ----
    {
        PluginRegistry reg;
        ScanOptions o;
        o.helperPath = BL_HOST_EXE;
        o.timeoutMs = 1500;
        o.formats = {PluginFormat::Clap};
        o.clapPaths = {kDir};
        auto r = scanPlugins(reg, o);
        CHECK(r.scanned == 6);
        CHECK(r.failed == 2);
        CHECK(reg.find("clap:org.freestudio.test.gain") != nullptr);
        CHECK(reg.find("clap:org.freestudio.test.crash-process") != nullptr);  // only crashes when processing
        CHECK(reg.find("clap:org.freestudio.test.crash-init") == nullptr);
        bool sawCrash = false, sawHang = false;
        for (const auto& f : reg.failures()) {
            sawCrash |= f.path.find("crash_in_init") != std::string::npos && f.reason.find("SIGSEGV") != std::string::npos;
            sawHang |= f.path.find("hang_in_init") != std::string::npos && f.reason.find("timed out") != std::string::npos;
        }
        CHECK(sawCrash);
        CHECK(sawHang);
        const auto* g = reg.find("clap:org.freestudio.test.gain");
        CHECK(g && g->kind == PluginKind::Effect && g->name == "Test Gain");

        // Second scan: nothing changed, nothing rescanned (failures are not retried either).
        auto r2 = scanPlugins(reg, o);
        CHECK(r2.scanned == 0);
        CHECK(r2.unchanged == 6);
        o.force = true;
        CHECK(scanPlugins(reg, o).scanned == 6);
    }

    // ---- a working plugin: audio, parameters, state, through the engine node ----
    {
        SandboxedPlugin p(opts());
        std::string err;
        CHECK(p.load(PluginFormat::Clap, "org.freestudio.test.gain", kDir + "/bl_gain.clap", err));
        CHECK(p.activate(48000, 256, err));
        CHECK(p.state() == SandboxState::Running);
        auto params = p.parameters(err);
        CHECK(params.size() == 1 && params[0].name == "Gain" && params[0].maxValue == 2.0);

        Block b(256);
        p.process(b.block(256));
        CHECK(std::fabs(b.out[0][10] - 0.5f) < 1e-6f);

        CHECK(p.setParameter(0, 0.5));
        p.process(b.block(256));
        CHECK(std::fabs(b.out[1][100] - 0.25f) < 1e-6f);
        CHECK(p.parameterValue(0) == 0.5);

        auto state = p.saveState();
        CHECK(state && state->size() == sizeof(double));
        p.setParameter(0, 2.0);
        p.process(b.block(64));
        CHECK(std::fabs(b.out[0][0] - 1.0f) < 1e-6f);
        CHECK(p.loadState(*state, err));
        p.process(b.block(64));
        CHECK(std::fabs(b.out[0][0] - 0.25f) < 1e-6f);

        // Through the engine adapter: sine source -> gain plugin -> graph output.
        freestudio::engine::AudioGraph graph;
        graph.addNode(std::make_unique<PluginChainNode>(std::make_unique<freestudio::engine::SineNode>(440.0, 0.4f),
                                                        std::vector<SandboxedPlugin*>{&p}));
        graph.prepare(48000, 256);
        graph.send({freestudio::engine::EngineCommand::Type::Play, 0.0f});
        std::vector<float> l(256), r(256);
        float peak = 0;
        for (int i = 0; i < 20; ++i) {
            graph.process(l, r);
            for (float v : l)
                peak = std::max(peak, std::fabs(v));
        }
        CHECK(std::fabs(peak - 0.2f) < 0.005f);  // sine 0.4 * restored gain 0.5
    }

    // ---- a plugin that crashes mid-session: dry signal, Crashed badge, restart restores state ----
    {
        SandboxedPlugin p(opts());
        std::string err;
        CHECK(p.load(PluginFormat::Clap, "org.freestudio.test.crash-process", kDir + "/bl_crash_in_process.clap", err));
        CHECK(p.activate(48000, 256, err));
        p.setParameter(0, 0.5);
        Block b(128);
        for (int i = 0; i < 3; ++i)
            p.process(b.block(128));
        const auto saved = p.saveState();
        CHECK(saved.has_value());
        for (int i = 0; i < 4; ++i)
            p.process(b.block(128));  // the 5th block crashes the host
        CHECK(waitFor(p, SandboxState::Crashed, 2000));
        CHECK(p.failureReason().find("SIGSEGV") != std::string::npos);
        p.process(b.block(128));
        CHECK(b.out[0][0] == 0.5f);  // effect fallback is the dry signal
        CHECK(p.saveState() == saved);  // last known state is still there for the project file

        const int oldPid = p.hostPid();
        CHECK(p.restart(err));
        CHECK(p.state() == SandboxState::Running);
        CHECK(p.hostPid() != oldPid);
        p.process(b.block(128));
        CHECK(std::fabs(b.out[0][0] - 0.25f) < 1e-6f);  // state restored: gain 0.5
    }

    // ---- a plugin that hangs: blocks are skipped, then it is killed and marked Hung ----
    {
        SandboxedPlugin p(opts(5, 200));
        std::string err;
        CHECK(p.load(PluginFormat::Clap, "org.freestudio.test.hang-process", kDir + "/bl_hang_in_process.clap", err));
        CHECK(p.activate(48000, 256, err));
        Block b(128);
        const auto t0 = std::chrono::steady_clock::now();
        for (int i = 0; i < 200 && p.state() == SandboxState::Running; ++i)
            p.process(b.block(128));
        CHECK(waitFor(p, SandboxState::Hung, 2000));
        // Each process() call waited at most ~5 ms, so the "audio thread" never stalled.
        const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
        CHECK(ms < 2000);
        CHECK(p.failureReason().find("stopped responding") != std::string::npos);
        p.process(b.block(128));
        CHECK(b.out[1][5] == 0.5f);
    }

    // ---- loading errors come back as errors, not crashes ----
    {
        SandboxedPlugin p(opts());
        std::string err;
        CHECK(!p.load(PluginFormat::Clap, "org.nope", kDir + "/bl_gain.clap", err));
        CHECK(err.find("not found") != std::string::npos);
        CHECK(!p.load(PluginFormat::Vst3, "0123", "/nowhere.vst3", err));
        CHECK(err.find("yabridge") != std::string::npos);  // no Linux binary: point Windows users at yabridge
    }

    // ---- VST3: load-based scan of a bundle without moduleinfo.json, audio, parameters, state ----
    {
        PluginRegistry reg;
        ScanOptions o;
        o.helperPath = BL_HOST_EXE;
        o.formats = {PluginFormat::Vst3};
        o.vst3Paths = {BL_VST3_DIR};
        auto r = scanPlugins(reg, o);
        CHECK(r.scanned == 1 && r.failed == 0);
        const PluginInfo* info = nullptr;
        for (const auto& p : reg.plugins())
            if (p.name == "Test VST3 Gain")
                info = &p;
        CHECK(info != nullptr);
        if (info) {
            CHECK(info->kind == PluginKind::Effect);
            CHECK(info->vendor == "FreeStudio Tests");
            CHECK(info->id.size() == 32);

            SandboxedPlugin p(opts());
            std::string err;
            CHECK(p.load(PluginFormat::Vst3, info->id, info->path, err));
            CHECK(p.activate(48000, 256, err));
            auto params = p.parameters(err);
            CHECK(params.size() == 1 && params[0].name == "Gain" && params[0].defaultValue == 0.5);
            Block b(256);
            p.process(b.block(256));
            CHECK(std::fabs(b.out[0][3] - 0.5f) < 1e-6f);  // default 0.5 -> gain 1.0
            p.setParameter(0, 0.25);                         // -> gain 0.5
            p.process(b.block(256));
            CHECK(std::fabs(b.out[1][9] - 0.25f) < 1e-6f);
            CHECK(p.parameterValue(0) == 0.25);
            auto st = p.saveState();
            CHECK(st && st->rfind("FSV3", 0) == 0);
            p.setParameter(0, 1.0);
            p.process(b.block(256));
            CHECK(std::fabs(b.out[0][0] - 1.0f) < 1e-6f);
            CHECK(p.loadState(*st, err));
            p.process(b.block(256));
            CHECK(std::fabs(b.out[0][0] - 0.25f) < 1e-6f);
        }
    }

    // ---- live playing: MIDI into a sandboxed instrument, then an effect chain ----
    {
        SandboxedPlugin synth(opts()), gain(opts());
        std::string err;
        CHECK(synth.load(PluginFormat::Clap, "org.freestudio.test.synth", kDir + "/bl_synth.clap", err));
        CHECK(synth.info() && synth.info()->kind == PluginKind::Instrument);
        CHECK(gain.load(PluginFormat::Clap, "org.freestudio.test.gain", kDir + "/bl_gain.clap", err));
        CHECK(synth.activate(48000, 128, err) && gain.activate(48000, 128, err));
        gain.setParameter(0, 0.5);

        LivePluginNode live(&synth, {&gain});
        live.prepare(48000, 128);
        std::vector<float> l(128), r(128);
        freestudio::engine::ProcessContext ctx;
        ctx.sampleRate = 48000;
        ctx.frames = 128;
        auto run = [&] {
            std::fill(l.begin(), l.end(), 0.0f);
            std::fill(r.begin(), r.end(), 0.0f);
            live.process(ctx, l, r);
        };
        run();
        CHECK(l[64] == 0.0f);
        CHECK(live.queueMidi(0x90, 60, 127));  // note on, full velocity
        run();
        CHECK(std::fabs(l[127] - 0.25f) < 1e-5f);  // 0.5 * velocity 1 * gain 0.5
        CHECK(std::fabs(r[127] - 0.25f) < 1e-5f);
        live.queueMidi(0x80, 60, 0);
        run();
        CHECK(l[127] == 0.0f);

        // A note that arrives mid-block lands mid-block (one buffer of constant latency).
        run();
        live.queueMidi(0x90, 62, 127, monotonicNowNs());
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
        run();
        CHECK(l[0] == 0.0f || l[127] > 0.2f);
        CHECK(l[127] > 0.2f);

        // Stuck notes: allNotesOff() releases what is down.
        live.allNotesOff();
        run();
        run();
        CHECK(l[127] == 0.0f);
        CHECK(live.droppedMidi() == 0);
    }

    // ---- live playing: audio input (guitar, mic) through an effect chain ----
    {
        SandboxedPlugin gain(opts());
        std::string err;
        CHECK(gain.load(PluginFormat::Clap, "org.freestudio.test.gain", kDir + "/bl_gain.clap", err));
        CHECK(gain.activate(48000, 64, err));
        gain.setParameter(0, 2.0);
        LivePluginNode live(nullptr, {&gain});
        live.prepare(48000, 64);
        std::vector<float> in(64, 0.1f), l(64, 0.0f), r(64, 0.0f);
        freestudio::engine::ProcessContext ctx;
        ctx.sampleRate = 48000;
        ctx.frames = 64;
        ctx.inputLeft = in;  // mono input: both sides
        live.process(ctx, l, r);
        CHECK(std::fabs(l[10] - 0.2f) < 1e-6f && std::fabs(r[10] - 0.2f) < 1e-6f);
    }

    // ---- a real VST3 instrument with a separate controller (DPF's Kars), if installed ----
    if (fs::exists("/usr/lib/vst3/Kars.vst3")) {
        PluginRegistry reg;
        ScanOptions o;
        o.helperPath = BL_HOST_EXE;
        o.formats = {PluginFormat::Vst3};
        o.vst3Paths = {"/usr/lib/vst3/Kars.vst3"};
        scanPlugins(reg, o);
        const PluginInfo* kars = reg.plugins().empty() ? nullptr : &reg.plugins()[0];
        CHECK(kars && kars->kind == PluginKind::Instrument);
        if (kars) {
            SandboxedPlugin p(opts());
            std::string err;
            CHECK(p.load(PluginFormat::Vst3, kars->id, kars->path, err));
            CHECK(p.activate(48000, 256, err));
            LivePluginNode live(&p, {});
            live.prepare(48000, 256);
            std::vector<float> l(256), r(256);
            freestudio::engine::ProcessContext ctx;
            ctx.sampleRate = 48000;
            ctx.frames = 256;
            live.queueMidi(0x90, 57, 110);
            float peak = 0;
            for (int i = 0; i < 40; ++i) {
                std::fill(l.begin(), l.end(), 0.0f);
                std::fill(r.begin(), r.end(), 0.0f);
                live.process(ctx, l, r);
                for (float v : l)
                    peak = std::max(peak, std::fabs(v));
            }
            CHECK(peak > 0.01f);
            CHECK(p.saveState().has_value());
            std::printf("VST3 instrument Kars tested, peak %.3f\n", static_cast<double>(peak));
        }
    } else {
        std::printf("dpf-plugins-vst3 not installed, real VST3 instrument test skipped\n");
    }

    // ---- LV2, if the swh amp plugin is installed (apt install swh-lv2) ----
#ifdef BL_HAVE_LV2
    const bool haveAmp = fs::exists("/usr/lib/lv2/amp-swh.lv2");
#else
    const bool haveAmp = false;
#endif
    if (haveAmp) {
        SandboxedPlugin p(opts());
        std::string err;
        CHECK(p.load(PluginFormat::Lv2, "http://plugin.org.uk/swh-plugins/amp", "", err));
        CHECK(p.activate(48000, 256, err));
        p.setParameter(0, -6.0);  // port 0: gain in dB
        Block b(256);
        p.process(b.block(256));
        CHECK(std::fabs(b.out[0][200] - 0.5f * std::pow(10.0f, -6.0f / 20.0f)) < 1e-3f);
        auto st = p.saveState();
        CHECK(st && st->find("-6") != std::string::npos);
        std::printf("LV2 amp tested\n");
    } else {
        std::printf("LV2 hosting not built or swh-lv2 not installed, LV2 sandbox test skipped\n");
    }
    TEST_MAIN_END();
}
