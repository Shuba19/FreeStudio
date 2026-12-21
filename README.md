# Beatloom (working name)

A free, pattern-first DAW for Linux, built for beatmakers. C++20, Qt 6, JACK/PipeWire,
LV2 and CLAP hosting, and shareable `.blpack` packs for the community.

This is the milestone 0 skeleton: it builds, runs its tests, and renders a test tone.
The design document describes where it goes next.

## Build

```sh
# Ubuntu/Debian. JACK and Qt are optional; without them you get the CLI and tests only.
sudo apt install cmake ninja-build g++ libjack-jackd2-dev libasound2-dev qt6-base-dev

cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug
cmake --build build
ctest --test-dir build --output-on-failure

./build/src/app/beatloom-cli render tone.wav 2   # offline render to WAV
./build/src/app/beatloom-cli play 2              # live, through JACK or PipeWire-JACK
./build/src/app/beatloom                         # placeholder Qt window

# Pad controllers and MIDI (needs libasound2-dev for devices; logic and tests build without it)
./build/src/app/beatloom-cli pads-demo pads.wav  # scripted pad performance with note repeat, no hardware
./build/src/app/beatloom-cli midi list           # MIDI devices and the controller profile each matches
./build/src/app/beatloom-cli midi monitor 30     # print what your controller sends (check a profile)
./build/src/app/beatloom-cli midi learn mixer/1/volume
./build/src/app/beatloom-cli pads 120            # play the test kit live from your pads (JACK/PipeWire)
```

## Layout

| Path | Module | Notes |
| --- | --- | --- |
| `src/core` | Project model | Ticks at 960 PPQ, channels, patterns, playlist. No Qt, no audio. |
| `src/engine` | Real-time engine | Lock-free SPSC queue, audio graph, built-in nodes. No locks or allocation in `process()`. |
| `src/packages` | `.blpack` packs | Manifest model and validation (IDs, versions, zip-slip, blocked executables). |
| `src/midi` | Controllers | MIDI parsing, controller profiles, MIDI learn, pad mode (banks, note repeat, 16 levels, choke), ALSA device detection. |
| `profiles/controllers` | Profiles | One JSON file per controller model. Values marked as unchecked need a hardware owner to confirm. |
| `src/io` | Audio I/O | `AudioBackend` interface, offline renderer, JACK backend, WAV writer. |
| `src/app` | Apps | `beatloom-cli` and the Qt GUI. |
| `tests` | Unit tests | Plain CTest executables; move to Catch2 as they grow. |

## License

Not chosen yet (the design proposes GPL-3.0-or-later). Add a `LICENSE` file before publishing.
