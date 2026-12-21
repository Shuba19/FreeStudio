// Live playing: sound card input -> LiveInputNode -> Pedalboard -> master, and the input picker.
#include "freestudio/io/AudioBackend.hpp"
#include "freestudio/io/AudioDeviceManager.hpp"
#include "freestudio/rig/Catalog.hpp"
#include "freestudio/rig/ChainPreset.hpp"
#include "freestudio/rig/DemoGuitar.hpp"
#include "freestudio/rig/LiveInput.hpp"
#include "freestudio/rig/Presets.hpp"
#include "check.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <vector>

using namespace freestudio;
using namespace freestudio::rig;

namespace {

constexpr double kSr = 48000.0;
constexpr std::uint32_t kBlock = 128;

std::vector<float> sine(double hz, float amp, std::size_t n)
{
    std::vector<float> v(n);
    for (std::size_t i = 0; i < n; ++i)
        v[i] = amp * static_cast<float>(std::sin(2.0 * std::numbers::pi * hz * static_cast<double>(i) / kSr));
    return v;
}

float maxDiff(const std::vector<float>& a, const std::vector<float>& b, std::size_t from = 0)
{
    float d = 0.0f;
    for (std::size_t i = from; i < std::min(a.size(), b.size()); ++i)
        d = std::max(d, std::abs(a[i] - b[i]));
    return d;
}

/// Renders `inL/inR` through a LiveRig as if they came from the sound card.
struct Rendered {
    std::vector<float> left, right;
    float inputPeak = 0.0f;
    bool signal = false;
};
Rendered renderLive(Pedalboard& board, std::vector<float> inL, std::vector<float> inR, InputMode mode,
                    float gainDb = 0.0f)
{
    LiveRig live(board);
    live.input().setMode(mode);
    live.input().setGainDb(gainDb);
    const auto frames = inL.size();
    io::OfflineBackend backend(kSr, kBlock, frames);
    backend.setInput(std::move(inL), std::move(inR));
    backend.start(live.callback());
    return {backend.left(), backend.right(), live.input().takeInputPeak(), live.input().takeSignalSeen()};
}

/// Plays a pre-recorded buffer as a graph source (the offline path the rig already had).
class BufferNode final : public engine::Node {
public:
    explicit BufferNode(std::vector<float> v) : v_(std::move(v)) {}
    void prepare(double, std::uint32_t) override { pos_ = 0; }
    void process(const engine::ProcessContext& ctx, std::span<float> l, std::span<float> r) noexcept override
    {
        for (std::uint32_t i = 0; i < ctx.frames && pos_ < v_.size(); ++i, ++pos_) {
            l[i] += v_[pos_];
            r[i] += v_[pos_];
        }
    }

private:
    std::vector<float> v_;
    std::size_t pos_ = 0;
};

} // namespace

