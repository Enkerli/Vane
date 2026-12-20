# Guess a patch, and check the measure first

Two tools from the published work on synthesizer sound matching, built for WindCore on 2026-12-20 (branch
`local-model/from-research`). They sit beside [patch-toward-take.md](patch-toward-take.md) and use its
`match.py` and `listen.py` as they are. The research behind them is in the suite's
[LOCAL_MODEL_RESEARCH.md](https://github.com/Enkerli/mtilt-suite/blob/local-model/from-research/docs/LOCAL_MODEL_RESEARCH.md).

| File | What it does |
|---|---|
| `WindCore/tools/concordance.py` | Which measure points toward the right patch: how often it ranks patches in the right order, near and far; what each measure hears of each group of controls; and whether its lowest point drifts away from the right patch when the take rings on in a room |
| `WindCore/tools/sound_profile.py` | 93 numbers per sound, read only where notes are held and breathed, gathered by breath level and by note (spectrum shape, centre, tilt, noise and level by breath; attack; MIDI-DDSP's note-level movement), so that two phrases on one patch give close numbers |
| `WindCore/tools/guess.py` | Learns from WindCore's own renders to guess a patch from a recording, keeps a memory of those lessons, checks a shortlist on the take itself, and hands the best to the search |

## In short

- **On a patch WindCore can make (a known answer), the guess wins clearly.** On the Dio Smoothie take's notes
  played by a hidden patch, the checked shortlist reaches 3.05 dB of spectrum shape with 28 renders; the search
  from the default needs 341 renders to reach 3.52. Starting the search from the shortlist ends at 2.40 dB for
  the same budget. On 30 patches and a phrase it never saw, the shortlist brings shape from 11.0 dB to 4.9 dB in
  28 renders, and it gets closer with every batch of lessons (5.7 dB after 250).
- **On Alex's Dio Smoothie take the gain is small.** The shortlist moves shape from 12.2 to 11.3 dB without
  spoiling the attack; after 20 generations, the search from it (8.80) ends level with the search from the
  default (8.65). WindCore can't become Dio Smoothie's oscillator patch, and the lessons are random patches, so
  the nearest lessons are not near enough yet.
- **The network alone is not the part that learns best; the memory is.** A network over the sound profile
  guesses Vane's filter, the breath curve, air and body well, and about half of the controls not at all (the
  articulation and transition controls, and vibrato, which the profile doesn't hear yet). The shortlist (the
  network's guess plus the nearest lessons, each played with the take's notes and checked) is what improves
  with more lessons.
- **The concordance check explains part of the first fit going wrong.** With a plain room ringing on in the
  reference, the first (mel) measure still ranks patches well and stays centred on the right one. The movement
  measures don't: brightness, noise and tilt drop to a coin toss, and their lowest point moves away from the
  right patch for 40 to 61% of candidates. So weighting those three on a take with a room steers a search
  away; shape and attack hold up.

## Concordance on the Dio Smoothie take's notes

Eight reference patches, 36 candidates each at known distances (`concordance.py take.mid` and `room=1.2`).
Concordance is the share of candidate pairs a measure orders the same way the controls do (50% is a coin toss);
drift is the share of candidates it hears as closer to the reference than the reference's own patch.

| measure | dry: concordance | room: concordance | room: drift |
|---|---|---|---|
| mel (match.py's first measure) | 81% | 81% | 1% |
| shape | 80% | 75% | 6% |
| attack | 74% | 74% | 9% |
| profile (all 93 numbers) | 80% | 71% | 19% |
| level | 73% | 70% | 16% |
| brightness | 74% | 57% | 40% |
| noise | 73% | 53% | 48% |
| tilt | 73% | 44% | 61% |

Without a room, every measure follows every group of controls (player, mouthpiece, horn, hands, Vane's filter
and breath curve) with a Spearman correlation of 0.45 to 0.92. With the room, only mel, attack and level still
follow the player and the filter; almost nothing hears the mouthpiece or the horn. A real take differs from
WindCore in more ways than a room (here, a different instrument), so this is a first check, not the whole
story: the same tool can be pointed at any recorded room or engine once PerfRender joins as a renderer.

## The guess

Lessons: 8,000 random patches (every free control uniform, as Yee-King and colleagues did for the DX7), each
playing a bench phrase transposed by up to a fifth and with its breath rescaled; the held-out phrase
(D, high leaps) is never used. The network sees the take's profile and, beside it, the default patch's profile
on the same notes and breath, so it can tell the phrase from the patch. About 17 minutes of rendering on four
cores, then a few minutes of training.

**The training curve** (30 unseen patches on the unseen phrase, spectrum shape in dB):

| lessons | default | middle of every range | network alone (1 render) | checked shortlist (28 renders) | shortlist closer than default |
|---|---|---|---|---|---|
| 250 | 11.02 | 8.84 | 7.14 | 5.71 | 93% |
| 1,000 | 11.02 | 8.81 | 6.31 | 5.62 | 90% |
| 4,000 | 11.02 | 8.87 | 7.26 | 5.01 | 97% |
| 8,000 | 11.02 | 8.85 | 8.47 | **4.88** | 100% |

With all 8,000 lessons the shortlist is also closer than the default on every other measure (brightness 2.04
to 1.05, tilt 1.49 to 0.82, attack 3.21 to 1.42, noise 0.54 to 0.29, level 4.16 to 2.85). The network alone does
not improve with more lessons, which is why the shortlist checks it against the take. How well each control
is heard from the profile (R squared on lessons held back): Vane's cutoff 0.87, breath curve 0.82, Breath to
Cutoff 0.76, air 0.73, body size 0.59, body 0.57, key noise 0.46; reed, fingers, tongue, scoop, vibrato and
slur 0.

**On the Dio Smoothie take's notes** (raw listen.py measures; lower is closer; renders is what each row cost):

| patch | renders | shape | brightness | tilt | attack | noise | level |
|---|---|---|---|---|---|---|---|
| hidden patch: default | 0 | 5.43 | 0.30 | 0.53 | 0.50 | 0.39 | 0.32 |
| hidden patch: network alone | 2 | 5.87 | 0.80 | 0.41 | 0.56 | 0.23 | 0.23 |
| hidden patch: checked shortlist | 28 | **3.05** | 0.30 | 0.37 | 0.44 | 0.30 | 0.94 |
| hidden patch: default, then 20 generations | 341 | 3.52 | 0.48 | 0.42 | 0.84 | 0.40 | 0.80 |
| hidden patch: shortlist, then 20 generations | 369 | **2.40** | 0.58 | 0.22 | 0.42 | 0.73 | 0.26 |
| Alex's take: default | 0 | 12.21 | 1.31 | 0.96 | 0.49 | 0.87 | 2.44 |
| Alex's take: network alone | 2 | 10.41 | 1.26 | 0.99 | 1.55 | 1.07 | 1.65 |
| Alex's take: checked shortlist | 28 | 11.34 | 1.87 | 0.79 | 0.57 | 0.55 | 2.77 |
| Alex's take: default, then 20 generations | 341 | 8.65 | 1.40 | 0.90 | 0.47 | 0.57 | 1.65 |
| Alex's take: shortlist, then 20 generations | 369 | 8.80 | 2.33 | 0.92 | 0.27 | 0.59 | 3.08 |

The shortlist is picked by shape, with a cost for any other measure that ends clearly worse than the default's
(a quarter of its smallest audible step, `listen.FLOORS`). Without that guard it picked 9.22 dB of shape on
Alex's take, but tripled the attack distance.

## What it means for the next steps

- **Lessons nearer real playing.** Uniform random patches are mostly far from any sound a musicker keeps.
  Lessons drawn around Vane's factory WindCore presets and the patches the steer page keeps would put the
  memory where takes are. This is the cheapest next gain.
- **Hear vibrato and transitions.** Half of the controls aren't heard by the profile. MIDI-DDSP reads vibrato
  from pitch; WindCore's own renders can tell the profile what a slur or a tongued note looks like.
- **Other engines.** With Tools/PerfRender as a renderer, the same lessons can come from Dio Smoothie's own
  engine, whose preset is a known answer for Alex's take.
- **Choosing measures by checking them.** Before weighting a measure in steer.py, run concordance.py on the
  take's notes with and without a room; a measure with high drift is one to leave at zero.

## Running it

From the Vane folder, with numpy, mido and torch installed (the suite's `build/lines-venv` has them) and ffmpeg:

```sh
python3 WindCore/tools/guess.py train out=build/guess n=8000
python3 WindCore/tools/guess.py <take.mid> <take audio> refine=20
python3 WindCore/tools/concordance.py <take.mid> out=build/concordance-room room=1.2
```

`guess.py <take>` writes, in `build/guess/<name>/`: `report.md`, a `.wav` and `.controls.json` for the default,
the network's guess, the shortlist, and the search from each, and a Vane preset for each guess. Nothing leaves
the machine; the lessons are WindCore's own renders and the take is only read.
