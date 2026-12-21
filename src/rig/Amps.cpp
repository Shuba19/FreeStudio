// Amp heads and speaker cabinets.
//
// All heads share one tube-amp model: input coupling, a bright cap, N cascaded triode stages
// (run at 4x oversampling), a passive-style tone stack, presence, a push-pull power stage
// with supply sag, and a master volume. Each head is a different AmpVoicing.
// These are musical approximations of each circuit family, not component-level simulations.

#include "freestudio/rig/Catalog.hpp"
#include "freestudio/rig/Dsp.hpp"

#include <algorithm>
#include <array>
#include <cmath>

namespace freestudio::rig {
namespace {

using namespace dsp;

// Indexes shared by every amp head's parameter list.
enum AmpParam : std::size_t { kGain, kBass, kMiddle, kTreble, kPresence, kMaster, kExtra };

constexpr std::array kAmpParams{
    ParamInfo{"gain", "Gain", 0.0f, 10.0f, 5.0f, ""},
    ParamInfo{"bass", "Bass", 0.0f, 10.0f, 5.0f, ""},
    ParamInfo{"middle", "Middle", 0.0f, 10.0f, 5.0f, ""},
    ParamInfo{"treble", "Treble", 0.0f, 10.0f, 5.0f, ""},
    ParamInfo{"presence", "Presence", 0.0f, 10.0f, 5.0f, ""},
    ParamInfo{"master", "Master", 0.0f, 10.0f, 5.0f, ""},
};
constexpr std::array kCleanAmpParams{
    ParamInfo{"gain", "Volume", 0.0f, 10.0f, 4.0f, ""},
    ParamInfo{"bass", "Bass", 0.0f, 10.0f, 5.0f, ""},
    ParamInfo{"middle", "Middle", 0.0f, 10.0f, 5.0f, ""},
    ParamInfo{"treble", "Treble", 0.0f, 10.0f, 6.0f, ""},
    ParamInfo{"presence", "Presence", 0.0f, 10.0f, 4.0f, ""},
    ParamInfo{"master", "Master", 0.0f, 10.0f, 5.0f, ""},
    ParamInfo{"bright", "Bright", 0.0f, 1.0f, 1.0f, "", true},
};
constexpr std::array kCharacterAmpParams{
    ParamInfo{"gain", "Gain", 0.0f, 10.0f, 6.0f, ""},
    ParamInfo{"bass", "Bass", 0.0f, 10.0f, 5.0f, ""},
    ParamInfo{"middle", "Middle", 0.0f, 10.0f, 5.0f, ""},
    ParamInfo{"treble", "Treble", 0.0f, 10.0f, 6.0f, ""},
    ParamInfo{"presence", "Presence", 0.0f, 10.0f, 5.0f, ""},
    ParamInfo{"master", "Master", 0.0f, 10.0f, 5.0f, ""},
    ParamInfo{"character", "Character", 0.0f, 10.0f, 5.0f, ""},
};

struct AmpVoicing {
    float inputHpHz = 40.0f;
    float brightHz = 2500.0f, brightDb = 0.0f;
    int stages = 2;
    float gainMinDb = 0.0f, gainMaxDb = 30.0f;
    std::array<float, 4> stageDrive{1, 1, 1, 1};
    std::array<float, 4> stageBias{0.1f, 0.1f, 0.1f, 0.1f};
    float interstageHpHz = 30.0f;    // higher = tighter low end under gain
    float interstageLpHz = 12000.0f; // Miller-capacitance style top-end loss per stage
    float bassHz = 120.0f, midHz = 600.0f, midQ = 0.7f, trebleHz = 2800.0f;
    float toneRangeDb = 10.0f;
    float midBaseDb = 0.0f;          // the stack's built-in scoop (negative) or hump (positive)
    float presenceHz = 3500.0f;
    float powerDrive = 1.0f;
    float sag = 0.2f;
    float outputTrimDb = 0.0f;       // levels heads against each other at default settings
    bool characterControl = false;   // sweeps the voicing between US-style scoop and UK-style mids
    bool brightSwitch = false;
};

// --- The heads -----------------------------------------------------------------------------

constexpr DeviceInfo kBluebird{"rig.amp.bluebird-clean", "Bluebird Clean", DeviceKind::AmpHead, "clean amp",
    "American 1960s 'black panel' clean amps: lots of headroom, scooped mids, glassy top",
    "Sparkling clean platform for pedals. Breaks up only at the top of the Volume knob.", kCleanAmpParams};
constexpr AmpVoicing kBluebirdVoicing{
    .inputHpHz = 30, .brightHz = 3000, .brightDb = 5, .stages = 2, .gainMinDb = -6, .gainMaxDb = 30,
    .stageDrive = {0.6f, 0.8f, 1, 1}, .stageBias = {0.05f, 0.08f, 0, 0},
    .interstageHpHz = 25, .interstageLpHz = 14000, .bassHz = 110, .midHz = 450, .midQ = 0.6f, .trebleHz = 3200,
    .toneRangeDb = 10, .midBaseDb = -5, .presenceHz = 4000, .powerDrive = 0.6f, .sag = 0.1f,
    .outputTrimDb = 10.0f, .brightSwitch = true};

constexpr DeviceInfo kCrown{"rig.amp.crown-chime", "Crown Chime 30", DeviceKind::AmpHead, "chime amp",
    "British 1960s class-A 'top boost' amps: chiming upper mids and a cathode-biased, compressed break-up",
    "Jangly, bright and touch-sensitive. Pushes into a creamy class-A crunch as Gain rises.", kAmpParams};
constexpr AmpVoicing kCrownVoicing{
    .inputHpHz = 50, .brightHz = 2200, .brightDb = 3, .stages = 2, .gainMinDb = 0, .gainMaxDb = 30,
    .stageDrive = {0.8f, 1.1f, 1, 1}, .stageBias = {0.12f, 0.2f, 0, 0},
    .interstageHpHz = 60, .interstageLpHz = 11000, .bassHz = 140, .midHz = 1200, .midQ = 0.8f, .trebleHz = 2600,
    .toneRangeDb = 9, .midBaseDb = 2, .presenceHz = 3200, .powerDrive = 1.6f, .sag = 0.45f,
    .outputTrimDb = 3.0f};

constexpr DeviceInfo kUnion{"rig.amp.union-crunch", "Union Crunch", DeviceKind::AmpHead, "crunch amp",
    "British late-1960s 50/100 W plexi-era stacks: big mids, roaring power-tube crunch",
    "The classic rock crunch. Dig in for roar, roll back your guitar volume for grit.", kAmpParams};
constexpr AmpVoicing kUnionVoicing{
    .inputHpHz = 45, .brightHz = 2000, .brightDb = 4, .stages = 3, .gainMinDb = 4, .gainMaxDb = 36,
    .stageDrive = {0.8f, 1.0f, 1.2f, 1}, .stageBias = {0.1f, 0.15f, 0.2f, 0},
    .interstageHpHz = 70, .interstageLpHz = 9000, .bassHz = 120, .midHz = 750, .midQ = 0.7f, .trebleHz = 2500,
    .toneRangeDb = 10, .midBaseDb = 3, .presenceHz = 3500, .powerDrive = 2.0f, .sag = 0.35f,
    .outputTrimDb = 0.0f};

constexpr DeviceInfo kObsidian{"rig.amp.obsidian-ht", "Obsidian HT", DeviceKind::AmpHead, "high-gain amp",
    "Modern British high-gain heads with a sweepable tone-shape control between American and British voicings",
    "Modern, saturated high gain. Character sweeps the EQ from a scooped US voice (0) to a mid-forward UK voice (10).",
    kCharacterAmpParams};
constexpr AmpVoicing kObsidianVoicing{
    .inputHpHz = 70, .brightHz = 2500, .brightDb = 2, .stages = 4, .gainMinDb = 10, .gainMaxDb = 48,
    .stageDrive = {0.7f, 1.0f, 1.2f, 1.3f}, .stageBias = {0.1f, 0.2f, 0.25f, 0.3f},
    .interstageHpHz = 120, .interstageLpHz = 7500, .bassHz = 110, .midHz = 650, .midQ = 0.8f, .trebleHz = 2800,
    .toneRangeDb = 10, .midBaseDb = 0, .presenceHz = 3800, .powerDrive = 1.4f, .sag = 0.2f,
    .outputTrimDb = 0.0f, .characterControl = true};

constexpr DeviceInfo kIron{"rig.amp.iron-forge", "Iron Forge", DeviceKind::AmpHead, "high-gain amp",
    "American 1990s rectifier-era high-gain heads: tight, scooped and huge in the low end",
    "Crushing modern metal tone. Tight bass, aggressive top, scoop the mids for chugs.", kAmpParams};
constexpr AmpVoicing kIronVoicing{
    .inputHpHz = 90, .brightHz = 3000, .brightDb = 3, .stages = 4, .gainMinDb = 12, .gainMaxDb = 50,
    .stageDrive = {0.8f, 1.1f, 1.3f, 1.4f}, .stageBias = {0.1f, 0.25f, 0.3f, 0.3f},
    .interstageHpHz = 160, .interstageLpHz = 8000, .bassHz = 90, .midHz = 500, .midQ = 0.9f, .trebleHz = 3200,
    .toneRangeDb = 12, .midBaseDb = -4, .presenceHz = 4200, .powerDrive = 1.8f, .sag = 0.3f,
    .outputTrimDb = 0.0f};

class TubeAmp final : public Device {
public:
    TubeAmp(const DeviceInfo& info, const AmpVoicing& v) : Device(info), v_(v) {}

