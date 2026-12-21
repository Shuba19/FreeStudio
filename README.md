# Beatloom (working name)

A free, pattern-first DAW for Linux, built for beatmakers. C++20, Qt 6, JACK/PipeWire,
LV2 and CLAP hosting, and shareable `.blpack` packs for the community.

This is the milestone 0 skeleton: it builds, runs its tests, and renders a test tone.
The design document describes where it goes next.

## Build

```sh
# Ubuntu/Debian. JACK and Qt are optional; without them you get the CLI and tests only.
sudo apt install cmake ninja-build g++ libjack-jackd2-dev qt6-base-dev

cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug
cmake --build build
ctest --test-dir build --output-on-failure

./build/src/app/beatloom-cli render tone.wav 2   # offline render to WAV
./build/src/app/beatloom-cli play 2              # live, through JACK or PipeWire-JACK
./build/src/app/beatloom                         # placeholder Qt window
```

## Guitar rig (pedalboard and amp heads)

```sh
./build/src/app/beatloom-cli rig-list                                # 11 pedals, 5 amp heads, 2 cabinets, factory presets
./build/src/app/beatloom-cli rig-demo metal.wav modern-metal         # built-in demo riff through a factory rig
./build/src/app/beatloom-cli rig-demo clean.wav glass-clean 9.6 clean
./build/src/app/beatloom-cli rig my-di.wav out.wav desert-crunch     # your own DI recording (16/24/32-bit or float WAV)
./build/src/app/beatloom-cli rig-save desert-crunch my-rig.json      # write a preset to edit by hand, then pass the .json path
```

Device artwork lives in `assets/themes/default/art/rig/` as one SVG plus a `.layout.json` per device.
The current images are placeholders made by `tools/gen_rig_art.py`; replace any SVG to give a device real art.

## Layout

| Path | Module | Notes |
| --- | --- | --- |
| `src/core` | Project model | Ticks at 960 PPQ, channels, patterns, playlist. No Qt, no audio. |
| `src/engine` | Real-time engine | Lock-free SPSC queue, audio graph, built-in nodes. No locks or allocation in `process()`. |
| `src/packages` | `.blpack` packs | Manifest model and validation (IDs, versions, zip-slip, blocked executables). |
| `src/io` | Audio I/O | `AudioBackend` interface, offline renderer, JACK backend, WAV writer. |
| `src/rig` | Guitar rig | Pedals, amp heads and cabinets chained in series on a pedalboard. Real-time safe, same rules as the engine. |
| `src/app` | Apps | `beatloom-cli` and the Qt GUI. |
| `tests` | Unit tests | Plain CTest executables; move to Catch2 as they grow. |

## License

Not chosen yet (the design proposes GPL-3.0-or-later). Add a `LICENSE` file before publishing.
