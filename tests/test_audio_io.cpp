// Audio device layer: config, settings file, sample formats, channel routing, the dummy
// loopback with the latency probe, and the device manager's fallback, loss and reconnect.
// Runs without any sound card. Real ALSA is exercised through alsa-lib's "null" PCM when present.

#include "freestudio/engine/AudioGraph.hpp"
#include "freestudio/io/AudioBackend.hpp"
#include "freestudio/io/AudioDeviceManager.hpp"
#include "freestudio/io/AudioSettings.hpp"
#include "freestudio/io/LatencyProbe.hpp"
#include "IoInternal.hpp"
#include "SampleFormat.hpp"
#include "check.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <memory>
#include <thread>

using namespace freestudio;
using namespace std::chrono_literals;

namespace {

float peak(const std::vector<float>& v)
{
    float p = 0;
    for (float s : v)
        p = std::max(p, std::fabs(s));
    return p;
}

/// Copies the graph's stereo input to its output.
class PassThroughNode final : public engine::Node {
public:
    void prepare(double, std::uint32_t) override {}
    void process(const engine::ProcessContext& ctx, std::span<float> l, std::span<float> r) noexcept override
    {
        for (std::uint32_t i = 0; i < ctx.frames && !ctx.inputLeft.empty(); ++i) {
            l[i] += ctx.inputLeft[i];
            r[i] += ctx.inputRight[i];
        }
    }
};

/// Pretend hardware for the manager tests: the test decides which devices exist and when one dies.
struct FakeWorld {
    bool serverUp = true;
    std::vector<io::DeviceInfo> devices;
    io::AudioBackend* live = nullptr;
};

class FakeBackend final : public io::AudioBackend {
public:
    FakeBackend(FakeWorld& w, io::BackendKind k) : world_(w), kind_(k) {}
    ~FakeBackend() override
    {
        if (world_.live == this)
            world_.live = nullptr;
    }
    io::BackendKind kind() const override { return kind_; }
    std::string name() const override { return "fake"; }
    std::vector<io::DeviceInfo> listDevices() override { return world_.serverUp ? world_.devices : std::vector<io::DeviceInfo>{}; }
    bool open(const io::AudioConfig& c) override
    {
        if (!world_.serverUp)
            return fail("fake: server down");
        if (!c.outputDevice.empty() &&
            std::none_of(world_.devices.begin(), world_.devices.end(), [&](auto& d) { return d.id == c.outputDevice; }))
            return fail("fake: no such device");
        actual_ = c;
        setState(io::BackendState::Open);
        return true;
    }
    bool start(io::AudioIoCallback&) override
    {
        setState(io::BackendState::Running);
        world_.live = this;
        return true;
    }
    void stop() override { setState(io::BackendState::Open); }
    void close() override { setState(io::BackendState::Closed); }
    void loseDevice() { setState(io::BackendState::DeviceLost); }

private:
    FakeWorld& world_;
    io::BackendKind kind_;
};

io::DeviceInfo dev(const char* id, const char* name, io::BackendKind kind)
{
    io::DeviceInfo d;
    d.id = id;
    d.name = name;
    d.backend = kind;
    return d;
}

struct NullCallback final : io::AudioIoCallback {
    void prepare(double, std::uint32_t, std::uint32_t, std::uint32_t) override {}
    void process(const io::AudioBlock&) noexcept override {}
};

} // namespace

