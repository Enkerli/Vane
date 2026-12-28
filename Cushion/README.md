# Cushion

A reverb for wind and voice sections (a sax section, a vocal quartet), after a small woody rehearsal room with
carpet and fabric panels. The aim: not dry, not metallic. The sound lingers, its highs die sooner than its mids, its
lows don't boom, and no single resonance rings out. A cushion for the sound, the kind of reverb one barely notices.

- [docs/LITERATURE.md](docs/LITERATURE.md): what the research says about metallic reverbs, smooth tails, "warmth",
  and how to study a percept like this with listeners.
- [docs/DESIGN.md](docs/DESIGN.md): the brief read as goals, the signal path, what is measured, how the
  measurements chose the voicing, the results against reference reverbs, and a listening plan.

**Status: 0.4.0.** Done:
- the core, with its measurements and tests;
- the plugin, with its own panel, light (paper and ink) or dark like the rest of the suite;
- (0.4.0, from the first tests) every knob moves without a noise of its own, measured; an **Engine** menu that plays
  the reference impulse responses by convolution beside the live reverb; the decay display's points can be dragged;
  Air Decay; an icon.

**It has not been judged by ear yet.** The measures say the tail is smooth, decays on target and leaves a tuned note
alone. Whether it sounds like the room is the next question (DESIGN.md, "Listening").

## Getting it

Cushion is its own plugin, not part of Vane or Vane FX: in a host it is **Cushion** (Enkerli), an audio effect
listed with the reverbs. Insert it on a track or a bus and its panel opens; there is nothing to switch on first.

