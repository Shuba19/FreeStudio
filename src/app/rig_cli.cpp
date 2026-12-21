#include "rig_cli.hpp"

#include "freestudio/engine/AudioGraph.hpp"
#include "freestudio/io/AudioBackend.hpp"
#include "freestudio/io/WavReader.hpp"
#include "freestudio/io/WavWriter.hpp"
#include "freestudio/rig/Catalog.hpp"
#include "freestudio/rig/ChainPreset.hpp"
#include "freestudio/rig/DemoGuitar.hpp"
#include "freestudio/rig/Pedalboard.hpp"
#include "freestudio/rig/Presets.hpp"

#include <cstdio>
#include <fstream>
#include <memory>
#include <optional>
#include <sstream>
#include <string>

using namespace freestudio;

void rigUsage()
{
    std::puts("\n"
              "guitar rig:\n"
              "       freestudio-cli rig-list              list pedals, amp heads, cabinets and factory presets\n"
              "       freestudio-cli rig-demo <out.wav> <preset> [seconds] [clean]\n"
              "                                           play a built-in demo riff through a rig\n"
              "       freestudio-cli rig <in.wav> <out.wav> <preset>\n"
              "                                           run a recorded DI guitar through a rig\n"
              "       freestudio-cli rig-save <preset> <out.json>   write a factory preset to a file\n"
              "  <preset> is a factory preset name (see rig-list) or a path to a .json rig file");
}

namespace {

std::optional<rig::ChainPreset> loadPreset(const std::string& nameOrPath)
{
    std::string text;
    if (const auto* bp = rig::findBuiltinPreset(nameOrPath)) {
        text = std::string(bp->json);
    } else {
        std::ifstream in(nameOrPath);
        if (!in) {
            std::fprintf(stderr, "no factory preset or file named '%s'\n", nameOrPath.c_str());
            return std::nullopt;
        }
        std::stringstream ss;
        ss << in.rdbuf();
        text = ss.str();
    }
    std::string err;
    auto preset = rig::fromJson(text, &err);
    if (!preset)
        std::fprintf(stderr, "%s: %s\n", nameOrPath.c_str(), err.c_str());
    return preset;
}

bool applyPreset(const std::string& nameOrPath, rig::Pedalboard& board)
{
    auto preset = loadPreset(nameOrPath);
    if (!preset)
        return false;
    for (const auto& w : rig::apply(*preset, board))
        std::fprintf(stderr, "warning: %s\n", w.c_str());
    std::printf("rig '%s':", preset->name.c_str());
    for (std::size_t i = 0; i < board.size(); ++i)
        std::printf("%s%s", i ? " -> " : " ", std::string(board.at(i).info().name).c_str());
    std::printf("\n");
    return true;
}

/// Plays a pre-loaded buffer once.
class BufferNode final : public engine::Node {
public:
    BufferNode(std::vector<float> l, std::vector<float> r) : l_(std::move(l)), r_(std::move(r)) {}
    void prepare(double, std::uint32_t) override { pos_ = 0; }
    void process(const engine::ProcessContext& ctx, std::span<float> left, std::span<float> right) noexcept override
    {
        for (std::uint32_t i = 0; i < ctx.frames && pos_ < l_.size(); ++i, ++pos_) {
            left[i] += l_[pos_];
            right[i] += r_[pos_];
        }
    }

private:
    std::vector<float> l_, r_;
    std::size_t pos_ = 0;
};

int rigList()
{
    for (const auto* info : rig::catalog()) {
        std::printf("%-27s %-16s %-5s %s\n", std::string(info->id).c_str(), std::string(info->name).c_str(),
                    std::string(rig::toString(info->kind)).c_str(), std::string(info->category).c_str());
        std::printf("    inspired by: %s\n    controls:", std::string(info->inspiredBy).c_str());
        for (const auto& p : info->params)
            std::printf(" %s", std::string(p.id).c_str());
        std::printf("\n");
    }
    std::printf("\nfactory presets:");
    for (const auto& p : rig::builtinPresets())
        std::printf(" %s", std::string(p.slug).c_str());
    std::printf("\n");
    return 0;
}

} // namespace

int rigCommand(const std::string& cmd, int argc, char** argv)
{
    if (cmd == "rig-list")
        return rigList();

    if (cmd == "rig-save" && argc >= 4) {
        auto preset = loadPreset(argv[2]);
        if (!preset)
            return 1;
        std::ofstream(argv[3]) << rig::toJson(*preset);
        std::printf("wrote %s\n", argv[3]);
        return 0;
    }

    if ((cmd == "rig-demo" && argc >= 4) || (cmd == "rig" && argc >= 5)) {
        const double sr = 48000.0;
        rig::Pedalboard board;
        std::unique_ptr<engine::Node> source;
        std::uint64_t frames = 0;
        std::string outPath;
        if (cmd == "rig-demo") {
            outPath = argv[2];
            if (!applyPreset(argv[3], board))
                return 1;
            const double seconds = argc >= 5 ? std::stod(argv[4]) : 9.6;
            const bool clean = argc >= 6 && std::string(argv[5]) == "clean";
            source = std::make_unique<rig::DemoGuitarNode>(
                clean ? rig::DemoGuitarNode::Riff::CleanArpeggio : rig::DemoGuitarNode::Riff::PowerChords);
            frames = static_cast<std::uint64_t>(seconds * sr);
        } else {
            std::string err;
            auto wav = io::readWav(argv[2], &err);
            if (!wav) {
                std::fprintf(stderr, "%s: %s\n", argv[2], err.c_str());
                return 1;
            }
            if (wav->sampleRate != static_cast<int>(sr))
                std::fprintf(stderr, "note: input is %d Hz; processing as 48000 Hz (no resampling yet)\n", wav->sampleRate);
            outPath = argv[3];
            if (!applyPreset(argv[4], board))
                return 1;
            frames = wav->left.size() + static_cast<std::uint64_t>(sr * 2.0); // room for echo/reverb tails
            source = std::make_unique<BufferNode>(std::move(wav->left), std::move(wav->right));
        }
        engine::AudioGraph rigGraph;
        rigGraph.addNode(std::make_unique<rig::PedalboardNode>(std::move(source), board));
        rigGraph.send({engine::EngineCommand::Type::Play, 0.0f});
        io::OfflineBackend backend(sr, 256, frames);
        backend.start(rigGraph);
        if (!io::writeWavStereoFloat(outPath, backend.left(), backend.right(), static_cast<int>(sr))) {
            std::fprintf(stderr, "could not write %s\n", outPath.c_str());
            return 1;
        }
        std::printf("rendered %.1f s to %s (output peak %.2f)\n", static_cast<double>(frames) / sr, outPath.c_str(),
                    static_cast<double>(board.takeOutputPeak()));
        return 0;
    }
    return -1;
}
