# Vane panel redesign: handoff to the coding agent

*29 November 2026. From the design runs of 17 and 29 November (Alex with Claude). Written for whoever implements the new panel in `music-suite/apps/vane/index.html`.*

This brief tells you what the new panel must be, and where the decisions are yours. Sections marked **Must** are design decisions: keep them unless you find they can't work, and then say so in the PR. Sections marked **Your call** leave the implementation, and sometimes the exact behaviour, to you. Write down what you choose.

The reference prototype is in [`prototype/Proto.dc.html`](prototype/Proto.dc.html). It's a clickable iPad mock-up running on a simulated phrase. It uses a design-canvas format: the logic is a plain JS class at the bottom (`renderVals()` builds everything the page shows), and the markup above it uses `{{holes}}`, `<sc-if>` and `<sc-for>`. Read it for behaviour, data and wording, but don't port it line by line. The two other files in `prototype/` are the "where everything goes" map and the low-fidelity screens.

---

## 1. The problem

Today's panel is an editor with a lab notebook inside it. It has eight places (Patch, Matrix and Presets tabs, four Stage views, a Rig modal) and no modes, so a player opening it can't tell what they're meant to do. Most controls carry a paragraph of text. On narrow windows, the page and the tab body both scroll (`body{overflow:auto}` at ≤860 px plus `.tabbody{overflow-y:auto}`). Legacy controls show even where they do nothing. There is one level of undo. Nothing shows the playing itself well enough to perform with.

The redesign separates **playing** (the main use, on any device, often with nobody looking at the screen) from **designing a sound** (at a desk, by ear, holding a note and moving a slider). Vane should work as a synth in *anyone's* playflow, not one person's rig.

## 2. Constraints (Must)

- **Parameter ids and choice indices never change.** Reorganise the presentation only. Old presets and sessions must load and sound the same.
- **Labels that come from C++ are ASCII** (see `Vane/CLAUDE.md`: no `→`, `×` or `·` in APVTS names). Panel-only labels in JS may use Unicode.
- **One UI** serves the plugin (JUCE WebView, `window.__JUCE__` bridge) and the browser build (`synth-main.js`, simulated input).
- **The list of reed models varies by build.** Public builds have MiniSax and WindCore; private builds add models such as Frankensax. The panel gets the list from the plugin (`reedModels` event) and must work with any number of models. A preset naming a model this build lacks plays as WindCore and says so (this already happens: keep it).
- **Use the `--vn-*` tokens** and the existing `[data-theme]` mechanism. **Light is the default in both modes**; dark keeps working through the theme switch. Don't hard-code colours.
- **Vanilla JS + SVG, no build step,** in the existing file structure.

## 3. The shape of the app (Must)

| | What it is | Notes |
|---|---|---|
| **Play** | The default mode. Shows the playing and gets out of the way. | iPad on stage, Pi, FM1 later, a DAW track. Must also work with no screen (§4.8). |
| **Design** | The workshop: the open Sound, edited by ear. | Desk first, but must work on iPad. |
| **A Sound** | The one object. What a preset is, and what a program change selects. | Played by, Source, Shape, Space, Movement (routes), Playing, Tuning. |
| **Settings** | Rare, Vane-wide. | Tuning *source* (MTS-ESP or internal), what Vane hears (read-only), audio-in state, compatibility (legacy routes and parameters, models this build lacks), theme. |
| **Outside Vane** | Not Vane's job. | Rigs and playflows (Manifold), breath shaping and flubs (Flue), reverb chains, long recording. Vane *listens* to these; it doesn't rebuild them. |

The mode switch is a two-way segmented control (Play | Design), top left, always visible, 44 pt targets.

**The Rig modal leaves the user-facing UI.** Its job becomes a read-only "What Vane hears" in Settings: controller name, channels, MPE or not, bend ranges, 14-bit pairs. It's filled by what arrives (the existing `midiProbe`, `controllerState`, `controllerLabel` events), and later by a peer or Manifold. Keep the code paths that *apply* profiles; just stop presenting rig-building as a task in Vane.

Today's tabs move as follows:

