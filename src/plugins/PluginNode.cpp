#include "freestudio/plugins/PluginNode.hpp"

#include <algorithm>
#include <cstring>
#include <ctime>

namespace freestudio::plugins {

PluginChainNode::PluginChainNode(std::unique_ptr<engine::Node> source, std::vector<SandboxedPlugin*> chain)
    : source_(std::move(source)), chain_(std::move(chain))
{
}

void PluginChainNode::prepare(double sampleRate, std::uint32_t maxFrames)
{
    source_->prepare(sampleRate, maxFrames);
    for (int c = 0; c < 2; ++c) {
        a_[c].assign(maxFrames, 0.0f);
        b_[c].assign(maxFrames, 0.0f);
    }
}

void PluginChainNode::process(const engine::ProcessContext& ctx, std::span<float> left, std::span<float> right) noexcept
{
    const auto n = std::min<std::size_t>(ctx.frames, a_[0].size());
    std::fill_n(a_[0].begin(), n, 0.0f);
    std::fill_n(a_[1].begin(), n, 0.0f);
    source_->process(ctx, std::span(a_[0].data(), n), std::span(a_[1].data(), n));

    float* cur[2] = {a_[0].data(), a_[1].data()};
    float* nxt[2] = {b_[0].data(), b_[1].data()};
    for (auto* p : chain_) {
        ProcessBlock blk;
        blk.frames = static_cast<std::uint32_t>(n);
        blk.inputs = cur;
        blk.outputs = nxt;
        p->process(blk);
        std::swap(cur[0], nxt[0]);
        std::swap(cur[1], nxt[1]);
    }
    for (std::size_t i = 0; i < n; ++i) {
        left[i] += cur[0][i];
        right[i] += cur[1][i];
    }
}

PluginInstrumentNode::PluginInstrumentNode(SandboxedPlugin& plugin) : plugin_(plugin) {}

void PluginInstrumentNode::prepare(double /*sampleRate*/, std::uint32_t maxFrames)
{
    pending_.reserve(512);
    out_[0].assign(maxFrames, 0.0f);
    out_[1].assign(maxFrames, 0.0f);
}

bool PluginInstrumentNode::queueMidi(std::uint8_t status, std::uint8_t d1, std::uint8_t d2) noexcept
{
    MidiEvent e;
    e.bytes[0] = status;
    e.bytes[1] = d1;
    e.bytes[2] = d2;
    return midi_.push(e);
}

void PluginInstrumentNode::process(const engine::ProcessContext& ctx, std::span<float> left, std::span<float> right) noexcept
{
    pending_.clear();  // capacity reserved in prepare(): no allocation below 512 events
    while (pending_.size() < pending_.capacity()) {
        auto e = midi_.pop();
        if (!e)
            break;
        pending_.push_back(*e);
    }
    const auto n = std::min<std::size_t>(ctx.frames, out_[0].size());
    float* outs[2] = {out_[0].data(), out_[1].data()};
    ProcessBlock blk;
    blk.frames = static_cast<std::uint32_t>(n);
    blk.outputs = outs;
    blk.midi = pending_.data();
    blk.midiCount = static_cast<std::uint32_t>(pending_.size());
    plugin_.process(blk);
    for (std::size_t i = 0; i < n; ++i) {
        left[i] += outs[0][i];
        right[i] += outs[1][i];
    }
}

} // namespace freestudio::plugins

