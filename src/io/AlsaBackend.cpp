// ALSA backend: talks straight to the card ("hw:CARD=...") with no sound server.
// Lowest latency and the only choice on systems without PipeWire or JACK, but it takes
// the card exclusively, so other apps go silent while FreeStudio plays.

#include "freestudio/io/AudioBackend.hpp"
#include "IoInternal.hpp"
#include "SampleFormat.hpp"

#include <alsa/asoundlib.h>

#include <algorithm>
#include <cerrno>
#include <cstdarg>
#include <string>
#include <thread>

namespace freestudio::io {

namespace {

// alsa-lib prints probe failures to stderr; keep the device scan quiet.
void silentAlsaErrors(const char*, int, const char*, int, const char*, ...) {}

struct QuietAlsa {
    QuietAlsa() { snd_lib_error_set_handler(&silentAlsaErrors); }
    ~QuietAlsa() { snd_lib_error_set_handler(nullptr); }
};

struct FormatChoice {
    snd_pcm_format_t alsa;
    detail::SampleFormat ours;
};

// Preferred first. Pro cards usually take S32 or S24_3LE; consumer chips S16.
constexpr FormatChoice kFormats[] = {
    {SND_PCM_FORMAT_FLOAT_LE, detail::SampleFormat::Float32},
    {SND_PCM_FORMAT_S32_LE, detail::SampleFormat::Int32},
    {SND_PCM_FORMAT_S24_3LE, detail::SampleFormat::Int24Packed},
    {SND_PCM_FORMAT_S24_LE, detail::SampleFormat::Int24In32},
    {SND_PCM_FORMAT_S16_LE, detail::SampleFormat::Int16},
};

struct Probe {
    bool ok = false;
    bool busy = false;
    std::uint32_t maxChannels = 0;
    std::vector<double> rates;
    std::vector<std::uint32_t> periods;
};

Probe probePcm(const std::string& name, snd_pcm_stream_t stream)
{
    Probe p;
    snd_pcm_t* pcm = nullptr;
    const int err = snd_pcm_open(&pcm, name.c_str(), stream, SND_PCM_NONBLOCK);
    if (err < 0) {
        p.busy = (err == -EBUSY);
        return p;
    }
    snd_pcm_hw_params_t* hw;
    snd_pcm_hw_params_alloca(&hw);
    if (snd_pcm_hw_params_any(pcm, hw) >= 0) {
        p.ok = true;
        unsigned int maxCh = 0;
        snd_pcm_hw_params_get_channels_max(hw, &maxCh);
        p.maxChannels = std::min(maxCh, 256u); // "default"/plug report huge numbers
        snd_pcm_hw_params_set_rate_resample(pcm, hw, 0);
        for (double r : commonSampleRates())
            if (snd_pcm_hw_params_test_rate(pcm, hw, static_cast<unsigned>(r), 0) == 0)
                p.rates.push_back(r);
        snd_pcm_uframes_t minP = 0, maxP = 0;
        int dir = 0;
        snd_pcm_hw_params_get_period_size_min(hw, &minP, &dir);
        snd_pcm_hw_params_get_period_size_max(hw, &maxP, &dir);
        for (auto b : commonBufferSizes())
            if (b >= minP && b <= maxP)
                p.periods.push_back(b);
    }
    snd_pcm_close(pcm);
    return p;
}

class AlsaBackend final : public AudioBackend {
public:
    ~AlsaBackend() override { close(); }

    BackendKind kind() const override { return BackendKind::Alsa; }
    std::string name() const override { return "alsa"; }

    std::vector<DeviceInfo> listDevices() override
    {
        QuietAlsa quiet;
        std::vector<DeviceInfo> out;

        // "default" follows the user's ALSA config (often routed into PipeWire or Pulse).
        addDevice(out, "default", "System default (ALSA)", true);

        int card = -1;
        while (snd_card_next(&card) == 0 && card >= 0) {
            snd_ctl_t* ctl = nullptr;
            const std::string ctlName = "hw:" + std::to_string(card);
            if (snd_ctl_open(&ctl, ctlName.c_str(), 0) < 0)
                continue;
            snd_ctl_card_info_t* info;
            snd_ctl_card_info_alloca(&info);
            if (snd_ctl_card_info(ctl, info) == 0) {
                const std::string cardId = snd_ctl_card_info_get_id(info);
                const std::string cardName = snd_ctl_card_info_get_name(info);
                int dev = -1;
                while (snd_ctl_pcm_next_device(ctl, &dev) == 0 && dev >= 0) {
                    snd_pcm_info_t* pinfo;
                    snd_pcm_info_alloca(&pinfo);
                    snd_pcm_info_set_device(pinfo, static_cast<unsigned>(dev));
                    snd_pcm_info_set_subdevice(pinfo, 0);
                    std::string pcmName;
                    for (auto st : {SND_PCM_STREAM_PLAYBACK, SND_PCM_STREAM_CAPTURE}) {
                        snd_pcm_info_set_stream(pinfo, st);
                        if (snd_ctl_pcm_info(ctl, pinfo) == 0) {
                            pcmName = snd_pcm_info_get_name(pinfo);
                            break;
                        }
                    }
                    const std::string id = "hw:CARD=" + cardId + ",DEV=" + std::to_string(dev);
                    addDevice(out, id, cardName + " - " + pcmName, false);
                }
            }
            snd_ctl_close(ctl);
        }
        return out;
    }

