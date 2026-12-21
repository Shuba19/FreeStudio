#include "freestudio/studio/Deck.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace freestudio::studio {

namespace {
float cubic(const std::vector<float>& ch, double index) noexcept
{
    const auto n = static_cast<long long>(ch.size());
    const double fl = std::floor(index);
    const auto i = static_cast<long long>(fl);
    if (i < -1 || i > n)
        return 0.0f;
    const auto t = static_cast<float>(index - fl);
    const auto at = [&](long long k) { return k >= 0 && k < n ? ch[static_cast<std::size_t>(k)] : 0.0f; };
    const float a = at(i - 1), b = at(i), c = at(i + 1), d = at(i + 2);
    const float c1 = 0.5f * (c - a), c2 = a - 2.5f * b + 2.0f * c - 0.5f * d, c3 = 0.5f * (d - a) + 1.5f * (b - c);
    return ((c3 * t + c2) * t + c1) * t + b;
}
} // namespace

Deck::~Deck()
{
    while (auto r = pending_.pop())
        delete *r;
    collectGarbage();
    delete current_;
}

bool Deck::load(std::shared_ptr<const Sample> sample, std::shared_ptr<const vinyl::TimecodeLookup> timecode)
{
    if (!sample)
        return false;
    collectGarbage();
    auto rec = std::make_unique<Record>();
    rec->sample = std::move(sample);
    if (timecode) {
        rec->decoder = std::make_unique<vinyl::TimecodeDecoder>(std::move(timecode));
        rec->decoder->prepare(sampleRate_);
    }
    if (!pending_.push(rec.get()))
        return false;
    (void)rec.release();
    return true;
}

void Deck::collectGarbage()
{
    while (auto r = retired_.pop())
        delete *r;
}

void Deck::prepare(double sampleRate)
{
    sampleRate_ = sampleRate;
    if (current_ && current_->decoder) {
        current_->decoder->prepare(sampleRate);
        current_->lastMotion = 0.0;
    }
}

void Deck::process(std::span<const float> inLeft, std::span<const float> inRight, float* left, float* right,
                   std::uint32_t frames) noexcept
{
    while (auto r = pending_.pop()) {
        if (current_)
            retired_.push(current_);
        current_ = *r;
        pos_ = 0.0;
        speed_ = 0.0;
    }
    if (!current_)
        return;

    if (const double s = seek_.exchange(-1.0, std::memory_order_acq_rel); s >= 0.0)
        pos_ = s;
    const Sample& smp = *current_->sample;
    auto* dec = current_->decoder.get();
    const bool held = held_.load(std::memory_order_acquire);
    const double target = target_.load(std::memory_order_relaxed);
    const double motorSpeed =
        motor_.load(std::memory_order_relaxed) ? 1.0 + static_cast<double>(pitch.load(std::memory_order_relaxed)) : 0.0;
    const bool wrap = loop.load(std::memory_order_relaxed);
    const bool abs = absolute.load(std::memory_order_relaxed);
    const float gainTo = gain.load(std::memory_order_relaxed), filterTo = filter.load(std::memory_order_relaxed);
    const bool hasInput = inLeft.size() >= frames && inRight.size() >= frames;
    const double dt = 1.0 / sampleRate_;
    const double length = smp.seconds();
    const double platter = 1.0 - std::exp(-dt / 0.09);   // the motor takes about 0.3 s to reach speed
    constexpr double kHand = 140.0;                      // rad/s: how tightly the record follows the mouse

    for (std::uint32_t i = 0; i < frames; ++i) {
        if (dec && !held) {
            dec->processSample(hasInput ? inLeft[i] : 0.0f, hasInput ? inRight[i] : 0.0f);
            const double motion = dec->motionCycles(), hz = dec->format().carrierHz;
            if (abs && dec->locked())
                pos_ = dec->positionSeconds();
            else
                pos_ += (motion - current_->lastMotion) / hz;
            current_->lastMotion = motion;
            speed_ = dec->speed();
        } else {
            if (held)   // critically damped: no overshoot, no zipper noise between mouse events
                speed_ += ((target - pos_) * kHand * kHand - 2.0 * kHand * speed_) * dt;
            else
                speed_ += (motorSpeed - speed_) * platter;
            pos_ += speed_ * dt;
        }
        if (!held) {
            if (wrap && length > 0.0) {
                if (pos_ >= length || pos_ < 0.0)
                    pos_ -= std::floor(pos_ / length) * length;
            } else {
                pos_ = std::clamp(pos_, 0.0, length);
            }
        }

        gainNow_ += (gainTo - gainNow_) * 0.002f;
        filterNow_ += (filterTo - filterNow_) * 0.002f;
        const double read = held && wrap && length > 0.0 ? pos_ - std::floor(pos_ / length) * length : pos_;
        float s[2] = {cubic(smp.left, read * smp.sampleRate), cubic(smp.right, read * smp.sampleRate)};
        if (std::abs(filterNow_) > 0.01f) {
            const float amount = std::abs(filterNow_);
            const float hz = filterNow_ < 0 ? 12000.0f * std::pow(0.01f, amount) : 30.0f * std::pow(200.0f, amount);
            const float f = 2.0f * std::sin(std::numbers::pi_v<float> * std::min(hz, 7000.0f) / static_cast<float>(sampleRate_));
            for (int c = 0; c < 2; ++c) {
                low_[c] += f * band_[c];
                const float high = s[c] - low_[c] - 0.8f * band_[c];
                band_[c] += f * high;
                s[c] = filterNow_ < 0 ? low_[c] : high;
            }
        }
        // A stopped record is silent; without this a held sample would leave a DC offset.
        const auto moving = static_cast<float>(std::min(1.0, std::abs(speed_) * 25.0));
        left[i] += s[0] * gainNow_ * moving;
        right[i] += s[1] * gainNow_ * moving;
    }

    tPos_.store(pos_, std::memory_order_relaxed);
    tSpeed_.store(speed_, std::memory_order_relaxed);
    tLevel_.store(dec ? dec->level() : 0.0f, std::memory_order_relaxed);
    tLocked_.store(dec && dec->locked(), std::memory_order_relaxed);
}

} // namespace freestudio::studio
