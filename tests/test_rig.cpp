#include "freestudio/engine/AudioGraph.hpp"
#include "freestudio/io/AudioBackend.hpp"
#include "freestudio/rig/Catalog.hpp"
#include "freestudio/rig/ChainPreset.hpp"
#include "freestudio/rig/DemoGuitar.hpp"
#include "freestudio/rig/MiniJson.hpp"
#include "freestudio/rig/Pedalboard.hpp"
#include "freestudio/rig/Presets.hpp"
#include "check.hpp"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <numbers>
#include <set>
#include <sstream>
#include <string>
#include <vector>

using namespace freestudio;
using namespace freestudio::rig;

namespace {

constexpr double kSr = 48000.0;
constexpr std::uint32_t kBlock = 256;

std::vector<float> sine(double hz, float amp, std::size_t n)
{
    std::vector<float> v(n);
    for (std::size_t i = 0; i < n; ++i)
        v[i] = amp * static_cast<float>(std::sin(2.0 * std::numbers::pi * hz * static_cast<double>(i) / kSr));
    return v;
}

/// Runs buffers through a device or board in blocks, in place.
template <typename F>
void runBlocks(std::vector<float>& l, std::vector<float>& r, F&& fn)
{
    for (std::size_t pos = 0; pos < l.size(); pos += kBlock) {
        const auto n = std::min<std::size_t>(kBlock, l.size() - pos);
        fn(std::span<float>(l.data() + pos, n), std::span<float>(r.data() + pos, n));
    }
}

float rms(const std::vector<float>& v, std::size_t from = 0)
{
    double s = 0;
    for (std::size_t i = from; i < v.size(); ++i) s += double(v[i]) * v[i];
    return static_cast<float>(std::sqrt(s / double(v.size() - from)));
}

float peak(const std::vector<float>& v)
{
    float p = 0;
    for (float x : v) p = std::max(p, std::abs(x));
    return p;
}

bool allFinite(const std::vector<float>& v)
{
    return std::all_of(v.begin(), v.end(), [](float x) { return std::isfinite(x); });
}

/// Goertzel magnitude of one frequency.
double tone(const std::vector<float>& v, double hz, std::size_t from)
{
    const double w = 2.0 * std::numbers::pi * hz / kSr, c = 2.0 * std::cos(w);
    double s1 = 0, s2 = 0;
    for (std::size_t i = from; i < v.size(); ++i) {
        const double s = v[i] + c * s1 - s2;
        s2 = s1;
        s1 = s;
    }
    return std::sqrt(s1 * s1 + s2 * s2 - c * s1 * s2) / double(v.size() - from);
}

// A test device that multiplies by its "factor" and counts live instances.
int g_liveTestDevices = 0;
constexpr std::array kTestParams{ParamInfo{"factor", "Factor", 0.0f, 10.0f, 2.0f, ""}};
constexpr DeviceInfo kTestInfo{"rig.test.gain", "Test Gain", DeviceKind::Pedal, "test", "", "", kTestParams};
class TestGain final : public Device {
public:
    explicit TestGain(float f = 2.0f) : Device(kTestInfo) { ++g_liveTestDevices; setParam(std::size_t{0}, f); }
    ~TestGain() override { --g_liveTestDevices; }
    void prepare(double, std::uint32_t) override {}
    void process(std::span<float> l, std::span<float> r) noexcept override
    {
        for (auto& x : l) x *= p(0);
        for (auto& x : r) x *= p(0);
    }
};

std::string readFile(const std::string& path)
{
    std::ifstream in(path);
    std::stringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

} // namespace

int main()
{
    // --- Catalog ---------------------------------------------------------------------------
    {
        int pedals = 0, amps = 0, cabs = 0;
        std::set<std::string_view> ids;
        for (const auto* info : catalog()) {
            CHECK(ids.insert(info->id).second);
            CHECK(info->id.starts_with("rig."));
            CHECK(!info->inspiredBy.empty());
            CHECK(info->params.size() <= Device::kMaxParams);
            for (const auto& p : info->params) {
                CHECK(p.min < p.max);
                CHECK(p.defaultValue >= p.min && p.defaultValue <= p.max);
            }
            pedals += info->kind == DeviceKind::Pedal;
            amps += info->kind == DeviceKind::AmpHead;
            cabs += info->kind == DeviceKind::Cabinet;
            CHECK(createDevice(info->id) != nullptr);
        }
        CHECK(pedals == 12);
        CHECK(amps == 5);
        CHECK(cabs == 2);
        CHECK(createDevice("rig.pedal.does-not-exist") == nullptr);
    }

    // --- Parameters clamp, and toggles snap --------------------------------------------------
    {
        auto d = createDevice("rig.pedal.clean-lift");
        CHECK(d->setParam("boost", 99.0f));
        CHECK(d->param("boost").value() == 20.0f);
        d->setParam("bright", 0.7f);
        CHECK(d->param("bright").value() == 1.0f);
        CHECK(!d->setParam("nope", 1.0f));
        d->setParam(std::size_t{0}, std::nanf(""));
        CHECK(d->param("boost").value() == 20.0f);
    }

    // --- Every device: stable, finite, silent in silence, sane level on a sine --------------
    for (const auto* info : catalog()) {
        auto d = createDevice(info->id);
        d->setParam("hiss", 0.0f); // tape hiss is meant to be heard in silence
        d->prepare(kSr, kBlock);
        std::vector<float> zl(static_cast<std::size_t>(kSr / 2), 0.0f), zr = zl;
        runBlocks(zl, zr, [&](auto l, auto r) { d->process(l, r); });
        CHECK(allFinite(zl) && peak(zl) < 1e-4f);
        if (peak(zl) >= 1e-4f) std::fprintf(stderr, "  not silent: %s\n", info->id.data());

        d->reset();
        auto l = sine(220.0, 0.25f, static_cast<std::size_t>(kSr));
        auto r = l;
        runBlocks(l, r, [&](auto a, auto b) { d->process(a, b); });
        const float outDb = 20.0f * std::log10(std::max(rms(l, 4800), 1e-9f));
        std::printf("  %-28s out %6.1f dBFS rms, peak %.2f\n", info->id.data(), outDb, peak(l));
        CHECK(allFinite(l) && allFinite(r));
        CHECK(peak(l) < 4.0f);
        CHECK(outDb > -40.0f);                  // passes signal
        const bool stereoFx = info->category == "chorus" || info->category == "phaser" || info->category == "reverb" ||
                              info->category == "lo-fi tape";
        CHECK(stereoFx || l == r);              // mono in gives identical stereo out, except stereo effects
    }

    // --- Overdrive adds harmonics; amps at higher gain add more ------------------------------
    {
        auto d = createDevice("rig.pedal.verdant-drive");
        d->prepare(kSr, kBlock);
        auto harm = [&](float drive) {
            d->setParam("drive", drive);
            d->reset();
            auto l = sine(440.0, 0.3f, 24000), r = l;
            runBlocks(l, r, [&](auto a, auto b) { d->process(a, b); });
            return tone(l, 1320.0, 4800) / tone(l, 440.0, 4800);
        };
        CHECK(harm(10.0f) > harm(0.0f) * 2.0);

        auto amp = createDevice("rig.amp.obsidian-ht");
        amp->prepare(kSr, kBlock);
        auto ampHarm = [&](float gain) {
            amp->setParam("gain", gain);
            amp->reset();
            auto l = sine(220.0, 0.1f, 24000), r = l;
            runBlocks(l, r, [&](auto a, auto b) { amp->process(a, b); });
            double h = 0;
            for (int k = 2; k <= 9; ++k) h += std::pow(tone(l, 220.0 * k, 4800), 2.0);
            return std::sqrt(h) / tone(l, 220.0, 4800); // total harmonic distortion, 2nd to 9th
        };
        CHECK(ampHarm(9.0f) > ampHarm(0.0f));
    }

    // --- Fifth Dub: wow bends the pitch, failure drops the level out --------------------------
    {
        auto run = [&](float wow, float failure, std::size_t n) {
            auto d = createDevice("rig.pedal.fifth-dub");
            d->setParam("wow", wow);
            d->setParam("flutter", 0.0f);
            d->setParam("hiss", 0.0f);
            d->setParam("failure", failure);
            d->prepare(kSr, kBlock);
            auto l = sine(1000.0, 0.2f, n), r = l;
            runBlocks(l, r, [&](auto a, auto b) { d->process(a, b); });
            return l;
        };
        auto periodSpread = [](const std::vector<float>& v) {
            std::vector<double> periods;
            double last = -1;
            for (std::size_t i = 9600; i + 1 < v.size(); ++i)
                if (v[i] <= 0.0f && v[i + 1] > 0.0f) {
                    const double t = double(i) + v[i] / double(v[i] - v[i + 1]);
                    if (last >= 0) periods.push_back(t - last);
                    last = t;
                }
            double mn = 1e9, mx = 0;
            for (double p : periods) { mn = std::min(mn, p); mx = std::max(mx, p); }
            return mx - mn;
        };
        CHECK(periodSpread(run(10.0f, 0.0f, 96000)) > 4.0 * periodSpread(run(0.0f, 0.0f, 96000)) + 0.01);

        auto windowRange = [](const std::vector<float>& v) {
            float lo = 1e9f, hi = 0.0f;
            for (std::size_t w = 9600; w + 480 <= v.size(); w += 480) {
                double e = 0;
                for (std::size_t i = w; i < w + 480; ++i) e += double(v[i]) * v[i];
                const auto rmsW = static_cast<float>(std::sqrt(e / 480));
                lo = std::min(lo, rmsW);
                hi = std::max(hi, rmsW);
            }
            return lo / hi;
        };
        CHECK(windowRange(run(0.0f, 10.0f, 144000)) < 0.6f);  // at least one clear dropout in 3 s
        CHECK(windowRange(run(0.0f, 0.0f, 144000)) > 0.9f);   // and none without Failure
    }

    // --- Pedalboard: empty board is unity, chain is serial and ordered ----------------------
    {
        Pedalboard board;
        board.prepare(kSr, kBlock);
        auto l = sine(1000.0, 0.5f, 4800), r = l;
        const auto ref = l;
        runBlocks(l, r, [&](auto a, auto b) { board.process(a, b); });
        CHECK(l == ref);

        board.insert(std::make_unique<TestGain>(2.0f));
        board.insert(std::make_unique<TestGain>(3.0f));
        std::vector<float> one(kBlock, 1.0f), one2 = one;
        board.process(one, one2);
        CHECK(std::abs(one[100] - 6.0f) < 1e-5f);

        board.move(1, 0);
        CHECK(board.at(0).param("factor").value() == 3.0f);
        board.remove(0);
        CHECK(board.size() == 1);
        std::fill(one.begin(), one.end(), 1.0f);
        board.process(one, one2);
        CHECK(std::abs(one[0] - 2.0f) < 1e-5f);
    }

    // --- Removed devices are freed only after the audio thread lets go -----------------------
    {
        g_liveTestDevices = 0;
        Pedalboard board;
        board.prepare(kSr, kBlock);
        board.insert(std::make_unique<TestGain>());
        std::vector<float> l(kBlock, 0.1f), r = l;
        board.process(l, r);          // audio thread now holds snapshot 1 (with the device)
        board.remove(0);              // publishes snapshot 2 (without it)
        board.collectGarbage();
        CHECK(g_liveTestDevices == 1); // still referenced by the live snapshot
        board.process(l, r);          // audio thread swaps to snapshot 2, retires 1
        board.collectGarbage();
        CHECK(g_liveTestDevices == 0);
    }

    // --- Many edits with no audio running do not overflow, and the last state wins -----------
    {
        Pedalboard board;
        board.prepare(kSr, kBlock);
        for (int i = 0; i < 200; ++i) {
            board.insert(std::make_unique<TestGain>(1.0f));
            if (board.size() > 3) board.remove(0);
        }
        board.at(0).setParam(std::size_t{0}, 5.0f);
        std::vector<float> l(kBlock, 1.0f), r = l;
        board.process(l, r);
        board.collectGarbage();
        board.process(l, r);
        std::fill(l.begin(), l.end(), 1.0f);
        board.process(l, r);
        CHECK(std::abs(l[0] - 5.0f) < 1e-5f); // 5 * 1 * 1
    }

    // --- Bypass is click-free and fully transparent once faded --------------------------------
    {
        Pedalboard board;
        board.prepare(kSr, kBlock);
        board.insert(createDevice("rig.pedal.crimson-grit"));
        auto l = sine(110.0, 0.2f, 48000), r = l;
        const auto dry = l;
        std::size_t pos = 0;
        float maxStep = 0.0f;
        runBlocks(l, r, [&](auto a, auto b) {
            if (pos == 24064) board.at(0).setBypassed(true);
            board.process(a, b);
            pos += a.size();
        });
        for (std::size_t i = 24064 + 1; i < 24064 + 2000; ++i) maxStep = std::max(maxStep, std::abs(l[i] - l[i - 1]));
        CHECK(maxStep < 0.15f);
        CHECK(std::equal(l.begin() + 30000, l.end(), dry.begin() + 30000));
    }

    // --- Presets round-trip through JSON ------------------------------------------------------
    {
        Pedalboard board;
        board.prepare(kSr, kBlock);
        board.insert(createDevice("rig.pedal.verdant-drive"));
        board.insert(createDevice("rig.amp.union-crunch"));
        board.insert(createDevice("rig.cab.closed-412"));
        board.at(0).setParam("drive", 3.5f);
        board.at(0).setBypassed(true);
        board.setOutputGainDb(-3.0f);
        const auto json = toJson(capture(board, "Desert \"crunch\""));
        std::string err;
        auto back = fromJson(json, &err);
        CHECK(back.has_value());
        if (!back) std::fprintf(stderr, "%s\n%s\n", err.c_str(), json.c_str());
        CHECK(back->name == "Desert \"crunch\"");
        CHECK(back->chain.size() == 3);

        Pedalboard other;
        other.prepare(kSr, kBlock);
        CHECK(apply(*back, other).empty());
        CHECK(other.size() == 3);
        CHECK(other.at(0).param("drive").value() == 3.5f);
        CHECK(other.at(0).bypassed());
        CHECK(other.outputGainDb() == -3.0f);

        auto future = fromJson(R"({"format":"freestudio-rig","formatVersion":1,"chain":[
            {"device":"rig.pedal.from-the-future"},{"device":"rig.cab.open-112","params":{"mic":2,"wobble":1}}]})");
        CHECK(future.has_value());
        CHECK(apply(*future, other).size() == 2);
        CHECK(other.size() == 1);
        CHECK(!fromJson("{\"format\":\"something-else\",\"formatVersion\":1,\"chain\":[]}"));
        CHECK(!fromJson("{not json"));
    }

    // --- Factory presets all load cleanly ------------------------------------------------------
    for (const auto& bp : builtinPresets()) {
        std::string err;
        auto p = fromJson(bp.json, &err);
        CHECK(p.has_value());
        if (!p) { std::fprintf(stderr, "  preset %s: %s\n", bp.slug.data(), err.c_str()); continue; }
        Pedalboard board;
        const auto warnings = apply(*p, board);
        CHECK(warnings.empty());
        for (const auto& w : warnings) std::fprintf(stderr, "  preset %s: %s\n", bp.slug.data(), w.c_str());
    }

    // --- Graph integration: demo guitar through a full rig renders sound ---------------------
    {
        Pedalboard board;
        for (auto id : {"rig.pedal.hush-gate", "rig.pedal.verdant-drive", "rig.amp.obsidian-ht", "rig.cab.closed-412",
                        "rig.pedal.ember-echo"})
            board.insert(createDevice(id));
        engine::AudioGraph g;
        g.addNode(std::make_unique<PedalboardNode>(std::make_unique<DemoGuitarNode>(), board));
        g.send({engine::EngineCommand::Type::Play, 0.0f});
        io::OfflineBackend b(kSr, kBlock, 48000);
        b.start(g);
        CHECK(allFinite(b.left()));
        CHECK(rms(b.left()) > 0.01f);
        CHECK(peak(b.left()) < 2.0f);
        CHECK(board.takeOutputPeak() > 0.0f);
    }

    // --- Artwork: every device has an SVG and a layout covering all its controls -------------
    {
        const std::string root = FREESTUDIO_RIG_ART_DIR;
        for (const auto* info : catalog()) {
            const auto base = root + "/" + info->artworkPath().substr(4); // strip "rig/"
            const auto svg = readFile(base);
            CHECK(svg.find("<svg") != std::string::npos);
            if (svg.empty()) std::fprintf(stderr, "  missing artwork: %s\n", base.c_str());
            const auto layoutText = readFile(root + "/" + info->layoutPath().substr(4));
            auto layout = json::parse(layoutText);
            CHECK(layout.has_value());
            if (!layout) continue;
            CHECK(layout->get("device") && layout->get("device")->string() == info->id);
            std::set<std::string> controls;
            if (auto* cs = layout->get("controls"); cs && cs->array())
                for (const auto& c : *cs->array())
                    if (auto* p = c.get("param"); p && p->string()) controls.insert(std::string(*p->string()));
            for (const auto& p : info->params) {
                CHECK(controls.count(std::string(p.id)) == 1);
                if (!controls.count(std::string(p.id)))
                    std::fprintf(stderr, "  %s layout lacks control %s\n", info->id.data(), p.id.data());
            }
        }
    }

    TEST_MAIN_END();
}