| Today | Goes to |
|---|---|
| Presets tab | Play: the set you step through. Design: save, compare, revert. One library, not a tab. |
| Matrix tab | Design › Movement, inside the Sound. Each route also shows as a ring on the control it moves. Keep the 24-slot list as a detail view inside Movement. |
| Rig modal | Settings › What Vane hears (read-only). |
| Stage (Sources, Spectrum, Outputs, Notes) | Play: the performance strip (§4.3). Design: the Listen panel (§5.6). |
| Tuning chip | Settings (source); per-Sound tuning in Design › Tuning (§5.7); Play shows the tuning's name. |
| WindCore's 28 sliders with paragraphs | Design › Source: the model's main controls, then its groups. One line of text at most; the rest on request. |
| Legacy parameters, older fixed routes | Settings › Compatibility. Never drawn inside a Sound. |
| Voice controls | Design › Played by, when the Sound is played by voice (it replaces the controller). |
| Synthetic breath | Design › Played by, when the Sound is played by keys. |
| Room, Vane FX | Design › Space. Vane FX uses the same UI; Played by says "audio in". |

## 4. Play mode

### 4.1 Layout (Must, iPad landscape first; see the prototype)

From top to bottom:
1. **Top bar**: mode switch · set name and input line (e.g. "Set: Sunday session · Diosynth → Flue → Vane") · input lights (Notes, Breath, Bend, Slide, Pressure) · Panic.
2. **Hero row**: previous Sound (large target) · the Sound's card · four live controls · next Sound.
   - The Sound card shows: program number, "played by …", name in large type (readable from two metres), source and model, then chips for tuning, bend and space, plus a warning chip such as "needs audio in" when the Sound can't play with what's connected.
3. **Performance strip** (§4.3).
4. **Range strip** (§4.4).
5. **Set row** (one card per Sound in the set, §4.6) · **Keep** (large) · Takes · All sounds.

Nothing in Play needs reading up close. No paragraphs, no settings.

### 4.2 Live controls (Must: the behaviour; Your call: which controls)

Each Sound declares up to four **performed controls**: the ones likely to be played or modulated live. Each tile shows the name, the current *effective* value (after modulation) and a bar. When a route or CC is moving it, the tile lights in that source's colour and says so ("moved by Breath now"); otherwise it reads "routed from Breath" or "set in the Sound". This is the SWAM-style "you can see when growl is applied".

In MPE (§4.5), a per-voice control shows the **spread** across sounding voices as a band ("0.54–0.78, per voice, from slide").

- **Data**: the effective values come from `modOut` where a destination exists there; otherwise from `paramChanged` plus route amounts.
- **Your call**: how a Sound declares its performed controls (preset metadata in JS is fine for v1), and the fallback when a preset declares none. Suggestion: the four destinations with the most route amount, else the model's first four main controls.

### 4.3 Performance strip (Must)

- **Mono (wind controller, keys):** an 8-second trace of breath, with Flue's ceiling as a dashed line when known, and bend over it. Beside it, small bars for bend, slide, pressure and velocity (dimmed when absent), and a **Sounding** box with the note name and its offset: `just −13.7 c · bend +18 c`, or `12-TET`.
- **MPE (full polyphonic expression):** one lane per sounding voice, each in its own colour (keep colours stable per voice index `vi`). Per voice: note name, its *own* bend in cents (note bend plus master bend plus tuning offset), slide, pressure. Above it, a trace of each voice's pressure. Data: the existing `voices` event (`vi, note, hz, pressure, slide, bend`) and the per-voice history already built in `pushVoices()`. Reuse it.
- Decide mono or MPE from what arrives (MPE configuration from `midiProbe`, or more than one voice sounding), not from a setting.

### 4.4 Range strip (Must)

A row of **equal-width cells**, one per MIDI note across the model's whole range, as some MPE synths draw it:
- cells of the current tuning's scale are darker, others lighter;
- a marker for each sounding note sits at **note + its own bend** (continuous), one marker per voice in MPE, coloured like its lane;
- for a physical model, the last 5 notes at each end are tinted, and the strip says "near the top of the model's range" when a sounding note enters them. WindCore speaks from F♯1 to E♭7; notes above E♭7 are silent (`docs/windcore.md`);
- for the wavetable source, the strip shows the played span and "no model limit";
- octave labels (C2…C7) under the cells.

**Your call**: where per-model ranges come from. Best is the plugin sending them with the model list (see §9). A static JS table is acceptable for v1.

