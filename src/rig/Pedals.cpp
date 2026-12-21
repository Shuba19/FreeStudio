// Built-in stompbox pedals. Names and artwork are original; `inspiredBy` names only the
// generic circuit family, so we never use another company's trademarks.

#include "freestudio/rig/Catalog.hpp"
#include "freestudio/rig/Dsp.hpp"

#include <algorithm>
#include <array>
#include <cmath>

namespace freestudio::rig {
namespace {

using namespace dsp;

/// Shared output level law for pedals: knob 5 is unity, each step is 4 dB.
float levelGain(float knob) noexcept { return dbToGain((knob - 5.0f) * 4.0f); }

struct Frame {
    std::array<float*, 2> ch;
    std::size_t n;
};
Frame frame(std::span<float> l, std::span<float> r) noexcept { return {{l.data(), r.data()}, std::min(l.size(), r.size())}; }

// ---------------------------------------------------------------------------------------------
// Hush Gate: noise gate
// ---------------------------------------------------------------------------------------------
constexpr std::array kGateParams{
    ParamInfo{"threshold", "Threshold", -80.0f, -20.0f, -58.0f, "dB"},
    ParamInfo{"release", "Release", 10.0f, 500.0f, 80.0f, "ms"},
};
constexpr DeviceInfo kGate{"rig.pedal.hush-gate", "Hush Gate", DeviceKind::Pedal, "noise gate",
    "Classic downward noise gates used to silence hum between high-gain chugs",
    "Mutes the signal below the threshold, with hysteresis so notes do not chatter as they fade.", kGateParams};

class HushGate final : public Device {
public:
    HushGate() : Device(kGate) {}
    void prepare(double sr, std::uint32_t) override { sr_ = sr; gain_.prepare(sr, 2.0); reset(); }
    void reset() noexcept override { env_.reset(); open_ = false; gain_.setImmediate(0.0f); }
    void process(std::span<float> l, std::span<float> r) noexcept override
    {
        auto f = frame(l, r);
        env_.set(sr_, 0.5, p(1));
        const float openAt = dbToGain(p(0));
        const float closeAt = dbToGain(p(0) - 6.0f);
        for (std::size_t i = 0; i < f.n; ++i) {
            const float e = env_.process(std::max(std::abs(f.ch[0][i]), std::abs(f.ch[1][i])));
            if (!open_ && e > openAt) open_ = true;
            else if (open_ && e < closeAt) open_ = false;
            gain_.setTarget(open_ ? 1.0f : 0.0f);
            const float g = gain_.next();
            f.ch[0][i] *= g;
            f.ch[1][i] *= g;
        }
    }

private:
    double sr_ = 48000.0;
    EnvelopeFollower env_;
    Smoothed gain_;
    bool open_ = false;
};

// ---------------------------------------------------------------------------------------------
// Velvet Squeeze: compressor
// ---------------------------------------------------------------------------------------------
constexpr std::array kCompParams{
    ParamInfo{"sustain", "Sustain", 0.0f, 10.0f, 5.0f, ""},
    ParamInfo{"attack", "Attack", 1.0f, 50.0f, 8.0f, "ms"},
    ParamInfo{"level", "Level", 0.0f, 10.0f, 5.0f, ""},
    ParamInfo{"blend", "Blend", 0.0f, 100.0f, 100.0f, "%"},
};
constexpr DeviceInfo kComp{"rig.pedal.velvet-squeeze", "Velvet Squeeze", DeviceKind::Pedal, "compressor",
    "Two-knob OTA 'squash' compressors from the 1970s, with a modern parallel blend",
    "Evens out picking and adds sustain. Blend mixes the dry signal back in for parallel compression.", kCompParams};

class VelvetSqueeze final : public Device {
public:
    VelvetSqueeze() : Device(kComp) {}
    void prepare(double sr, std::uint32_t) override { sr_ = sr; gain_.prepare(sr, 5.0); reset(); }
    void reset() noexcept override { env_.reset(); gain_.setImmediate(1.0f); }
    void process(std::span<float> l, std::span<float> r) noexcept override
    {
        auto f = frame(l, r);
        const float k = knob01(p(0));
        const float thrDb = -12.0f - 30.0f * k;
        const float ratio = 2.0f + 10.0f * k;
        const float makeup = dbToGain(-thrDb * (1.0f - 1.0f / ratio) * 0.5f) * levelGain(p(2));
        const float wet = p(3) / 100.0f;
        env_.set(sr_, p(1), 180.0);
        for (std::size_t i = 0; i < f.n; ++i) {
            const float e = env_.process(std::max(std::abs(f.ch[0][i]), std::abs(f.ch[1][i])));
            const float over = gainToDb(e) - thrDb;
            gain_.setTarget(over > 0.0f ? dbToGain(-over * (1.0f - 1.0f / ratio)) : 1.0f);
            const float g = gain_.next() * makeup;
            for (auto* c : f.ch)
                c[i] = c[i] * (1.0f - wet) + c[i] * g * wet;
        }
    }

private:
    double sr_ = 48000.0;
    EnvelopeFollower env_;
    Smoothed gain_;
};

// ---------------------------------------------------------------------------------------------
// Clean Lift: clean boost
// ---------------------------------------------------------------------------------------------
constexpr std::array kBoostParams{
    ParamInfo{"boost", "Boost", 0.0f, 20.0f, 8.0f, "dB"},
    ParamInfo{"bright", "Bright", 0.0f, 1.0f, 0.0f, "", true},
};
constexpr DeviceInfo kBoost{"rig.pedal.clean-lift", "Clean Lift", DeviceKind::Pedal, "boost",
    "Single-transistor and JFET clean boosts used to push an amp's input harder",
    "Up to 20 dB of clean gain. Put it before a crunch amp to tighten and saturate it.", kBoostParams};

class CleanLift final : public Device {
public:
    CleanLift() : Device(kBoost) {}
    void prepare(double sr, std::uint32_t) override { sr_ = sr; gain_.prepare(sr); reset(); }
    void reset() noexcept override
    {
        for (auto& s : shelf_) s.reset();
        gain_.setImmediate(dbToGain(p(0)));
    }
    void process(std::span<float> l, std::span<float> r) noexcept override
    {
        auto f = frame(l, r);
        const bool bright = p(1) > 0.5f;
        for (auto& s : shelf_) s.highShelf(sr_, 2500.0, bright ? 6.0 : 0.0);
        gain_.setTarget(dbToGain(p(0)));
        for (std::size_t i = 0; i < f.n; ++i) {
            const float g = gain_.next();
            for (int c = 0; c < 2; ++c)
                f.ch[c][i] = shelf_[c].process(f.ch[c][i]) * g;
        }
    }

private:
    double sr_ = 48000.0;
    std::array<Biquad, 2> shelf_;
    Smoothed gain_;
};

// ---------------------------------------------------------------------------------------------
// Verdant Drive: mid-hump overdrive
// ---------------------------------------------------------------------------------------------
constexpr std::array kOdParams{
    ParamInfo{"drive", "Drive", 0.0f, 10.0f, 5.0f, ""},
    ParamInfo{"tone", "Tone", 0.0f, 10.0f, 5.0f, ""},
    ParamInfo{"level", "Level", 0.0f, 10.0f, 5.0f, ""},
};
constexpr DeviceInfo kOd{"rig.pedal.verdant-drive", "Verdant Drive", DeviceKind::Pedal, "overdrive",
    "Green op-amp overdrives with soft diode clipping in the feedback loop and a mid-range hump",
    "Smooth, mid-forward overdrive. Lows pass through clean, so it stays tight in front of a driven amp.", kOdParams};

class VerdantDrive final : public Device {
public:
    VerdantDrive() : Device(kOd) {}
    void prepare(double sr, std::uint32_t) override
    {
        sr_ = sr;
        for (int c = 0; c < 2; ++c) {
            hp_[c].setLowpass(sr, 720.0);   // clipping path only sees content above ~720 Hz
            os_[c].prepare(sr);
        }
        reset();
    }
    void reset() noexcept override
    {
        for (int c = 0; c < 2; ++c) { hp_[c].reset(); tone_[c].reset(); os_[c].reset(); }
    }
    void process(std::span<float> l, std::span<float> r) noexcept override
    {
        auto f = frame(l, r);
        const float k = knob01(p(0));
        const float g = dbToGain(12.0f + 30.0f * k);
        const float out = levelGain(p(2)) * 0.8f;
        for (int c = 0; c < 2; ++c) tone_[c].lowpass(sr_, expMap(knob01(p(1)), 800.0f, 6500.0f), 0.6);
        for (std::size_t i = 0; i < f.n; ++i) {
            for (int c = 0; c < 2; ++c) {
                const float x = f.ch[c][i];
                // Non-inverting stage: output = input + clipped(gain * high-passed input).
                const float clipped = os_[c].process(hp_[c].highpass(x) * g, [](float u) { return 0.6f * diodeClip(u); });
                f.ch[c][i] = tone_[c].process(0.6f * x + clipped) * out;
            }
        }
    }

private:
    double sr_ = 48000.0;
    std::array<OnePole, 2> hp_;
    std::array<Biquad, 2> tone_;
    std::array<Oversampler4x, 2> os_;
};

// ---------------------------------------------------------------------------------------------
// Crimson Grit: hard-clipping distortion
// ---------------------------------------------------------------------------------------------
constexpr std::array kDistParams{
    ParamInfo{"distortion", "Distortion", 0.0f, 10.0f, 6.0f, ""},
    ParamInfo{"filter", "Filter", 0.0f, 10.0f, 4.0f, ""},
    ParamInfo{"volume", "Volume", 0.0f, 10.0f, 5.0f, ""},
};
constexpr DeviceInfo kDist{"rig.pedal.crimson-grit", "Crimson Grit", DeviceKind::Pedal, "distortion",
    "High-gain op-amp distortions with hard diode clipping and a reversed low-pass 'filter' knob",
    "Raw, aggressive distortion. Turn Filter up to darken it, as on the classic boxes.", kDistParams};

class CrimsonGrit final : public Device {
public:
    CrimsonGrit() : Device(kDist) {}
    void prepare(double sr, std::uint32_t) override
    {
        sr_ = sr;
        for (int c = 0; c < 2; ++c) { hp_[c].setLowpass(sr, 60.0); os_[c].prepare(sr); }
        reset();
    }
    void reset() noexcept override
    {
        for (int c = 0; c < 2; ++c) { hp_[c].reset(); bw_[c].reset(); filt_[c].reset(); os_[c].reset(); }
    }
    void process(std::span<float> l, std::span<float> r) noexcept override
    {
        auto f = frame(l, r);
        const float g = dbToGain(10.0f + 42.0f * knob01(p(0)));
        // Op-amp gain-bandwidth: more gain, less top end before the diodes.
        const float bw = std::clamp(1.0e6f / g, 1500.0f, 20000.0f);
        const float fc = expMap(1.0f - knob01(p(1)), 500.0f, 12000.0f);
        const float out = levelGain(p(2)) * 0.5f;
        for (int c = 0; c < 2; ++c) { bw_[c].setLowpass(sr_, bw); filt_[c].setLowpass(sr_, fc); }
        for (std::size_t i = 0; i < f.n; ++i) {
            for (int c = 0; c < 2; ++c) {
                const float pre = bw_[c].lowpass(hp_[c].highpass(f.ch[c][i]) * g);
                const float y = os_[c].process(pre, [](float u) { return hardClip(diodeClip(u * 2.0f) * 1.4f, 0.9f); });
                f.ch[c][i] = filt_[c].lowpass(y) * out;
            }
        }
    }

private:
    double sr_ = 48000.0;
    std::array<OnePole, 2> hp_, bw_, filt_;
    std::array<Oversampler4x, 2> os_;
};

// ---------------------------------------------------------------------------------------------
// Orbit Fuzz: two-transistor fuzz
// ---------------------------------------------------------------------------------------------
constexpr std::array kFuzzParams{
    ParamInfo{"fuzz", "Fuzz", 0.0f, 10.0f, 7.0f, ""},
    ParamInfo{"bias", "Bias", 0.0f, 10.0f, 7.0f, ""},
    ParamInfo{"tone", "Tone", 0.0f, 10.0f, 5.0f, ""},
    ParamInfo{"volume", "Volume", 0.0f, 10.0f, 5.0f, ""},
};
constexpr DeviceInfo kFuzz{"rig.pedal.orbit-fuzz", "Orbit Fuzz", DeviceKind::Pedal, "fuzz",
    "Round-enclosure two-transistor fuzzes of the 1960s, with a bias trim for sputtery, gated tones",
    "Thick, woolly fuzz. Lower Bias for a starved, gated sputter.", kFuzzParams};

class OrbitFuzz final : public Device {
public:
    OrbitFuzz() : Device(kFuzz) {}
    void prepare(double sr, std::uint32_t) override
    {
        sr_ = sr;
        for (int c = 0; c < 2; ++c) { hp_[c].setLowpass(sr, 90.0); dc_[c].setLowpass(sr, 20.0); os_[c].prepare(sr); }
        reset();
    }
    void reset() noexcept override
    {
        for (int c = 0; c < 2; ++c) { hp_[c].reset(); dc_[c].reset(); tone_[c].reset(); os_[c].reset(); }
    }
    void process(std::span<float> l, std::span<float> r) noexcept override
    {
        auto f = frame(l, r);
        const float g = dbToGain(14.0f + 40.0f * knob01(p(0)));
        const float dead = (1.0f - knob01(p(1))) * 0.04f; // starved bias = dead zone
        const float out = levelGain(p(3)) * 0.45f;
        for (int c = 0; c < 2; ++c) tone_[c].lowpass(sr_, expMap(knob01(p(2)), 600.0f, 7000.0f), 0.5);
        for (std::size_t i = 0; i < f.n; ++i) {
            for (int c = 0; c < 2; ++c) {
                float x = hp_[c].highpass(f.ch[c][i]);
                x = std::copysign(std::max(std::abs(x) - dead, 0.0f), x);
                const float y = os_[c].process(x * g, [](float u) {
                    // Asymmetric: positive side rounds off, negative side slams into the rail.
                    return u >= 0.0f ? fastTanh(u * 0.8f) : hardClip(u * 1.3f, 0.75f);
                });
                f.ch[c][i] = tone_[c].process(dc_[c].highpass(y)) * out;
            }
        }
    }

private:
    double sr_ = 48000.0;
    std::array<OnePole, 2> hp_, dc_;
    std::array<Biquad, 2> tone_;
    std::array<Oversampler4x, 2> os_;
};

// ---------------------------------------------------------------------------------------------
// Tidepool Chorus
// ---------------------------------------------------------------------------------------------
constexpr std::array kChorusParams{
    ParamInfo{"rate", "Rate", 0.1f, 5.0f, 0.8f, "Hz"},
    ParamInfo{"depth", "Depth", 0.0f, 10.0f, 5.0f, ""},
    ParamInfo{"mix", "Mix", 0.0f, 100.0f, 50.0f, "%"},
};
constexpr DeviceInfo kChorus{"rig.pedal.tidepool-chorus", "Tidepool Chorus", DeviceKind::Pedal, "chorus",
    "Bucket-brigade analog choruses of the late 1970s, widened to stereo",
    "Lush stereo chorus. The left and right voices sweep a quarter cycle apart.", kChorusParams};

class TidepoolChorus final : public Device {
public:
    TidepoolChorus() : Device(kChorus) {}
    void prepare(double sr, std::uint32_t) override
    {
        sr_ = sr;
        for (auto& d : delay_) d.resize(static_cast<std::size_t>(sr * 0.05));
        reset();
    }
    void reset() noexcept override
    {
        for (int c = 0; c < 2; ++c) { delay_[c].reset(); lfo_[c].reset(static_cast<float>(c) * 0.25f); dark_[c].reset(); }
        for (auto& d : dark_) d.setLowpass(sr_, 7000.0); // BBD-style top-end roll-off on the wet path
    }
    void process(std::span<float> l, std::span<float> r) noexcept override
    {
        auto f = frame(l, r);
        const float base = static_cast<float>(sr_ * 0.008);
        const float depth = static_cast<float>(sr_ * 0.004) * knob01(p(1));
        const float wet = p(2) / 100.0f;
        for (std::size_t i = 0; i < f.n; ++i) {
            for (int c = 0; c < 2; ++c) {
                const float x = f.ch[c][i];
                delay_[c].push(x);
                const float d = base + depth * (0.5f + 0.5f * lfo_[c].next(sr_, p(0)));
                const float y = dark_[c].lowpass(delay_[c].read(d));
                f.ch[c][i] = x * (1.0f - 0.5f * wet) + y * wet;
            }
        }
    }

private:
    double sr_ = 48000.0;
    std::array<DelayLine, 2> delay_;
    std::array<Lfo, 2> lfo_;
    std::array<OnePole, 2> dark_;
};

// ---------------------------------------------------------------------------------------------
// Spin Phase: four-stage phaser
// ---------------------------------------------------------------------------------------------
constexpr std::array kPhaserParams{
    ParamInfo{"speed", "Speed", 0.05f, 5.0f, 0.5f, "Hz"},
    ParamInfo{"depth", "Depth", 0.0f, 10.0f, 7.0f, ""},
    ParamInfo{"feedback", "Feedback", 0.0f, 10.0f, 3.0f, ""},
};
constexpr DeviceInfo kPhaser{"rig.pedal.spin-phase", "Spin Phase", DeviceKind::Pedal, "phaser",
    "Single-knob four-stage JFET phasers, with added depth and feedback controls",
    "Swirling four-stage phaser, from slow sweeps to fast warble.", kPhaserParams};

class SpinPhase final : public Device {
public:
    SpinPhase() : Device(kPhaser) {}
    void prepare(double sr, std::uint32_t) override { sr_ = sr; reset(); }
    void reset() noexcept override
    {
        for (int c = 0; c < 2; ++c) { state_[c].fill(0.0f); fb_[c] = 0.0f; lfo_[c].reset(static_cast<float>(c) * 0.15f); }
    }
    void process(std::span<float> l, std::span<float> r) noexcept override
    {
        auto f = frame(l, r);
        const float depth = knob01(p(1));
        const float fb = knob01(p(2)) * 0.7f;
        for (std::size_t i = 0; i < f.n; ++i) {
            for (int c = 0; c < 2; ++c) {
                const float m = 0.5f + 0.5f * lfo_[c].next(sr_, p(0));
                const float fc = expMap(m * depth, 180.0f, 2400.0f);
                const float t = std::tan(kPi * fc / static_cast<float>(sr_));
                const float a = (t - 1.0f) / (t + 1.0f);
                float y = f.ch[c][i] + fb_[c] * fb;
                for (auto& s : state_[c]) {
                    const float out = a * y + s;
                    s = sanitize(y - a * out);
                    y = out;
                }
                fb_[c] = y;
                f.ch[c][i] = 0.5f * (f.ch[c][i] + y);
            }
        }
    }

private:
    double sr_ = 48000.0;
    std::array<std::array<float, 4>, 2> state_{};
    std::array<float, 2> fb_{};
    std::array<Lfo, 2> lfo_;
};

// ---------------------------------------------------------------------------------------------
// Pulse Trem: tremolo
// ---------------------------------------------------------------------------------------------
constexpr std::array kTremParams{
    ParamInfo{"rate", "Rate", 0.5f, 12.0f, 5.0f, "Hz"},
    ParamInfo{"depth", "Depth", 0.0f, 10.0f, 6.0f, ""},
    ParamInfo{"shape", "Shape", 0.0f, 10.0f, 3.0f, ""},
};
constexpr DeviceInfo kTrem{"rig.pedal.pulse-trem", "Pulse Trem", DeviceKind::Pedal, "tremolo",
    "Optical and bias-wobble amp tremolos, from smooth sine to choppy square",
    "Rhythmic volume tremolo. Shape morphs from a smooth sine to a hard chop.", kTremParams};

class PulseTrem final : public Device {
public:
    PulseTrem() : Device(kTrem) {}
    void prepare(double sr, std::uint32_t) override { sr_ = sr; reset(); }
    void reset() noexcept override { lfo_.reset(); }
    void process(std::span<float> l, std::span<float> r) noexcept override
    {
        auto f = frame(l, r);
        const float depth = knob01(p(1));
        const float hard = 1.0f + 8.0f * knob01(p(2));
        const float norm = 1.0f / fastTanh(hard);
        for (std::size_t i = 0; i < f.n; ++i) {
            const float s = fastTanh(lfo_.next(sr_, p(0)) * hard) * norm;
            const float g = 1.0f - depth * (0.5f + 0.5f * s);
            f.ch[0][i] *= g;
            f.ch[1][i] *= g;
        }
    }

private:
    double sr_ = 48000.0;
    Lfo lfo_;
};

// ---------------------------------------------------------------------------------------------
// Ember Echo: analog-voiced delay
// ---------------------------------------------------------------------------------------------
constexpr std::array kDelayParams{
    ParamInfo{"time", "Time", 20.0f, 1500.0f, 380.0f, "ms"},
    ParamInfo{"feedback", "Feedback", 0.0f, 10.0f, 4.0f, ""},
    ParamInfo{"tone", "Tone", 0.0f, 10.0f, 5.0f, ""},
    ParamInfo{"mix", "Mix", 0.0f, 100.0f, 35.0f, "%"},
};
constexpr DeviceInfo kDelay{"rig.pedal.ember-echo", "Ember Echo", DeviceKind::Pedal, "delay",
    "Analog and tape-style echoes whose repeats darken and saturate as they decay",
    "Warm echo up to 1.5 s. Repeats lose top end and saturate softly; changing Time bends the pitch like tape.", kDelayParams};

class EmberEcho final : public Device {
public:
    EmberEcho() : Device(kDelay) {}
    void prepare(double sr, std::uint32_t) override
    {
        sr_ = sr;
        for (auto& d : line_) d.resize(static_cast<std::size_t>(sr * 1.6));
        time_.prepare(sr, 250.0);
        reset();
    }
    void reset() noexcept override
    {
        for (int c = 0; c < 2; ++c) { line_[c].reset(); tone_[c].reset(); hp_[c].reset(); }
        time_.setImmediate(p(0));
    }
    void process(std::span<float> l, std::span<float> r) noexcept override
    {
        auto f = frame(l, r);
        const float fb = knob01(p(1)) * 0.95f;
        const float wet = p(3) / 100.0f;
        for (int c = 0; c < 2; ++c) {
            tone_[c].setLowpass(sr_, expMap(knob01(p(2)), 1200.0f, 9000.0f));
            hp_[c].setLowpass(sr_, 80.0);
        }
        time_.setTarget(p(0));
        const float msToSamples = static_cast<float>(sr_ / 1000.0);
        for (std::size_t i = 0; i < f.n; ++i) {
            const float d = time_.next() * msToSamples;
            for (int c = 0; c < 2; ++c) {
                const float x = f.ch[c][i];
                const float y = line_[c].read(d);
                const float back = fastTanh(hp_[c].highpass(tone_[c].lowpass(y)) * fb * 1.1f) / 1.1f;
                line_[c].push(x + back);
                f.ch[c][i] = x + y * wet;
            }
        }
    }

private:
    double sr_ = 48000.0;
    std::array<DelayLine, 2> line_;
    std::array<OnePole, 2> tone_, hp_;
    Smoothed time_;
};

// ---------------------------------------------------------------------------------------------
// Glasshouse Verb: stereo reverb (Schroeder-Moorer network, public-domain "Freeverb" tunings)
// ---------------------------------------------------------------------------------------------
constexpr std::array kVerbParams{
    ParamInfo{"decay", "Decay", 0.0f, 10.0f, 5.0f, ""},
    ParamInfo{"tone", "Tone", 0.0f, 10.0f, 6.0f, ""},
    ParamInfo{"predelay", "Pre-delay", 0.0f, 100.0f, 15.0f, "ms"},
    ParamInfo{"mix", "Mix", 0.0f, 100.0f, 30.0f, "%"},
};
constexpr DeviceInfo kVerb{"rig.pedal.glasshouse-verb", "Glasshouse Verb", DeviceKind::Pedal, "reverb",
    "Digital hall and room reverb pedals; built on the public-domain Schroeder-Moorer comb and all-pass network",
    "Stereo reverb from small room to long hall, with pre-delay and a tone control for the tail.", kVerbParams};

class GlasshouseVerb final : public Device {
public:
    GlasshouseVerb() : Device(kVerb) {}
    void prepare(double sr, std::uint32_t) override
    {
        sr_ = sr;
        const double scale = sr / 44100.0;
        static constexpr std::array<int, 8> kComb{1116, 1188, 1277, 1356, 1422, 1491, 1557, 1617};
        static constexpr std::array<int, 4> kAp{556, 441, 341, 225};
        constexpr int kSpread = 23;
        for (int c = 0; c < 2; ++c) {
            for (std::size_t k = 0; k < kComb.size(); ++k)
                comb_[c][k].resize(static_cast<std::size_t>((kComb[k] + c * kSpread) * scale));
            for (std::size_t k = 0; k < kAp.size(); ++k)
                ap_[c][k].resize(static_cast<std::size_t>((kAp[k] + c * kSpread) * scale));
        }
        pre_.resize(static_cast<std::size_t>(sr * 0.11));
        reset();
    }
    void reset() noexcept override
    {
        for (int c = 0; c < 2; ++c) {
            for (auto& k : comb_[c]) k.reset();
            for (auto& a : ap_[c]) a.reset();
        }
        pre_.reset();
    }
    void process(std::span<float> l, std::span<float> r) noexcept override
    {
        auto f = frame(l, r);
        const float feedback = 0.70f + 0.28f * knob01(p(0));
        const float damp = 0.05f + 0.6f * (1.0f - knob01(p(1)));
        const float wet = p(3) / 100.0f;
        const float pre = std::max(1.0f, p(2) * static_cast<float>(sr_ / 1000.0));
        for (std::size_t i = 0; i < f.n; ++i) {
            pre_.push((f.ch[0][i] + f.ch[1][i]) * 0.5f);
            const float in = pre_.read(pre) * 0.03f;
            for (int c = 0; c < 2; ++c) {
                float acc = 0.0f;
                for (auto& k : comb_[c]) acc += k.process(in, feedback, damp);
                for (auto& a : ap_[c]) acc = a.process(acc);
                f.ch[c][i] = f.ch[c][i] * (1.0f - 0.5f * wet) + acc * wet;
            }
        }
    }

private:
    struct Comb {
        std::vector<float> buf;
        std::size_t idx = 0;
        float store = 0.0f;
        void resize(std::size_t n) { buf.assign(std::max<std::size_t>(n, 1), 0.0f); idx = 0; }
        void reset() noexcept { std::fill(buf.begin(), buf.end(), 0.0f); store = 0.0f; }
        float process(float x, float fb, float damp) noexcept
        {
            const float y = buf[idx];
            store = sanitize(y * (1.0f - damp) + store * damp);
            buf[idx] = x + store * fb;
            if (++idx == buf.size()) idx = 0;
            return y;
        }
    };
    struct Allpass {
        std::vector<float> buf;
        std::size_t idx = 0;
        void resize(std::size_t n) { buf.assign(std::max<std::size_t>(n, 1), 0.0f); idx = 0; }
        void reset() noexcept { std::fill(buf.begin(), buf.end(), 0.0f); }
        float process(float x) noexcept
        {
            const float b = buf[idx];
            buf[idx] = sanitize(x + b * 0.5f);
            if (++idx == buf.size()) idx = 0;
            return b - x;
        }
    };

