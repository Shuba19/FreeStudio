#include "freestudio/engine/AudioGraph.hpp"
#include "freestudio/io/AudioBackend.hpp"
#include "freestudio/vinyl/ScratchDeck.hpp"
#include "freestudio/vinyl/TimecodeDecoder.hpp"
#include "freestudio/vinyl/TimecodeGenerator.hpp"
#include "check.hpp"

#include <cmath>
#include <cstdio>
#include <numbers>
#include <random>
#include <vector>

using namespace freestudio;
using namespace freestudio::vinyl;

namespace {

constexpr double kRate = 48000.0;

struct Run {
    std::vector<double> truth;    // cycles
    std::vector<double> position; // decoder output, cycles
    std::vector<double> speed;
    std::vector<bool> locked;
};

Run decode(const std::shared_ptr<const TimecodeLookup>& lut, const std::vector<double>& truth, float noise = 0.0f)
{
    TimecodeGenerator gen(lut);
    std::vector<float> l(truth.size()), r(truth.size());
    gen.render(truth, l, r);
    std::mt19937 rng(7);
    std::normal_distribution<float> n(0.0f, noise);
    TimecodeDecoder dec(lut);
    dec.prepare(kRate);
    Run run{truth, {}, {}, {}};
    for (std::size_t i = 0; i < truth.size(); ++i) {
        dec.processSample(l[i] + (noise > 0 ? n(rng) : 0.0f), r[i] + (noise > 0 ? n(rng) : 0.0f));
        run.position.push_back(dec.positionCycles());
        run.speed.push_back(dec.speed());
        run.locked.push_back(dec.locked());
    }
    return run;
}

std::vector<double> constantMotion(double startSec, double speed, double seconds, double hz)
{
    std::vector<double> p(static_cast<std::size_t>(seconds * kRate));
    for (std::size_t i = 0; i < p.size(); ++i)
        p[i] = (startSec + speed * double(i) / kRate) * hz;
    return p;
}

// Largest |position error| in milliseconds over samples [from, to), plus first lock sample.
double maxErrorMs(const Run& r, std::size_t from, std::size_t to, double hz)
{
    double worst = 0.0;
    for (std::size_t i = from; i < to && i < r.truth.size(); ++i)
        worst = std::max(worst, std::abs(r.position[i] - r.truth[i]) / hz * 1000.0);
    return worst;
}

std::size_t firstLock(const Run& r)
{
    for (std::size_t i = 0; i < r.locked.size(); ++i)
        if (r.locked[i])
            return i;
    return r.locked.size();
}

} // namespace