    void prepare(double sr, std::uint32_t) override
    {
        sr_ = sr;
        const double osr = sr * Oversampler4x::kFactor;
        for (auto& c : ch_) {
            c.inputHp.setLowpass(sr, v_.inputHpHz);
            c.pre.prepare(sr);
            c.power.prepare(sr);
            for (int s = 0; s < 4; ++s) {
                c.stageHp[s].setLowpass(osr, v_.interstageHpHz);
                c.stageLp[s].setLowpass(osr, v_.interstageLpHz);
            }
            c.dc.setLowpass(sr, 15.0);
        }
        sagEnv_.set(sr, 5.0, 120.0);
        gain_.prepare(sr);
        master_.prepare(sr);
        reset();
    }

    void reset() noexcept override
    {
        for (auto& c : ch_) {
            c.inputHp.reset(); c.bright.reset(); c.bass.reset(); c.mid.reset(); c.treble.reset();
            c.presence.reset(); c.pre.reset(); c.power.reset(); c.dc.reset();
            for (int s = 0; s < 4; ++s) { c.stageHp[s].reset(); c.stageLp[s].reset(); }
        }
        sagEnv_.reset();
        gain_.setImmediate(preGain());
        master_.setImmediate(masterGain());
    }

    void process(std::span<float> left, std::span<float> right) noexcept override
    {
        const std::size_t n = std::min(left.size(), right.size());
        std::array<float*, 2> io{left.data(), right.data()};
        updateTone();
        gain_.setTarget(preGain());
        master_.setTarget(masterGain());
        const int stages = v_.stages;
        const float pd = v_.powerDrive;

        for (std::size_t i = 0; i < n; ++i) {
            const float g = gain_.next();
            const float m = master_.next();
            const float sag = 1.0f / (1.0f + v_.sag * sagEnv_.process(std::max(std::abs(io[0][i]), std::abs(io[1][i]))));
            for (int c = 0; c < 2; ++c) {
                auto& s = ch_[c];
                float x = s.bright.process(s.inputHp.highpass(io[c][i])) * g;
                // Preamp: cascaded triode stages at 4x.
                x = s.pre.process(x, [&](float u) {
                    for (int k = 0; k < stages; ++k) {
                        u = triode(u * v_.stageDrive[k] * (k == 0 ? 1.0f : 2.2f), v_.stageBias[k]);
                        u = s.stageLp[k].lowpass(s.stageHp[k].highpass(u));
                    }
                    return u;
                });
                // Tone stack and presence at the base rate.
                x = s.treble.process(s.mid.process(s.bass.process(x)));
                x = s.presence.process(x);
                // Power amp: symmetric push-pull saturation, softened by supply sag.
                x = s.power.process(x, [&](float u) { return fastTanh(u * pd * sag) / std::max(pd * 0.6f, 0.5f); });
                io[c][i] = s.dc.highpass(x) * m;
            }
        }
    }

private:
    [[nodiscard]] float preGain() const noexcept
    {
        const float k = knob01(p(kGain));
        return dbToGain(v_.gainMinDb + (v_.gainMaxDb - v_.gainMinDb) * std::pow(k, 1.3f));
    }
    [[nodiscard]] float masterGain() const noexcept
    {
        // Knob 5 is about unity at the output; 0 is silent.
        const float k = knob01(p(kMaster));
        return k <= 0.0f ? 0.0f : dbToGain(-24.0f + 30.0f * k + v_.outputTrimDb) * 0.5f;
    }

