#include "Voices.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace freestudio::studio {

namespace {
constexpr double kTau = 2.0 * std::numbers::pi;

double keyHz(double key) noexcept { return 440.0 * std::pow(2.0, (key - 69.0) / 12.0); }

/// Saw without the harsh aliasing of a naive one (polyBLEP).
float saw(double& phase, double inc) noexcept
{
    phase += inc;
    if (phase >= 1.0)
        phase -= 1.0;
    double v = 2.0 * phase - 1.0;
    if (phase < inc) {
        const double t = phase / inc;
        v -= t + t - t * t - 1.0;
    } else if (phase > 1.0 - inc) {
        const double t = (phase - 1.0) / inc;
        v -= t * t + t + t + 1.0;
    }
    return static_cast<float>(v);
}
} // namespace

float VoicePool::perSample(float seconds) const noexcept
{
    return std::exp(-1.0f / (std::max(seconds, 0.0005f) * static_cast<float>(sampleRate_)));
}

void VoicePool::prepare(double sampleRate) noexcept
{
    sampleRate_ = sampleRate;
    for (auto& v : voices_)
        v.active = false;
}

VoicePool::Voice& VoicePool::allocate() noexcept
{
    Voice* oldest = &voices_[0];
    for (auto& v : voices_) {
        if (!v.active)
            return v;
        if (v.age < oldest->age)
            oldest = &v;
    }
    return *oldest;
}

void VoicePool::start(const NoteStart& n, const VoiceSetup& s) noexcept
{
    if (s.instrument == Instrument::Plugin || (s.instrument == Instrument::Sampler && !s.sample))
        return;
    if (s.chokeGroup > 0)
        cutGroup(s.chokeGroup, n.channel, n.frame);

    const double key = static_cast<double>(n.key) + static_cast<double>(s.pitch);
    if (n.slide && s.instrument != Instrument::Sampler) {
        // A slide bends the note that is already sounding and takes over its length.
        Voice* last = nullptr;
        for (auto& v : voices_)
            if (v.active && v.channel == n.channel && !v.cutting && v.cutIn < 0 && (!last || v.age > last->age))
                last = &v;
        if (last) {
            last->slideIn = static_cast<std::int32_t>(n.frame);
            last->slideHz = keyHz(key);
            last->slideKey = n.key;
            last->slideOff = n.lengthFrames;
            return;
        }
    }
    // An 808 is one string: a new note ends the previous one. Repeated hits of a one-shot
    // also replace each other, which keeps fast rolls tight.
    if (s.instrument == Instrument::Bass808 || (s.instrument == Instrument::Sampler && s.oneShot))
        cut(n.channel, n.frame);

    Voice& v = allocate();
    v = Voice{};
    v.active = true;
    v.instrument = s.instrument;
    v.channel = n.channel;
    v.key = n.key;
    v.group = s.chokeGroup;
    v.age = ++counter_;
    v.startIn = n.frame;
    v.offIn = n.lengthFrames;
    v.velocity = n.velocity * (0.35f + 0.65f * n.velocity);   // softer hits are clearly softer
    v.tone = s.tone;
    v.env = 1.0f;
    v.cut = perSample(0.0025f);
    switch (s.instrument) {
    case Instrument::Sampler:
        v.sample = s.sample;
        v.oneShot = s.oneShot;
        v.step = s.sample->sampleRate / sampleRate_ * std::pow(2.0, (key - 60.0) / 12.0);
        v.release = perSample(0.01f + 0.5f * s.decay * s.decay);
        break;
    case Instrument::Bass808:
        v.oneShot = false;
        v.hz = v.hzTarget = keyHz(key);
        v.pitchEnv = 1.0f;
        v.envStep = perSample(0.15f + 2.2f * s.decay * s.decay);
        v.release = perSample(0.035f);
        break;
    case Instrument::Pluck:
        v.oneShot = false;
        v.hz = v.hzTarget = keyHz(key);
        v.phase[1] = 0.37;
        v.filterEnv = 1.0f;
        v.envStep = perSample(0.08f + 1.8f * s.decay * s.decay);
        v.release = perSample(0.09f);
        break;
    case Instrument::Plugin: break;
    }
}

void VoicePool::release(int channel, int key, std::uint32_t frame) noexcept
{
    for (auto& v : voices_)
        if (v.active && v.offIn == kHeld && !v.releasing && v.channel == channel && (key < 0 || v.key == key))
            v.offIn = static_cast<std::int32_t>(frame);
}

void VoicePool::cut(int channel, std::uint32_t frame, int exceptChannel) noexcept
{
    for (auto& v : voices_)
        if (v.active && (channel < 0 || v.channel == channel) && v.channel != exceptChannel && !v.cutting && v.cutIn < 0)
            v.cutIn = static_cast<std::int32_t>(frame);
}