### 4.5 MPE specifics (Must)

- Pressure blows each voice's reed (it is that note's breath). Slide is per voice. Bend is per note, on top of the zone's master bend.
- Live controls show spreads (§4.2); the range strip shows one marker per voice (§4.4); the performance strip shows lanes (§4.3).
- Design › Played by, for an MPE Sound, states the mapping in plain words: "Pressure → breath, curve 0.50 · Slide → Mouth +0.40 · Note bend ±48 st, master ±2".

### 4.6 Sets and switching (Must)

- A **set** is an ordered list of Sounds for one setup (one playflow), with program-change numbers. Previous/next step within the current set.
- Each Sound card in the set row says what switching would change compared with the current Sound: "changes: Wavetable, 12-TET, bend off", "same setup", or "playing now". Compare source, tuning, bend on/off and played-by.
- **All sounds** (a sheet): set chips (switch set, new set) plus **facets** for finding (Played by: Breath, Keys, MPE, Voice, CV · Source · Tuning · Character). Facets are tags in preset metadata.
- **Your call**: storage for sets and tags (preset metadata, a sidecar file, or `PresetManager`); how many sets; reordering UI. Keep it simple. Camelot Pro is the reference for setlists, but don't rebuild it.

### 4.7 Keep (Must: the user-facing behaviour; Your call: the implementation, see §7)

One large **Keep** button saves *the last phrase* (Keep more: the last 1, 5 or 15 minutes). **Takes** lists what was kept; each take can **Open in Design**.

### 4.8 Play without a screen (Must)

On Pi or FM1, or with the iPad locked:
- a **program change** selects a Sound in the current set (program changes change the *sound*; the setup stays);
- an assignable CC or footswitch does **Keep**, and others do next and previous;
- one light (an LED, or the top-bar lights) says something is arriving.

Program change isn't handled in the processor today (no `ProgramChange` in `Source/`). Adding it is part of this work (§9).

### 4.9 Small AUv3 window (Must)

In AUM-sized windows, the hero row becomes the name plus previous/next. The live controls wrap under it, the performance strip becomes one line (breath trace plus the sounding note), and the range strip stays. The set row scrolls horizontally. Still one scroll at most.

## 5. Design mode

### 5.1 Layout (Must)

- **Top bar**: mode switch · Sound name · "edited" marker · **A | B** · **Undo** (with count) · **Snapshot** · **Save**.
- **Left**: the section list, fixed, never scrolling: Played by · Source · Shape · Space · Movement · Playing · Tuning.
- **Centre**: the section's content. This is the only scrolling area.
- **Right**: the **Listen** panel (§5.6).
- On desktop, the centre gets wider and shows the model's groups beside its main controls; the structure stays the same.

### 5.2 Text (Must)

No paragraphs in the flow. Each control shows a name, its two ends (`oo / ee`) and a value. The existing `says` text in `WIND.controls` moves behind a tap on the name, as a one-line meaning with "more" for the full note, in a sheet or popover. Group hints become a tooltip-equivalent line at most.

### 5.3 Only this Sound's controls (Must)

- Draw only the controls of the current source and model. A control this model doesn't use is **not drawn** in the Sound; it remains reachable in Settings › Compatibility.
- **No reflow while playing.** Nothing appears, disappears or moves because of incoming data (a voice heard, breath arriving). Layout changes only on a deliberate choice: source, model, section, depth.
- A control that exists but can't act right now (Bloom when Response is at even, Room size when mix is 0) is **dimmed with its reason in words**, not hidden.

### 5.4 Reed models: WindCore, Frankensax, and the next ones (Must: the principle; Your call: the mechanism)

Frankensax shares WindCore's controls, but some of them are legacy for it. **Each model declares the controls it uses**, and the panel draws only those, in that model's groups and order. The model choice is a segmented control (or a menu beyond three models) at the top of Source. Switching model never changes parameter ids; it only changes what's drawn.

- Best is the plugin sending each model's uses list with `reedModels` (§9). Until then, a JS table keyed by model *name* is acceptable (names, not indices, since the order varies by build).
- A public build that only knows WindCore must show nothing about Frankensax.

### 5.5 Undo, A/B, snapshots (Must)

