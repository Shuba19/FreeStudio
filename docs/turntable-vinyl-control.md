# Turntable vinyl control

Status: first working version (milestone "vinyl-0"). Guesses are marked **(guess)**.

## Goal

Let a producer put a record on a real turntable and scratch any sample, loop or track
in FreeStudio with their hands: forward plays, backward plays in reverse, holding the
platter stops, dropping the needle jumps. The point is the tactile feel of vinyl, not
DJ mixing, so the deck is a normal graph node that can sit on any channel.

## Approach: timecode vinyl first

A plain music record tells the computer very little about where the needle is. A
**timecode record** is made to be read: it carries a stereo sine carrier whose two
channels are 90 degrees apart, plus one data bit per carrier cycle. That gives:

- **Speed and direction** from the carrier phase, at any speed, every sample.
- **Absolute position** from the bits: they form a maximal-length LFSR sequence, so any
  20 to 23 bits in a row name exactly one place on the record.

This is how Serato, Traktor, Rekordbox DVS, Mixxx and xwax work. FreeStudio reads the
existing records, so users can buy any of them second hand. We do not press our own.

Plain-record tracking is a later experiment (see the end).

## Supported formats

`freestudio-cli formats` lists them. Parameters come from xwax (`timecoder.c`, GPL-3), which
reads these records in production. **Not yet checked against a physical record in FreeStudio.**

| id | Record | Carrier | Length |
| --- | --- | --- | --- |
| `serato_2a` / `serato_2b` | Serato Control Vinyl 2nd Ed. | 1000 Hz | 12 / 15 min |
| `serato_cd` | Serato Control CD | 1000 Hz | 16 min |
| `traktor_a` / `traktor_b` | Traktor Scratch MK1 | 2000 Hz | 12 / 18 min |
| `mixvibes_v2`, `mixvibes_7inch` | MixVibes | 1300 Hz | 12 / 4 min |
| `pioneer_a` / `pioneer_b` | Rekordbox DVS Control Vinyl | 1000 Hz | 11 / 15 min |

Each format also says which channel carries the bits, and whether bits sit on the
positive or negative peak and which channel leads when the record goes forwards. Traktor
MK2 and Serato's newer "NoisMap" records use different encodings and are not supported **(open question)**.

## Signal chain

```
turntable -> phono preamp (RIAA) -> line in of audio interface
          -> JACK / PipeWire-JACK in_L, in_R -> AudioGraph::process(inputs)
          -> ScratchDeck: TimecodeDecoder -> track position -> cubic resampler -> out
```

- The engine change is small: `ProcessContext` now carries an optional stereo input
  block, `AudioGraph::process` has an overload that takes one, the JACK backend can
  register `in_L`/`in_R` and auto-connect the first two capture ports, and
  `OfflineBackend::setInput` feeds a recording for tests and offline renders.
- **Phono vs line**: turntables without a built-in preamp need a phono stage or an
  interface with phono inputs. Timecode works fine through RIAA EQ, which is what DJ
  interfaces do **(guess, matches xwax/Mixxx docs)**.
- **Latency**: the decoder adds a few ms of tracking lag on top of the JACK period. At
  48 kHz and 128-frame periods the round trip is about 6 ms plus converter latency,
  which feels immediate for scratching **(guess, needs a hands-on test)**.

## Decoder (`src/vinyl/TimecodeDecoder.*`)

Per sample, real-time safe (no locks, no allocation; the lookup is a binary search):

1. **Conditioning.** Pick primary/secondary channels and signs per format so the signal
   becomes a canonical `(x, y) = (a cos t, sin t)` where `t` grows forwards. Remove DC
   (1 Hz one-pole), follow the peak level (50 ms release), and squelch below about
   -46 dBFS **(guess, tune per interface)**.
2. **Motion path.** `atan2(y, x)` gives the carrier phase. It is unwrapped and fed to a
   second-order tracking loop (default 80 Hz bandwidth, damping 0.8). The loop output is
   the position in cycles with sub-cycle precision and the speed (`1.0` = nominal).
   It smooths the phase ripple caused by the amplitude-coded bits without adding much lag.
   This path keeps working during fast scratches when the bits are unreadable.
