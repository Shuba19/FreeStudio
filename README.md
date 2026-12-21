# FreeStudio

A free, pattern-first DAW for Linux, built for beatmakers. C++20, Qt 6, JACK/PipeWire,
VST3, CLAP and LV2 hosting, and shareable `.fspack` packs for the community.

Early development. What works today:

- The studio window: channel rack and step sequencer, piano roll with slides and ghost notes, timeline with
  MIDI, audio and pattern tracks, mixer with automation on every pot and fader, pedalboard, 4x4 pads, scratch deck, browser, undo, projects and WAV export.
- Audio output and input through PipeWire, JACK or ALSA, with device selection, hotplug and latency measurement.
- Turntable control with timecode vinyl (Serato, Traktor, Mixvibes, Pioneer formats) driving a scratch deck.
- Pad controllers over MIDI: controller profiles, MIDI learn, pad mode with banks, note repeat and 16 levels.
- VST3, CLAP and LV2 plugin hosting in a sandboxed helper process, so a crashing plugin cannot take the DAW down.
  Windows VST3 plugins (what most FL Studio users own) work through yabridge.
- Live playing through plugins: a MIDI keyboard, pads or the computer keyboard into an instrument, or a guitar or mic into an effect chain.
- A guitar rig: pedals, amp heads and cabinets on a pedalboard.

Not there yet: audio recording, warping and time-stretching audio clips, time signatures other than 4/4,
and `.fspack` import from the window. The window follows the mockup in `docs/design/`.

## Build

```sh
# Ubuntu/Debian. Every audio driver and Qt are optional; without them you get the
# dummy/offline backends, the CLI and tests only.
sudo apt install cmake ninja-build g++ libpipewire-0.3-dev libjack-jackd2-dev libasound2-dev libdbus-1-dev qt6-base-dev liblilv-dev lv2-dev
# Optional: real plugins for the plugin tests and for trying things out.
sudo apt install swh-lv2 dpf-plugins-vst3

cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo
cmake --build build
ctest --test-dir build --output-on-failure

./build/src/app/freestudio                         # the studio
./build/src/app/freestudio-cli render tone.wav 2   # offline render to WAV
./build/src/app/freestudio-cli devices             # sound cards per driver
./build/src/app/freestudio-cli play 2              # live, Auto picks PipeWire > JACK > ALSA
./build/src/app/freestudio-cli scratch loop.wav serato_2a   # scratch a sample with a timecode record

# Pad controllers and MIDI (needs libasound2-dev for devices; logic and tests build without it)
./build/src/app/freestudio-cli pads-demo pads.wav  # scripted pad performance with note repeat, no hardware
./build/src/app/freestudio-cli midi list           # MIDI devices and the controller profile each matches
./build/src/app/freestudio-cli midi monitor 30     # print what your controller sends (check a profile)
./build/src/app/freestudio-cli midi learn mixer/1/volume
./build/src/app/freestudio-cli pads 120            # play the test kit live from your pads (JACK/PipeWire)

# Plugins (VST3, CLAP, LV2)
./build/src/app/freestudio-cli plugins scan                 # out-of-process, cached, crash-safe
./build/src/app/freestudio-cli plugins list reverb          # search the browser list
./build/src/app/freestudio-cli plugins params lv2:http://plugin.org.uk/swh-plugins/amp
./build/src/app/freestudio-cli plugins render-fx lv2:http://plugin.org.uk/swh-plugins/amp out.wav 2 0=-12
./build/src/app/freestudio-cli plugins list --kind instrument         # then copy a key from the last column
./build/src/app/freestudio-cli plugins play <instrument key> [<effect key> ...]   # live: MIDI keyboard or typing keyboard
./build/src/app/freestudio-cli plugins play <effect key> --in 1             # live: guitar or mic on input 1 through effects
./build/src/app/freestudio-cli plugins render-inst <instrument key> phrase.wav [<effect key> ...]
./build/src/app/freestudio-cli plugins doctor                              # Windows plugins: Wine and yabridge check
```

## Using the window

FreeStudio opens with a short demo beat. Press Space to loop the current pattern, or L and then Space for the
whole song. Click steps to change the beat; F5 to F8 switch between Make, Studio, Mix and Perform.

