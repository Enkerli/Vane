# Cushion

A reverb for wind and voice sections (a sax section, a vocal quartet), after a small woody rehearsal room with
carpet and fabric panels. The aim: not dry, not metallic. The sound lingers, its highs die sooner than its mids, its
lows don't boom, and no single resonance rings out. A cushion for the sound, the kind of reverb one barely notices.

- [docs/LITERATURE.md](docs/LITERATURE.md): what the research says about metallic reverbs, smooth tails, "warmth",
  and how to study a percept like this with listeners.
- [docs/DESIGN.md](docs/DESIGN.md): the brief read as goals, the signal path, what is measured, how the
  measurements chose the voicing, the results against reference reverbs, and a listening plan.

**Status: 0.1.0.** The core, its measurements and tests, and a plugin with JUCE's generic editor are done. **It has
not been judged by ear yet.** The measures say the tail is smooth, decays on target and leaves a tuned note alone.
Whether it sounds like the room is the next question (DESIGN.md, "Listening").

## The knobs

| Knob | Range (default) | What it does |
| --- | --- | --- |
| Mix | 0–100% (30) | wet against dry, equal power |
| Size | 0–100% (50) | a booth to a large rehearsal room: the delays scale 0.6× to 1.5× |
| Decay | 0.2–4 s (1.1) | the decay time in the mids (500 Hz–1 kHz) |
| Low Decay | 0.5–1.5× (0.9) | the lows' decay against the mids' (under 1: wood panels take bass, no boom) |
| Warmth | 0–100% (60) | how much sooner the highs and the air die (carpet, fabric); also darkens the later reflections |
| Early | 0–100% (70) | the early reflections' level |
| Diffusion | 0–100% (60) | the reflections smeared (0: distinct; 100: soft bursts) |
| Pre-delay | 0–60 ms (6) | before the reflections and the tail |
| Motion | 0–100% (35) | the tail's mixing turns slowly (no pitch change on a held note) |
| Width | 0–100% (80) | the wet's stereo width |
| Tone | −1 to +1 (0) | the wet's tilt, darker to brighter |
| Room | 1–64 (1) | another room of the same kind: other reflection times, delays and signs |

## Build

The core (`Source/CushionReverb.h`) is one header with no dependencies. The tools and tests need only a C++17
compiler and CMake:

```sh
cmake -S Cushion -B Cushion/build -DCMAKE_BUILD_TYPE=Release && cmake --build Cushion/build
ctest --test-dir Cushion/build                 # the checks (tests/cushion_tests.cpp)
Cushion/build/cushion-measure                  # Cushion against Vane's Room, Schroeder's reverberator and noise
Cushion/build/cushion-measure --wav irs/       # also write each impulse response (folder must exist)
Cushion/build/cushion-measure --sweep          # rerun the steps that chose the voicing (DESIGN.md)
```

The plugin (AU and VST3 on macOS, VST3 and LV2 on Linux, VST3 on Windows; no standalone app). JUCE is taken from
`-DJUCE_PATH=...`, `$JUCE_PATH`, a `JUCE` folder beside the repository, or `/Applications/JUCE`, else fetched (8.0.13):

```sh
cmake -S Cushion -B Cushion/build-plugin -DCMAKE_BUILD_TYPE=Release -DCUSHION_PLUGIN=ON
cmake --build Cushion/build-plugin
```

Built plugins are copied into the user plug-in folders (`~/Library/Audio/Plug-Ins/` on macOS);
`-DENKERLI_INSTALL_PLUGINS=OFF` keeps them in the build folder. `cushion-hostcheck` loads a built plugin as a host
would and checks it:

```sh
Cushion/build-plugin/cushion-hostcheck_artefacts/Release/cushion-hostcheck Cushion/build-plugin/Cushion_artefacts/Release/VST3/Cushion.vst3
```

CI (`.github/workflows/cushion.yml`) runs the tests and the measurements, builds the Linux plugin and runs the host
check on its VST3 and LV2. macOS has not been built yet.

## Listening to the impulse responses

`cushion-measure --wav DIR` writes 32-bit float stereo impulse responses, 3.5 s at 48 kHz. Any convolution reverb
can load them to compare versions on real recordings:

| File | What it is |
| --- | --- |
| `cushion.wav` | the defaults |
| `cushion-still.wav` | the same, MOTION 0 (a fixed network) |
| `cushion-erfed.wav` | the same network, with the early reflections fed into the tail (the comb that caused the ringing) |
| `cushion-first.wav` | as first built: 16 lines of 11–41 ms, reflections fed in |
| `vane-room.wav` | Vane's Room (8 lines), for comparison |
| `schroeder.wav` | Schroeder's 1962 reverberator: the classic metallic one |
| `noise.wav` | decaying Gaussian noise: smooth by construction, with no room in it |

## Files

| Path | What it is |
| --- | --- |
| `Source/CushionReverb.h` | the reverb: header only, no JUCE, real-time safe (allocates only in `prepare`) |
| `Source/Analysis.h` | the measures (decay times, echo density, ringing, pitch spread, correlation) |
| `cli/cushion_measure.cpp` | measurements, sweeps, impulse responses |
| `tests/cushion_tests.cpp` | the core's checks |
| `Plugin/` | the JUCE plugin (`CushionProcessor`), its CMake (`Plugin.cmake`), the host check |
| `docs/` | LITERATURE.md, DESIGN.md |