- **Multi-level undo** of every parameter change made in the panel, with coalescing: one drag is one step, one −/+ tap is one step. This replaces today's single `_undo` slot.
- **A/B**: two full sets of parameter values for the open Sound, switched instantly, without a click, while a note is held. Edits apply to the active side.
- **Snapshot**: a named, timestamped copy of the current values in a list, restorable in one tap. Snapshots can be promoted to a saved Sound.
- **Your call**: whether A/B and snapshots live in JS only (sending `setParam` bursts) or in C++ (atomic state swaps; better for click-free switching). If you start JS-only, note it.

### 5.6 Listen panel and "What moved?" (Must: the panel; Your call: how deep v1 goes)

The Listen panel shows the last 8 seconds of breath (or pressure per voice), the sounding note(s) with cents, and the spectrum on request.

**What moved?** answers "the sound changed by itself for a moment: why?". It keeps a rolling buffer (about 30 s) of parameter values, route outputs (`modOut`) and input meters. On request, it ranks what changed most in the last few seconds, or in a span the user drags on the trace, in plain lines: "Breath 0.30 to 0.88, touched Flue's ceiling", "Vibrato moved by breath, up to 0.44".

- **v1 can be JS-only**, from `meters`, `modOut` and `paramChanged`.
- **v2** adds a few model states the engine reports, such as which register the reed is in and a brightness estimate. Those explain the PhysMod jumps that parameter values can't. Propose names in the PR.

### 5.7 Tuning per Sound (Must: the UI; needs C++)

Design › Tuning shows the Sound's scale (e.g. "Just · D♭ major"), its **chord intervals** (from the tuning, or equal-tempered), its pitch bend, and what happens when an MTS-ESP master is present: "Use this Sound's tuning" or "Follow the master". Play shows the tuning's name, and the range strip marks the scale.

Today the tuning source is Vane-wide (`tuningStatus`). Making it per Sound needs the preset to carry tuning, and the processor to apply it on load and on program change (§9). The Vane-wide *source* (MTS-ESP connection, internal tables) stays in Settings.

### 5.8 Played by (Must)

This section says what plays the Sound (breath, keys, MPE touch, voice, CV) and shows the matching controls only:
- **Breath through Flue:** Flue's six settings, in Flue's words: breath curve, deadzone, ceiling, smoothing, key delay, bite bend. Mark them "these are Flue's settings". Vane's own breath curve then reads "stands aside while Flue shapes upstream".
- **Breath without Flue:** the same six words, as Vane's own settings.
- **Keys:** keyboard (synthetic) breath and velocity.
- **MPE:** the per-note mapping (§4.5).
- **Voice:** the voice controls. The voice *replaces* the controller; "both at once" is a later option.

### 5.9 Playing (Must)

Mono is **legato, always**: a new attack needs a tongued start (a breath break), never note overlap. Don't add articulation-reading options, and don't add flub handling (that's Flue's job). Portamento, chords and unison stay. Poly and MPE: one voice per note, each reed its own instrument.

## 6. Names (Must)

Keep the names Pass 1 shipped (Vowel filter, Portamento, Attack sample, Follow, Voice vowel, Voice onset noise, Fine tune). One name per thing in the panel. The word **Breath** means only the merged value that blows the reed. Where breath is shaped, use Flue's words (curve, deadzone, ceiling, smoothing, bite bend).

## 7. The take keeper (Must: what a take is; Your call: everything about how)

A **take** has three parts: the **MIDI** (as it arrived, after Flue), the **audio** (Vane's output), and the **settings** that made it (the Sound's full state, plus tuning and model). Ideally the MIDI clip carries the settings: it starts with a program change and a settings message (e.g. SysEx with the state, or a reference to it plus a hash). Dropped into a host, the clip then brings its sound back. If that isn't feasible in a given host, there must be an easy way to retrieve the full setup from the take.

Your decisions, written down in the PR:
- buffer length and memory budget per platform (iPad AUv3 is tight; the Pi tighter);
- what "the last phrase" means (e.g. since the last silence longer than about 2 s, capped);
- file format and location (MIDI file plus WAV or FLAC plus JSON, or one container), and how the browser build downloads it;
- drag-out to the host (it differs by host and format; a "Reveal in Finder / Share" fallback is fine);
- whether the audio buffer lives in C++ (likely) and how Keep is triggered from a CC or footswitch.

