// The sequencer node, project file and offline render behind the main window.
#include "check.hpp"
#include "freestudio/io/WavWriter.hpp"
#include "freestudio/studio/ProjectFile.hpp"
#include "freestudio/studio/Render.hpp"
#include "freestudio/studio/StudioNode.hpp"
#include "freestudio/studio/Templates.hpp"

#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <new>

using namespace freestudio;
using namespace freestudio::studio;

// Counts allocations while the "audio thread" runs, to hold process() to the real-time rule.
static bool g_trap = false;
static int g_allocs = 0;
void* operator new(std::size_t n)
{
    if (g_trap)
        ++g_allocs;
    if (void* p = std::malloc(n ? n : 1))
        return p;
    throw std::bad_alloc{};
}
void operator delete(void* p) noexcept
{
    if (g_trap && p)
        ++g_allocs;
    std::free(p);
}
void operator delete(void* p, std::size_t) noexcept { operator delete(p); }

namespace {

constexpr double kRate = 48000.0;
constexpr std::uint32_t kBlock = 128;

struct Rig {
    StudioNode node;
    SampleBank bank;
    std::vector<float> l, r;
    Rig() { node.prepare(kRate, kBlock); }
    void run(std::size_t frames)
    {
        const auto at = l.size();
        l.resize(at + frames);
        r.resize(at + frames);
        for (std::size_t pos = at; pos < l.size(); pos += kBlock) {
            const auto n = static_cast<std::uint32_t>(std::min<std::size_t>(kBlock, l.size() - pos));
            engine::ProcessContext ctx{kRate, n};
            g_trap = true;
            node.process(ctx, std::span(l.data() + pos, n), std::span(r.data() + pos, n));
            g_trap = false;
        }
    }
    /// First sample at or after `from` that is louder than the threshold.
    [[nodiscard]] std::size_t onset(std::size_t from, float threshold = 0.02f) const
    {
        for (std::size_t i = from; i < l.size(); ++i)
            if (std::abs(l[i]) > threshold)
                return i;
        return l.size();
    }
    [[nodiscard]] float peak(std::size_t from, std::size_t to) const
    {
        float p = 0;
        for (std::size_t i = from; i < std::min(to, l.size()); ++i)
            p = std::max(p, std::abs(l[i]));
        return p;
    }
};

bool near(std::size_t a, double b, double tolerance) { return std::abs(static_cast<double>(a) - b) <= tolerance; }

core::Project oneChannel(const char* sound)
{
    auto p = blankProject();
    p.tempoBpm = 120.0;   // a step is exactly 6000 frames
    p.channels.push_back(samplerChannel(sound, 0, 1));
    return p;
}

void patternPlaysOnTheGrid()
{
    Rig t;
    auto p = oneChannel("builtin:rim");
    p.patterns[0].toggleStep(p.channels[0].id, 4);
    t.node.publish(p, {false, p.patterns[0].id}, t.bank);
    t.run(9600);
    CHECK(t.peak(0, 9600) == 0.0f);   // stopped = silent
    t.l.clear(), t.r.clear();
    t.node.play();
    t.run(96000 * 2);   // two bars
    CHECK(near(t.onset(0), 24000, 30));
    CHECK(t.peak(40000, 119000) < 0.02f);
    CHECK(near(t.onset(100000), 96000 + 24000, 30));   // the loop point does not drift
    CHECK(t.node.playing());
    t.node.stop();
    t.run(kBlock);
    CHECK(!t.node.playing());
    CHECK(t.node.position() == 0.0);
}

void swingDelaysOffSteps()
{
    Rig t;
    auto p = oneChannel("builtin:rim");
    p.swing = 66.0;
    p.patterns[0].toggleStep(p.channels[0].id, 1);
    p.patterns[0].toggleStep(p.channels[0].id, 8);
    t.node.publish(p, {false, p.patterns[0].id}, t.bank);
    t.node.play();
    t.run(96000);
    CHECK(near(t.onset(0), 12000 * 0.66, 30));
    CHECK(near(t.onset(30000), 48000, 30));   // on-beat steps stay put
}

void songModeFollowsThePlaylist()
{
    Rig t;
    auto p = oneChannel("builtin:rim");
    p.patterns[0].toggleStep(p.channels[0].id, 0);
    const auto id = p.patterns[0].id;
    p.playlist.push_back({id, 0, core::kBarTicks, 2 * core::kBarTicks, {}, 0});   // bars 2 and 3
    t.node.publish(p, {true, id, false}, t.bank);
    t.node.play();
    t.run(96000 * 4);
    CHECK(near(t.onset(0), 96000, 30));
    CHECK(near(t.onset(110000), 192000, 30));   // the clip repeats its pattern
    CHECK(t.onset(210000) == t.l.size());
    CHECK(!t.node.playing());                   // no loop: stops at the end

    p.tracks[0].muted = true;
    t.node.publish(p, {true, id, false}, t.bank);
    t.l.clear(), t.r.clear();
    t.node.play();
    t.run(96000 * 2);
    CHECK(t.onset(0) == t.l.size());
}

void hatsChokeAndMixerControls()
{
    auto p = oneChannel("builtin:openhat");
    p.channels.push_back(samplerChannel("builtin:rim", 0, 1));
    auto& pat = p.patterns[0];
    pat.toggleStep(p.channels[0].id, 0);
    pat.toggleStep(p.channels[1].id, 1);
    const auto energyAfter = [&](int group) {
        Rig t;
        p.channels[0].chokeGroup = p.channels[1].chokeGroup = group;
        t.node.publish(p, {false, pat.id}, t.bank);
        t.node.play();
        t.run(12000);
        return t.peak(10500, 12000);   // the rim is over by now, an open hat is not
    };
    CHECK(energyAfter(0) > 0.02f);
    CHECK(energyAfter(1) < 0.005f);

    const auto level = [&](auto change) {
        Rig t;
        auto q = p;
        change(q);
        t.node.publish(q, {false, pat.id}, t.bank);
        t.run(kBlock);
        t.node.play();
        t.run(4000);
        return t.peak(0, 5000);
    };
    const float normal = level([](auto&) {});
    CHECK(normal > 0.1f);
    CHECK(level([](auto& q) { q.mixer[1].muted = true; }) == 0.0f);
    CHECK(level([](auto& q) { q.mixer[5].solo = true; }) == 0.0f);
    CHECK(level([](auto& q) { q.mixer[1].solo = true; }) == normal);
    CHECK(level([](auto& q) { q.channels[0].muted = q.channels[1].muted = true; }) == 0.0f);
    const float half = level([](auto& q) { q.mixer[1].volume = 0.8f * std::pow(10.0f, -6.02f / 60.0f); });
    CHECK(std::abs(half / normal - 0.5f) < 0.02f);
}

void slidesGlide()
{
    auto p = blankProject();
    p.tempoBpm = 120.0;
    core::Channel c;
    c.id = "bass";
    c.deviceUri = "freestudio:808";
    c.oneShot = false;
    c.tone = 0.0f;
    c.insert = 1;
    p.channels.push_back(c);
    const auto crossings = [&](bool slide) {
        Rig t;
        p.patterns[0].lanes = {{"bass", {{0, 4 * core::kStepTicks, 36, 1.0f, false}, {4 * core::kStepTicks, 4 * core::kStepTicks, 48, 1.0f, slide}}}};
        t.node.publish(p, {false, p.patterns[0].id}, t.bank);
        t.node.play();
        t.run(48000);
        int n = 0;
        for (std::size_t i = 36001; i < 44000; ++i)   // well after the slide started
            n += t.l[i - 1] < 0 && t.l[i] >= 0;
        return n;
    };
    const double expected = 130.81 * 8000 / kRate;   // both end on C3
    CHECK(std::abs(crossings(true) - expected) <= 2);
    CHECK(std::abs(crossings(false) - expected) <= 2);
}

void padsAndKeyboardPlay()
{
    Rig t;
    auto p = starterKit();
    t.node.publish(p, {false, p.patterns[0].id}, t.bank);
    t.node.padPress(0, 1.0f);
    t.run(4800);
    CHECK(t.peak(0, 4800) > 0.1f);
    CHECK((t.node.padStatus().active & 1) != 0);
    CHECK(t.node.hits(0) == 1);
    const auto live = t.node.popLiveNote();
    CHECK(live && live->on && live->channel == 0 && !live->playing);
    t.node.padRelease(0);
    t.run(kBlock);
    CHECK(t.node.padStatus().active == 0);

    // Note repeat runs with the transport stopped.
    t.node.setNoteRepeat(true);
    t.node.padPress(3, 0.8f);
    t.run(static_cast<std::size_t>(kRate));
    CHECK(t.node.hits(3) >= 8);
    t.node.padRelease(3);
    t.node.setNoteRepeat(false);

    // A controller sends note 36 = pad 1, a key above the pads plays the selected channel.
    t.node.setKeyboardChannel(7);
    t.node.pushMidi(midi::MidiMessage::noteOn(9, 36, 100));
    t.node.pushMidi(midi::MidiMessage::noteOn(0, 72, 100));
    t.run(kBlock * 4);
    CHECK(t.node.hits(0) == 2);
    CHECK(t.node.hits(7) == 1);
}

void editingWhilePlayingIsSafe()
{
    Rig t;
    auto p = demoBeat();
    PlayOptions o{true, p.patterns[0].id};
    t.node.syncRigs(p);
    t.node.publish(p, o, t.bank);
    t.node.play();
    for (int i = 0; i < 300; ++i) {
        p.mixer[1].volume = 0.5f + 0.001f * static_cast<float>(i);
        p.patterns[0].toggleStep(p.channels[0].id, i % 16);
        if (i % 50 == 25)
            p.channels.erase(p.channels.begin() + 2);
        t.node.publish(p, o, t.bank);
        t.run(kBlock * 5);
    }
    CHECK(t.peak(0, t.l.size()) > 0.2f);
    CHECK(t.peak(0, t.l.size()) <= 1.0f);
    CHECK(g_allocs == 0);
    for (float x : t.l)
        if (!std::isfinite(x)) {
            CHECK(false);
            break;
        }
}

void liveInputGoesThroughAnInsert()
{
    Rig t;
    auto p = core::Project{};
    p.mixer = blankProject().mixer;
    for (auto& m : p.mixer) {
        m.rig.clear();
        m.plugins.clear();
        m.reverbSend = m.delaySend = 0;
    }
    PlayOptions o;
    t.node.syncRigs(p);
    CHECK(t.node.publish(p, o, t.bank));
    std::vector<float> in(kBlock), l(kBlock), r(kBlock);
    const auto level = [&](int insert) {
        t.node.liveInsert.store(insert);
        float peak = 0;
        for (int b = 0; b < 100; ++b) {
            for (std::size_t i = 0; i < in.size(); ++i)
                in[i] = 0.2f * std::sin(static_cast<float>(i) * 0.049087f * 2);
            std::fill(l.begin(), l.end(), 0.0f);
            std::fill(r.begin(), r.end(), 0.0f);
            engine::ProcessContext ctx{kRate, kBlock};
            ctx.inputLeft = in;
            g_trap = true;
            t.node.process(ctx, l, r);
            g_trap = false;
            if (b > 50)
                for (const float x : r)   // a mono guitar must reach both sides
                    peak = std::max(peak, std::abs(x));
        }
        return peak;
    };
    CHECK(level(-1) < 1e-4f);   // off unless asked for
    const float dry = level(3);
    CHECK(dry > 0.05f);
    CHECK(t.node.liveInput.takeInputPeak() > 0.19f);
    p.mixer[3].muted = true;
    CHECK(t.node.publish(p, o, t.bank));
    CHECK(level(3) < 1e-4f);    // it obeys its mixer channel
    CHECK(level(4) > 0.05f);
    CHECK(g_allocs == 0);
}

void deckFollowsTheHand()
{
    Deck d;
    d.prepare(kRate);
    SampleBank bank;
    d.load(bank.get("builtin:crackle"));
    std::vector<float> l(kBlock), r(kBlock);
    const auto run = [&](int blocks) {
        for (int i = 0; i < blocks; ++i)
            d.process({}, {}, l.data(), r.data(), kBlock);
    };
    run(50);
    CHECK(d.seconds() == 0.0);
    d.setMotor(true);
    run(375 * 2);   // 2 s
    CHECK(std::abs(d.speed() - 1.0) < 0.001);
    CHECK(std::abs(d.seconds() - 1.91) < 0.03);
    const double at = d.seconds();
    d.hold(at - 0.5);
    run(100);
    CHECK(std::abs(d.seconds() - (at - 0.5)) < 0.001);
    d.setMotor(false);
    d.letGo();
    run(400);
    CHECK(std::abs(d.speed()) < 0.001);
}

void projectRoundTrip()
{
    const auto p = demoBeat();
    std::string error;
    const auto q = projectFromJson(projectToJson(p), &error);
    CHECK(q.has_value());
    if (q) {
        CHECK(projectToJson(*q) == projectToJson(p));
        CHECK(q->patterns[2].lanes[0].notes == p.patterns[2].lanes[0].notes || q->patterns[2].lanes[0].notes.size() == 8);
    }
    CHECK(!projectFromJson("{\"format\":\"other\"}"));
    CHECK(!projectFromJson("{"));
    CHECK(!projectFromJson("{\"format\":\"freestudio-project\",\"version\":99}"));
    const auto odd = projectFromJson(R"({"format":"freestudio-project","version":1,"tempo":1e9,"channels":[{"insert":99,"volume":7}],
        "patterns":[{"length":-5,"lanes":[{"channel":"x","notes":[[1],[0,0,900,5]]}]}]})");
    CHECK(odd && odd->tempoBpm == 400.0 && odd->channels[0].insert == 11 && odd->patterns[0].lanes[0].notes.size() == 1);