| Do this | To |
| --- | --- |
| Click or drag over steps | Paint steps |
| Double-click a sound in the browser, or drag it onto the rack or playlist | Add it |
| Click in the piano roll, right-click | Draw, erase |
| Z S X D C ... and Q 2 W 3 E ... | Play the selected channel; `[` and `]` change octave |
| Play live in the pedalboard | Hear a guitar or microphone through that mixer channel's effects; choose the input next to it |
| Play a MIDI keyboard | Play the selected channel, plugin instruments included |
| Right-click a knob | Type a value, reset it, or learn a MIDI control |
| Shift while dragging a knob | Fine control |
| Drag the record | Scratch. The Mouse button picks a timecode vinyl instead |
| Click the audio text in the status bar | Pick the sound card, buffer and channels |

A project is a folder, `MyBeat.fsproj/`, with a readable `project.json` and copies of its samples.

### Tracks, clips and automation

Right-click the timeline to insert a track:

- A **MIDI track** plays one instrument or plugin. Click to add a note clip, double-click it for the piano roll.
- An **audio track** holds audio clips. Right-click a clip to cut, reverse or fade it. Drag its edges to trim it and
  the handles in its top corners to fade it.
- A **pattern track** plays the patterns from the channel rack.

Drag with the right button to erase clips. MIDI and audio tracks each get their own mixer channel with effect slots
and pots for gain, soft saturation, filter, pan, reverb send, delay send, and the pan of each send.

To automate a pot or fader, right-click it and choose *Automate in the timeline*, or use the A button on the track.
Click in the lane to add points and right-click a point to delete it. Automation plays in Song mode.

### Themes

Pick one in View > Theme. A theme is a folder with a `theme.json`, in `assets/themes/` or
`~/.config/freestudio/themes/`. List only the colours you change and name a `base` for the rest;
`assets/themes/ember/theme.json` is a short example. Saving the file restyles the running window.

## Plugins from FL Studio

FreeStudio runs the plugins FL Studio users already own:

