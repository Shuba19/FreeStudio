#include "freestudio/io/AudioDevice.hpp"

#include <algorithm>
#include <cmath>

namespace freestudio::io {

std::string_view toString(BackendKind kind) noexcept
{
    switch (kind) {
    case BackendKind::Auto: return "auto";
    case BackendKind::PipeWire: return "pipewire";
    case BackendKind::Jack: return "jack";
    case BackendKind::Alsa: return "alsa";
    case BackendKind::Dummy: return "dummy";
    }
    return "auto";
}

std::optional<BackendKind> backendFromString(std::string_view text) noexcept
{
    for (auto k : {BackendKind::Auto, BackendKind::PipeWire, BackendKind::Jack, BackendKind::Alsa,
                   BackendKind::Dummy})
        if (toString(k) == text)
            return k;
    if (text == "pw")
        return BackendKind::PipeWire;
    return std::nullopt;
}

const std::vector<BackendKind>& defaultBackendOrder()
{
    static const std::vector<BackendKind> order{BackendKind::PipeWire, BackendKind::Jack,
                                                BackendKind::Alsa, BackendKind::Dummy};
    return order;
}

std::uint32_t AudioConfig::outputChannelCount() const noexcept
{
    return std::max<std::uint32_t>(2, std::max(masterLeft, masterRight) + 1);
}

std::uint32_t AudioConfig::inputChannelCount() const noexcept
{
    if (inputChannels.empty())
        return 0;
    return *std::max_element(inputChannels.begin(), inputChannels.end()) + 1;
}

const std::vector<double>& commonSampleRates()
{
    static const std::vector<double> rates{44100, 48000, 88200, 96000, 176400, 192000};
    return rates;
}

const std::vector<std::uint32_t>& commonBufferSizes()
{
    static const std::vector<std::uint32_t> sizes{16, 32, 64, 128, 256, 512, 1024, 2048, 4096};
    return sizes;
}

double nearestRate(const std::vector<double>& options, double wanted)
{
    return *std::min_element(options.begin(), options.end(), [wanted](double a, double b) {
        return std::abs(a - wanted) < std::abs(b - wanted);
    });
}

std::uint32_t nearestBuffer(const std::vector<std::uint32_t>& options, std::uint32_t wanted)
{
    return *std::min_element(options.begin(), options.end(), [wanted](std::uint32_t a, std::uint32_t b) {
        const auto da = a > wanted ? a - wanted : wanted - a;
        const auto db = b > wanted ? b - wanted : wanted - b;
        return da < db;
    });
}

} // namespace freestudio::io
