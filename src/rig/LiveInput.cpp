#include "freestudio/rig/LiveInput.hpp"

#include "freestudio/io/AudioDeviceManager.hpp"

#include <algorithm>
#include <cmath>

namespace freestudio::rig {

void LiveInputNode::prepare(double sampleRate, std::uint32_t)
{
    gain_.prepare(sampleRate);
    gain_.setImmediate(dsp::dbToGain(gainDb()));
}

void LiveInputNode::setGainDb(float db) noexcept
{
    if (std::isfinite(db))
        gainDb_.store(std::clamp(db, -24.0f, 24.0f), std::memory_order_relaxed);
}

void LiveInputNode::process(const engine::ProcessContext& ctx, std::span<float> left, std::span<float> right) noexcept
{
    if (ctx.inputLeft.empty())
        return;
    const std::size_t n = std::min({static_cast<std::size_t>(ctx.frames), ctx.inputLeft.size(), left.size(), right.size()});
    const auto inL = ctx.inputLeft;
    const auto inR = ctx.inputRight.size() >= n ? ctx.inputRight : ctx.inputLeft;
    const InputMode mode = this->mode();

    float peak = 0.0f;
    for (std::size_t i = 0; i < n; ++i)
        peak = std::max({peak, std::abs(inL[i]), mode == InputMode::Mono ? 0.0f : std::abs(inR[i])});
    if (peak > peak_.load(std::memory_order_relaxed))
        peak_.store(peak, std::memory_order_relaxed);
    if (peak > 1e-4f) // about -80 dBFS: above an idle interface's noise floor
        signal_.store(true, std::memory_order_relaxed);

    gain_.setTarget(muted() ? 0.0f : dsp::dbToGain(gainDb()));
    for (std::size_t i = 0; i < n; ++i) {
        const float g = gain_.next();
        float l = inL[i], r = inR[i];
        switch (mode) {
        case InputMode::Mono: r = l; break;
        case InputMode::MonoSum: l = r = 0.5f * (l + r); break;
        case InputMode::Stereo: break;
        }
        left[i] += l * g;
        right[i] += r * g;
    }
}

std::vector<InputChoice> inputChoicesFrom(const std::vector<io::DeviceInfo>& devices)
{
    std::vector<InputChoice> out;
    for (const auto& d : devices) {
        for (std::uint32_t c = 0; c < d.maxInputs; ++c) {
            InputChoice ch;
            ch.backend = d.backend;
            ch.deviceId = d.id;
            ch.deviceName = d.name;
            ch.channel = c;
            ch.label = d.name + ": Input " + std::to_string(c + 1);
            ch.isDefault = d.isDefault;
            out.push_back(std::move(ch));
        }
    }
    return out;
}

std::vector<InputChoice> listInputChoices(io::AudioDeviceManager& manager, io::BackendKind kind)
{
    return inputChoicesFrom(manager.devices(kind));
}

io::AudioConfig applyInputChoice(io::AudioConfig base, const InputChoice& choice)
{
    if (choice.backend != io::BackendKind::Auto && base.backend != choice.backend) {
        // The output device belongs to the old backend; let the new one pick its default.
        if (base.backend != io::BackendKind::Auto)
            base.outputDevice.clear();
        base.backend = choice.backend;
    }
    base.inputDevice = choice.deviceId;
    base.inputChannels = {choice.channel};
    return base;
}

LiveRig::LiveRig(Pedalboard& board, std::uint32_t masterLeft, std::uint32_t masterRight)
    : board_(board), callback_(graph_, masterLeft, masterRight)
{
    auto in = std::make_unique<LiveInputNode>();
    input_ = in.get();
    graph_.addNode(std::make_unique<PedalboardNode>(std::move(in), board_));
    graph_.send({engine::EngineCommand::Type::Play, 0.0f});
    // Never monitor the dry input as well: the rig output is the monitor.
    callback_.setMonitorInputs(false);
}

} // namespace freestudio::rig