Long recording and multitrack stay with the host, or with mvane-yard on the FM1.

## 8. Working with peers: Flue and others (Must: one-window goal; Your call: protocol)

The goal is to keep **only one plugin window open**: Vane shows Flue's state, and eventually edits it.

- **v1, read-only:** Flue sits *before* Vane in the MIDI chain, so it can describe itself downstream in the same stream: a small SysEx or MIDI-CI Property Exchange-style message with its settings whenever they change. Vane reads it, shows it in Played by, and lets its own breath curve stand aside. This works in any host.
- **v2, editing:** needs a return path (IPC, shared memory, or a host-side channel). Out of scope for this PR; leave a seam.
- The same idea applies to Manifold rigs: Vane may *receive* a description of the setup. It never builds one.

## 9. New engine or bridge pieces (proposed; Your call on names and shapes)

| Piece | Why | Where |
|---|---|---|
| Model info with `reedModels`: per model, `uses: [param keys]`, `range: [lo, hi]`, groups | §4.4, §5.4 | C++ → JS |
| Program change handling in the processor, mapped through the current set | §4.8 | C++ |
| CC or footswitch bindings for Keep, next and previous (Settings) | §4.8 | C++ + JS |
| Per-Sound tuning in the preset, applied on load and program change | §5.7 | C++ |
| Take buffers (MIDI, audio, settings) and a `keep` command | §7 | C++ + JS |
| Peer state from Flue (SysEx in), exposed as a `peerState` event | §8 | C++ → JS |
| Model state telemetry (register, brightness) for What moved? v2 | §5.6 | C++ → JS |

Everything else in this brief can be done panel-side with today's events: `meters`, `voices`, `modOut`, `paramChanged`, `presetList`, `tuningStatus`, `controllerLabel`, `midiProbe`, `spectrum`.

## 10. Suggested phases (Your call on order within a phase)

1. **Panel only, no C++.**
   - Play and Design modes; the light default; one scroll.
   - Play: hero, live controls, performance strip, range strip (static JS ranges), the set row from the preset list.
   - Design: section layout, text behind taps, only this model's controls (static JS uses table), dimming with reasons, multi-level undo, A/B and snapshots (JS), What moved? v1, Flue settings as Vane's own words (no peer yet).
2. **Small C++.** Model info, program change, CC bindings for Keep and next/previous, per-Sound tuning.
3. **Bigger.** Take keeper, Flue peer state, model telemetry.

Each phase should leave the panel shippable.

## 11. Acceptance

A tester should manage these without help, on iPad first. They are on the canvas next to the prototype too:

1. Which note are you on, and how far is it from just?
2. You're near the top of the reed: where does it say so?
3. Switch to the digital sound. What changes with it?
4. Keep the phrase you just played, then find it.
5. Open that take in Design and make Mouth brighter.
6. That was worse: get back to how it was.
7. Compare two versions while a note holds (A/B).
8. Where are Flue's breath settings?
9. With an MPE controller: which voice is bending, and by how much?
10. Switch the reed model (in a build that has two). What changed on the page?

Also check:
- **Layout:** no double scroll at any width from 320 px up; no reflow while notes play; every target ≥ 44 pt; light and dark both legible (text contrast ≥ 4.5:1).
- **Compatibility:** old presets load and sound identical; a preset with a missing model plays as WindCore and says so; parameter ids are unchanged (`StringSafetyTests` still pass).

## 12. Open questions (decide, or ask Alex)

- Which four live controls each factory preset declares.
- Whether sets are stored per device or travel with presets.
- How Settings › Compatibility shows legacy controls: read-only, or editable with a warning.
- Whether "both voice and controller at once" needs anything reserved now.
- The host parameter list (the 17 November run proposed about 57 of 303 to automate). It's not part of this work unless trivial.

## Files here

- `README.md`: this brief.
- `prototype/Proto.dc.html`: the clickable Play + Design mock-up (iPad, simulated input, two sets including an MPE one, model switch, Keep, Takes, A/B, undo).
- `prototype/Map.dc.html`: where everything goes, and the UX rules.
- `prototype/Screens.dc.html`: the low-fidelity Play and Design sketches. Its Play sketch is dark; it predates the decision that light is the default in both modes (§2). The prototype is the reference.