    bool open(const AudioConfig& config) override
    {
        close();
        QuietAlsa quiet;
        actual_ = config;
        actual_.backend = BackendKind::Alsa;
        if (actual_.outputDevice.empty())
            actual_.outputDevice = "default";
        const bool wantInput = !config.inputChannels.empty();
        if (wantInput && actual_.inputDevice.empty())
            actual_.inputDevice = actual_.outputDevice;

        int err = snd_pcm_open(&play_, actual_.outputDevice.c_str(), SND_PCM_STREAM_PLAYBACK, 0);
        if (err < 0)
            return failOpen("playback " + actual_.outputDevice, err);
        if (!configure(play_, actual_.outputChannelCount(), playDev_, true))
            return false;

        if (wantInput) {
            err = snd_pcm_open(&cap_, actual_.inputDevice.c_str(), SND_PCM_STREAM_CAPTURE, 0);
            if (err < 0)
                return failOpen("capture " + actual_.inputDevice, err);
            if (!configure(cap_, actual_.inputChannelCount(), capDev_, false))
                return false;
            // Same card: start and stop together so input and output stay sample-aligned.
            linked_ = snd_pcm_link(cap_, play_) == 0;
        }
        setState(BackendState::Open);
        return true;
    }

    bool start(AudioIoCallback& cb) override
    {
        if (state() != BackendState::Open)
            return fail("alsa: not open");
        const auto frames = actual_.bufferSize;
        out_.resize(actual_.outputChannelCount(), frames);
        in_.resize(static_cast<std::uint32_t>(actual_.inputChannels.size()), frames);
        playBytes_.assign(static_cast<std::size_t>(frames) * playDev_.channels * detail::bytesPerSample(playDev_.fmt), 0);
        if (cap_)
            capBytes_.assign(static_cast<std::size_t>(frames) * capDev_.channels * detail::bytesPerSample(capDev_.fmt), 0);
        cb.prepare(actual_.sampleRate, frames, in_.channels(), out_.channels());

        if (!restartStreams())
            return false;
        running_.store(true);
        setState(BackendState::Running);
        thread_ = std::thread([this, &cb] { run(cb); });
        return true;
    }

    void stop() override
    {
        running_.store(false);
        if (thread_.joinable())
            thread_.join();
        if (play_)
            snd_pcm_drop(play_);
        if (cap_ && !linked_)
            snd_pcm_drop(cap_);
        if (state() == BackendState::Running)
            setState(BackendState::Open);
    }

    void close() override
    {
        stop();
        if (cap_) {
            if (linked_)
                snd_pcm_unlink(cap_);
            snd_pcm_close(cap_);
            cap_ = nullptr;
        }
        if (play_) {
            snd_pcm_close(play_);
            play_ = nullptr;
        }
        linked_ = false;
        setState(BackendState::Closed);
    }

    LatencyInfo latency() const override
    {
        LatencyInfo l;
        l.sampleRate = actual_.sampleRate;
        l.bufferFrames = actual_.bufferSize;
        // Output waits behind the whole hardware ring; input is ready one period after capture.
        l.outputFrames = static_cast<std::uint32_t>(playDev_.ringFrames);
        l.inputFrames = cap_ ? actual_.bufferSize : 0;
        return l;
    }

private:
    struct DevFormat {
        std::uint32_t channels = 0;
        detail::SampleFormat fmt = detail::SampleFormat::Int16;
        snd_pcm_uframes_t ringFrames = 0;
    };

