# Patch toward a take

A take already holds what is needed to teach a patch: the notes and breath the musicker played, and the
sound that came out. `WindCore/tools/match.py` plays the take's own notes and breath through WindCore,
compares the result with the recorded sound, and moves the patch, generation by generation, until the two
are closer. It is the first piece of the MTILT local model that improves visibly from training: the
distance drops at every step, and the renders along the way can be heard moving toward the take.

Nothing leaves the machine. It runs on a Mac in about two minutes for a ten-second take.

## What it fits

| Part | What moves | Where it goes in Vane |
|---|---|---|
| WindCore character | 23 controls (Player, Mouthpiece and reed, Horn, Fingers and tongue, Vibrato, Slur); the random ones (Wobble, Shimmer, Pitch drift, Vibrato rate) stay as they are | The Wind controls, 0..1, as is |
| Vane's filter | Cutoff, resonance, and how far breath opens it (the factory Breath to Cutoff route, mod slot 4, exponential) | Filter Cutoff, Filter Res, slot 4 amount |
| Breath curve | Breath to a power, from 0.1 to 4 | Not in Vane: Flue's or the Breath Router's job, reported as a number |

The distance is the mean difference in dB, on a 48-band mel scale every 10 ms, over the frames where the
take sounds, after matching overall level. Alongside it, the report says how much brighter (in semitones of
spectral centre) and louder (dB) the take and the render get from soft to full breath: an expressive patch is
one that answers breath as the recording does.