    double sr_ = 48000.0;
    std::array<std::array<Comb, 8>, 2> comb_;
    std::array<std::array<Allpass, 4>, 2> ap_;
    DelayLine pre_;
};

// ---------------------------------------------------------------------------------------------
// Fifth Dub: tape generation loss (a worn cassette or VHS copied one too many times)
// ---------------------------------------------------------------------------------------------
constexpr std::array kDubParams{
    ParamInfo{"wow", "Wow", 0.0f, 10.0f, 4.0f, ""},
    ParamInfo{"flutter", "Flutter", 0.0f, 10.0f, 3.0f, ""},
    ParamInfo{"saturate", "Saturate", 0.0f, 10.0f, 4.0f, ""},
    ParamInfo{"failure", "Failure", 0.0f, 10.0f, 2.0f, ""},
    ParamInfo{"hiss", "Hiss", 0.0f, 10.0f, 3.0f, ""},
    ParamInfo{"generation", "Generation", 0.0f, 10.0f, 5.0f, ""},
    ParamInfo{"mix", "Mix", 0.0f, 100.0f, 100.0f, "%"},
};
constexpr DeviceInfo kDub{"rig.pedal.fifth-dub", "Fifth Dub", DeviceKind::Pedal, "lo-fi tape",
    "Lo-fi 'generation loss' pedals that model audio dubbed again and again onto worn cassette or VHS tape",
    "Worn-tape degradation: slow wow and fast flutter bend the pitch, the tape saturates, the bandwidth "
    "narrows with each Generation, hiss creeps in, and Failure adds dropouts where the tape is creased.", kDubParams};

class FifthDub final : public Device {
public:
    FifthDub() : Device(kDub) {}