- **Built with Vane** (macOS): Vane's own build makes it too (`cmake --build build-mac --target Cushion_AU
  Cushion_VST3`, or no target for everything) and copies it beside Vane's plug-ins.
- **On its own**: the commands under "Build" below.
- **From CI**: the `cushion` workflow's `cushion-macos` download (AU and VST3, not notarized: clear the
  quarantine flag with `xattr -dr com.apple.quarantine` on each bundle).

## The panel

![Cushion's panel](docs/media/panel.png)

**Look** (top right) chooses light or dark. Auto follows the system's setting, as the suite's pages do; Light and
Dark stay put. The choice is a preference, not part of a session: one setting for every Cushion, kept in
`Enkerli/Cushion.settings` (Application Support on macOS, `~/.config` on Linux).

![The same panel, dark](docs/media/panel-dark.png)

The knobs sit in four groups by what they change:
- ROOM: where the sound is;
- DECAY: how long it lingers, per band;
- REFLECTIONS: the first 90 ms;
- SPACE: how the tail moves and spreads.

Mix has its own big knob, and Output its own smaller one under it. Two displays show the room the knobs made:
- **Decay across frequency**: the room's decay time from 60 Hz to 16 kHz (blue), computed from the filters actually
  built, against what Decay, Low Decay, Warmth and Air Decay aim at (amber dots). **Drag a dot** up or down to set
  that band's decay: LOWS sets Low Decay, MIDS sets Decay, HIGHS sets Warmth (the air follows), AIR sets Air Decay.
  The knobs follow, and a host records the drag as their automation. Double-click a dot for its default.
- **Early reflections and the tail**: each reflection as a stem (left above, right below), the pre-delay, and when
  the tail starts.

**Engine** (top right, beside Look) plays Cushion live, or one of the impulse responses it was measured against
(below, "Listening to the impulse responses"), by convolution, so they can be compared by ear on the same track. Each
IR is brought to the energy of Cushion's own, so a switch compares rooms, not levels; a switch crossfades. With an IR,
Mix, Pre-delay, Width, Tone and Output act as they do live; the knobs that shape the room are shown faint, and the displays
show the IR: its decay per octave (T30, measured) and its first 150 ms.

![Engine: an impulse response (Vane's Room)](docs/media/panel-ir.png)

A line at the bottom says what the control under the pointer does. Double-click a knob for its default; Shift-drag
for fine steps. The window scales from 75% to 150%. DESIGN.md, "The panel", has more.

## The knobs

| Knob | Range (default) | What it does |
| --- | --- | --- |
| Mix | 0–100% (30) | wet against dry, equal power |
| Size | 0–100% (50) | a booth to a large rehearsal room: the delays scale 0.6× to 1.5× |
| Decay | 0.2–4 s (1.1) | the decay time in the mids (500 Hz–1 kHz) |
| Low Decay | 0.5–1.5× (0.9) | the lows' decay against the mids' (under 1: wood panels take bass, no boom) |
| Warmth | 0–100% (60) | how much sooner the highs and the air die (carpet, fabric); also darkens the later reflections |
| Air Decay | 0.5–1.5× (1) | the air's decay (~10 kHz) against what Warmth gives it |
| Early | 0–100% (70) | the early reflections' level |
| Diffusion | 0–100% (60) | the reflections smeared (0: distinct; 100: soft bursts) |
| Pre-delay | 0–60 ms (6) | before the reflections and the tail |
| Motion | 0–100% (35) | the tail's mixing turns slowly (no pitch change on a held note) |
| Width | 0–200% (80) | the wet's stereo width: 0 mono, 100 as the room made it, over 100 wider still (mid/side: the side raised, the mono sum unchanged) |
| Tone | −1 to +1 (0) | the wet's tilt, darker to brighter |
| Room | 1–64 (1) | another room of the same kind: other reflection times, delays and signs |
| Engine | Cushion (live), or an IR | the live reverb, or a reference impulse response played by convolution |
| Output | −12 to +12 dB (+1.5) | the whole output's level, after Mix: makeup for the equal-power mix (below) |

**Output.** Mixing at equal power, the dry loses 1.5 dB at Mix 30%, and the wet that replaces it is 4–5 LU quieter
than the dry (its highs die early, and loudness weighs the highs), so at 0 dB Cushion measures 0.3–1.0 LU softer
than the dry sound. Output's default, +1.5 dB, makes up for it: the default room measures +0.5 to +1.2 LU against
the dry (`cushion-measure --loudness`, DESIGN.md "Loudness"). Each preset carries its own Output. A session saved
before Output existed opens at 0 dB, as loud as it was.

**Presets.** Ten factory presets (`Source/Presets.h`): rooms of the same kind, from a practice booth to a softened
chapel, and a few uses (Section glue, Soloist's halo, a send version of the default, all wet). A host's preset menu
lists them (they are the plugin's programs), and so does the panel's PRESET menu, which says "(edited)" once a knob
has moved. Each sets every knob, Mix and Output included, and the live engine. They are starting points, not yet
judged by ear.

**Your own presets.** The same PRESET menu lists yours under the factory ones, and saves them: **Save as...** (a name;
a name already taken asks before it overwrites), **Save over "name"** (the one chosen last), **Delete "name"...**
(asks first), and **Show the presets' folder** (not on iPadOS). Each is a small XML file, `<name>.cushionpreset`, with
every parameter's value:

| System | Folder |
| --- | --- |
| macOS | `~/Library/Application Support/Cushion/Presets` |
| iPadOS | `Library/Application Support/Cushion/Presets` inside the container (the app's and the AUv3's are separate) |
| Linux | `$XDG_DATA_HOME/Cushion/Presets` (`~/.local/share/Cushion/Presets`) |
| Windows | `%APPDATA%\Cushion\Presets` |

Copy a file to another machine's folder and it appears in the menu. A session remembers which of yours it was on. A
host's own presets (Logic's, AUM's, a DAW's) save the whole state as before; the host's program list stays the ten
factory presets.

Any knob can move while the sound plays, by hand or by automation, without a click or a zipper: gains and decay times
glide, the reflections and the pre-delay crossfade to their new pattern, Size glides the delay lengths (the tail
bends in pitch a little while it moves, as a tape would), and a new Room is a second network that takes the input
over while the old one rings out. `cushion-tests` measures it (DESIGN.md, "Moving a knob").

## Takes: Keep, and what Cushion adds to other pieces' takes

Cushion remembers the last two minutes of what came in, what it played, and (since 2026-12-28) the MIDI it was sent.
Nothing is kept on disk until someone presses Keep.

**When another piece keeps a take** (Vane, Frankensax, another Cushion), Cushion adds its part beside that take's
files: its wet and dry sound, and, when MIDI reached it, `<take> cushion.mid` with the notes, the controllers, and the
chords a piece upstream sent as the suite's SysEx (GloriArp, Progression Studio). It leaves out notes the instrument it
heard kept already, and chords the take has already. With a **Group** set (the field beside Keep), it adds to that
group's takes and to takes with no group whose sound it heard.

**Keep** (the button beside the Group field) keeps the last phrase Cushion heard: from the first sound or note after
two seconds of quiet, to the last, with the room's tail. It is for a track whose instrument keeps no takes of its own
(a hardware synth, Menagerie, Swoop), or Cushion on a group's bus. The take goes to `Takes/Groups/<date time> <group>/`
with a Group set, else `Takes/Cushion/<date time> Cushion/`, inside the suite's takes folder (`~/Music/MTILT/Takes`
on a Mac). Its lanes: the sound that came in (the take's main sound), the room, the notes and the chords. Members of
the group then have 20 seconds after the take's end to add their parts; the hint bar names them as they come, and
then Cushion writes the take's library item.

**MIDI into Cushion, by format.** VST3, CLAP and LV2 take MIDI. The AU stays an effect (`aufx`) so Logic sessions keep
it, and an AU effect gets no MIDI: in Logic, Cushion keeps sound only. In Bitwig, notes stop at the instrument, so Cushion
right after it on the track gets the sound but no notes, and Cushion before it gets notes but no sound. What works
(tried 2026-12-28): Cushion inside an Instrument Layer with the instrument, where both reach it; the take is then
named after the layer, so rename the layer to name your takes. With Frankensax or Vane, give the instrument and its
Cushion the same Group instead: the instrument adds its own notes to Cushion's take.

**Chords.** The suite's SysEx reaches Cushion only where the host passes SysEx between plug-ins, and Bitwig doesn't
(checked 2026-12-28 with the suite's `tools/clap-chords-check`). So Cushion also takes the chords two other ways, the
first it finds: chords held as notes on channel 16 (GloriArp's "Chords as notes on 16", Progression Studio's chord
channel layout), and the chord that GloriArp and Progression Studio leave in the suite library folder
(`<library>/chords/`, `Source/SuiteChords.hpp`), from a sender in Cushion's Group or with none. In Bitwig the folder
needs nothing set up. Vane, Frankensax and Menagerie play channel 16, so keep the channel 16 setting off when one of
them follows GloriArp.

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

The plugin: AU and VST3 on macOS, AUv3 on iPadOS, VST3 and LV2 on Linux, VST3 on Windows. There is no standalone
app, except the one iPadOS needs around an AUv3. JUCE is taken from `-DJUCE_PATH=...`, `$JUCE_PATH`, a `JUCE`
folder beside the repository, or `/Applications/JUCE`, else fetched (9.0.7):

```sh
cmake -S Cushion -B Cushion/build-plugin -DCMAKE_BUILD_TYPE=Release -DCUSHION_PLUGIN=ON
cmake --build Cushion/build-plugin
```

**Trying it on a Mac without building.** Each push builds the AU and the VST3 (Apple Silicon and Intel) and checks
them with `auval` and the host check: the `cushion` workflow's run on GitHub has a `cushion-macos` download. Unzip
`Cushion.component.zip` into `~/Library/Audio/Plug-Ins/Components/` and `Cushion.vst3.zip` into
`~/Library/Audio/Plug-Ins/VST3/`. They are not notarized, so macOS blocks a downloaded copy until its quarantine
flag is cleared:

```sh
xattr -dr com.apple.quarantine ~/Library/Audio/Plug-Ins/Components/Cushion.component ~/Library/Audio/Plug-Ins/VST3/Cushion.vst3
```

**On an iPad.** CI builds the AUv3 unsigned, which proves it builds but cannot be installed. To put it on an iPad,
generate an Xcode project on a Mac, choose your team for the `Cushion_Standalone` and `Cushion_AUv3` targets
(Signing & Capabilities; a free Apple ID works, for 7 days at a time), and run `Cushion_Standalone` on the iPad.
Hosts such as AUM, Loopy Pro or Logic for iPad then list Cushion as an effect.

```sh
cmake -S Cushion -B Cushion/build-ios -G Xcode -DCMAKE_SYSTEM_NAME=iOS -DCUSHION_PLUGIN=ON
open Cushion/build-ios/Cushion.xcodeproj
```

Built plugins are copied into the user plug-in folders (`~/Library/Audio/Plug-Ins/` on macOS);
`-DENKERLI_INSTALL_PLUGINS=OFF` keeps them in the build folder. `cushion-hostcheck` loads a built plugin as a host
would and checks it:

```sh
Cushion/build-plugin/cushion-hostcheck_artefacts/Release/cushion-hostcheck Cushion/build-plugin/Cushion_artefacts/Release/VST3/Cushion.vst3
```

On Linux the panel needs a display: run the host check under `xvfb-run -a` to open it (VST3).
`cushion-snapshot` draws the panel to a PNG, at any parameter values, light unless `look=dark` (without changing
the saved Look):

```sh
xvfb-run -a Cushion/build-plugin/cushion-snapshot_artefacts/Release/cushion-snapshot panel.png 2 decay=2.4 warmth=0.85
xvfb-run -a Cushion/build-plugin/cushion-snapshot_artefacts/Release/cushion-snapshot panel-dark.png 2 look=dark
```

The LV2 panel is not opened by the host check, because JUCE's LV2 host fails on Xvfb before the plugin's code runs.
To see the LV2 panel in a real host, use jalv. Copy `Cushion.lv2` into `~/.lv2`, start `jackd -d dummy`, and run
`jalv.gtk3 https://enkerli.com/plugins/cushion`. Remove the copy afterwards: with two copies, the host check finds
neither.

