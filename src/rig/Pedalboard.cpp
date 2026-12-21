#include "freestudio/rig/Pedalboard.hpp"

#include <algorithm>
#include <cmath>

namespace freestudio::rig {

namespace {
constexpr std::uint64_t kMaxInFlight = 60; // below both queue capacities (64, one slot kept empty)
}

Pedalboard::Pedalboard() { devices_.reserve(kMaxSlots); }

Pedalboard::~Pedalboard()
{
    // The audio thread must be stopped before the board is destroyed.
    delete current_;
    while (auto s = pending_.pop()) delete *s;
    while (auto s = retired_.pop()) delete *s;
}

void Pedalboard::prepare(double sampleRate, std::uint32_t maxFrames)
{
    sampleRate_ = sampleRate;
    maxFrames_ = maxFrames;
    dryL_.assign(maxFrames, 0.0f);
    dryR_.assign(maxFrames, 0.0f);
    inGain_.prepare(sampleRate);
    outGain_.prepare(sampleRate);
    inGain_.setImmediate(dsp::dbToGain(inputGainDb()));
    outGain_.setImmediate(dsp::dbToGain(outputGainDb()));
    for (auto& d : devices_) {
        d->prepare(sampleRate, maxFrames);
        d->bypassMix = d->bypassed() ? 1.0f : 0.0f;
    }
    publish();
}

int Pedalboard::insert(std::unique_ptr<Device> device, std::size_t index)
{
    if (!device || devices_.size() >= kMaxSlots)
        return -1;
    if (sampleRate_ > 0.0)
        device->prepare(sampleRate_, maxFrames_);
    device->bypassMix = device->bypassed() ? 1.0f : 0.0f;
    index = std::min(index, devices_.size());
    devices_.insert(devices_.begin() + static_cast<std::ptrdiff_t>(index), std::move(device));
    publish();
    return static_cast<int>(index);
}

void Pedalboard::remove(std::size_t index)
{
    if (index >= devices_.size())
        return;
    auto dev = std::move(devices_[index]);
    devices_.erase(devices_.begin() + static_cast<std::ptrdiff_t>(index));
    publish();
    // If the publish was deferred, the next published generation is the first without it.
    graveyard_.push_back({std::move(dev), dirty_ ? generation_ + 1 : generation_});
}

void Pedalboard::move(std::size_t from, std::size_t to)
{
    if (from >= devices_.size() || devices_.empty())
        return;
    to = std::min(to, devices_.size() - 1);
    if (from == to)
        return;
    auto dev = std::move(devices_[from]);
    devices_.erase(devices_.begin() + static_cast<std::ptrdiff_t>(from));
    devices_.insert(devices_.begin() + static_cast<std::ptrdiff_t>(to), std::move(dev));
    publish();
}

void Pedalboard::clear()
{
    while (!devices_.empty())
        remove(devices_.size() - 1);
}

void Pedalboard::setInputGainDb(float db) noexcept { inputDb_.store(std::clamp(db, -24.0f, 24.0f), std::memory_order_relaxed); }
void Pedalboard::setOutputGainDb(float db) noexcept { outputDb_.store(std::clamp(db, -60.0f, 12.0f), std::memory_order_relaxed); }

void Pedalboard::publish()
{
    if (generation_ - collected_ >= kMaxInFlight) {
        reclaim();
        if (generation_ - collected_ >= kMaxInFlight) {
            dirty_ = true; // the audio thread is not running; retry on the next collectGarbage()
            return;
        }
    }
    auto* snap = new Snapshot;
    snap->generation = ++generation_;
    snap->chain.reserve(devices_.size());
    for (auto& d : devices_)
        snap->chain.push_back(d.get());
    pending_.push(snap); // cannot fail: in-flight count is below capacity
    dirty_ = false;
}

void Pedalboard::collectGarbage()
{
    reclaim();
    if (dirty_)
        publish();
}

void Pedalboard::reclaim()
{
    while (auto s = retired_.pop()) {
        retiredUpTo_ = std::max(retiredUpTo_, (*s)->generation);
        delete *s;
        ++collected_;
    }
    // A device removed in generation G is safe once every snapshot before G is retired.
    std::erase_if(graveyard_, [&](const Grave& g) { return retiredUpTo_ + 1 >= g.removedIn; });
}

void Pedalboard::process(std::span<float> left, std::span<float> right) noexcept
{
    while (auto s = pending_.pop()) {
        if (current_)
            retired_.push(current_); // capacity is guaranteed by kMaxInFlight
        current_ = *s;
    }

    const std::size_t n = std::min({left.size(), right.size(), dryL_.size()});
    if (n == 0)
        return;
    left = left.first(n);
    right = right.first(n);

    inGain_.setTarget(dsp::dbToGain(inputDb_.load(std::memory_order_relaxed)));
    for (std::size_t i = 0; i < n; ++i) {
        const float g = inGain_.next();
        left[i] *= g;
        right[i] *= g;
    }

    if (current_) {
        constexpr float kStep = 1.0f / static_cast<float>(kBypassFadeSamples);
        for (Device* dev : current_->chain) {
            const float target = dev->bypassed() ? 1.0f : 0.0f;
            if (dev->bypassMix == 1.0f && target == 1.0f)
                continue; // fully bypassed: skip the DSP entirely
            if (dev->bypassMix == 1.0f)
                dev->reset(); // coming back from bypass: start clean, no stale delay or reverb tails

            const bool fading = dev->bypassMix != target;
            if (fading || dev->bypassMix > 0.0f) {
                std::copy(left.begin(), left.end(), dryL_.begin());
                std::copy(right.begin(), right.end(), dryR_.begin());
            }
            dev->process(left, right);
            if (!fading && dev->bypassMix == 0.0f)
                continue;

            float mix = dev->bypassMix;
            for (std::size_t i = 0; i < n; ++i) {
                mix = target > mix ? std::min(target, mix + kStep) : std::max(target, mix - kStep);
                left[i] = left[i] * (1.0f - mix) + dryL_[i] * mix;
                right[i] = right[i] * (1.0f - mix) + dryR_[i] * mix;
            }
            dev->bypassMix = mix;
        }
    }

    outGain_.setTarget(dsp::dbToGain(outputDb_.load(std::memory_order_relaxed)));
    float peak = 0.0f;
    for (std::size_t i = 0; i < n; ++i) {
        const float g = outGain_.next();
        left[i] = dsp::sanitize(left[i] * g);
        right[i] = dsp::sanitize(right[i] * g);
        peak = std::max({peak, std::abs(left[i]), std::abs(right[i])});
    }
    if (peak > outputPeak_.load(std::memory_order_relaxed))
        outputPeak_.store(peak, std::memory_order_relaxed);
}

// ---------------------------------------------------------------------------------------------

PedalboardNode::PedalboardNode(std::unique_ptr<engine::Node> source, Pedalboard& board)
    : source_(std::move(source)), board_(board)
{
}

void PedalboardNode::prepare(double sampleRate, std::uint32_t maxFrames)
{
    l_.assign(maxFrames, 0.0f);
    r_.assign(maxFrames, 0.0f);
    if (source_)
        source_->prepare(sampleRate, maxFrames);
    board_.prepare(sampleRate, maxFrames);
}

void PedalboardNode::process(const engine::ProcessContext& ctx, std::span<float> left, std::span<float> right) noexcept
{
    const std::size_t n = std::min<std::size_t>({ctx.frames, l_.size(), left.size(), right.size()});
    std::span<float> l(l_.data(), n), r(r_.data(), n);
    std::fill(l.begin(), l.end(), 0.0f);
    std::fill(r.begin(), r.end(), 0.0f);
    if (source_) {
        // Pass the live input through too, so a LiveInputNode source can read the sound card.
        engine::ProcessContext sub = ctx;
        sub.frames = static_cast<std::uint32_t>(n);
        if (sub.inputLeft.size() > n) sub.inputLeft = sub.inputLeft.first(n);
        if (sub.inputRight.size() > n) sub.inputRight = sub.inputRight.first(n);
        source_->process(sub, l, r);
    }
    board_.process(l, r);
    for (std::size_t i = 0; i < n; ++i) {
        left[i] += l[i];
        right[i] += r[i];
    }
}

} // namespace freestudio::rig