    void prepare(double sr, std::uint32_t) override
    {
        sr_ = sr;
        for (auto& d : line_) d.resize(static_cast<std::size_t>(sr * 0.05));
        dropGain_.prepare(sr, 15.0);
        reset();
    }

    void reset() noexcept override
    {
        for (int c = 0; c < 2; ++c) {
            line_[c].reset(); hp_[c].reset(); lp1_[c].reset(); lp2_[c].reset(); bump_[c].reset(); dc_[c].reset();
            hissLp_[c].reset(); hissHp_[c].reset();
        }
        flutter_.reset(0.0f);
        wowValue_ = wowTarget_ = 0.0f;
        wowCountdown_ = 0;
        dropCountdown_ = static_cast<std::int64_t>(sr_);
        dropRemaining_ = 0;
        dropGain_.setImmediate(1.0f);
        lastGeneration_ = -1.0f;
    }

    void process(std::span<float> l, std::span<float> r) noexcept override
    {
        auto f = frame(l, r);
        const float wowDepth = knob01(p(0)) * static_cast<float>(sr_ * 0.0035);     // up to 3.5 ms of drift
        const float flutterDepth = knob01(p(1)) * static_cast<float>(sr_ * 0.00025); // up to 0.25 ms, fast
        const float drive = 1.0f + 5.0f * knob01(p(2));
        const float failure = knob01(p(3));
        const float hiss = knob01(p(4)) * knob01(p(4)) * 0.03f;
        const float wet = p(6) / 100.0f;
        updateTone(knob01(p(5)));

        const float base = static_cast<float>(sr_ * 0.006) + wowDepth; // keep the read point behind the write point
        const float wowSmooth = 1.0f - std::exp(-2.0f * kPi * 1.5f / static_cast<float>(sr_));
        const float norm = 1.0f / drive; // unity for quiet signals, so Saturate changes tone, not level

        for (std::size_t i = 0; i < f.n; ++i) {
            // Wow: a slowly wandering random target, smoothed, so the pitch drifts unevenly.
            if (--wowCountdown_ <= 0) {
                wowTarget_ = random();
                wowCountdown_ = static_cast<std::int64_t>(sr_ * (0.25 + 0.5 * (0.5 + 0.5 * random())));
            }
            wowValue_ += (wowTarget_ - wowValue_) * wowSmooth;
            const float flutterHz = 7.0f + 1.5f * wowValue_;
            const float delay = base + wowDepth * wowValue_ + flutterDepth * flutter_.next(sr_, flutterHz);

            // Failure: occasional dropouts where the oxide is worn or the tape is creased.
            if (failure > 0.0f) {
                if (dropRemaining_ > 0) {
                    if (--dropRemaining_ == 0) dropGain_.setTarget(1.0f);
                } else if (--dropCountdown_ <= 0) {
                    const float depth = 0.15f + 0.7f * (0.5f + 0.5f * random()) * (1.0f - 0.6f * failure);
                    dropGain_.setTarget(depth);
                    dropRemaining_ = static_cast<std::int64_t>(sr_ * (0.02 + 0.13 * (0.5 + 0.5 * random())));
                    // More failure, more often: every ~6 s at 1, a few per second at 10.
                    const double meanGap = 6.0 / (0.3 + 9.7 * failure);
                    dropCountdown_ = static_cast<std::int64_t>(sr_ * meanGap * (0.3 + 1.4 * (0.5 + 0.5 * random())));
                }
            } else {
                dropGain_.setTarget(1.0f);
            }
            const float drop = dropGain_.next();

            const float noise = random();
            for (int c = 0; c < 2; ++c) {
                const float x = f.ch[c][i];
                line_[c].push(x);
                float y = line_[c].read(delay + static_cast<float>(c) * 0.5f);
                y = fastTanh(y * drive) * norm;                       // tape saturation
                y = bump_[c].process(hp_[c].process(y));             // low cut and head bump
                y = lp2_[c].process(lp1_[c].process(y));             // bandwidth shrinks per generation
                y = y * drop;
                y += hissHp_[c].highpass(hissLp_[c].lowpass(noise)) * hiss;
                y = dc_[c].highpass(y);
                f.ch[c][i] = x * (1.0f - wet) + y * wet;
            }
        }
    }

private:
    void updateTone(float generation) noexcept
    {
        if (generation == lastGeneration_) return;
        lastGeneration_ = generation;
        // First generation: 14 kHz and tight lows. Tenth: a muffled 2.8 kHz with thin lows.
        const float lpHz = expMap(1.0f - generation, 2800.0f, 14000.0f);
        const float hpHz = 40.0f + 110.0f * generation;
        for (int c = 0; c < 2; ++c) {
            hp_[c].highpass(sr_, hpHz, 0.7);
            bump_[c].peak(sr_, hpHz * 2.2, 1.0, 2.5);
            lp1_[c].lowpass(sr_, lpHz, 0.7);
            lp2_[c].lowpass(sr_, lpHz * 1.15, 0.55);
            hissLp_[c].setLowpass(sr_, std::min(9000.0f, lpHz));
            hissHp_[c].setLowpass(sr_, 1500.0);
            dc_[c].setLowpass(sr_, 10.0);
        }
    }