namespace freestudio::plugins {

std::uint64_t monotonicNowNs() noexcept
{
    timespec ts{};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<std::uint64_t>(ts.tv_sec) * 1'000'000'000ull + static_cast<std::uint64_t>(ts.tv_nsec);
}

LivePluginNode::LivePluginNode(SandboxedPlugin* instrument, std::vector<SandboxedPlugin*> effects)
    : instrument_(instrument), effects_(std::move(effects))
{
}

void LivePluginNode::prepare(double sampleRate, std::uint32_t maxFrames)
{
    sampleRate_ = sampleRate;
    pending_.reserve(kMaxEvents);
    for (int c = 0; c < 2; ++c) {
        a_[c].assign(maxFrames, 0.0f);
        b_[c].assign(maxFrames, 0.0f);
    }
}

bool LivePluginNode::queueMidi(std::uint8_t status, std::uint8_t d1, std::uint8_t d2, std::uint64_t timeNs) noexcept
{
    TimedMidi m;
    m.timeNs = timeNs;
    m.bytes[0] = status;
    m.bytes[1] = d1;
    m.bytes[2] = d2;
    if (queue_.push(m))
        return true;
    dropped_.fetch_add(1);
    return false;
}

void LivePluginNode::process(const engine::ProcessContext& ctx, std::span<float> left, std::span<float> right) noexcept
{
    const auto n = std::min<std::size_t>({ctx.frames, a_[0].size(), left.size(), right.size()});
    if (n == 0)
        return;
    const std::uint64_t now = monotonicNowNs();
    const double blockNs = static_cast<double>(n) / sampleRate_ * 1e9;

    // MIDI that arrived during the previous block is placed at the same position in this one:
    // constant latency of one buffer, no jitter. Events older than that (a stall) go to frame 0.
    pending_.clear();
    if (panic_.exchange(false)) {
        // Note-offs for the keys we know are down, then All Notes Off on every channel.
        for (std::uint8_t ch = 0; ch < 16; ++ch)
            for (std::uint8_t key = 0; key < 128; ++key)
                if (held_[ch][key] && pending_.size() < kMaxEvents) {
                    MidiEvent off;
                    off.bytes[0] = static_cast<std::uint8_t>(0x80 | ch);
                    off.bytes[1] = key;
                    pending_.push_back(off);
                    held_[ch][key] = false;
                }
        for (std::uint8_t ch = 0; ch < 16 && pending_.size() < kMaxEvents; ++ch) {
            MidiEvent e;
            e.bytes[0] = static_cast<std::uint8_t>(0xB0 | ch);
            e.bytes[1] = 123;
            pending_.push_back(e);
        }
    }
    const std::uint64_t windowStart = lastBlockNs_ ? lastBlockNs_ : now;
    while (pending_.size() < kMaxEvents) {
        auto m = queue_.pop();
        if (!m)
            break;
        MidiEvent e;
        std::memcpy(e.bytes, m->bytes, 3);
        if (m->timeNs > windowStart && lastBlockNs_) {
            const double pos = static_cast<double>(m->timeNs - windowStart) / blockNs * static_cast<double>(n);
            e.frame = static_cast<std::uint32_t>(std::min(pos, static_cast<double>(n - 1)));
        }
        const std::uint8_t status = e.bytes[0] & 0xF0, ch = e.bytes[0] & 0x0F, key = e.bytes[1] & 0x7F;
        if (status == 0x90)
            held_[ch][key] = e.bytes[2] > 0;
        else if (status == 0x80)
            held_[ch][key] = false;
        pending_.push_back(e);
    }
    lastBlockNs_ = now;
    // Plugins expect events in time order. Insertion sort: stable, no allocation.
    for (std::size_t i = 1; i < pending_.size(); ++i) {
        const MidiEvent tmp = pending_[i];
        std::size_t j = i;
        while (j > 0 && pending_[j - 1].frame > tmp.frame) {
            pending_[j] = pending_[j - 1];
            --j;
        }
        pending_[j] = tmp;
    }

    float* cur[2] = {a_[0].data(), a_[1].data()};
    float* nxt[2] = {b_[0].data(), b_[1].data()};
    if (instrument_) {
        ProcessBlock blk;
        blk.frames = static_cast<std::uint32_t>(n);
        blk.outputs = cur;
        blk.midi = pending_.data();
        blk.midiCount = static_cast<std::uint32_t>(pending_.size());
        instrument_->process(blk);
    } else {
        // Audio input; a mono input feeds both sides.
        const bool haveL = ctx.inputLeft.size() >= n;
        const bool haveR = ctx.inputRight.size() >= n;
        for (std::size_t i = 0; i < n; ++i) {
            const float l = haveL ? ctx.inputLeft[i] : 0.0f;
            cur[0][i] = l;
            cur[1][i] = haveR ? ctx.inputRight[i] : l;
        }
    }
    for (auto* p : effects_) {
        ProcessBlock blk;
        blk.frames = static_cast<std::uint32_t>(n);
        blk.inputs = cur;
        blk.outputs = nxt;
        if (!instrument_ && p == effects_.front()) {
            blk.midi = pending_.data();  // effect-only rigs still pass MIDI (e.g. a MIDI-controlled wah)
            blk.midiCount = static_cast<std::uint32_t>(pending_.size());
        }
        p->process(blk);
        std::swap(cur[0], nxt[0]);
        std::swap(cur[1], nxt[1]);
    }
    for (std::size_t i = 0; i < n; ++i) {
        left[i] += cur[0][i];
        right[i] += cur[1][i];
    }
}

} // namespace freestudio::plugins