The search is CMA-ES (Hansen's standard settings), written out in the file, so it needs only numpy and
mido, plus ffmpeg to read audio.

## First results (2026-12-20)

**A hidden patch, to check that it learns.** A patch far from the default (covered holes, dark bell, soft
reed, breathy air, Vane's filter near 2.5 kHz opened by breath) plays the Dio Smoothie take's notes and
breath; the search starts from the default and never sees the patch. Two bench phrases it never trains on
(A legato run, D high leaps) are measured at every step. 80 generations, 1,281 renders:

| | start | fitted | change |
|---|---|---|---|
| Distance on the take | 3.27 dB | 0.71 dB | -78% |
| Held-out phrase A | 4.15 dB | 1.26 dB | -70% |
| Held-out phrase D | 4.19 dB | 1.01 dB | -76% |
| Mean distance from the hidden patch (0..1 per control) | 0.225 | 0.088 | -61% |

The held-out phrases improve almost as much as the take itself, so the search learned the sound rather than
one phrase. Some controls stay away from the hidden values while the sound matches: a ten-second take does
not pin every control down, as `fit.py` already noted ("several answers can fit").

**Alex's Dio Smoothie take, recorded 2026-11-29.** The target is the real recording. Dio Smoothie is
Vane's oscillator-and-filter patch, not WindCore, so WindCore can only come partway; the question is how far.
100 generations, 1,601 renders:

| | start (default WindCore, filter open) | fitted | take |
|---|---|---|---|
| Distance | 9.98 dB | 7.71 dB (-23%) | |
| Long-term spectrum | 5.66 dB | 3.39 dB (-40%) | |
| Brightness, soft to full breath | -11.0 semitones | +2.8 | +14.7 |
| Loudness, soft to full breath | 51 dB | 38 dB | 19 dB |
| Breath to Cutoff | 0 | 0.26 | 0.25 in the Dio Smoothie preset |

The fitted patch now brightens with breath, as the take does, where the default darkened. Vane's filter
settled near 1.2 kHz, and its Breath to Cutoff amount landed at 0.26, beside the 0.25 the original preset
uses (a different engine, so read that as a hint, not a proof). What stays apart is dynamic range: WindCore
gets about twice as much louder from soft to full breath as the oscillator patch does, even with breath
lifted by a curve of 0.71. That points at WindCore's breath response (`breathFloor`, `breathCurve`, the
speaking threshold), not at the character controls.

## What went wrong, and what changed (2026-12-20, later)

Alex listened: the first fit sounded worse at the end than at the start. Looking at the spectrograms showed
why. The take keeps ringing between notes (Dio Smoothie's release and Vane's room), WindCore stops when the
breath stops, and the first measure compared whole frames, level matched, so most of what it measured was the
gaps. The search spent itself on making WindCore sustain, which is the room's job, not the patch's.

Three things changed:

- **`listen.py`: what to listen for, named.** Shape of the spectrum in held notes with level removed;
  brightness and tilt as they move with breath; how the spectrum moves over a note's attack; noise; level.
  All are read only where the take holds and breathes a note.
- **A guard and a check.** Every measure is reported start and end, and the report names any that ended
  worse. With `guard=1` a weighted measure that ends worse than it started costs the search.
- **`steer.py`: your ear ranks.** A page on your own computer shows four candidates a round against the
  take, with spectrograms and each measure against the start. Your order is what the search learns from
  (CMA-ES needs only a ranking). You can also weight the measures for the rounds it runs on its own, pin
  controls, keep a candidate as a Vane preset, and go back. Every round is written to `choices.jsonl`, a
  record of what your ear chose that a later model can learn from.

Checked again with the new measure, 80 generations of 24:

| | hidden patch: the take | hidden patch: phrase A, never heard | phrase D, never heard | Dio Smoothie take |
|---|---|---|---|---|
| Shape, start to fitted | 5.43 to 1.37 dB | 5.86 to 1.89 | 6.13 to 1.82 | 12.2 to 8.2 |

On the Dio Smoothie take every measure ends at or better than the start (shape 0.67 of the start, noise 0.67,
attack 0.75, level 0.34, brightness and tilt 0.99 and 0.98). Fitting by all the movement measures at once did
worse on the unheard phrases, so by default only shape leads and the rest are shown, guarded and yours to
weight. None of this replaces listening: the chooser is how the ear decides.

## Running it

From the Vane folder, with numpy and mido installed and ffmpeg on the path:

```sh
python3 WindCore/tools/match_check.py <take.mid> out=build/match/check
python3 WindCore/tools/match.py <take.mid> <take audio> out=build/match/<name> gens=80 pop=24
python3 WindCore/tools/steer.py <take.mid> <take audio>      # then open http://localhost:8765
```

Options: `measure=listen|mel`, `w.shape= w.brightness= w.tilt= w.attack= w.noise= w.level=` (weights),
`guard=1|0`, `gens=` (generations), `pop=` (renders per generation, 16), `seed=`, `jobs=` (parallel renders),
`start=controls.json` (start from a patch), `hold=a.mid:a.wav,...` (takes to measure but not train on),
`free=id,id` (only these controls), `chain=windcore` (WindCore alone, no filter or breath curve).

Outputs in `out=`: `progress.json`, `steps/gen*.wav` (the patch as it was at generations 0, 1, 3, 6, 12, 25 and
the last), `curve.svg`, `spectrograms.png` (with matplotlib), `report.md`, `fitted.controls.json`, and
`<name> fitted.vanepreset`. steer.py writes its candidates, `kept/` and `choices.jsonl` in `build/steer/<name>`.

The preset has not been loaded in Vane yet. It turns WindCore on, sets the Wind controls, the filter and slot
4, and zeroes the other routes that move the filter (slide, expression, pressure, velocity, breath to
resonance), since the take was matched without them. Vane adds its own stages that the renderer leaves out
(room, transients), so a listen in Vane is the real check.

## What comes next

- **More takes on one sound.** Fit on two or three takes at once (`hold=` already measures them), so the
  patch answers breath across a range of playing, not one phrase.
- **Frankensax and Vane's own engines.** `Tools/PerfRender` already plays a .mid through the whole Vane
  processor offline, with parameters set on top (`VANE_SET`). As a second renderer for `match.py`, it would fit
  any of Vane's engines, Dio Smoothie's included, with the preset's own values as a known answer, and it would
  hear every stage Vane adds.
- **From a search to a model.** Every fit is a pair: a sound and the patch that makes it. Enough of them
  (cheap to make from WindCore itself, as the hidden-patch check does) train a small model that guesses a
  patch from a recording in one step; the search then starts from its guess. That model is the part that
  keeps learning.