int main()
{
    // ---- config helpers
    {
        io::AudioConfig c;
        CHECK(c.outputChannelCount() == 2);
        CHECK(c.inputChannelCount() == 0);
        c.masterLeft = 6;
        c.masterRight = 7;
        c.inputChannels = {0, 4};
        CHECK(c.outputChannelCount() == 8);
        CHECK(c.inputChannelCount() == 5);
        CHECK(io::nearestRate(io::commonSampleRates(), 47000) == 48000);
        CHECK(io::nearestBuffer(io::commonBufferSizes(), 100) == 128);
        CHECK(io::backendFromString("pipewire") == io::BackendKind::PipeWire);
        CHECK(!io::backendFromString("asio").has_value());
    }

    // ---- channel lists are 1-based on the outside, 0-based inside
    {
        auto ch = io::parseChannelList("1,2,5-7");
        CHECK(ch && *ch == (std::vector<std::uint32_t>{0, 1, 4, 5, 6}));
        CHECK(!io::parseChannelList("0"));
        CHECK(!io::parseChannelList("3-1"));
        CHECK(io::parseChannelList("")->empty());
    }

    // ---- settings round trip, and bad lines are reported not fatal
    {
        io::AudioConfig c;
        c.backend = io::BackendKind::Alsa;
        c.outputDevice = "hw:CARD=USB,DEV=0";
        c.sampleRate = 96000;
        c.bufferSize = 64;
        c.periods = 3;
        c.masterLeft = 2;
        c.masterRight = 3;
        c.inputChannels = {0, 1};
        c.exclusive = true;
        c.latencyCorrection = -37;
        c.threads = 3;
        const auto back = io::parseAudioConfig(io::serializeAudioConfig(c));
        CHECK(back == c);

        std::string warnings;
        const auto partial = io::parseAudioConfig("rate=banana\nbuffer=128\nfuture_key=1\n", &warnings);
        CHECK(partial.bufferSize == 128);
        CHECK(partial.sampleRate == 48000.0);
        CHECK(warnings.find("rate=banana") != std::string::npos);
        CHECK(warnings.find("future_key") != std::string::npos);
    }

    // ---- sample format conversion round trips within one LSB
    {
        using io::detail::SampleFormat;
        const float a[4] = {0.0f, 0.5f, -0.25f, 0.999f};
        const float b[4] = {-1.0f, 0.125f, 0.75f, -0.5f};
        const float* planar[2] = {a, b};
        for (auto fmt : {SampleFormat::Float32, SampleFormat::Int32, SampleFormat::Int24In32,
                         SampleFormat::Int24Packed, SampleFormat::Int16}) {
            std::vector<std::uint8_t> bytes(4 * 3 * io::detail::bytesPerSample(fmt));
            io::detail::interleave(planar, 2, bytes.data(), 3, 4, fmt); // 3rd device channel = silence
            float x[4], y[4], z[4];
            float* outs[3] = {x, y, z};
            const std::uint32_t map[3] = {0, 1, 2};
            io::detail::deinterleave(bytes.data(), 3, map, outs, 3, 4, fmt);
            const float tol = fmt == SampleFormat::Int16 ? 1.0f / 16384 : 1.0f / 1048576;
            for (int i = 0; i < 4; ++i) {
                CHECK(std::fabs(x[i] - a[i]) <= tol);
                CHECK(std::fabs(y[i] - b[i]) <= tol);
                CHECK(z[i] == 0.0f);
            }
        }
        // Clipping, not wrap-around.
        const float hot[1] = {1.7f};
        const float* hp[1] = {hot};
        std::int16_t s16 = 0;
        io::detail::interleave(hp, 1, &s16, 1, 1, SampleFormat::Int16);
        CHECK(s16 == 32767);
    }

    // ---- master routed to outputs 3+4 of a 4-channel device, others silent
    {
        engine::AudioGraph g;
        g.addNode(std::make_unique<engine::SineNode>(440.0, 0.5f));
        g.send({engine::EngineCommand::Type::Play, 0.0f});
        io::OfflineBackend b(48000.0, 128, 4800);
        io::AudioConfig cfg;
        cfg.masterLeft = 2;
        cfg.masterRight = 3;
        b.setDefaultConfig(cfg);
        CHECK(b.start(g));
        CHECK(b.outputs().size() == 4);
        CHECK(peak(b.outputs()[0]) == 0.0f);
        CHECK(peak(b.outputs()[1]) == 0.0f);
        CHECK(std::fabs(peak(b.outputs()[2]) - 0.5f) < 0.01f);
        CHECK(b.outputs()[2] == b.outputs()[3]);
    }

    // ---- device inputs reach the engine (turntable / mic path)
    {
        engine::AudioGraph g;
        g.addNode(std::make_unique<PassThroughNode>());
        g.send({engine::EngineCommand::Type::Play, 0.0f});
        io::OfflineBackend b(48000.0, 64, 256);
        b.setInput(std::vector<float>(256, 0.25f), std::vector<float>(100, -0.5f)); // right is short
        CHECK(b.start(g));
        CHECK(b.left()[10] == 0.25f);
        CHECK(b.right()[10] == -0.5f);
        CHECK(b.right()[200] == 0.0f); // zero-padded
    }

    // ---- FrameRing keeps order and reports overflow/underflow
    {
        io::detail::FrameRing ring;
        ring.resize(1, 8);
        float src[6] = {1, 2, 3, 4, 5, 6};
        const float* sp[1] = {src};
        CHECK(ring.write(sp, 6) == 0);
        CHECK(ring.write(sp, 6) == 4); // only 2 fit
        float dst[10];
        float* dp[1] = {dst};
        CHECK(ring.read(dp, 10) == 2);
        CHECK(dst[0] == 1 && dst[5] == 6 && dst[6] == 1 && dst[7] == 2 && dst[8] == 0);
    }

    // ---- dummy loopback cable + latency probe measure exactly the cable's delay
    {
        io::DummyOptions o;
        o.loopbackDelayFrames = 300;
        o.realTimePacing = false;
        auto b = io::makeDummyBackend(o);
        io::AudioConfig cfg;
        cfg.bufferSize = 64;
        cfg.inputChannels = {0};
        CHECK(b->open(cfg));
        io::LatencyProbe::Options po;
        po.intervalSeconds = 0.01;
        po.pings = 5;
        io::LatencyProbe probe(po);
        CHECK(b->start(probe));
        for (int i = 0; i < 500 && !probe.done(); ++i)
            std::this_thread::sleep_for(2ms);
        b->stop();
        CHECK(probe.done());
        CHECK(probe.roundTripFrames().value_or(0) == 300);
        const auto l = b->latency();
        CHECK(l.inputFrames + l.outputFrames == 300);
        CHECK(probe.timeouts() == 0);
    }

    // ---- the dummy clock runs at roughly real time
    {
        auto b = io::makeDummyBackend();
        io::AudioConfig cfg;
        cfg.bufferSize = 480; // 10 ms
        CHECK(b->open(cfg));
        struct Counter final : io::AudioIoCallback {
            std::atomic<int> blocks{0};
            void prepare(double, std::uint32_t, std::uint32_t, std::uint32_t) override {}
            void process(const io::AudioBlock&) noexcept override { blocks.fetch_add(1); }
        } counter;
        CHECK(b->start(counter));
        std::this_thread::sleep_for(200ms);
        b->stop();
        CHECK(counter.blocks >= 12 && counter.blocks <= 30); // ~20 expected; loose for busy CI
    }

    // ---- manager: Auto falls back past backends that are not running
    {
        FakeWorld up, down;
        down.serverUp = false;
        up.devices = {dev("hw:CARD=USB,DEV=0", "USB", io::BackendKind::Alsa)};
        NullCallback cb; // must outlive the manager
        io::AudioDeviceManager m([&](io::BackendKind k) -> std::unique_ptr<io::AudioBackend> {
            if (k == io::BackendKind::Alsa)
                return std::make_unique<FakeBackend>(up, k);
            if (k == io::BackendKind::Dummy)
                return io::makeDummyBackend();
            return std::make_unique<FakeBackend>(down, k);
        });
        std::vector<io::AudioDeviceManager::Event> events;
        m.setListener([&](const auto& e) { events.push_back(e); });
        CHECK(m.open(io::AudioConfig{}, cb));
        CHECK(m.activeBackend() == io::BackendKind::Alsa);
        CHECK(events.size() == 1 && events[0].type == io::AudioDeviceManager::Event::Type::FellBack);
        m.close();
    }

    // ---- manager: explicit backend does not silently switch
    {
        FakeWorld down;
        down.serverUp = false;
        NullCallback cb; // must outlive the manager
        io::AudioDeviceManager m([&](io::BackendKind k) { return std::make_unique<FakeBackend>(down, k); });
        io::AudioConfig cfg;
        cfg.backend = io::BackendKind::Jack;
        CHECK(!m.open(cfg, cb));
        CHECK(m.lastError().find("server down") != std::string::npos);
    }

    // ---- manager: card unplugged -> dummy clock -> card back -> reconnected with same settings
    {
        FakeWorld w;
        w.devices = {dev("hw:CARD=USB,DEV=0", "USB interface", io::BackendKind::Alsa)};
        NullCallback cb; // must outlive the manager
        io::AudioDeviceManager m([&](io::BackendKind k) -> std::unique_ptr<io::AudioBackend> {
            if (k == io::BackendKind::Dummy)
                return io::makeDummyBackend();
            return std::make_unique<FakeBackend>(w, k);
        });
        std::vector<io::AudioDeviceManager::Event::Type> events;
        m.setListener([&](const auto& e) { events.push_back(e.type); });
        io::AudioConfig cfg;
        cfg.backend = io::BackendKind::Alsa;
        cfg.outputDevice = "hw:CARD=USB,DEV=0";
        cfg.bufferSize = 128;
        CHECK(m.open(cfg, cb));
        CHECK(m.activeBackend() == io::BackendKind::Alsa);

        m.poll(); // nothing changed
        CHECK(events.empty());

        // Unplug: the backend notices (ALSA -ENODEV) and the card leaves the list.
        static_cast<FakeBackend*>(w.live)->loseDevice();
        const auto saved = w.devices;
        w.devices.clear();
        m.poll();
        CHECK(m.waitingForDevice());
        CHECK(m.activeBackend() == io::BackendKind::Dummy);
        CHECK(m.running()); // transport keeps going on the silent clock
        CHECK(std::count(events.begin(), events.end(), io::AudioDeviceManager::Event::Type::DeviceLost) == 1);

        m.poll(); // still gone: no repeated events
        CHECK(std::count(events.begin(), events.end(), io::AudioDeviceManager::Event::Type::DeviceLost) == 1);

        w.devices = saved; // plug back in
        m.poll();
        CHECK(!m.waitingForDevice());
        CHECK(m.activeBackend() == io::BackendKind::Alsa);
        CHECK(m.actualConfig().outputDevice == "hw:CARD=USB,DEV=0");
        CHECK(m.actualConfig().bufferSize == 128);
        CHECK(events.back() == io::AudioDeviceManager::Event::Type::Reconnected);
    }

    // ---- manager: a device that vanishes without the backend noticing (PipeWire) is caught by the scan
    {
        FakeWorld w;
        w.devices = {dev("alsa_output.usb", "USB", io::BackendKind::PipeWire)};
        NullCallback cb; // must outlive the manager
        io::AudioDeviceManager m([&](io::BackendKind k) -> std::unique_ptr<io::AudioBackend> {
            if (k == io::BackendKind::Dummy)
                return io::makeDummyBackend();
            return std::make_unique<FakeBackend>(w, k);
        });
        io::AudioConfig cfg;
        cfg.backend = io::BackendKind::PipeWire;
        cfg.outputDevice = "alsa_output.usb";
        CHECK(m.open(cfg, cb));
        w.devices.clear();
        m.poll();
        CHECK(m.waitingForDevice());
        m.setAutoReconnect(false);
        w.devices = {dev("alsa_output.usb", "USB", io::BackendKind::PipeWire)};
        m.poll();
        CHECK(m.waitingForDevice()); // stays on dummy when auto-reconnect is off
    }

#ifdef FREESTUDIO_HAVE_ALSA
    // ---- real ALSA code path against alsa-lib's "null" PCM (skipped if the config lacks it)
    {
        auto b = io::makeAlsaBackend();
        io::AudioConfig cfg;
        cfg.backend = io::BackendKind::Alsa;
        cfg.outputDevice = "null";
        cfg.bufferSize = 128;
        cfg.masterLeft = 2;
        cfg.masterRight = 3;
        cfg.inputChannels = {0, 1};
        if (b->open(cfg)) {
            CHECK(b->actualConfig().bufferSize > 0);
            NullCallback cb;
            CHECK(b->start(cb));
            std::this_thread::sleep_for(50ms);
            CHECK(b->state() == io::BackendState::Running);
            b->stop();
            b->close();
            CHECK(b->state() == io::BackendState::Closed);
        } else {
            std::fprintf(stderr, "skipping ALSA null test: %s\n", b->lastError().c_str());
        }
    }
#endif
    TEST_MAIN_END();
}