- **Linux VST3, CLAP and LV2** builds load directly (Vital, Surge XT, u-he, TAL, LSP, Dragonfly, DISTRHO and more).
- **Windows VST3 plugins** load through [yabridge](https://github.com/robbert-vdh/yabridge) and Wine. Install the
  plugin with Wine, run `yabridgectl add "$HOME/.wine/drive_c/Program Files/Common Files/VST3"` and
  `yabridgectl sync`, then `freestudio-cli plugins scan`. Bridged plugins are marked `[Windows, yabridge]`.
- **FL Studio's own plugins** (Sytrus, Harmor, Gross Beat, ...) only where Image-Line sells them as VST3 for other
  DAWs; those are Windows builds, so they go through yabridge too. FL's `.flp` projects and `.fst` presets are
  closed formats and are not read.
- Windows **VST2** plugins are not hosted (VST2 is discontinued and its SDK is not open). Many are also sold as VST3.

Every plugin runs in its own `freestudio-plugin-host` process, so a crash or hang mutes that slot (effects pass the
dry signal) instead of stopping the session, and the plugin restarts with its last state.

## Audio cards and drivers

FreeStudio talks to sound cards through four backends behind one `AudioBackend` interface:

| Backend | When to use it |
| --- | --- |
| `pipewire` | Default on current distros. Shares the card with other apps. `--exclusive` forces our buffer and rate on the graph. |
| `jack` | jackd, or PipeWire's JACK layer. The server owns rate and buffer. |
| `alsa` | Straight to the hardware (`hw:CARD=...`), no server. Lowest latency; takes the card exclusively. |
| `dummy` | No card: a silent clock so the app still runs. Also used while a lost card is unplugged. |

```sh
freestudio-cli devices                                   # list devices, channels, rates, buffers
freestudio-cli play 5 --backend alsa --device hw:CARD=USB,DEV=0 --rate 48000 --buffer 64 --out 3,4
freestudio-cli watch 60 --backend pipewire               # play and report hotplug, loss and reconnect
freestudio-cli latency --in 1 --save                     # loopback cable: measure the real round trip
freestudio-cli settings                                  # show ~/.config/freestudio/audio.conf
```

Channels are 1-based on the command line and in the settings file, as printed on the interface.
For real-time priority add yourself to the `audio` group (or install rtkit); the CLI says whether it got it.

### CPU threads

Mixer strips are computed in parallel: each strip with its channels, pedalboard and plugins is one task, shared out
between the audio thread and its helpers. The reverb and delay buses follow, also side by side, and the master last.
The sound is the same bit for bit whatever the number of threads.

- **CPU threads** in the audio settings, or `threads=` in `audio.conf`: 0 is automatic (all cores but one, at most 8),
  1 turns it off.
- One strip is never split, so a single very heavy strip is as heavy as before. Small projects stay on one thread,
  where waking others would cost more than it saves.
- Helpers need the same real-time priority as the audio thread, from the `audio` group or rtkit (with libdbus). A
  helper that cannot get it is left out; the audio settings show how many are in use.

## Guitar rig (pedalboard and amp heads)

```sh
./build/src/app/freestudio-cli rig-list                                # 12 pedals, 5 amp heads, 2 cabinets, factory presets
./build/src/app/freestudio-cli rig-demo metal.wav modern-metal         # built-in demo riff through a factory rig
./build/src/app/freestudio-cli rig-demo clean.wav glass-clean 9.6 clean
./build/src/app/freestudio-cli rig my-di.wav out.wav desert-crunch     # your own DI recording (16/24/32-bit or float WAV)
./build/src/app/freestudio-cli rig-save desert-crunch my-rig.json      # write a preset to edit by hand, then pass the .json path
```

Play live through a rig (guitar or bass plugged into the audio interface):

```sh
./build/src/app/freestudio-cli rig-inputs                              # every input jack the drivers can see
./build/src/app/freestudio-cli rig-live modern-metal --in 1 --buffer 64   # input 1 through the rig until Ctrl+C
./build/src/app/freestudio-cli rig-live worn-cassette --in 2 --gain 6     # input 2, 6 dB of input trim
```

`--mode mono|sum|stereo` picks how the inputs feed the rig (mono, the default, is right for one guitar).
Use a small buffer (64 or 128) so the delay between picking and hearing stays under about 10 ms.
In code, `rig::LiveRig` wires input, board and output together, and `rig::listInputChoices()` plus
`rig::applyInputChoice()` drive the GUI's input picker.

Fifth Dub is a tape generation-loss pedal: wow and flutter, saturation, shrinking bandwidth,
hiss and dropouts, as if the sound were dubbed onto worn cassette again and again.

Device artwork lives in `assets/themes/default/art/rig/` as one SVG plus a `.layout.json` per device.
The window paints its own simple pedals and does not use these images yet. They are placeholders made by `tools/gen_rig_art.py`; replace any SVG to give a device real art.

## Layout

| Path | Module | Notes |
| --- | --- | --- |
| `src/core` | Project model | Ticks at 960 PPQ, channels, patterns, playlist. No Qt, no audio. |
| `src/engine` | Real-time engine | Lock-free SPSC queue, audio graph, built-in nodes. No locks or allocation in `process()`. |
| `src/packages` | `.fspack` packs | Manifest model and validation (IDs, versions, zip-slip, blocked executables). |
| `src/io` | Audio I/O | `AudioBackend` interface; PipeWire, JACK, ALSA, dummy and offline backends; device manager (fallback, hotplug, reconnect); settings file; latency probe; WAV writer. |
| `src/vinyl` | Turntable vinyl control | Timecode formats, decoder, scratch deck. See `docs/turntable-vinyl-control.md`. |
| `src/midi` | Controllers | MIDI parsing, controller profiles, MIDI learn, pad mode (banks, note repeat, 16 levels, choke), ALSA device detection. |
| `profiles/controllers` | Profiles | One JSON file per controller model. Values marked as unchecked need a hardware owner to confirm. |
| `src/rig` | Guitar rig | Pedals, amp heads and cabinets chained in series on a pedalboard. Real-time safe, same rules as the engine. |
| `src/studio` | Studio engine | Sequencer, sampler and synth voices, pads, deck and mixer in one real-time node; built-in sounds, project files, WAV render. No Qt. |
| `src/app` | Apps | `freestudio-cli`, the Qt GUI (`src/app/gui`), and `freestudio-plugin-host` (the plugin sandbox and scan helper). |
| `src/plugins` | Plugin hosting | Registry, scanner, sandbox client (`freestudio::plugins`, linked by the DAW) and format hosts for VST3, CLAP and LV2 (`freestudio::plugin_hosting`, linked only by `freestudio-plugin-host`). |
| `third_party/clap` | CLAP headers | Vendored, MIT. |
| `third_party/vst3` | VST3 interface headers | Vendored, MIT (VST SDK 3.8.1 `pluginterfaces`). |
| `tests` | Unit tests | Plain CTest executables; move to Catch2 as they grow. `tests/plugins` builds test `.clap` files, including ones that crash and hang on purpose. |

## License

Not chosen yet (the design proposes GPL-3.0-or-later). Add a `LICENSE` file before publishing.