    /// Uniform in [-1, 1). xorshift32: no allocation, no locks.
    float random() noexcept
    {
        rng_ ^= rng_ << 13;
        rng_ ^= rng_ >> 17;
        rng_ ^= rng_ << 5;
        return static_cast<float>(rng_ >> 8) / 8388608.0f - 1.0f;
    }

    double sr_ = 48000.0;
    std::array<DelayLine, 2> line_;
    std::array<Biquad, 2> hp_, bump_, lp1_, lp2_;
    std::array<OnePole, 2> hissLp_, hissHp_, dc_;
    Lfo flutter_;
    Smoothed dropGain_;
    float wowValue_ = 0.0f, wowTarget_ = 0.0f, lastGeneration_ = -1.0f;
    std::int64_t wowCountdown_ = 0, dropCountdown_ = 0, dropRemaining_ = 0;
    std::uint32_t rng_ = 0x9E3779B9u;
};

constexpr std::array<const DeviceInfo*, 12> kPedals{&kGate, &kComp, &kBoost, &kOd, &kDist, &kFuzz,
                                                    &kChorus, &kPhaser, &kTrem, &kDelay, &kVerb, &kDub};

} // namespace

namespace detail {

std::span<const DeviceInfo* const> pedalInfos() { return kPedals; }

std::unique_ptr<Device> createPedal(const DeviceInfo& info)
{
    if (&info == &kGate) return std::make_unique<HushGate>();
    if (&info == &kComp) return std::make_unique<VelvetSqueeze>();
    if (&info == &kBoost) return std::make_unique<CleanLift>();
    if (&info == &kOd) return std::make_unique<VerdantDrive>();
    if (&info == &kDist) return std::make_unique<CrimsonGrit>();
    if (&info == &kFuzz) return std::make_unique<OrbitFuzz>();
    if (&info == &kChorus) return std::make_unique<TidepoolChorus>();
    if (&info == &kPhaser) return std::make_unique<SpinPhase>();
    if (&info == &kTrem) return std::make_unique<PulseTrem>();
    if (&info == &kDelay) return std::make_unique<EmberEcho>();
    if (&info == &kVerb) return std::make_unique<GlasshouseVerb>();
    if (&info == &kDub) return std::make_unique<FifthDub>();
    return nullptr;
}

} // namespace detail
} // namespace freestudio::rig