void VoicePool::cutGroup(int group, int exceptChannel, std::uint32_t frame) noexcept
{
    for (auto& v : voices_)
        if (v.active && v.group == group && v.channel != exceptChannel && !v.cutting && v.cutIn < 0)
            v.cutIn = static_cast<std::int32_t>(frame);
}

bool VoicePool::anyActive() const noexcept
{
    return std::any_of(voices_.begin(), voices_.end(), [](const Voice& v) { return v.active; });
}

bool VoicePool::render(int channel, float* left, float* right, std::uint32_t frames, const float from[2],
                       const float to[2]) noexcept
{
    bool sounded = false;
    const float ramp[2] = {(to[0] - from[0]) / static_cast<float>(frames), (to[1] - from[1]) / static_cast<float>(frames)};
    const float pitchDecay = perSample(0.022f), filterDecay = perSample(0.12f);
    const double glide = 1.0 - static_cast<double>(perSample(0.028f));
    const auto sr = static_cast<float>(sampleRate_);

    for (auto& v : voices_) {
        if (v.channel != channel || !v.active)   // in this order: other channels may be rendering right now
            continue;
        sounded = true;
        for (std::uint32_t i = 0; i < frames; ++i) {
            if (v.cutIn >= 0 && v.cutIn-- == 0) {
                v.cutting = true;
                v.cutIn = -1;
            }
            if (v.startIn > 0) {
                --v.startIn;
                if (v.cutting) {   // cut before it was heard
                    v.active = false;
                    break;
                }
                continue;
            }
            if (v.slideIn >= 0 && v.slideIn-- == 0) {
                v.slideIn = -1;
                v.hzTarget = v.slideHz;
                v.key = v.slideKey;
                v.offIn = v.slideOff;
                v.releasing = false;
            }
            if (v.offIn > 0)
                --v.offIn;
            else if (v.offIn == 0 && !v.oneShot && v.slideIn < 0)
                v.releasing = true;

            float l = 0.0f, r = 0.0f;
            switch (v.instrument) {
            case Instrument::Sampler: {
                const auto idx = static_cast<std::size_t>(v.pos);
                const auto& sl = v.sample->left;
                const auto& sr2 = v.sample->right;
                if (idx + 1 >= sl.size()) {
                    v.active = false;
                    break;
                }
                const auto t = static_cast<float>(v.pos - static_cast<double>(idx));
                l = sl[idx] + (sl[idx + 1] - sl[idx]) * t;
                r = sr2[idx] + (sr2[idx + 1] - sr2[idx]) * t;
                v.pos += v.step;
                break;
            }
            case Instrument::Bass808: {
                v.hz += (v.hzTarget - v.hz) * glide;
                v.pitchEnv *= pitchDecay;
                v.phase[0] += kTau * v.hz * (1.0 + 2.2 * static_cast<double>(v.pitchEnv)) / sampleRate_;
                if (v.phase[0] > kTau)
                    v.phase[0] -= kTau;
                const float drive = 1.0f + 5.0f * v.tone * v.tone;
                l = std::tanh(drive * static_cast<float>(std::sin(v.phase[0]))) / std::tanh(drive) * 0.8f;
                r = l;
                v.env *= v.envStep;
                break;
            }
            case Instrument::Pluck: {
                v.hz += (v.hzTarget - v.hz) * glide;
                const double inc = v.hz / sampleRate_;
                const float a = saw(v.phase[0], inc * 0.9965), b = saw(v.phase[1], inc * 1.0035);
                v.filterEnv *= filterDecay;
                const float hz = std::min(sr / 7.0f, 250.0f + 5200.0f * v.tone * (0.25f + 1.6f * v.filterEnv * v.velocity));
                const float f = 2.0f * std::sin(std::numbers::pi_v<float> * hz / sr);
                const float in[2] = {0.65f * a + 0.35f * b, 0.35f * a + 0.65f * b};
                for (int c = 0; c < 2; ++c) {
                    v.low[c] += f * v.band[c];
                    v.band[c] += f * (in[c] - v.low[c] - 0.7f * v.band[c]);
                }
                l = v.low[0] * 0.42f;
                r = v.low[1] * 0.42f;
                v.env *= v.envStep;
                break;
            }
            case Instrument::Plugin: break;
            }
            if (!v.active)
                break;
            if (v.releasing)
                v.env *= v.release;
            if (v.cutting)
                v.env *= v.cut;
            const float amp = v.env * v.velocity;
            left[i] += l * amp * (from[0] + ramp[0] * static_cast<float>(i));
            right[i] += r * amp * (from[1] + ramp[1] * static_cast<float>(i));
            if (v.env < 1e-4f) {
                v.active = false;
                break;
            }
        }
    }
    return sounded;
}

} // namespace freestudio::studio