    void updateTone() noexcept
    {
        const auto knobDb = [&](std::size_t idx) { return (p(idx) - 5.0f) / 5.0f * v_.toneRangeDb; };
        float midHz = v_.midHz, midBase = v_.midBaseDb, bassExtra = 0.0f;
        if (v_.characterControl) {
            // 0 = US voice (scooped at 500 Hz, more lows), 10 = UK voice (mid hump near 900 Hz).
            const float c = knob01(p(kExtra));
            midHz = 500.0f + 400.0f * c;
            midBase = -7.0f + 10.0f * c;
            bassExtra = 3.0f * (1.0f - c);
        }
        const bool bright = v_.brightSwitch && p(kExtra) > 0.5f;
        for (auto& s : ch_) {
            s.bright.highShelf(sr_, v_.brightHz, v_.brightSwitch ? (bright ? v_.brightDb : 0.0f) : v_.brightDb);
            s.bass.lowShelf(sr_, v_.bassHz, knobDb(kBass) + bassExtra);
            s.mid.peak(sr_, midHz, v_.midQ, midBase + knobDb(kMiddle));
            s.treble.highShelf(sr_, v_.trebleHz, knobDb(kTreble));
            s.presence.highShelf(sr_, v_.presenceHz, (p(kPresence) - 5.0f) * 1.2f);
        }
    }

