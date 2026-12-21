#include "freestudio/midi/PadEngineNode.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace freestudio::midi {

namespace {
/// One synthesized sound per channel (0-15, repeating). Rough GM-drum stand-ins for keys 36-51.
struct KitSound {
    float freq, freqEnd, pitchDecayMs, decayMs, noise, noiseTone;
};
constexpr KitSound kKit[16] = {
    {150, 45, 40, 380, 0.00f, 1.0f},   // 36 kick
    {420, 380, 5, 60, 0.35f, 0.8f},    // 37 rim
    {200, 170, 15, 180, 0.65f, 0.6f},  // 38 snare
    {900, 800, 5, 160, 0.95f, 0.5f},   // 39 clap
    {230, 190, 15, 220, 0.6f, 0.5f},   // 40 snare 2
    {90, 70, 60, 350, 0.05f, 1.0f},    // 41 low tom
    {8000, 8000, 1, 45, 1.0f, 0.15f},  // 42 closed hat
    {120, 95, 60, 320, 0.05f, 1.0f},   // 43 tom
    {8000, 8000, 1, 70, 1.0f, 0.2f},   // 44 pedal hat
    {150, 120, 60, 300, 0.05f, 1.0f},  // 45 tom
    {8000, 8000, 1, 420, 1.0f, 0.2f},  // 46 open hat
    {185, 150, 60, 280, 0.05f, 1.0f},  // 47 tom
    {6000, 6000, 1, 900, 1.0f, 0.3f},  // 48 crash-ish
    {220, 180, 60, 260, 0.05f, 1.0f},  // 49 tom
    {55, 50, 30, 900, 0.0f, 1.0f},     // 50 808 sub
    {5000, 5000, 1, 700, 1.0f, 0.35f}, // 51 ride-ish
};
} // namespace

PadEngineNode::PadEngineNode(const ControllerProfile& profile, double bpm) : controller_(profile), bpm_(bpm) {}

void PadEngineNode::prepare(double sampleRate, std::uint32_t /*maxFrames*/)
{
    sampleRate_ = sampleRate;
    for (auto& v : voices_) v.active = false;
}

float PadEngineNode::noise() noexcept
{
    rng_ ^= rng_ << 13;
    rng_ ^= rng_ >> 17;
    rng_ ^= rng_ << 5;
    return static_cast<float>(rng_) / 2147483648.0f - 1.0f;
}

void PadEngineNode::startVoice(const PadEvent& e) noexcept
{
    // Steal a free voice, or the oldest.
    Voice* v = &voices_[0];
    for (auto& c : voices_) {
        if (!c.active) { v = &c; break; }
        if (c.age < v->age) v = &c;
    }
    // The test kit picks the sound by channel and pitches it by how far the key is from
    // the channel's default key (36 + channel), so 16 levels in pitch mode sounds right.
    const int ch = e.channel < 0 ? 0 : e.channel;
    const auto& s = kKit[static_cast<std::size_t>(ch % 16)];
    const auto sr = static_cast<float>(sampleRate_);
    const float transpose = std::pow(2.0f, static_cast<float>(static_cast<int>(e.key) - (36 + ch)) / 12.0f);
    *v = Voice{};
    v->active = true;
    v->channel = e.channel;
    v->key = e.key;
    v->freq = s.freq * transpose;
    v->freqEnd = s.freqEnd * transpose;
    v->pitchEnv = 1.0f;
    v->pitchDecay = std::exp(-1.0f / (s.pitchDecayMs * 0.001f * sr));
    v->env = 1.0f;
    v->decay = std::exp(-1.0f / (s.decayMs * 0.001f * sr / 4.0f));   // ~ -35 dB at decayMs
    v->amp = 0.5f * e.velocity * e.velocity;
    v->noise = s.noise;
    v->lpCoef = s.noiseTone;
    v->age = ++ageCounter_;
}

void PadEngineNode::chokeVoices(const PadEvent& e) noexcept
{
    for (auto& v : voices_)
        if (v.active && v.channel == e.channel && v.key == e.key && !v.choking) {
            v.choking = true;
            v.release = std::exp(-1.0f / (0.004f * static_cast<float>(sampleRate_)));   // 4 ms fade
        }
}

void PadEngineNode::process(const engine::ProcessContext& ctx, std::span<float> left, std::span<float> right) noexcept
{
    const double ticksPerFrame = static_cast<double>(core::kPpq) * bpm_.load(std::memory_order_relaxed) / 60.0 / ctx.sampleRate;
    const TickPos start = position_.load(std::memory_order_relaxed);
    const TickPos end = start + ticksPerFrame * ctx.frames;

    // MIDI that arrived since the last block lands at the block start. That is up to one
    // block of jitter (2.7 ms at 128/48k); JACK MIDI timestamps remove it later.
    events_.clear();
    while (auto m = midiIn_.pop()) controller_.handle(*m, start, events_);
    controller_.pads().advance(start, end, events_);
    std::sort(events_.begin(), events_.end(), [](const PadEvent& a, const PadEvent& b) { return a.tick < b.tick; });

    std::size_t next = 0;
    const auto twoPi = 2.0 * std::numbers::pi;
    for (std::uint32_t i = 0; i < ctx.frames; ++i) {
        // An event belongs to the frame its tick falls in; [start, end) maps onto 0..frames-1.
        while (next < events_.size() &&
               std::min<double>(ctx.frames - 1, std::floor((events_[next].tick - start) / ticksPerFrame)) <= i) {
            const auto& e = events_[next++];
            if (e.type == PadEvent::Type::NoteOn) {
                startVoice(e);
                hits_.push(e);
            } else if (e.type == PadEvent::Type::Choke) {
                chokeVoices(e);
            }
            // NoteOff: drum one-shots play out; the sampler will honour it per channel setting.
        }
        float sum = 0.0f;
        for (auto& v : voices_) {
            if (!v.active) continue;
            const float f = v.freqEnd + (v.freq - v.freqEnd) * v.pitchEnv;
            v.phase += twoPi * f / ctx.sampleRate;
            if (v.phase > twoPi) v.phase -= twoPi;
            const float tone = static_cast<float>(std::sin(v.phase));
            float n = noise();
            v.lp += v.lpCoef * (n - v.lp);
            n = v.lpCoef < 0.5f ? n - v.lp : v.lp;   // bright sounds use high-passed noise
            sum += v.amp * v.env * ((1.0f - v.noise) * tone + v.noise * n);
            v.env *= v.choking ? v.release : v.decay;
            v.pitchEnv *= v.pitchDecay;
            if (v.env < 1e-4f) v.active = false;
        }
        left[i] += sum;
        right[i] += sum;
    }
    position_.store(end, std::memory_order_relaxed);

    std::array<MidiMessage, kPadsPerBank> leds{};
    const auto n = controller_.collectLedUpdates(leds);
    for (std::size_t k = 0; k < n; ++k) ledOut_.push(leds[k]);
}

} // namespace freestudio::midi