3. **Bit path.** On each zero crossing of `y` (with 10% hysteresis) while `x > 0`, read
   one bit: the peak of `x` compared with a running average of recent peaks. The direction
   is the direction of the crossing. Bits are shifted into a register in record order
   (forwards: in at the MSB; backwards: in at the LSB) and checked against the LFSR's
   predicted next value. After 24 agreeing bits **(guess, xwax uses a similar count)** the
   register is looked up.
4. **Snapping.** A bit is read at a whole cycle, so the tracked position can only be off
   by a whole number of cycles: the decoder shifts it by `round(true - tracked)`. Small
   shifts are the initial lock; large ones are needle drops and are counted as jumps.
   Backwards, the newest bit belongs to cycle `index - (bits - 1)`; xwax does not correct
   for this, FreeStudio does (tested).
5. After 100 ms of silence the lock is dropped (needle lifted).

Measured on the synthesised signal (`tests/test_vinyl.cpp`): lock in 24 to 48 ms,
position error under 0.01 ms at steady speed in both directions, needle drops followed
in under 100 ms, under 0.5 ms error during 4 Hz baby scratches at 1.5x, unaffected by
-40 dB noise. Real records add wow, flutter, dust and cartridge crosstalk, so expect worse.

## Scratch deck (`src/vinyl/ScratchDeck.*`)

An `engine::Node` that plays a `DeckSample` (stereo floats at their own rate):

- **Absolute mode** (default): track time = record time x speed scale + cue offset.
  Needle drops jump in the track. Until the first lock it behaves like relative mode.
- **Relative mode**: only motion counts, needle drops are ignored. Use it with worn
  records, or to scratch a short loop from wherever the needle is.
- **Speed scale**: for a 33 record played at 45 rpm, set `33.333 / 45`.
- Cubic Hermite interpolation per output sample; silence outside the sample.
- Setters are atomics (UI thread), telemetry (speed, track time, lock, level) is
  published once per block for the GUI.

## Trying it

```sh
./build/src/app/freestudio-cli formats
./build/src/app/freestudio-cli timecode tc.wav serato_2a 5          # fake record, 5 s, normal speed
./build/src/app/freestudio-cli render track.wav 10                   # or any WAV of yours
./build/src/app/freestudio-cli scratch-render tc.wav track.wav out.wav serato_2a
./build/src/app/freestudio-cli scratch my_loop.wav serato_2a          # live, record on the inputs
./build/src/app/freestudio-cli scratch my_loop.wav serato_2a relative
```

You can also record your turntable with any recorder (Audacity, `pw-record`) and
feed that WAV to `scratch-render` to debug a setup without real-time pressure.

## Next steps

1. **Hands-on test with real records** (Serato and Traktor first): confirm channel order,
   polarity, bit threshold and squelch; record reference captures into `tests/data`.
2. **GUI**: lissajous scope (x against y) for setup, lock/level lamps, rotating platter
   and waveform with the needle position, mode and cue controls.
3. **Calibration wizard**: detect format, swapped channels and level automatically
   (try each format's LFSR on a few seconds of input).
4. **Deck features**: cue points, loop inside the sample, slip mode, a pitch readout,
   a short fade at stops to avoid DC clicks, sample loading off the audio thread
   with an atomic swap.
5. **Mixer/controller integration**: crossfader and cut from MIDI controllers (shared
   with the MIDI thread's work), so a turntable plus a controller is a full scratch setup.
6. **Recording the scratch** as automation (record position over time) so a performance
   can be edited and re-rendered offline.

## Later experiment: plain-record tracking

Goal: scratch with an ordinary record, using its own music as the "timecode".

- Digitise the record once at known speed as a reference.
- At play time estimate speed from the short-time spectrum (pitch shift of the whole
  spectrum) and align position against the reference with onset/chroma features and a
  constrained dynamic-time-warping search near the last known position.
- Expected limits **(guess)**: tens of ms of latency, ambiguity on loops and silence,
  no direction information during very slow moves. Fine for slow "tape-stop" style
  moves, probably not for fast cuts. Worth a prototype only after timecode works well.

## Legal note (not legal advice)

The formats are read for interoperability, as xwax and Mixxx have done for years.
FreeStudio contains no code from xwax; it re-implements the published method and uses the
published format constants. Both projects are GPL-3, which is the license the FreeStudio
design proposes, so borrowing code later would also be fine with attribution.