    struct Channel {
        OnePole inputHp, dc;
        Biquad bright, bass, mid, treble, presence;
        Oversampler4x pre, power;
        std::array<OnePole, 4> stageHp, stageLp;
    };

    const AmpVoicing& v_;
    double sr_ = 48000.0;
    std::array<Channel, 2> ch_;
    EnvelopeFollower sagEnv_;
    Smoothed gain_, master_;
};

// --- Cabinets ------------------------------------------------------------------------------

constexpr std::array kCabParams{
    ParamInfo{"mic", "Mic Position", 0.0f, 10.0f, 3.0f, ""},
    ParamInfo{"thump", "Thump", 0.0f, 10.0f, 5.0f, ""},
    ParamInfo{"level", "Level", -12.0f, 12.0f, 0.0f, "dB"},
};

struct CabVoicing {
    float hpHz, resHz, resDbMax, dipHz, dipDb, presHz, presDb, lpCenterHz, lpEdgeHz;
};

constexpr DeviceInfo kOpen112{"rig.cab.open-112", "Open Back 1x12", DeviceKind::Cabinet, "cabinet",
    "Open-back 1x12 combo cabinets with an alnico-style speaker",
    "Airy and open, with a loose low end. Pairs with the clean and chime heads.", kCabParams};
constexpr CabVoicing kOpen112Voicing{95, 120, 4, 900, -2, 2500, 3, 6500, 3500};

constexpr DeviceInfo kClosed412{"rig.cab.closed-412", "Closed Back 4x12", DeviceKind::Cabinet, "cabinet",
    "Closed-back 4x12 stacks with ceramic, upper-mid-forward speakers",
    "Tight, punchy and huge. The default for crunch and high-gain heads.", kCabParams};
constexpr CabVoicing kClosed412Voicing{70, 100, 7, 420, -4, 3200, 4, 5500, 3000};

class Cabinet final : public Device {
public:
    Cabinet(const DeviceInfo& info, const CabVoicing& v) : Device(info), v_(v) {}
    void prepare(double sr, std::uint32_t) override { sr_ = sr; gain_.prepare(sr); reset(); }
    void reset() noexcept override
    {
        for (auto& c : ch_) for (auto& b : c) b.reset();
        lastMic_ = lastThump_ = -1.0f;
        gain_.setImmediate(dbToGain(p(2)));
    }
    void process(std::span<float> left, std::span<float> right) noexcept override
    {
        const std::size_t n = std::min(left.size(), right.size());
        std::array<float*, 2> io{left.data(), right.data()};
        if (p(0) != lastMic_ || p(1) != lastThump_) {
            lastMic_ = p(0);
            lastThump_ = p(1);
            const float lp = expMap(knob01(lastMic_), v_.lpCenterHz, v_.lpEdgeHz);
            for (auto& c : ch_) {
                c[0].highpass(sr_, v_.hpHz, 0.9);
                c[1].peak(sr_, v_.resHz, 1.4, v_.resDbMax * knob01(lastThump_));
                c[2].peak(sr_, v_.dipHz, 1.0, v_.dipDb);
                c[3].peak(sr_, v_.presHz, 1.2, v_.presDb * (1.0f - 0.6f * knob01(lastMic_)));
                c[4].lowpass(sr_, lp, 0.7);
                c[5].lowpass(sr_, lp * 1.3, 0.6);
            }
        }
        gain_.setTarget(dbToGain(p(2)));
        for (std::size_t i = 0; i < n; ++i) {
            const float g = gain_.next();
            for (int c = 0; c < 2; ++c) {
                float x = io[c][i];
                for (auto& b : ch_[c]) x = b.process(x);
                io[c][i] = x * g;
            }
        }
    }

private:
    const CabVoicing& v_;
    double sr_ = 48000.0;
    std::array<std::array<Biquad, 6>, 2> ch_;
    float lastMic_ = -1.0f, lastThump_ = -1.0f;
    Smoothed gain_;
};

constexpr std::array<const DeviceInfo*, 5> kAmps{&kBluebird, &kCrown, &kUnion, &kObsidian, &kIron};
constexpr std::array<const DeviceInfo*, 2> kCabs{&kOpen112, &kClosed412};

} // namespace

namespace detail {

std::span<const DeviceInfo* const> ampInfos() { return kAmps; }
std::span<const DeviceInfo* const> cabInfos() { return kCabs; }

std::unique_ptr<Device> createAmp(const DeviceInfo& info)
{
    if (&info == &kBluebird) return std::make_unique<TubeAmp>(info, kBluebirdVoicing);
    if (&info == &kCrown) return std::make_unique<TubeAmp>(info, kCrownVoicing);
    if (&info == &kUnion) return std::make_unique<TubeAmp>(info, kUnionVoicing);
    if (&info == &kObsidian) return std::make_unique<TubeAmp>(info, kObsidianVoicing);
    if (&info == &kIron) return std::make_unique<TubeAmp>(info, kIronVoicing);
    return nullptr;
}

std::unique_ptr<Device> createCab(const DeviceInfo& info)
{
    if (&info == &kOpen112) return std::make_unique<Cabinet>(info, kOpen112Voicing);
    if (&info == &kClosed412) return std::make_unique<Cabinet>(info, kClosed412Voicing);
    return nullptr;
}

} // namespace detail
} // namespace freestudio::rig