int main()
{
    // Every built-in format is a non-repeating LFSR, and forward/reverse are inverses.
    for (const auto& f : timecodeFormats()) {
        auto lut = TimecodeLookup::build(f);
        CHECK(lut != nullptr);
        if (!lut)
            continue;
        for (std::uint32_t i : {0u, 1u, 12345u, f.length / 2, f.length - 2}) {
            const auto code = lut->codeAt(i);
            CHECK(f.reverse(f.forward(code)) == code);
            CHECK(lut->lookup(code).value_or(~0u) == i);
        }
    }

    for (const char* id : {"serato_2a", "traktor_a", "pioneer_a", "mixvibes_v2"}) {
        const auto* fmt = findTimecodeFormat(id);
        auto lut = TimecodeLookup::build(*fmt);
        const double hz = fmt->carrierHz;

        // Steady playback from 60 s in: locks quickly, tracks within a fraction of a ms.
        {
            auto run = decode(lut, constantMotion(60.0, 1.0, 1.0, hz));
            const auto lock = firstLock(run);
            const double err = maxErrorMs(run, lock + 2400, run.truth.size(), hz);
            std::printf("%-12s forward: lock after %.1f ms, max error %.3f ms, speed %.4f\n", id,
                        double(lock) / kRate * 1000.0, err, run.speed.back());
            CHECK(lock < static_cast<std::size_t>(0.1 * kRate));
            CHECK(err < 0.2);
            CHECK(std::abs(run.speed.back() - 1.0) < 0.002);
        }
        // Backwards: same, including the (bits - 1) correction.
        {
            auto run = decode(lut, constantMotion(200.0, -1.0, 1.0, hz));
            const auto lock = firstLock(run);
            const double err = maxErrorMs(run, lock + 2400, run.truth.size(), hz);
            std::printf("%-12s reverse: lock after %.1f ms, max error %.3f ms, speed %.4f\n", id,
                        double(lock) / kRate * 1000.0, err, run.speed.back());
            CHECK(lock < static_cast<std::size_t>(0.1 * kRate));
            CHECK(err < 0.2);
            CHECK(std::abs(run.speed.back() + 1.0) < 0.002);
        }
    }

    const auto* serato = findTimecodeFormat("serato_2a");
    auto lut = TimecodeLookup::build(*serato);
    const double hz = serato->carrierHz;

    // Needle drop: jump from 30 s to 300 s. The decoder must follow within 100 ms.
    {
        auto a = constantMotion(30.0, 1.0, 0.5, hz);
        auto b = constantMotion(300.0, 1.0, 0.5, hz);
        a.insert(a.end(), b.begin(), b.end());
        auto run = decode(lut, a);
        const std::size_t drop = b.size();
        const double err = maxErrorMs(run, drop + static_cast<std::size_t>(0.1 * kRate), run.truth.size(), hz);
        std::printf("needle drop: max error 100 ms after drop %.3f ms\n", err);
        CHECK(err < 0.2);
    }

    // Scratch: baby scratches, +-1.5x speed at 4 Hz around 90 s. Motion tracking error
    // stays small even while the bits are unreadable at the turns.
    {
        std::vector<double> p(static_cast<std::size_t>(2.0 * kRate));
        for (std::size_t i = 0; i < p.size(); ++i) {
            const double t = double(i) / kRate;
            const double sec = t < 0.3 ? 90.0 + t : 90.3 + 1.5 / (2 * std::numbers::pi * 4) * std::sin(2 * std::numbers::pi * 4 * (t - 0.3));
            p[i] = sec * hz;
        }
        auto run = decode(lut, p);
        const double err = maxErrorMs(run, static_cast<std::size_t>(0.3 * kRate), p.size(), hz);
        std::printf("scratch: max error %.3f ms, locked at end %d\n", err, int(run.locked.back()));
        CHECK(err < 2.0);
    }

    // Noise at -40 dB relative to the carrier: still locks and tracks.
    {
        auto run = decode(lut, constantMotion(10.0, 1.0, 1.0, hz), 0.005f);
        const auto lock = firstLock(run);
        const double err = maxErrorMs(run, lock + 2400, run.truth.size(), hz);
        std::printf("noisy: lock after %.1f ms, max error %.3f ms\n", double(lock) / kRate * 1000.0, err);
        CHECK(lock < static_cast<std::size_t>(0.2 * kRate));
        CHECK(err < 0.5);
    }

    // Silence: no lock, no motion.
    {
        TimecodeDecoder dec(lut);
        dec.prepare(kRate);
        for (int i = 0; i < 48000; ++i)
            dec.processSample(0.0f, 0.0f);
        CHECK(!dec.locked());
        CHECK(dec.speed() == 0.0);
        CHECK(dec.positionCycles() == 0.0);
    }

    // End to end through the graph: the deck's sample is a ramp whose value is its own
    // time in seconds / 10, so the output reads back where the deck is playing.
    {
        auto ramp = std::make_shared<DeckSample>();
        ramp->sampleRate = kRate;
        ramp->left.resize(static_cast<std::size_t>(10.0 * kRate));
        for (std::size_t i = 0; i < ramp->left.size(); ++i)
            ramp->left[i] = static_cast<float>(double(i) / kRate / 10.0);
        ramp->right = ramp->left;

        TimecodeGenerator gen(lut);
        std::vector<float> l, r;
        gen.renderConstant(2.0, 1.0, kRate, l, r, static_cast<std::size_t>(kRate));

        for (auto mode : {DeckMode::Absolute, DeckMode::Relative}) {
            engine::AudioGraph g;
            auto deck = std::make_unique<ScratchDeck>(lut, ramp);
            auto* d = deck.get();
            d->setMode(mode);
            d->setCueSeconds(1.0); // record time 2 s -> track time 3 s
            g.addNode(std::move(deck));
            g.send({engine::EngineCommand::Type::Play, 0.0f});
            io::OfflineBackend b(kRate, 128, static_cast<std::uint64_t>(kRate));
            b.setInput(l, r);
            b.start(g);
            const double endSec = double(b.left().back()) * 10.0;
            std::printf("deck %s: ends at %.4f s (expect %s)\n", mode == DeckMode::Absolute ? "absolute" : "relative",
                        endSec, mode == DeckMode::Absolute ? "4.0" : "~1.0");
            if (mode == DeckMode::Absolute)
                CHECK(std::abs(endSec - 4.0) < 0.001);
            else
                CHECK(std::abs(endSec - 1.0) < 0.01);
            CHECK(std::abs(d->speed() - 1.0) < 0.01);
        }
    }

    TEST_MAIN_END();
}