    static void addDevice(std::vector<DeviceInfo>& out, const std::string& id, const std::string& name, bool isDefault)
    {
        const auto play = probePcm(id, SND_PCM_STREAM_PLAYBACK);
        const auto cap = probePcm(id, SND_PCM_STREAM_CAPTURE);
        if (!play.ok && !cap.ok && !play.busy && !cap.busy)
            return;
        DeviceInfo d;
        d.id = id;
        d.name = name;
        d.backend = BackendKind::Alsa;
        d.maxOutputs = play.maxChannels;
        d.maxInputs = cap.maxChannels;
        d.sampleRates = play.ok ? play.rates : cap.rates;
        d.bufferSizes = play.ok ? play.periods : cap.periods;
        d.isDefault = isDefault;
        d.busy = play.busy || cap.busy;
        out.push_back(std::move(d));
    }

    bool failOpen(const std::string& what, int err)
    {
        const std::string msg = "alsa: cannot open " + what + ": " + snd_strerror(err) +
                                (err == -EBUSY ? " (another program is using the card; stop PipeWire/Pulse "
                                                 "for it or pick the PipeWire backend)"
                                               : "");
        close();
        setState(BackendState::Error);
        return fail(msg);
    }

    bool configure(snd_pcm_t* pcm, std::uint32_t wantChannels, DevFormat& dev, bool playback)
    {
        snd_pcm_hw_params_t* hw;
        snd_pcm_hw_params_alloca(&hw);
        auto bad = [&](const char* step, int err) {
            close();
            setState(BackendState::Error);
            return fail(std::string("alsa: ") + step + ": " + snd_strerror(err));
        };
        int err = snd_pcm_hw_params_any(pcm, hw);
        if (err < 0) return bad("no configuration", err);
        if ((err = snd_pcm_hw_params_set_access(pcm, hw, SND_PCM_ACCESS_RW_INTERLEAVED)) < 0)
            return bad("interleaved access", err);

        bool haveFormat = false;
        for (const auto& f : kFormats)
            if (snd_pcm_hw_params_set_format(pcm, hw, f.alsa) == 0) {
                dev.fmt = f.ours;
                haveFormat = true;
                break;
            }
        if (!haveFormat) return bad("no supported sample format", -EINVAL);

        // Multichannel interfaces often accept only their full channel count; open at least
        // what we need and as few extra as the card allows.
        unsigned minCh = 0, maxCh = 0;
        snd_pcm_hw_params_get_channels_min(hw, &minCh);
        snd_pcm_hw_params_get_channels_max(hw, &maxCh);
        if (maxCh < wantChannels) {
            close();
            setState(BackendState::Error);
            return fail("alsa: device has " + std::to_string(maxCh) + (playback ? " outputs" : " inputs") +
                        ", channel " + std::to_string(wantChannels) + " was requested");
        }
        unsigned ch = std::max(minCh, wantChannels);
        if ((err = snd_pcm_hw_params_set_channels(pcm, hw, ch)) < 0) return bad("channels", err);
        dev.channels = ch;

        snd_pcm_hw_params_set_rate_resample(pcm, hw, 0); // no hidden resampling on hw devices
        unsigned rate = static_cast<unsigned>(actual_.sampleRate);
        if (!playback && play_) rate = static_cast<unsigned>(actual_.sampleRate); // match playback
        if ((err = snd_pcm_hw_params_set_rate_near(pcm, hw, &rate, nullptr)) < 0) return bad("sample rate", err);
        if (!playback && play_ && rate != static_cast<unsigned>(actual_.sampleRate))
            return bad("capture cannot run at the playback rate", -EINVAL);

        snd_pcm_uframes_t period = actual_.bufferSize;
        if ((err = snd_pcm_hw_params_set_period_size_near(pcm, hw, &period, nullptr)) < 0) return bad("period size", err);
        unsigned periods = std::max(2u, actual_.periods);
        if ((err = snd_pcm_hw_params_set_periods_near(pcm, hw, &periods, nullptr)) < 0) return bad("periods", err);
        if ((err = snd_pcm_hw_params(pcm, hw)) < 0) return bad("apply hardware settings", err);

        snd_pcm_uframes_t ring = 0;
        snd_pcm_hw_params_get_buffer_size(hw, &ring);
        dev.ringFrames = ring;
        if (playback) {
            actual_.sampleRate = rate;
            actual_.bufferSize = static_cast<std::uint32_t>(period);
            actual_.periods = periods;
        } else if (period != actual_.bufferSize) {
            return bad("capture period differs from playback period", -EINVAL);
        }

        snd_pcm_sw_params_t* sw;
        snd_pcm_sw_params_alloca(&sw);
        snd_pcm_sw_params_current(pcm, sw);
        snd_pcm_sw_params_set_avail_min(pcm, sw, period);
        snd_pcm_sw_params_set_start_threshold(pcm, sw, playback ? ring : 1);
        if ((err = snd_pcm_sw_params(pcm, sw)) < 0) return bad("software settings", err);
        return true;
    }

