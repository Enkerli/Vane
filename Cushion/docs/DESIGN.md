# Cushion: from the brief to the code

[LITERATURE.md](LITERATURE.md) gathers what the research says. This page says what was built from it, what was
measured, how the measurements chose the voicing, and what only listening can settle.

Status: the DSP core, the offline measurements and the tests are done. The plugin (a JUCE audio effect, generic
editor) wraps the core. **Nothing has been judged by ear yet.** Every claim below is about numbers, and the numbers
are proxies.

## The brief, read as design goals

| The maintainer's words | What it is taken to mean | Where it lives | What checks it |
| --- | --- | --- | --- |
| "Not getting ringy resonance. Opposite of metallic" | No mode stands out from its neighbours; the tail never turns periodic or grainy | the late network (64 lines, fed by the input, Jot-Chaigne attenuation); the early reflections kept out of the tail | ringing (near noise's), echo density (0.7 within ~50 ms) |
| "which isn't anechoic either", "not dry" | A real tail, at a level that carries | DECAY, MIX, the tail's level | T30 on target |
| "The sound doesn't die that quickly" | One slope: the early decay no faster than the late | the balance of reflections and tail | EDT close to T30 |
| "Woody rehearsal room with carpeting and fabric panels", "warmth" | Highs die sooner than mids; lows don't outlast mids (no boom); nothing bright rings | four decay times (LOW, DECAY, WARMTH); the reflections darker as they come later | T30 per octave against its targets |
| "This complex attenuation" | The colour changes as the sound dies, smoothly | the per-line shelves; the darker later reflection groups | T30 per octave |
| "Adding some randomness to the reflections" | No regular pattern anywhere: random times, signs, lengths | the reflections (velvet-like), the lines' lengths (jittered primes), SEED | (by construction) |
| "A cushion… one I barely notice" | Smooth, unobtrusive, wide; a tuned chord left in tune | MOTION slow (no pitch smear), WIDTH, MIX | a sine's pitch spread; L/R correlation |

## The signal path

```
in ─► pre-delay ─┬─► EARLY (to the output only)
                 │     96 taps a side, times drawn with density ∝ t² from the first wall bounce
                 │     (2.5–7 ms) to 25 + 65 × scale ms; random signs; level ∝ (t0/t)^0.9 with a random
                 │     spread; 70% from the same side. Three groups (the first quarter, the next 3/8, the last
                 │     3/8), each through a one-pole lowpass (12, 6.5, 3.5 kHz, × (1 − WARMTH/2)) and a short
                 │     allpass (1.1–4.1 ms, g = 0.7 × DIFFUSION).
                 │
                 └─► LATE (fed by the pre-delayed input itself)
                       64 delay lines, 20–65 ms × scale (log-spaced, jittered, prime, shuffled).
                       Each line, per pass: three first-order shelves (180 Hz, 3 kHz, 7 kHz) and a gain, so
                       that it loses what its length should lose for the four decay times (Jot & Chaigne).
                       Mixing: 32 Givens rotations on pairs (k, k + 32), angles 0.9 × MOTION × sin(slow LFO,
                       0.06–0.35 Hz), then a 64-point Hadamard transform. Lossless.
                       Output: L reads every line with a random sign; R the same, half the lines flipped
                       (pairs of neighbouring lengths, one of each flipped).

wet = EARLY × 0.5 × EARLY knob + LATE × 3.2 / √DECAY  →  WIDTH (mid/side, 0–2)  →  TONE (±3 dB at 250 Hz, ±6 dB at 2.5 kHz)
out = (√(1 − MIX) × dry + √MIX × wet) × OUTPUT
out = √(1 − MIX) × dry + √MIX × wet
```

`scale` = 0.6 + 0.9 × SIZE (0.6 to 1.5). The four decay times:

| | Formula | At the defaults (DECAY 1.1, LOW 0.9, WARMTH 0.6) |
| --- | --- | --- |
| lows (below ~180 Hz) | DECAY × LOW | 0.99 s |
| mids (500 Hz–1 kHz) | DECAY | 1.10 s |
| highs (~3 kHz) | DECAY × (1 − 0.65 × WARMTH) | 0.67 s |
| air (~10 kHz) | highs × (1 − 0.6 × WARMTH) × AIR DECAY | 0.43 s |

Why LOW defaults under 1: the wood panels absorb some bass (LITERATURE.md, section 3), and in a small room, extra
bass decay reads as boom rather than warmth.

## What is measured, and what it stands for

All in `Source/Analysis.h`, run by `cushion-measure` and the tests. Each is a proxy for something heard. None has
been validated against listeners in this project.

| Measure | How | Stands for | Noise (the control) |
| --- | --- | --- | --- |
| T30 per octave | Schroeder's backward integration, fitted −5 to −35 dB, octave bands 125 Hz–8 kHz | the colour of the decay ("warmth", "complex attenuation") | flat 1.1 s |
| EDT | the same curve, 0 to −10 dB, in the 707 Hz octave | how soon the sound seems to die | 1.17 s |
| Echo density | Abel & Huang's NED, 20 ms windows; the time it first reaches 0.7 and 0.95 and stays | the tail's texture: sputtery to smooth | 0 ms |
| Ringing | the tail (0.15–0.65 s and 0.65–1.15 s), its envelope taken out, its spectrum; bins more than 10 dB over their ±1/6-octave neighbourhood, per 10,000, 200 Hz–8 kHz | modes that stand out: metallic, ringy | 0.45 in theory (an exponential's tail, e^−10), 0 measured |
| L/R correlation | the tail from 0.1 to 0.6 s | width; a narrow tail is correlated | 0 |
| Pitch spread | a 440 Hz sine through the reverb for 4 s; the share of output energy farther than 2 Hz from 440 (1.5–4 s) | a tuned chord's pitch smeared by the reverb | — |

Ringing and echo density are meant to be read **together**. They catch the two different kinds of "metallic"
(LITERATURE.md, section 1). Schroeder's reverberator scores only 20.7 on ringing, since its regular comb teeth raise
their own neighbourhood's mean. Its echo density never reaches 0.7, and that is the measure that catches it.

## How the voicing was chosen

`cushion-measure --sweep` reruns every table below. Each row is averaged over six seeds (six rooms of the kind) at
the defaults (DECAY 1.1, SIZE 0.5, WIDTH 0.8). At WIDTH 0.8 the side signal is scaled, and L/R correlation comes out
at (1 − 0.64) / (1 + 0.64) = 0.22 by design. The tests measure width at WIDTH 1.

### 1. Where it started and where it is

| | T30 | EDT | Density 0.7 / 0.95 | Ringing (two windows) |
| --- | --- | --- | --- | --- |
| First build: 16 lines 11–41 ms, reflections fed into the tail | 1.08 | 0.60 | 61 / 72 ms | 70.7 / 62.6 |
| Now: 64 lines 20–65 ms, the input fed into the tail | 1.09 | 1.01 | 50 / 97 ms | 0.6 / 0.6 |

### 2. What feeds the tail

The first build fed the late network from the early reflections, as many reverbs do, so the tail would continue
them. Its ringing was 70, against noise's 0.45. Longer lines (more modes) helped only partly. Several remedies did
not help, and some made it worse:
- in-loop allpasses in each line;
- an input diffuser of four allpasses;
- several output points per line;
- faster MOTION (it lowered ringing, but spread a sine's pitch by 1 to 4%).

These were tried with an experimental build that is not kept. A diagnosis then found the cause. With the early
reflections turned off and an impulse fed straight into the network, the ringing was **0**. The tail was inheriting
the reflections' spectrum. A sparse pattern of reflections is a comb filter, and fed into the network, its peaks
last as long as the tail does.

| 16 lines | Reflections → tail | Input → tail |
| --- | --- | --- |
| 11–41 ms | 70.7 / 62.6 | 21.6 / 14.4 |
| 25–80 ms | 33.2 / 32.9 | 2.8 / 1.6 |
| 40–130 ms | 27.5 / 13.8 | 0.3 / 0.9 |

(ringing, two windows). So the early reflections now go to the output only, and the tail starts from the input.
`Design::erToLate` keeps the old path for comparison; `cushion-erfed.wav` is it, at the current voicing.

### 3. How many lines, and how long

Fed by the input, the tail had stopped ringing, but it filled slowly. With 16 lines of 40–130 ms, it took 220 ms to
reach an echo density of 0.7: a sputtery start, wrong for a small room, which fuses within tens of milliseconds
(LITERATURE.md, section 2). An FDN's echoes multiply by the number of lines with each pass, so more lines fill
faster. Longer lines give more modes. 64 lines do both.

| | 15–50 ms | 20–65 ms | 25–80 ms | 40–130 ms |
| --- | --- | --- | --- | --- |
| 16 lines | 85 ms, 9.7 / 6.6 | 117 ms, 6.6 / 2.8 | 146 ms, 3.4 / 1.9 | 222 ms, 1.9 / 0.0 |
| 32 lines | 41 ms, 5.3 / 4.1 | 74 ms, 3.1 / 3.1 | 95 ms, 3.1 / 0.6 | 155 ms, 0.6 / 0.0 |
| 64 lines | 36 ms, 1.3 / 3.8 | **50 ms, 0.6 / 0.6** | 61 ms, 0.6 / 1.6 | 117 ms, 0.9 / 0.0 |

(the time to reach density 0.7; ringing, two windows). Chosen: **64 lines, 20–65 ms**. It is dense by 50 ms, and its
ringing is close to noise's in both windows. The cost is 5.6% of one desktop core (`cushion-measure`, 48 kHz
stereo).

### 4. The tail against the reflections

| Tail level | Reflections 0.50 | Reflections 0.35 |
| --- | --- | --- |
| 1.6 | EDT 0.78 | 0.92 |
| 2.4 | 0.93 | 1.02 |
| **3.2** | **1.01** | 1.07 |
| 4.0 | 1.05 | 1.08 |

(T30 1.08–1.09 throughout). Chosen: tail 3.2, reflections 0.5. EDT is within 8% of T30 (one slope), and the
reflections are still there for presence. The EARLY knob scales them further (0.7 by default).

### 5. MOTION

| Rotations | Ringing at MOTION 0 | Ringing at MOTION 1 | Pitch spread at MOTION 1 |
| --- | --- | --- | --- |
| **0.06–0.35 Hz, 0.9 rad** | 0.9 / 1.3 | 0.6 / 0.3 | **0.0007%** |
| 0.5–2 Hz, 1.2 rad | 0.9 / 1.3 | 3.1 / 0.9 | 9.2% |
| 1–3 Hz, 1.5 rad | 0.9 / 1.3 | 1.3 / 0.9 | 63.8% |

Chosen: the slow rotations. They lower the late window's ringing a little and leave a tuned note in tune. Faster
rotations make 64 lines' worth of amplitude modulation, and a sine comes out as a cloud. MOTION defaults to 0.35. In
the default IR, `cushion` against `cushion-still`, the second window's ringing is 0.0 with motion and 5.6 without.
Whether that is audible is a question for listening.

### 6. Over SIZE and DECAY

| SIZE | DECAY 0.4 s | DECAY 1.1 s | DECAY 2.5 s |
| --- | --- | --- | --- |
| 0 (booth) | T30 0.39, EDT 0.44; 22 ms; 3.4 / 2.5 | 1.10, 1.01; 23 ms; 4.4 / 4.1 | 2.50, 2.37; 22 ms; 4.7 / 6.9 |
| 0.5 | 0.38, 0.53; 62 ms; 0.0 / 0.9 | 1.09, 1.01; 50 ms; 0.6 / 0.6 | 2.49, 2.30; 49 ms; 0.0 / 0.9 |
| 1 (large room) | 0.32, 0.69; 101 ms; 0.0 / 0.0 | 1.10, 0.97; 75 ms; 0.6 / 0.3 | 2.46, 2.24; 76 ms; 1.6 / 1.3 |

(T30, EDT in the mids; density 0.7; ringing). The decay times hold. The weak spots:
- **SIZE 0** (shorter lines, fewer modes) rings more, up to 6.9 in the late window at a long decay: a booth with a
  long decay is an odd room anyway.
- **SIZE 1 with a short DECAY**: the reflections (out to 122 ms) outlast the tail's first slope, so EDT exceeds T30.

### The decay times against their targets

The default impulse response (`cushion-measure`):

| Octave | 125 | 250 | 500 | 1k | 2k | 4k | 8k |
| --- | --- | --- | --- | --- | --- | --- | --- |
| Measured T30 (s) | 0.98 | 1.13 | 1.11 | 1.07 | 0.92 | 0.70 | 0.55 |
| Aimed at | 0.99 (lows) | | 1.10 (mids) | 1.10 | | 0.67 (~3 kHz) | 0.43 (~10 kHz) |

First-order shelves are gentle: each takes a little on its neighbours' side. Two choices keep the mids on target:
- the high shelf sits at 3 kHz, where the "highs" decay time is defined (at 2 kHz, it pulled the mids 8% short);
- each line's mid gain makes up exactly what the three shelves take at 707 Hz.

The 250 Hz octave runs 3% long, between the lows and the mids. That is under the 5% that Prawda et al. found can be
audible. A graphic equaliser per line (their method) would be more exact, at several times the cost.

## Against the references

The same measures, the default IR (`cushion-measure`; `--wav DIR` writes each one):

| | T30 mids | EDT | Density 0.7 / 0.95 | Ringing | L/R | Pitch spread |
| --- | --- | --- | --- | --- | --- | --- |
| **cushion** | 1.11 / 1.07 | 0.96 | 52 / 103 ms | 1.9 / 0.0 | 0.24 (WIDTH 0.8) | 0.0002% |
| cushion-still (MOTION 0) | 1.10 / 1.06 | 0.96 | 52 / 107 ms | 1.9 / 5.6 | 0.24 | 0.0001% |
| cushion-erfed (reflections → tail) | 1.07 / 1.07 | 1.20 | 47 / 81 ms | 16.9 / 28.2 | 0.21 | 0.0005% |
| cushion-first (as first built) | 1.11 / 1.05 | 0.52 | 62 / 81 ms | 78.9 / 75.1 | 0.25 | 0.0004% |
| Vane's Room (8 lines) | 0.83 / 0.82 | 0.76 | 147 / 438 ms | 26.3 / 30.0 | 0.38 | 0.0001% |
| Schroeder 1962 | 1.10 / 1.07 | 1.14 | never | 20.7 / 20.7 | 1.00 (mono) | 0.0001% |
| Noise (the control) | 1.10 | 1.17 | 0 / 0 ms | 0.0 / 0.0 | 0.00 | — |

## Moving a knob

Alex's first tests: changing a parameter made unexpected noises (Mix was fine). In 0.3.0, Size, Pre-delay and Room
rebuilt the room at once: the reflections' times and the pre-delay jumped, the rotations restarted, and (a bug) the
lines' current lengths were reshuffled under them. Decay, Warmth, Tone and the rest swapped their filter
coefficients in one step. What 0.4.0 does instead:

| Knob | How it moves |
| --- | --- |
| Mix, Width, Tone, Output, Early, Diffusion, Warmth (on the reflections) | gains glide (15 ms). Tone is now fixed filters (a one-pole lowpass at 250 Hz, a highpass at 2.5 kHz) whose shares glide, instead of shelves whose coefficients change |
| Decay, Low Decay, Warmth, Air Decay (the tail) | the four decay times glide (60 ms, on a log scale); every line's three shelves and gain are recomputed every 16 samples and ramp to the new values sample by sample |
| Motion | its depth glides (100 ms); the rotations keep turning from where they were |
| Size | the lines' lengths glide (100 ms), their losses following; the reflections crossfade (40 ms) to the new pattern, the new set running unheard for 8 ms first so its allpasses are full |
| Pre-delay | the reflections and the tail's input crossfade (40 ms) between the old time and the new |
| Room | a second network, empty, takes the input over (20 ms) while the old one rings out (faded over half the decay time, 0.3 to 1.5 s), then is cleared a few lines a block; the reflections crossfade |

A change that arrives while a crossfade runs waits for it, then goes straight to the latest value. The default room
is the same as 0.3.0's (the impulse responses differ by -83 dB, from where the rotations start), the measures are
unchanged, and the cost is the same, except during a Room change (two networks for up to 1.5 s).

**How it is measured** (`quietChanges` in `tests/cushion_tests.cpp`). A low chord (110 and 165 Hz) through the wet
only; each knob swept across its range and back over 2 s, a new value every 256 samples as a host's automation
gives them; against the same chord with the knob held at either end. A click or a zipper is broadband, and the chord
has almost nothing above 4 kHz, so the measure is the loudest 1 ms of the output above 4 kHz (24 dB an octave)
against the output's mean, in dB (`analysis::clickPeakDb`). It must stay within 6 dB of the held runs', or 75 dB
under the sound.

| Knob | 0.3.0, moving | 0.4.0, moving | held |
| --- | --- | --- | --- |
| Size | **-10.7** | -81.8 | -80.6 |
| Pre-delay | **-11.5** | -89.4 | -94.6 |
| Room | **-15.3** | -82.9 | -93.2 |
| Decay | -44.0 | -91.9 | -80.3 |
| Tone | -54.9 | -92.6 | -89.6 |
| Width | -57.6 | -95.2 | -91.2 |
| Warmth | -58.8 | -86.4 | -86.3 |
| Early | -66.0 | -95.4 | -93.4 |
| Diffusion | -68.7 | -95.4 | -95.0 |
| Motion | -76.8 | -89.8 | -89.4 |
| Low Decay | -87.9 | -95.6 | -94.6 |
| Mix | -100.8 | -100.8 | -97.9 |

0.5.0 sweeps Width over its new range (0 to 200%) and adds Output (−12 to +12 dB): Width moving -96.2 dB (held
-91.2), Output moving -92.5 dB (held -95.6).

Room, moving, stays 10 dB over its held runs: the held runs are rooms 1 and 5, and rooms 2 to 4 have a little more
above 4 kHz of their own; it is 83 dB under the sound. The host check (`cushion-hostcheck`) measures the Engine
switch the same way, in the built plugin: live to an IR and back under the chord (an engine that starts begins from
silence and hears its input fade in over 30 ms, so its onset is not a click).

## Loudness

Alex, playing 0.4.0: whatever the room, Cushion sounded softer than the dry sound. Three reasons, measured
(`cushion-measure --loudness`: integrated loudness, ITU-R BS.1770-4, of the output against the dry signal, on pink
noise, a line of short horn-like notes with gaps, and the same line legato, ten seconds each):

1. **The equal-power mix takes from the dry.** At MIX 30% the dry is at √0.7, -1.5 dB. The attack of every note,
   before the room answers, is that much quieter.
2. **The wet is quieter than the dry it replaces**: 4 to 5 LU at the defaults (-5.0 noise, -4.3 notes, -4.5 legato).
   Its energy is close to the input's, but its highs die early (WARMTH), and loudness weighs the highs (the
   K-weighting's +4 dB shelf above 1.7 kHz). Brighter rooms lose less (Bright wood -3.6 to -3.8), darker ones more
   (Felt-lined to -6.6).
3. **The two don't add up to the dry's level.** 0.7 of the dry's power plus 0.3 of a quieter wet: the default room
   comes out at -1.0 (noise), -0.3 (notes), -0.3 LU (legato). The equal-power law keeps the sum's *power* only when
   the wet is as loud as the dry.

The fix is a plain OUTPUT gain after the mix (−12 to +12 dB, smoothed like the other gains) rather than a louder wet
(which would change what every MIX setting means) or an automatic makeup (which would hide what it does). Each
preset carries its own: the smallest 0.5 dB step that leaves it at least 0.2 LU over the dry on all three signals.
The default, +1.5 dB, also brings the attack back to the dry's level (-1.5 + 1.5). The send preset's +5.5 dB makes
its all-wet output as loud as what was sent.

| Preset | Mix | at 0 dB (noise / notes / legato) | Output | at its Output | wet alone |
| --- | --- | --- | --- | --- | --- |
| Rehearsal room (default) | 30% | -1.0 / -0.3 / -0.3 | +1.5 | +0.5 / +1.2 / +1.2 | -5.0 / -4.3 / -4.5 |
| Practice booth | 22% | -0.7 / -0.3 / -0.2 | +1.0 | +0.3 / +0.7 / +0.8 | -5.2 / -0.9 / -0.8 |
| Small studio | 20% | -0.6 / -0.9 / -0.9 | +1.5 | +0.9 / +0.6 / +0.6 | -4.7 / -3.3 / -3.4 |
| Large rehearsal room | 30% | -1.1 / -1.0 / -1.2 | +1.5 | +0.4 / +0.5 / +0.3 | -5.6 / -3.7 / -3.7 |
| Softened chapel | 32% | -1.1 / -1.4 / -1.5 | +2.0 | +0.9 / +0.6 / +0.5 | -5.5 / -5.1 / -5.1 |
| Felt-lined | 30% | -1.2 / -0.3 / -0.3 | +1.5 | +0.3 / +1.2 / +1.2 | -6.6 / -4.5 / -4.7 |
| Bright wood | 28% | -0.8 / -0.9 / -1.0 | +1.5 | +0.7 / +0.6 / +0.5 | -3.8 / -3.7 / -3.6 |
| Section glue | 18% | -0.5 / -0.5 / -0.5 | +1.0 | +0.5 / +0.5 / +0.5 | -4.1 / -1.8 / -1.7 |
| Soloist's halo | 25% | -0.8 / -0.9 / -1.0 | +1.5 | +0.7 / +0.6 / +0.5 | -5.3 / -3.7 / -3.6 |
| Rehearsal room (send) | 100% | -5.0 / -4.3 / -4.5 | +5.5 | +0.5 / +1.2 / +1.0 | -5.0 / -4.3 / -4.5 |

(The practice booth's wet is nearly as loud as the dry on the notes: its tail is so short that the wet is mostly
the early reflections, which carry the attack.) A slightly louder sound tends to be heard as a better one, so a
comparison by ear is fairest with Output matched to the measured level, not pushed past it. `cushion-tests`
(`notQuieter`) checks the defaults stay at or over the dry. The measuring tools (cushion-measure's impulse responses,
the IRs the plugin plays) run at 0 dB: their files are byte for byte what 0.4.0 wrote.

## Wider than the room

WIDTH went from 0–100% to 0–200%. It acts on the wet as mid and side: `L = M + w·S`, `R = M − w·S`, with
`M = (L + R)/2`, `S = (L − R)/2`. Under 100% it narrows the room toward mono, as before; over 100% the side is
raised (at 200%, +6 dB), so the tail spreads past the speakers' span. The mid is never touched, so the mono sum
(L + R) is the same at any width: nothing cancels when a phone, a PA or a mono bus folds it down. `cushion-tests`
(`widthMonoSafe`) checks the mono sums at 100% and 200% differ by less than -100 dB, the side rises 6.02 dB, and 0%
is mono. The gain glides (15 ms) like the others; the sweep 0 → 200% → 0 is in the click table above. The stereo
loudness of the wet rises with it (the wet alone, on the legato line: +4.2 LU from 100% to 200%, +2.3 LU at 150%), which is what
widening means: Output is there if that matters.

## The impulse responses in the plugin

The plugin's Engine menu plays the references cushion-measure compares (`Source/References.h`, the same code
cushion-measure uses: the files `--wav` writes are byte for byte what it rendered before). They are rendered when
first asked for, on a background thread, at the session's sample rate, 3.5 s long, then handed to JUCE's
convolution (non-uniform, a 512-sample head, zero latency; its loading is wait-free for the audio thread, and it
crossfades from one IR to the next). Cushion's variants are rendered with no pre-delay, full width and a flat tone,
and the plugin applies Pre-delay (a crossfading delay), Width and Tone (the same `cushion::Colour` as the live wet)
to every IR, so those knobs mean the same in both engines. Each IR is scaled to the energy of Cushion's own. The
convolution costs about 3% of a core on an M-series Mac (the live reverb about 8%).

## The panel

![Cushion's panel at its defaults](media/panel.png)

The panel's job is the suite's question: can a player answer "why did it do that?" Every knob is still there and
still a plain DAW parameter. The panel puts them in four groups by what they change, and adds two displays of the
room the knobs made.

**The groups.**
- **ROOM** (Size, Room, Pre-delay) changes where the sound is: how far apart the surfaces are, which room of the
  same kind, and how long before anything comes back.
- **DECAY** (Decay, Low Decay, Warmth, Air Decay) changes how long it lingers, per band.
- **REFLECTIONS** (Early, Diffusion) changes the first 90 ms.
- **SPACE** (Motion, Width, Tone) changes how the tail moves and spreads, and its colour.
- **Mix** has a well of its own: it is the knob most often reached for.

**Decay across frequency** (top left). The blue line is the room's decay time from 60 Hz to 16 kHz. It is computed
from the lines' actual attenuation filters, averaged over the 64 lines, so it shows what was built rather than what
was asked for. The amber dots are what the knobs aim at:
- LOWS at 90 Hz (Decay × Low Decay);
- MIDS at 707 Hz (Decay);
- HIGHS at 3 kHz (Warmth) and AIR at 10 kHz (Warmth, then Air Decay).

The dots are handles: dragging one sets the knob its band answers to (LOWS: Low Decay, MIDS: Decay, HIGHS: Warmth,
AIR: Air Decay), as a gesture the host records as automation; double-clicking one returns that knob to its default.
The scale holds still while a dot is dragged. Dragging MIDS moves the others with it, since they are shares of
Decay. Four bands, because the network has three shelves: more would cost more filters a line. In IR mode the
display shows the IR's measured decay per octave instead, with nothing to drag.

Where the line passes near the dots, the room does what the knobs say. The shelves are first order, so the line
bends between the dots instead of stepping. That smooth bend is the material's slow roll-off the brief asks for.

**Early reflections and the tail** (bottom left). Each early reflection is a stem: left above the line, right below,
height as the square root of its gain (so the quiet ones stay visible). The three groups are drawn from plain ink to
amber, because Warmth darkens the later ones more (more bounces on fabric). The colours are fixed; only the stems'
times and heights follow the knobs. The bracket at the start is the pre-delay. The dashed line marks when the tail's first echo can
arrive (pre-delay plus the shortest line), and the wash after it stands for the tail. Turning Diffusion smears
nothing here, since the stems are the taps before the diffusers. Size spreads them out; Room deals a new set.

![The same panel with a bigger, longer, darker room](media/panel-big-room.png)

*Size 90%, Decay 2.4 s, Low Decay 0.8×, Warmth 85%, Pre-delay 20 ms. The decay curve rises and its high end falls
further below the mids; the reflections spread to 160 ms and start later.*

**How the displays stay safe.** They read a second `cushion::Reverb`, built on the message thread from the same
parameters, 15 times a second and only when a parameter changed. The reverb the audio thread runs is never touched,
so drawing cannot glitch the sound. The cost is one more room built per change (`prepare` allocates), off the audio
thread.

**Small things.**
- A line along the bottom says what the control under the pointer does.
- Double-clicking a knob returns it to its default; Shift-drag gives fine steps.
- The window scales from 75% to 150% with a fixed aspect.
- The colours are the suite's tokens (`@enkerli/ui`, tokens.css): blue for values, amber for what Warmth shapes.
  **Look** (top right) picks paper and ink or the warm dark; Auto follows the system, as the suite's pages do. It
  is kept as a preference for every Cushion, not in the session, since it is about the player, not the song.

![The panel in the warm dark](media/panel-dark.png)
- All text is ASCII (Vane's CLAUDE.md).

**Checked.**
- `cushion-hostcheck` opens the VST3's panel under Xvfb (CI does this).
- `cushion-snapshot` draws the panel to a PNG at any parameter values (CI uploads one per run; the images above
  come from it).
- The LV2 panel is not opened by the host check. JUCE's LV2 host stops with an X error (BadAtom) before the plugin's
  UI code runs. The same LV2 panel opens and draws in jalv, a real LV2 host, under a dummy JACK server.
- The panel has not yet been seen on macOS or Windows, or at a real display's scaling.

## Listening: what the numbers cannot settle

The measures say Cushion's tail is smooth by two proxies, decays on target, and leaves a tuned note alone. They do
not say it sounds like a woody rehearsal room, or like a cushion. That needs ears, and the literature's qualitative
methods (LITERATURE.md, section 4) fit the question. A small plan:

**Material.** Short dry recordings of what Cushion is for: a sax section's chord (held, then a staccato figure),
the vocal quartet, a solo line. Use real players if possible. A tuned FM-1 section would do for a first pass.

**Stimuli.** The impulse responses `cushion-measure --wav` writes, loaded into any convolution reverb, at matched
loudness:
- `cushion`, `cushion-still`, `cushion-erfed`, `cushion-first`;
- Vane's Room;
- one or two reverbs the maintainer already likes or dislikes (the "lush" ones, a convolution of a real room);
- `noise`, as an anchor: smooth by construction, with no room in it.

The plugin itself, once built, lets the knobs move.

**Method.**
1. **Triads, no words first** (after Choisel and Wickelmaier). Three versions of the same phrase: which two belong
   together? Repeat over many triads. The groupings show the structure before any vocabulary.
2. **Then words, the listener's own** (repertory grid, Berg and Rumsey; individual vocabulary profiling, Lokki):
   "How are these two alike, and different from the third?" Each answer becomes a scale ("cushioned … glassy",
   "in the room … on top of it", whatever comes). Rate every version on every scale.
3. **Notes on the scene part each attribute refers to:** the attack, the tail, the high end, the chord as a whole.
4. **Several listeners if possible** (the section's players), each with their own constructs. Agreement between
   their constructs is itself a finding.

**What would change the design.** A construct that separates `cushion` from `cushion-still` says MOTION matters.
One that separates `cushion` from `noise` names what the room adds. If "metallic" or "ringy" turns up as a construct,
the ringing measure can be checked against it: does it rank the versions the same way? That would be the first
validation of the proxy.

## Files

| File | What it is |
| --- | --- |
| `Source/CushionReverb.h` | the reverb (no JUCE; header only; real-time safe) |
| `Source/Analysis.h` | the measures (tools and tests only) |
| `Source/References.h` | the reference impulse responses (cushion-measure and the plugin's Engine menu) |
| `cli/cushion_measure.cpp` | the candidates measured, the sweeps, the IRs, the presets' loudness (`--wav DIR`, `--sweep`, `--loudness`) |
| `tests/cushion_tests.cpp` | the checks: bypass, loudness at the defaults, width over 100% (mono-safe), stability, determinism, decay on target, one slope, dense soon, no ringing, in tune, width, quiet knob changes, the decay display's mapping, the presets |
| `Plugin/` | the JUCE audio effect, its panel (`CushionEditor`), the host check, the snapshot tool |
| `docs/media/` | the panel's snapshots |
