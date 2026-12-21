#include "freestudio/io/AudioSettings.hpp"

#include "freestudio/engine/WorkerPool.hpp"

#include <charconv>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace freestudio::io {

namespace {

std::string_view trim(std::string_view s)
{
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t'))
        s.remove_prefix(1);
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r'))
        s.remove_suffix(1);
    return s;
}

template <typename T>
bool toNumber(std::string_view s, T& out)
{
    const auto* end = s.data() + s.size();
    auto [p, ec] = std::from_chars(s.data(), end, out);
    return ec == std::errc{} && p == end;
}

std::string channelList(const std::vector<std::uint32_t>& chans)
{
    std::string out;
    for (std::size_t i = 0; i < chans.size(); ++i)
        out += (i ? "," : "") + std::to_string(chans[i] + 1);
    return out;
}

} // namespace

std::optional<std::vector<std::uint32_t>> parseChannelList(std::string_view text)
{
    std::vector<std::uint32_t> out;
    text = trim(text);
    if (text.empty())
        return out;
    while (!text.empty()) {
        const auto comma = text.find(',');
        auto item = trim(text.substr(0, comma));
        text = comma == std::string_view::npos ? std::string_view{} : text.substr(comma + 1);
        const auto dash = item.find('-');
        std::uint32_t a = 0, b = 0;
        if (dash == std::string_view::npos) {
            if (!toNumber(item, a) || a == 0)
                return std::nullopt;
            b = a;
        } else if (!toNumber(trim(item.substr(0, dash)), a) || !toNumber(trim(item.substr(dash + 1)), b) || a == 0 ||
                   b < a || b - a > 255) {
            return std::nullopt;
        }
        for (auto c = a; c <= b; ++c)
            out.push_back(c - 1);
    }
    return out;
}

std::string serializeAudioConfig(const AudioConfig& c)
{
    std::ostringstream o;
    o << "# FreeStudio audio settings. Channels are 1-based, as printed on the interface.\n"
      << "backend=" << toString(c.backend) << "\n"
      << "output=" << c.outputDevice << "\n"
      << "input=" << c.inputDevice << "\n"
      << "rate=" << static_cast<long>(c.sampleRate) << "\n"
      << "buffer=" << c.bufferSize << "\n"
      << "periods=" << c.periods << "\n"
      << "master=" << c.masterLeft + 1 << "," << c.masterRight + 1 << "\n"
      << "inputs=" << channelList(c.inputChannels) << "\n"
      << "exclusive=" << (c.exclusive ? "true" : "false") << "\n"
      << "latency_correction=" << c.latencyCorrection << "\n"
      << "threads=" << c.threads << "\n";
    return o.str();
}

AudioConfig parseAudioConfig(std::string_view text, std::string* warnings)
{
    AudioConfig c;
    auto warn = [&](std::string_view line) {
        if (warnings)
            (*warnings += "ignored: ") += std::string(line) + "\n";
    };
    while (!text.empty()) {
        const auto nl = text.find('\n');
        const auto line = trim(text.substr(0, nl));
        text = nl == std::string_view::npos ? std::string_view{} : text.substr(nl + 1);
        if (line.empty() || line.front() == '#')
            continue;
        const auto eq = line.find('=');
        if (eq == std::string_view::npos) {
            warn(line);
            continue;
        }
        const auto key = trim(line.substr(0, eq));
        const auto val = trim(line.substr(eq + 1));
        bool ok = true;
        if (key == "backend") {
            if (auto k = backendFromString(val)) c.backend = *k; else ok = false;
        } else if (key == "output") {
            c.outputDevice = val;
        } else if (key == "input") {
            c.inputDevice = val;
        } else if (key == "rate") {
            std::uint32_t r = 0;
            ok = toNumber(val, r) && r >= 8000 && r <= 768000;
            if (ok) c.sampleRate = r;
        } else if (key == "buffer") {
            ok = toNumber(val, c.bufferSize) && c.bufferSize >= 16 && c.bufferSize <= 8192;
        } else if (key == "periods") {
            ok = toNumber(val, c.periods) && c.periods >= 2 && c.periods <= 16;
        } else if (key == "master") {
            auto ch = parseChannelList(val);
            ok = ch && ch->size() == 2;
            if (ok) { c.masterLeft = (*ch)[0]; c.masterRight = (*ch)[1]; }
        } else if (key == "inputs") {
            auto ch = parseChannelList(val);
            ok = ch.has_value();
            if (ok) c.inputChannels = *ch;
        } else if (key == "exclusive") {
            c.exclusive = (val == "true" || val == "1" || val == "yes");
        } else if (key == "latency_correction") {
            ok = toNumber(val, c.latencyCorrection);
        } else if (key == "threads") {
            std::uint32_t t = 0;
            ok = toNumber(val, t) && t <= engine::WorkerPool::kMaxThreads;
            if (ok) c.threads = t;
        } else {
            ok = false;
        }
        if (!ok)
            warn(line);
    }
    return c;
}

std::string defaultAudioSettingsPath()
{
    std::filesystem::path base;
    if (const char* xdg = std::getenv("XDG_CONFIG_HOME"); xdg && *xdg)
        base = xdg;
    else if (const char* home = std::getenv("HOME"); home && *home)
        base = std::filesystem::path(home) / ".config";
    else
        base = ".";
    return (base / "freestudio" / "audio.conf").string();
}

std::optional<AudioConfig> loadAudioConfig(const std::string& path)
{
    std::ifstream in(path);
    if (!in)
        return std::nullopt;
    std::stringstream ss;
    ss << in.rdbuf();
    return parseAudioConfig(ss.str());
}

bool saveAudioConfig(const std::string& path, const AudioConfig& config)
{
    std::error_code ec;
    std::filesystem::create_directories(std::filesystem::path(path).parent_path(), ec);
    // Write then rename, so a crash never leaves a half-written file.
    const auto tmp = path + ".tmp";
    {
        std::ofstream out(tmp, std::ios::trunc);
        if (!out)
            return false;
        out << serializeAudioConfig(config);
        if (!out)
            return false;
    }
    std::filesystem::rename(tmp, path, ec);
    return !ec;
}

} // namespace freestudio::io