    // Prepare, fill the playback ring with silence (which starts it) and start capture.
    bool restartStreams()
    {
        snd_pcm_prepare(play_);
        if (cap_ && !linked_)
            snd_pcm_prepare(cap_);
        std::fill(playBytes_.begin(), playBytes_.end(), std::uint8_t{0});
        const auto frames = actual_.bufferSize;
        for (snd_pcm_uframes_t done = 0; done < playDev_.ringFrames; done += frames) {
            const auto r = snd_pcm_writei(play_, playBytes_.data(), frames);
            if (r < 0)
                return fail(std::string("alsa: prefill: ") + snd_strerror(static_cast<int>(r)));
        }
        if (cap_ && !linked_)
            snd_pcm_start(cap_);
        return true;
    }

    static bool deviceGone(long err) noexcept { return err == -ENODEV || err == -EBADFD || err == -EIO || err == -ENOTTY; }

    void run(AudioIoCallback& cb)
    {
        realtime_.store(detail::makeCurrentThreadRealtime());
        const auto frames = actual_.bufferSize;
        const AudioBlock block{in_.ptrs.data(), in_.channels(), out_.ptrs.data(), out_.channels(), frames};
        const auto* inMap = actual_.inputChannels.data();

        while (running_.load(std::memory_order_relaxed)) {
            if (cap_) {
                const auto r = readFully(frames);
                if (r < 0 && !handleError(r))
                    return;
                if (r < 0)
                    continue;
                detail::deinterleave(capBytes_.data(), capDev_.channels, inMap, in_.ptrs.data(), in_.channels(),
                                     frames, capDev_.fmt);
            }
            cb.process(block);
            detail::interleave(out_.ptrs.data(), out_.channels(), playBytes_.data(), playDev_.channels, frames,
                               playDev_.fmt);
            const auto w = writeFully(frames);
            if (w < 0 && !handleError(w))
                return;
        }
    }

    long readFully(std::uint32_t frames) noexcept
    {
        const auto frameBytes = capDev_.channels * detail::bytesPerSample(capDev_.fmt);
        std::uint32_t done = 0;
        while (done < frames) {
            const auto r = snd_pcm_readi(cap_, capBytes_.data() + done * frameBytes, frames - done);
            if (r == -EAGAIN) continue;
            if (r < 0) return r;
            done += static_cast<std::uint32_t>(r);
        }
        return done;
    }

    long writeFully(std::uint32_t frames) noexcept
    {
        const auto frameBytes = playDev_.channels * detail::bytesPerSample(playDev_.fmt);
        std::uint32_t done = 0;
        while (done < frames) {
            const auto r = snd_pcm_writei(play_, playBytes_.data() + done * frameBytes, frames - done);
            if (r == -EAGAIN) continue;
            if (r < 0) return r;
            done += static_cast<std::uint32_t>(r);
        }
        return done;
    }

    // Returns false when the loop must end.
    bool handleError(long err) noexcept
    {
        if (deviceGone(err)) {
            setState(BackendState::DeviceLost);
            running_.store(false);
            return false;
        }
        // -EPIPE (xrun) or -ESTRPIPE (suspend): count it, restart both streams in step.
        xruns_.fetch_add(1, std::memory_order_relaxed);
        snd_pcm_drop(play_);
        if (cap_ && !linked_)
            snd_pcm_drop(cap_);
        if (!restartStreams()) {
            setState(BackendState::DeviceLost);
            running_.store(false);
            return false;
        }
        return true;
    }

    snd_pcm_t* play_ = nullptr;
    snd_pcm_t* cap_ = nullptr;
    bool linked_ = false;
    DevFormat playDev_, capDev_;
    detail::PlanarBuffers out_, in_;
    std::vector<std::uint8_t> playBytes_, capBytes_;
    std::atomic<bool> running_{false};
    std::thread thread_;
};

} // namespace

std::unique_ptr<AudioBackend> makeAlsaBackend() { return std::make_unique<AlsaBackend>(); }

bool detail::alsaAvailable()
{
    int card = -1;
    return snd_card_next(&card) == 0 && card >= 0;
}

} // namespace freestudio::io