    // Saving gathers samples; two different files with one name both survive.
    namespace fs = std::filesystem;
    const auto dir = fs::temp_directory_path() / ("fs-test-" + core::newId());
    fs::create_directories(dir / "a");
    fs::create_directories(dir / "b");
    io::writeWavStereoFloat((dir / "a/hit.wav").string(), {0.1f, 0.2f}, {0.1f, 0.2f}, 48000);
    io::writeWavStereoFloat((dir / "b/hit.wav").string(), {0.3f, 0.4f}, {0.3f, 0.4f}, 48000);
    auto s = blankProject();
    s.channels = {samplerChannel((dir / "a/hit.wav").string(), 0, 1), samplerChannel((dir / "b/hit.wav").string(), 0, 1)};
    CHECK(saveProject(s, dir / "Beat.fsproj", &error));
    CHECK(saveProject(s, dir / "Beat.fsproj", &error));   // saving again must not pile up copies
    fs::rename(dir / "Beat.fsproj", dir / "Moved.fsproj");
    const auto back = loadProject(dir / "Moved.fsproj", &error);
    CHECK(back.has_value());
    if (back) {
        SampleBank bank;
        const auto a = bank.get(back->channels[0].sample), b = bank.get(back->channels[1].sample);
        CHECK(a && b && a->left[0] == 0.1f && b->left[0] == 0.3f);
    }
    int copies = 0;
    for ([[maybe_unused]] const auto& f : fs::directory_iterator(dir / "Moved.fsproj/samples"))
        ++copies;
    CHECK(copies == 2);
    fs::remove_all(dir);
}

