#include "freestudio/rig/DemoGuitar.hpp"

#include <algorithm>
#include <cmath>

namespace freestudio::rig {

namespace {
float midiHz(int note) { return 440.0f * std::pow(2.0f, static_cast<float>(note - 69) / 12.0f); }
} // namespace

DemoGuitarNode::DemoGuitarNode(Riff riff, double bpm) : bpm_(bpm)
{
    // Allocation happens here, before the node reaches the audio thread.
    auto power = [](int root) { return std::array<float, 3>{midiHz(root), midiHz(root + 7), midiHz(root + 12)}; };
    if (riff == Riff::PowerChords) {
        // E5 chugs, then G5, A5, and a held E5. Eighth notes at 100 BPM.
        const float mute = 0.985f, ring = 0.9975f;
        for (int i = 0; i < 6; ++i) hits_.push_back({i * 0.5, power(40), mute, 0.8f});
        hits_.push_back({3.0, power(43), ring, 1.0f});
        hits_.push_back({3.5, power(45), ring, 1.0f});
        for (int i = 0; i < 4; ++i) hits_.push_back({4.0 + i * 0.5, power(40), mute, 0.8f});
        hits_.push_back({6.0, power(40), 0.9985f, 1.0f});
    } else {
        // Clean Em - C - G - D arpeggio in eighths.
        const int chords[4][3] = {{52, 59, 67}, {48, 55, 64}, {43, 50, 59}, {50, 57, 66}};
        for (int c = 0; c < 4; ++c)
            for (int k = 0; k < 4; ++k)
                hits_.push_back({c * 2.0 + k * 0.5, {midiHz(chords[c][k % 3] + (k == 3 ? 12 : 0)), 0.0f, 0.0f}, 0.9975f, 0.7f});
    }
}

void DemoGuitarNode::prepare(double sampleRate, std::uint32_t)
{
    sampleRate_ = sampleRate;
    const auto maxLen = static_cast<std::size_t>(sampleRate / 40.0) + 2; // lowest string ~41 Hz
    for (auto& v : voices_) {
        v.buf.assign(maxLen, 0.0f);
        v.active = false;
    }
    pos_ = 0;
    next_ = 0;
}

void DemoGuitarNode::trigger(const Hit& h)
{
    for (float hz : h.hz) {
        if (hz <= 0.0f) continue;
        auto& v = voices_[nextVoice_];
        nextVoice_ = (nextVoice_ + 1) % voices_.size();
        v.len = std::clamp<std::size_t>(static_cast<std::size_t>(sampleRate_ / hz), 2, v.buf.size());
        v.idx = 0;
        v.decay = h.decay;
        v.last = 0.0f;
        v.active = true;
        // Pick burst: filtered noise, brighter for harder hits.
        float lp = 0.0f;
        for (std::size_t i = 0; i < v.len; ++i) {
            noise_ = noise_ * 1664525u + 1013904223u;
            const float n = static_cast<float>(noise_ >> 8) / 8388608.0f - 1.0f;
            lp += (n - lp) * 0.6f;
            v.buf[i] = lp * h.velocity * 0.5f;
        }
    }
}

void DemoGuitarNode::process(const engine::ProcessContext& ctx, std::span<float> left, std::span<float> right) noexcept
{
    const double samplesPerBeat = sampleRate_ * 60.0 / bpm_;
    const auto loopLen = static_cast<std::uint64_t>(beatsPerLoop_ * samplesPerBeat);
    for (std::uint32_t i = 0; i < ctx.frames; ++i) {
        const std::uint64_t inLoop = pos_ % loopLen;
        if (inLoop == 0) next_ = 0;
        while (next_ < hits_.size() && static_cast<std::uint64_t>(hits_[next_].beat * samplesPerBeat) == inLoop)
            trigger(hits_[next_++]);

        float s = 0.0f;
        for (auto& v : voices_) {
            if (!v.active) continue;
            const std::size_t j = (v.idx + 1) % v.len;
            const float y = v.buf[v.idx];
            v.buf[v.idx] = v.decay * 0.5f * (y + v.buf[j]);
            v.idx = j;
            s += y;
        }
        left[i] += s;
        right[i] += s;
        ++pos_;
    }
}

} // namespace freestudio::rig