CI (`.github/workflows/cushion.yml`) does the following:
- runs the tests and the measurements;
- builds the Linux plugin;
- runs the host check on its VST3 and LV2 (the VST3's panel included);
- uploads a snapshot of the panel;
- builds the AU and the VST3 on macOS, checks them with `auval` and the host check, and uploads them
  (`cushion-macos`);
- builds the AUv3 for iPadOS, unsigned.

## Listening to the impulse responses

The plugin's **Engine** menu plays these same impulse responses (made by the same code, `Source/References.h`, at
the session's sample rate; nothing is read from disk). `cushion-measure --wav DIR` writes them as 32-bit float stereo
files, 3.5 s at 48 kHz, for any other convolution reverb:

| File | What it is |
| --- | --- |
| `cushion.wav` | the defaults |
| `cushion-still.wav` | the same, MOTION 0 (a fixed network) |
| `cushion-plain.wav` | the same, MOTION 0 and DIFFUSION 0 |
| `cushion-erfed.wav` | the same network, with the early reflections fed into the tail (the comb that caused the ringing) |
| `cushion-first.wav` | as first built: 16 lines of 11–41 ms, reflections fed in |
| `vane-room.wav` | Vane's Room (8 lines), for comparison |
| `schroeder.wav` | Schroeder's 1962 reverberator: the classic metallic one |
| `noise.wav` | decaying Gaussian noise: smooth by construction, with no room in it |

## Files

| Path | What it is |
| --- | --- |
| `Source/CushionReverb.h` | the reverb: header only, no JUCE, real-time safe (allocates only in `prepare`) |
| `Source/Analysis.h` | the measures (decay times, echo density, ringing, pitch spread, correlation, clicks) |
| `Source/References.h` | the reference impulse responses (Cushion's variants, Vane's Room, Schroeder's, noise) |
| `cli/cushion_measure.cpp` | measurements, sweeps, impulse responses |
| `tests/cushion_tests.cpp` | the core's checks |
| `Plugin/` | the JUCE plugin (`CushionProcessor`), its panel (`CushionEditor`), its CMake (`Plugin.cmake`), the host check, the snapshot tool, the user presets' check (`cushion-presetcheck`) |
| `docs/` | LITERATURE.md, DESIGN.md, and `media/` (the panel's snapshots) |
| `Assets/icon/` | the icon (SVG, in the MTILT Suite family) and the PNGs the plugin and the iPadOS app use |