void demoRenders()
{
    SampleBank bank;
    plugins::PluginRegistry registry;
    const auto p = demoBeat();
    const auto out = renderProject(p, {true, {}}, bank, registry);
    CHECK(out.warnings.empty());
    CHECK(near(out.left.size(), (16 * 4 * 60.0 / 142.0 + 3.0) * kRate, 2));
    double sum = 0;
    float peak = 0;
    for (float x : out.left) {
        sum += static_cast<double>(x) * static_cast<double>(x);
        peak = std::max(peak, std::abs(x));
    }
    const double rms = 10 * std::log10(sum / static_cast<double>(out.left.size()));
    std::printf("demo: peak %.2f, rms %.1f dBFS\n", static_cast<double>(peak), rms);
    CHECK(rms > -26 && rms < -9);
    if (const char* path = std::getenv("FREESTUDIO_TEST_WAV"))
        io::writeWavStereoFloat(path, out.left, out.right, 48000);
}

} // namespace

int main()
{
    patternPlaysOnTheGrid();
    swingDelaysOffSteps();
    songModeFollowsThePlaylist();
    hatsChokeAndMixerControls();
    slidesGlide();
    padsAndKeyboardPlay();
    editingWhilePlayingIsSafe();
    liveInputGoesThroughAnInsert();
    deckFollowsTheHand();
    projectRoundTrip();
    demoRenders();
    CHECK(g_allocs == 0);
    TEST_MAIN_END();
}
