# Beatloom (working name)

A free, pattern-first DAW for Linux, built for beatmakers. C++20, Qt 6, JACK/PipeWire,
LV2 and CLAP hosting, and shareable `.blpack` packs for the community.

This is the milestone 0 skeleton: it builds, runs its tests, and renders a test tone.
The design document describes where it goes next.

## Build

```sh
# Ubuntu/Debian. JACK and Qt are optional; without them you get the CLI and tests only.
sudo apt install cmake ninja-build g++ libjack-jackd2-dev qt6-base-dev liblilv-dev lv2-dev
# Optional: real LV2 plugins for the plugin tests and for trying things out.
sudo apt install swh-lv2

cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug
cmake --build build
ctest --test-dir build --output-on-failure

./build/src/app/beatloom-cli render tone.wav 2   # offline render to WAV
./build/src/app/beatloom-cli play 2              # live, through JACK or PipeWire-JACK
./build/src/app/beatloom                         # placeholder Qt window

# Plugins (LV2, CLAP; VST3 is listed but not hosted yet)
./build/src/app/beatloom-cli plugins scan                 # out-of-process, cached, crash-safe
./build/src/app/beatloom-cli plugins list reverb          # search the browser list
./build/src/app/beatloom-cli plugins params lv2:http://plugin.org.uk/swh-plugins/amp
./build/src/app/beatloom-cli plugins render-fx lv2:http://plugin.org.uk/swh-plugins/amp out.wav 2 0=-12
```

## Layout

| Path | Module | Notes |
| --- | --- | --- |
| `src/core` | Project model | Ticks at 960 PPQ, channels, patterns, playlist. No Qt, no audio. |
| `src/engine` | Real-time engine | Lock-free SPSC queue, audio graph, built-in nodes. No locks or allocation in `process()`. |
| `src/packages` | `.blpack` packs | Manifest model and validation (IDs, versions, zip-slip, blocked executables). |
| `src/plugins` | Plugin hosting | Registry, scanner, sandbox client (`beatloom::plugins`, linked by the DAW) and format hosts for CLAP, LV2 and VST3 discovery (`beatloom::plugin_hosting`, linked only by `beatloom-plugin-host`). |
| `src/io` | Audio I/O | `AudioBackend` interface, offline renderer, JACK backend, WAV writer. |
| `src/app` | Apps | `beatloom-cli`, the Qt GUI, and `beatloom-plugin-host` (the plugin sandbox and scan helper). |
| `third_party/clap` | CLAP headers | Vendored, MIT. |
| `tests` | Unit tests | Plain CTest executables; move to Catch2 as they grow. `tests/plugins` builds test `.clap` files, including ones that crash and hang on purpose. |

## License

Not chosen yet (the design proposes GPL-3.0-or-later). Add a `LICENSE` file before publishing.
