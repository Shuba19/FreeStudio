#include "freestudio/studio/SampleBank.hpp"

#include "freestudio/io/WavReader.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <numbers>

namespace freestudio::studio {

namespace {

constexpr double kRate = 48000.0;
constexpr double kTau = 2.0 * std::numbers::pi;

constexpr std::array kBuiltins{
    BuiltinSound{"builtin:kick", "Kick", "Drums"},      BuiltinSound{"builtin:kick2", "Kick 2", "Drums"},
    BuiltinSound{"builtin:snare", "Snare", "Drums"},    BuiltinSound{"builtin:rim", "Rim", "Drums"},
    BuiltinSound{"builtin:clap", "Clap", "Drums"},      BuiltinSound{"builtin:snap", "Snap", "Drums"},
    BuiltinSound{"builtin:hat", "Hat closed", "Drums"}, BuiltinSound{"builtin:openhat", "Hat open", "Drums"},
    BuiltinSound{"builtin:perc", "Perc", "Drums"},      BuiltinSound{"builtin:perc2", "Perc 2", "Drums"},
    BuiltinSound{"builtin:tom", "Tom", "Drums"},        BuiltinSound{"builtin:crash", "Crash", "Drums"},
    BuiltinSound{"builtin:vox", "Vox chop", "FX"},      BuiltinSound{"builtin:riser", "Riser", "FX"},
    BuiltinSound{"builtin:impact", "Impact", "FX"},     BuiltinSound{"builtin:crackle", "Vinyl crackle", "FX"},
};

struct Noise {
    std::uint32_t s = 0x9E3779B9u;
    double operator()()
    {
        s ^= s << 13;
        s ^= s >> 17;
        s ^= s << 5;
        return static_cast<double>(s) / 2147483648.0 - 1.0;
    }
};

/// Two-pole state-variable filter for shaping noise.
struct Svf {
    double low = 0, band = 0;
    double f, q;
    Svf(double hz, double res) : f(2.0 * std::sin(std::numbers::pi * std::min(hz, kRate / 6.5) / kRate)), q(1.0 / res) {}
    void run(double x)
    {
        for (int i = 0; i < 2; ++i) {   // two passes keep it stable up to ~8 kHz
            low += 0.5 * f * band;
            high = x - low - q * band;
            band += 0.5 * f * high;
        }
    }
    double high = 0;
};

template <typename F>
std::shared_ptr<const Sample> make(double seconds, double peak, F&& f)
{
    auto s = std::make_shared<Sample>();
    s->sampleRate = kRate;
    const auto n = static_cast<std::size_t>(seconds * kRate);
    s->left.resize(n);
    s->right.resize(n);
    double top = 1e-9;
    std::vector<std::pair<double, double>> raw(n);
    for (std::size_t i = 0; i < n; ++i) {
        const double t = static_cast<double>(i) / kRate;
        const double tail = std::min(1.0, static_cast<double>(n - i) / (0.005 * kRate));   // no click at the end
        const std::pair<double, double> v = f(t);
        raw[i] = {v.first * tail, v.second * tail};
        top = std::max({top, std::abs(raw[i].first), std::abs(raw[i].second)});
    }
    for (std::size_t i = 0; i < n; ++i) {
        s->left[i] = static_cast<float>(raw[i].first / top * peak);
        s->right[i] = static_cast<float>(raw[i].second / top * peak);
    }
    return s;
}

double decay(double t, double seconds) { return std::exp(-t / seconds); }

std::shared_ptr<const Sample> kick(double base, double sweep, double length, double click)
{
    Noise n;
    double phase = 0;
    return make(length * 4, 0.95, [=](double t) mutable {
        phase += kTau * (base + sweep * decay(t, 0.018) + sweep * 0.25 * decay(t, 0.07)) / kRate;
        const double body = std::tanh(1.8 * std::sin(phase)) * decay(t, length);
        const double v = body + click * n() * decay(t, 0.002);
        return std::pair{v, v};
    });
}

std::shared_ptr<const Sample> hat(double seconds, double length)
{
    // Six detuned squares through a high-pass: the classic drum-machine cymbal.
    static constexpr double kHz[6] = {263, 400, 421, 474, 587, 845};
    std::array<double, 6> ph{};
    Noise n;
    Svf hp(7200, 0.9), hp2(7200, 0.8);
    return make(length, 0.7, [=](double t) mutable {
        double x = 0;
        for (std::size_t i = 0; i < 6; ++i) {
            ph[i] = std::fmod(ph[i] + kHz[i] * 1.5 / kRate, 1.0);
            x += ph[i] < 0.5 ? 1.0 : -1.0;
        }
        hp.run(x / 6.0 + 0.5 * n());
        hp2.run(hp.high);
        const double v = hp2.high * decay(t, seconds) * std::min(1.0, t / 0.0005);
        return std::pair{v, v};
    });
}

std::shared_ptr<const Sample> tonal(double hz, double hz2, double sweep, double length, double noise)
{
    Noise n;
    double a = 0, b = 0;
    return make(length * 5, 0.85, [=](double t) mutable {
        const double bend = 1.0 + sweep * decay(t, 0.02);
        a += kTau * hz * bend / kRate;
        b += kTau * hz2 * bend / kRate;
        const double v = (std::sin(a) + 0.6 * std::sin(b)) * decay(t, length) + noise * n() * decay(t, 0.004);
        return std::pair{v, v};
    });
}

std::shared_ptr<const Sample> clap(double tail, double hz, int bursts)
{
    Noise nl, nr;
    nr.s = 0x1234567u;
    Svf fl(hz, 1.6), fr(hz * 1.04, 1.6);
    return make(tail * 6, 0.9, [=](double t) mutable {
        double env = 0;
        for (int i = 0; i < bursts; ++i) {
            const double at = i * 0.011;
            if (t >= at)
                env = std::max(env, decay(t - at, i + 1 == bursts ? tail : 0.004));
        }
        const double c = nl();
        fl.run(c * 0.8 + nr() * 0.2);
        fr.run(c * 0.8 - nr() * 0.2);
        return std::pair{fl.band * env, fr.band * env};
    });
}

std::shared_ptr<const Sample> synthesize(std::string_view uri)
{
    if (uri == "builtin:kick")
        return kick(47, 210, 0.16, 0.25);
    if (uri == "builtin:kick2")
        return kick(56, 330, 0.09, 0.5);
    if (uri == "builtin:snare") {
        Noise nl, nr;
        nr.s = 0xBEEF1234u;
        Svf fl(1900, 0.8), fr(1950, 0.8);
        double a = 0, b = 0;
        return make(0.45, 0.9, [=](double t) mutable {
            a += kTau * (185 + 90 * decay(t, 0.012)) / kRate;
            b += kTau * (331 + 90 * decay(t, 0.012)) / kRate;
            const double body = (std::sin(a) + 0.5 * std::sin(b)) * decay(t, 0.055);
            fl.run(nl());
            fr.run(nr());
            const double env = 0.75 * decay(t, 0.085);
            return std::pair{body * 0.8 + (fl.high + fl.band) * env, body * 0.8 + (fr.high + fr.band) * env};
        });
    }
    if (uri == "builtin:rim")
        return tonal(1680, 2480, 0.1, 0.014, 0.4);
    if (uri == "builtin:clap")
        return clap(0.09, 1350, 4);
    if (uri == "builtin:snap")
        return clap(0.035, 2400, 2);
    if (uri == "builtin:hat")
        return hat(0.028, 0.16);
    if (uri == "builtin:openhat")
        return hat(0.19, 0.75);
    if (uri == "builtin:crash")
        return hat(0.65, 2.4);
    if (uri == "builtin:perc")
        return tonal(540, 812, 0.05, 0.06, 0.05);
    if (uri == "builtin:perc2")
        return tonal(860, 1290, 0.4, 0.035, 0.1);
    if (uri == "builtin:tom")
        return tonal(96, 148, 0.7, 0.16, 0.05);
    if (uri == "builtin:vox") {
        // A sung "ah": a buzzy source through three vowel formants, with a little vibrato.
        Svf f1(730, 9), f2(1090, 11), f3(2440, 13), g1(735, 9), g2(1110, 11), g3(2500, 13);
        double ph = 0;
        Noise n;
        return make(0.55, 0.85, [=](double t) mutable {
            const double hz = 174.6 * (1.0 + 0.012 * std::sin(kTau * 5.5 * t) - 0.06 * decay(t, 0.03));
            ph = std::fmod(ph + hz / kRate, 1.0);
            const double src = (2.0 * ph - 1.0) + 0.06 * n();
            f1.run(src); f2.run(src); f3.run(src);
            g1.run(src); g2.run(src); g3.run(src);
            const double env = std::min(1.0, t / 0.015) * decay(std::max(0.0, t - 0.18), 0.12);
            return std::pair{(f1.band + 0.6 * f2.band + 0.3 * f3.band) * env, (g1.band + 0.6 * g2.band + 0.3 * g3.band) * env};
        });
    }
    if (uri == "builtin:riser") {
        Noise nl, nr;
        nr.s = 0xCAFE4321u;
        double ll = 0, lr = 0, ph = 0;
        return make(1.75, 0.6, [=](double t) mutable {
            const double k = t / 1.75;
            const double c = 0.01 + 0.45 * k * k;
            ll += c * (nl() - ll);
            lr += c * (nr() - lr);
            ph += kTau * (180 + 900 * k * k) / kRate;
            const double tone = 0.18 * std::sin(ph);
            return std::pair{(ll + tone) * k * k, (lr + tone) * k * k};
        });
    }
    if (uri == "builtin:impact") {
        Noise nl, nr;
        nr.s = 0xFACE8765u;
        double ll = 0, lr = 0, ph = 0;
        return make(2.4, 0.9, [=](double t) mutable {
            const double c = 0.03 + 0.4 * decay(t, 0.06);
            ll += c * (nl() - ll);
            lr += c * (nr() - lr);
            ph += kTau * (38 + 70 * decay(t, 0.05)) / kRate;
            const double boom = std::sin(ph) * decay(t, 0.45);
            return std::pair{boom + ll * decay(t, 0.4), boom + lr * decay(t, 0.4)};
        });
    }
    if (uri == "builtin:crackle") {
        Noise n, pick;
        pick.s = 0x51ED270Bu;
        double pop = 0, side = 0, lp = 0;
        return make(4.0, 0.35, [=](double) mutable {
            if (pick() > 0.9996) {
                pop = 0.4 + 0.6 * std::abs(pick());
                side = pick() * 0.5;
            }
            pop *= 0.93;
            lp += 0.05 * (n() - lp);
            const double c = pop * n();
            return std::pair{c * (1 - side) + lp * 0.12, c * (1 + side) + lp * 0.12};
        });
    }
    return nullptr;
}

} // namespace

std::span<const BuiltinSound> SampleBank::builtins() { return kBuiltins; }

std::shared_ptr<const Sample> SampleBank::get(const std::string& source, std::string* error)
{
    if (const auto it = loaded_.find(source); it != loaded_.end())
        return it->second;

    std::shared_ptr<const Sample> result;
    if (source.starts_with("builtin:")) {
        result = synthesize(source);
        if (!result && error)
            *error = "there is no built-in sound called " + source;
    } else {
        std::string why;
        if (auto wav = io::readWav(source, &why); wav && !wav->left.empty() && wav->sampleRate > 0) {
            auto s = std::make_shared<Sample>();
            s->left = std::move(wav->left);
            s->right = std::move(wav->right);
            s->right.resize(s->left.size());
            s->sampleRate = wav->sampleRate;
            result = std::move(s);
        } else if (error) {
            *error = why.empty() ? "the file has no audio" : why;
        }
    }
    if (result)
        loaded_[source] = result;
    return result;
}

std::string sampleDisplayName(const std::string& source)
{
    for (const auto& b : kBuiltins)
        if (b.uri == source)
            return std::string(b.name);
    return std::filesystem::path(source).stem().string();
}

} // namespace freestudio::studio
