#pragma once
// Wire format between the DAW and freestudio-plugin-host. Both sides are built from the same
// source tree, so the layout only needs to match within one build; kVersion guards against a
// stale helper binary on PATH.
//
// Two channels:
//   * Audio: a shared memory block (memfd) with two process-shared semaphores. The engine fills
//     the inputs, posts toHost, and waits on toEngine with a deadline. Nothing else on that path.
//   * Control: a Unix socket with one text line per request and per reply (tab separated, fields
//     escaped as in PluginInfo serialization). Load, activate, parameters, state. Never used by
//     the audio thread.

#include "freestudio/plugins/PluginInstance.hpp"

#include <atomic>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <semaphore.h>

namespace freestudio::plugins::sandbox {

constexpr std::uint32_t kMagic = 0x424c5048;  // "BLPH"
constexpr std::uint32_t kVersion = 1;
constexpr std::uint32_t kMaxFrames = 4096;
constexpr std::uint32_t kMaxMidi = 512;
constexpr std::uint32_t kMaxParams = 256;

/// File descriptor numbers the host process receives.
constexpr int kShmFd = 3;
constexpr int kControlFd = 4;

struct SharedBlock {
    std::uint32_t magic;
    std::uint32_t version;
    sem_t toHost;     // engine -> host: a block is ready
    sem_t toEngine;   // host -> engine: the block is processed (also posted by the watchdog on crash)
    std::atomic<std::uint32_t> quit;
    std::atomic<std::uint64_t> requestSeq;  // written by the engine before posting toHost
    std::atomic<std::uint64_t> doneSeq;     // written by the host before posting toEngine

    std::uint32_t frames;
    std::uint32_t midiCount;
    std::uint32_t paramCount;
    std::uint32_t transportPlaying;
    double tempoBpm;

    float in[2][kMaxFrames];
    float out[2][kMaxFrames];
    MidiEvent midi[kMaxMidi];
    ParamChange params[kMaxParams];
};

/// Plugin state blobs travel hex-encoded on the control socket.
std::string hexEncode(const std::string& in);
std::optional<std::string> hexDecode(std::string_view in);

static_assert(std::atomic<std::uint64_t>::is_always_lock_free, "shared atomics must be lock free");

} // namespace freestudio::plugins::sandbox
