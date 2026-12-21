#include "freestudio/io/AudioBackend.hpp"
#include "IoInternal.hpp"

#include <algorithm>
#include <cstdio>
#include <span>

namespace freestudio::io {

std::string_view toString(BackendState state) noexcept
{
    switch (state) {
    case BackendState::Closed: return "closed";
    case BackendState::Open: return "open";
    case BackendState::Running: return "running";
    case BackendState::DeviceLost: return "device lost";
    case BackendState::Error: return "error";
    }
    return "?";
}

// ---------------------------------------------------------------- GraphCallback

GraphCallback::GraphCallback(engine::AudioGraph& graph, std::uint32_t masterLeft, std::uint32_t masterRight)
    : graph_(graph), masterLeft_(masterLeft), masterRight_(masterRight)
{
}

void GraphCallback::prepare(double sampleRate, std::uint32_t maxFrames, std::uint32_t, std::uint32_t)
{
    left_.assign(maxFrames, 0.0f);
    right_.assign(maxFrames, 0.0f);
    graph_.prepare(sampleRate, maxFrames);
}

void GraphCallback::process(const AudioBlock& block) noexcept
{
    const auto n = std::min<std::size_t>(block.frames, left_.size());
    std::span<float> l(left_.data(), n), r(right_.data(), n);
    // The first two opened inputs are the engine's stereo input (turntable, mic, line).
    // A single input feeds both sides.
    if (block.numInputs > 0) {
        const float* inL = block.inputs[0];
        const float* inR = block.numInputs > 1 ? block.inputs[1] : block.inputs[0];
        graph_.process(l, r, std::span<const float>(inL, n), std::span<const float>(inR, n));
    } else {
        graph_.process(l, r);
    }

    if (monitorInputs_) {
        for (std::uint32_t c = 0; c < block.numInputs; ++c)
            for (std::size_t i = 0; i < n; ++i) {
                l[i] += block.inputs[c][i];
                r[i] += block.inputs[c][i];
            }
    }

    for (std::uint32_t c = 0; c < block.numOutputs; ++c) {
        float* out = block.outputs[c];
        if (c == masterLeft_)
            std::copy_n(l.data(), n, out);
        else if (c == masterRight_)
            std::copy_n(r.data(), n, out);
        else
            std::fill_n(out, block.frames, 0.0f);
        if (block.frames > n) // never expected: backends respect maxFrames
            std::fill(out + n, out + block.frames, 0.0f);
    }
}

// ---------------------------------------------------------------- AudioBackend

bool AudioBackend::fail(std::string message)
{
    error_ = std::move(message);
    return false;
}

LatencyInfo AudioBackend::latency() const
{
    LatencyInfo l;
    l.sampleRate = actual_.sampleRate;
    l.bufferFrames = actual_.bufferSize;
    l.outputFrames = actual_.bufferSize;
    l.inputFrames = actual_.inputChannels.empty() ? 0 : actual_.bufferSize;
    return l;
}

bool AudioBackend::start(engine::AudioGraph& graph)
{
    if (state() == BackendState::Closed && !open(defaultConfig_))
        return false;
    ownedGraphCallback_ =
        std::make_unique<GraphCallback>(graph, actual_.masterLeft, actual_.masterRight);
    return start(*ownedGraphCallback_);
}

// ---------------------------------------------------------------- OfflineBackend

OfflineBackend::OfflineBackend(double sampleRate, std::uint32_t blockSize, std::uint64_t totalFrames)
    : totalFrames_(totalFrames)
{
    actual_.sampleRate = sampleRate;
    actual_.bufferSize = blockSize;
    actual_.clientName = "offline";
}

bool OfflineBackend::open(const AudioConfig& config)
{
    const auto rate = actual_.sampleRate;
    const auto block = actual_.bufferSize;
    actual_ = config;
    actual_.backend = BackendKind::Dummy;
    actual_.sampleRate = rate;
    actual_.bufferSize = block;
    actual_.inputChannels.clear();
    if (!inputs_.empty())
        actual_.inputChannels = {0, 1};
    setState(BackendState::Open);
    return true;
}

void OfflineBackend::setInput(std::vector<float> left, std::vector<float> right)
{
    inputs_ = {std::move(left), std::move(right)};
    if (state() != BackendState::Closed)
        actual_.inputChannels = {0, 1};
}

bool OfflineBackend::start(AudioIoCallback& callback)
{
    if (state() == BackendState::Closed)
        open(actual_);
    const auto channels = actual_.outputChannelCount();
    const auto block = actual_.bufferSize;
    out_.assign(channels, std::vector<float>(totalFrames_, 0.0f));
    for (auto& in : inputs_)
        in.resize(totalFrames_, 0.0f); // zero-pad short input
    const auto nIn = static_cast<std::uint32_t>(inputs_.size());
    callback.prepare(actual_.sampleRate, block, nIn, channels);

    std::vector<float*> ptrs(channels);
    std::vector<const float*> inPtrs(nIn);
    setState(BackendState::Running);
    for (std::uint64_t pos = 0; pos < totalFrames_; pos += block) {
        const auto n = static_cast<std::uint32_t>(std::min<std::uint64_t>(block, totalFrames_ - pos));
        for (std::uint32_t c = 0; c < channels; ++c)
            ptrs[c] = out_[c].data() + pos;
        for (std::uint32_t c = 0; c < nIn; ++c)
            inPtrs[c] = inputs_[c].data() + pos;
        callback.process(AudioBlock{inPtrs.data(), nIn, ptrs.data(), channels, n});
    }
    setState(BackendState::Open);
    return true;
}

// ---------------------------------------------------------------- factory

std::unique_ptr<AudioBackend> makeBackend(BackendKind kind)
{
    switch (kind) {
    case BackendKind::PipeWire: return makePipeWireBackend();
    case BackendKind::Jack: return makeJackBackend();
    case BackendKind::Alsa: return makeAlsaBackend();
    case BackendKind::Dummy: return makeDummyBackend();
    case BackendKind::Auto: break;
    }
    return nullptr;
}

std::unique_ptr<AudioBackend> makeJackBackend(const std::string& clientName, bool withInputs)
{
    auto b = makeJackBackend();
    if (b) {
        AudioConfig cfg;
        cfg.backend = BackendKind::Jack;
        cfg.clientName = clientName;
        if (withInputs)
            cfg.inputChannels = {0, 1};
        b->setDefaultConfig(cfg);
    }
    return b;
}

std::vector<BackendKind> compiledBackends()
{
    std::vector<BackendKind> out;
    for (auto k : defaultBackendOrder())
        if (makeBackend(k))
            out.push_back(k);
    return out;
}

// Backends that are not compiled in.
#ifndef FREESTUDIO_HAVE_ALSA
std::unique_ptr<AudioBackend> makeAlsaBackend() { return nullptr; }
bool detail::alsaAvailable() { return false; }
#endif
#ifndef FREESTUDIO_HAVE_JACK
std::unique_ptr<AudioBackend> makeJackBackend() { return nullptr; }
bool detail::jackAvailable() { return false; }
#endif
#ifndef FREESTUDIO_HAVE_PIPEWIRE
std::unique_ptr<AudioBackend> makePipeWireBackend() { return nullptr; }
bool detail::pipewireAvailable() { return false; }
#endif

bool backendAvailable(BackendKind kind)
{
    switch (kind) {
    case BackendKind::PipeWire: return detail::pipewireAvailable();
    case BackendKind::Jack: return detail::jackAvailable();
    case BackendKind::Alsa: return detail::alsaAvailable();
    case BackendKind::Dummy: return true;
    case BackendKind::Auto: return true;
    }
    return false;
}

} // namespace freestudio::io