int main()
{
    // --- An empty board passes the input through, in each input mode -----------------------
    {
        const auto a = sine(220.0, 0.3f, 4800), b = sine(330.0, 0.2f, 4800);
        Pedalboard board;
        auto mono = renderLive(board, a, b, InputMode::Mono);
        CHECK(maxDiff(mono.left, a) < 1e-6f);
        CHECK(maxDiff(mono.right, a) < 1e-6f);          // guitar in jack 1 comes out of both sides
        CHECK(std::abs(mono.inputPeak - 0.3f) < 0.01f);
        CHECK(mono.signal);

        Pedalboard board2;
        auto stereo = renderLive(board2, a, b, InputMode::Stereo);
        CHECK(maxDiff(stereo.left, a) < 1e-6f);
        CHECK(maxDiff(stereo.right, b) < 1e-6f);

        Pedalboard board3;
        auto sum = renderLive(board3, a, b, InputMode::MonoSum);
        std::vector<float> avg(a.size());
        for (std::size_t i = 0; i < a.size(); ++i) avg[i] = 0.5f * (a[i] + b[i]);
        CHECK(maxDiff(sum.left, avg) < 1e-6f);
        CHECK(sum.left == sum.right);
    }

    // --- Input trim and mute -------------------------------------------------------------------
    {
        const auto a = sine(220.0, 0.25f, 9600);
        Pedalboard board;
        auto loud = renderLive(board, a, a, InputMode::Mono, 6.0f);
        const float g = std::pow(10.0f, 6.0f / 20.0f);
        CHECK(std::abs(loud.left[5000] - a[5000] * g) < 1e-4f);
        CHECK(std::abs(loud.inputPeak - 0.25f) < 0.01f); // the meter shows the raw input, before trim

        Pedalboard b2;
        LiveRig live(b2);
        live.input().setMuted(true);
        io::OfflineBackend backend(kSr, kBlock, 9600);
        backend.setInput(a, a);
        backend.start(live.callback());
        CHECK(std::all_of(backend.left().begin() + 4800, backend.left().end(), [](float x) { return x == 0.0f; }));
    }

    // --- Silence in, no "signal" light; no inputs at all is silent, not a crash ----------------
    {
        Pedalboard board;
        auto quiet = renderLive(board, std::vector<float>(4800, 0.0f), std::vector<float>(4800, 0.0f), InputMode::Mono);
        CHECK(!quiet.signal);

        Pedalboard b2;
        LiveRig live(b2);
        io::OfflineBackend noInputs(kSr, kBlock, 4800);
        noInputs.start(live.callback());
        CHECK(std::all_of(noInputs.left().begin(), noInputs.left().end(), [](float x) { return x == 0.0f; }));
    }

    // --- Live input through a real rig sounds the same as rendering the recording offline ------
    {
        // Make a DI guitar recording with the demo guitar, then play it "live".
        engine::AudioGraph g;
        g.addNode(std::make_unique<DemoGuitarNode>());
        g.send({engine::EngineCommand::Type::Play, 0.0f});
        io::OfflineBackend rec(kSr, kBlock, 48000);
        rec.start(g);
        const auto di = rec.left();

        auto preset = fromJson(findBuiltinPreset("modern-metal")->json);
        Pedalboard liveBoard, offlineBoard;
        CHECK(apply(*preset, liveBoard).empty());
        CHECK(apply(*preset, offlineBoard).empty());

        auto live = renderLive(liveBoard, di, di, InputMode::Mono);

        engine::AudioGraph og;
        og.addNode(std::make_unique<PedalboardNode>(std::make_unique<BufferNode>(di), offlineBoard));
        og.send({engine::EngineCommand::Type::Play, 0.0f});
        io::OfflineBackend off(kSr, kBlock, di.size());
        off.start(og);

        CHECK(maxDiff(live.left, off.left()) < 1e-5f);
        float peak = 0.0f;
        for (float x : live.left) peak = std::max(peak, std::abs(x));
        CHECK(peak > 0.05f && peak < 2.0f);
    }

    // --- Editing the board while "live" (between blocks) is safe ----------------------------
    {
        Pedalboard board;
        LiveRig live(board);
        live.callback().prepare(kSr, kBlock, 1, 2);
        std::vector<float> in = sine(440.0, 0.2f, kBlock), o0(kBlock), o1(kBlock);
        const float* ins[1] = {in.data()};
        float* outs[2] = {o0.data(), o1.data()};
        for (int block = 0; block < 400; ++block) {
            if (block % 40 == 10) board.insert(createDevice("rig.pedal.fifth-dub"));
            if (block % 40 == 30 && board.size() > 0) board.remove(0);
            if (block % 7 == 0) board.collectGarbage();
            live.callback().process(io::AudioBlock{ins, 1, outs, 2, kBlock});
            CHECK(std::all_of(o0.begin(), o0.end(), [](float x) { return std::isfinite(x) && std::abs(x) < 4.0f; }));
        }
    }

    // --- Input picker ----------------------------------------------------------------------------
    {
        io::DeviceInfo usb;
        usb.id = "hw:CARD=USB,DEV=0";
        usb.name = "Scarlett 2i2 USB";
        usb.backend = io::BackendKind::Alsa;
        usb.maxInputs = 2;
        usb.maxOutputs = 2;
        io::DeviceInfo hdmi = usb;
        hdmi.id = "hw:CARD=HDMI,DEV=3";
        hdmi.name = "HDMI";
        hdmi.maxInputs = 0;
        const auto choices = inputChoicesFrom({usb, hdmi});
        CHECK(choices.size() == 2);                       // HDMI has no inputs
        CHECK(choices[1].label == "Scarlett 2i2 USB: Input 2");
        CHECK(choices[1].channel == 1);

        io::AudioConfig base;
        base.backend = io::BackendKind::Alsa;
        base.outputDevice = "hw:CARD=USB,DEV=0";
        base.bufferSize = 64;
        base.inputChannels = {0, 1};
        const auto cfg = applyInputChoice(base, choices[1]);
        CHECK(cfg.inputDevice == "hw:CARD=USB,DEV=0");
        CHECK(cfg.inputChannels == std::vector<std::uint32_t>{1});
        CHECK(cfg.outputDevice == base.outputDevice); // same backend: output untouched
        CHECK(cfg.bufferSize == 64);

        InputChoice pw = choices[0];
        pw.backend = io::BackendKind::PipeWire;
        const auto switched = applyInputChoice(base, pw);
        CHECK(switched.backend == io::BackendKind::PipeWire);
        CHECK(switched.outputDevice.empty());          // an ALSA id means nothing to PipeWire

        // Through the device manager, with only the dummy backend available.
        io::AudioDeviceManager m([](io::BackendKind k) {
            return k == io::BackendKind::Dummy ? io::makeDummyBackend() : nullptr;
        });
        const auto dummy = listInputChoices(m, io::BackendKind::Dummy);
        CHECK(dummy.size() == 2);
        CHECK(dummy[0].isDefault);
    }

    // --- Running on a device backend: the dummy clock with a loopback cable ------------------
    {
        io::DummyOptions opt;
        opt.realTimePacing = false;
        io::AudioDeviceManager m([opt](io::BackendKind k) {
            return k == io::BackendKind::Dummy ? io::makeDummyBackend(opt) : nullptr;
        });
        Pedalboard board;
        board.insert(createDevice("rig.amp.crown-chime"));
        LiveRig live(board);
        io::AudioConfig cfg;
        cfg.backend = io::BackendKind::Dummy;
        cfg.bufferSize = 64;
        const auto choice = listInputChoices(m, io::BackendKind::Dummy).at(0);
        CHECK(m.open(applyInputChoice(cfg, choice), live.callback()));
        CHECK(m.running());
        CHECK(m.actualConfig().inputChannels.size() == 1);
        m.close();
    }

    TEST_MAIN_END();
}
