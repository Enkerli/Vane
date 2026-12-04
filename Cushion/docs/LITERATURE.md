# Cushion: what the research says

The brief, in the maintainer's words: a reverb for a sax section and a vocal quartet, after "this kind of woody
rehearsal room with carpeting and fabric panels. That ineffable 'warmth'. Again, not dry. The sound doesn't die
that quickly. It's more about this complex attenuation. Adding some randomness to the reflections. Not getting
ringy resonance. Opposite of metallic, which isn't anechoic either." And, earlier: "the ideal reverb is often one
I barely notice. Not that it sounds dry, exactly. More like a 'cushion' for the sound."

This page gathers what the literature says about each part of that brief: why digital reverbs sound metallic,
what makes a tail smooth, what "warm" may correspond to in a room, and how one might study a percept like this
with listeners rather than meters. [DESIGN.md](DESIGN.md) says how each finding became a choice in the code, and
what was measured.

A caveat on reading: several of these papers are behind the AES paywall. Where only the abstract or a reliable
summary was read, the entry says so. Nothing here should be taken as a closer reading than that.

## 1. Why digital reverbs sound metallic

"Metallic" is the word listeners and designers use for a tail in which some frequencies ring on as faintly pitched
tones, or the whole tail has a buzzy, periodic grain. The research points to several distinct causes. Telling
them apart mattered here, because each one calls for a different remedy.

**Too few modes, or modes too far apart.** A feedback delay network (FDN) or a comb filter has a finite number of
resonances (modes). Its modal density, in modes per hertz, equals the total length of its delay lines in seconds.
When the modes are farther apart than their bandwidth, each one is heard on its own. A mode's bandwidth depends
only on the decay: B ≈ 6.9 / (π · T60), about 2 Hz for a one-second decay. Schroeder's classic condition for a
"colourless" response is three or more modes within each mode's bandwidth.

**Modes excited unevenly.** Even with enough modes, coloration is heard when a few modes are excited much more
strongly than their neighbours. Heldmann and Schlecht ran three listening tests on this. A narrow distribution of
modal excitation sounds "white", and a subset of strongly excited modes makes coloration audible
([The Role of Modal Excitation in Colorless Reverberation](https://aaltodoc.aalto.fi/items/941e143d-6c30-4b1f-815c-1ab7b940895d),
DAFx 2021). Dal Santo, Prawda, Schlecht and Välimäki made this an optimisation target. They tuned an FDN's input,
output and mixing gains by gradient descent to flatten its spectrum, and their listening test found lower perceived
coloration
([Differentiable Feedback Delay Network for Colorless Reverberation](https://dafx.de/paper-archive/details/bwyPN0CBpFcNVpD-ciAPcA),
DAFx 2023, best paper; extended as
[Optimizing tiny colorless feedback delay networks](https://arxiv.org/abs/2402.11216), EURASIP JASMP 2025).

**Modes decaying at different rates.** If some modes outlast the rest, the tail ends on them, and they ring. Jot and
Chaigne's rule prevents this: give each delay line an attenuation filter in proportion to its length, so that every
mode at a given frequency decays at the same rate, whichever lines it lives in
([Digital Delay Networks for Designing Artificial Reverberators](https://aes2.org/publications/elibrary-page/?id=5663),
AES 90th Convention, 1991; abstract and secondary accounts read, such as
[Smith's history of FDNs](https://ccrma.stanford.edu/~jos/pasp05/History_FDNs_Artificial_Reverberation.html)).
Some later ways of densifying an FDN break this uniformity. Schlecht and Habets' delay feedback matrices make echo
density grow much faster, "at the cost of non-uniform modal decays"
([Dense Reverberation with Delay Feedback Matrices](https://www.audiolabs-erlangen.de/resources/2019-WASPAA-DFM-FDN),
WASPAA 2019; abstract read).

**Echoes too sparse: a sputtery, grainy tail.** This one is in the time domain. If reflections arrive as countable
events, the tail sounds rough, fluttery or periodic, whatever its spectrum. Abel and Huang's normalized echo
density (NED) measures it: the share of an impulse response's samples that stand out from its local standard
deviation, divided by what Gaussian noise would give (1 means as dense as noise)
([A Simple, Robust Measure of Reverberation Echo Density](https://www.aes.org/e-lib/browse.cfm?elib=13819), AES 121st,
2006). Huang, Abel, Terasawa and Berger tested it with listeners. Dissimilarity ratings tracked differences in NED,
and listeners heard breakpoints in the texture at NED values near 0.3 and 0.7, from "sputtery" to "smooth"
([Reverberation Echo Density Psychoacoustics](https://aes.org/publications/elibrary-page/?id=14735), AES 125th, 2008;
abstract read). Schroeder's 1962 reverberator, four combs and two allpasses, is the classic metallic case. Its NED
never reaches 0.7 (see DESIGN.md).

**A fixed comb under the whole tail.** No paper below names this case, but it follows from the ones above, and it
turned out to be the main cause in Cushion's first build (DESIGN.md, "What feeds the tail"). If the signal entering
the late network has passed through a fixed pattern of early reflections, the tail's spectrum is that pattern's
spectrum times the network's. A sparse reflection pattern is a comb filter. Its peaks then stay for the whole
decay, as a colour the tail never loses.

## 2. What makes a tail smooth

**Velvet noise.** Järveläinen and Karjalainen looked for the sparsest random pulse sequences that still sound like
smooth noise. Sequences of +1, 0 and −1 at random positions, about 1500 to 2000 pulses a second, can sound smoother
than Gaussian noise, hence the name
([Reverberation Modeling Using Velvet Noise](https://aes.org/publications/elibrary-page/?id=13941), AES 30th Conference,
2007; abstract and later summaries read). The Aalto group built on it: interleaved velvet noise for late
reverberation, and "dark" velvet noise, whose pulses have random widths so the sequence is lowpass. Dark velvet noise
can also model decays that are not exponential, fitting a measured late tail's decay times to within a 4% mean error
([Dark Velvet Noise](https://dafx.de/paper-archive/details/ILD1US20IjnihJf7xTLI3g), DAFx 2022;
[Non-Exponential Reverberation Modeling Using Dark Velvet Noise](https://arxiv.org/abs/2403.20090), JAES 2024).
Cushion's early reflections are velvet-like (random times, random signs, falling level), but they are not a velvet
noise reverberator.

**The mixing time.** A room's early reflections are distinct; after the *mixing time* they fuse into a diffuse
tail. Lindau, Kosanke and Weinzierl measured the *perceptual* mixing time in nine spaces. For shoebox rooms it
followed the volume-to-surface ratio (the mean free path), and Abel and Huang's echo density profile predicted it
from measured responses
([Perceptual Evaluation of Model- and Signal-Based Predictors of the Mixing Time in Binaural Room Impulse Responses](https://www.aes.org/e-lib/browse.cfm?elib=16633),
JAES 60(11), 2012; abstract read). A small rehearsal room has a short mean free path, so its reflections fuse within
tens of milliseconds. A reverb that sounds like one should not sputter for 200 ms.

**Time variation without pitch wobble.** Modulating delay lengths (chorus in the tail) smears modes and hides
ringing, but it also bends pitch, which a tuned section will hear as beating. Schlecht and Habets instead varied the
*feedback matrix* over time. The mixing stays lossless, the delays stay fixed, and the poles move
([Time-varying feedback matrices in feedback delay networks and their application in artificial reverberation](https://cris.fau.de/publications/212195437),
JASA 138(3), 2015; abstract read). In the measurements here, a slowly turning matrix left a sine in tune (0.0007% of
its energy moved), and turning it faster spread the sine badly (DESIGN.md, step 5). Matrix modulation is not free
of side effects: it is gentler than delay modulation only when it is slow.

## 3. "Warmth", decay by frequency, and the room's materials

**There is no single measure of warmth.** In concert halls the classic proxy is the bass ratio: the low
frequencies' reverberation time over the mids'. Above 1 is "warm". In small rooms it fails. Weisser and Rindel
found that the classical bass-ratio definitions correlated poorly with listeners' ratings of small rooms. They
proposed new parameters, among them a *small room bass ratio*, for "boominess" and "boxiness"
([Evaluation of sound quality, boominess, and boxiness in small rooms](https://www.aes.org/e-lib/browse.cfm?elib=13688),
AES 2006; abstract read). A small room's bass is a different matter from a hall's: too much reads as boom, not
warmth. In timbre research, brightness tracks the spectral centroid well; "warm" is often used for its opposite,
but warmth has no agreed acoustic correlate of its own.

So in this design, "warm" is taken to mean three things together:
- highs that die sooner than mids (fabric and carpet);
- lows that do not outlast the mids (wood panels take some bass, so there is no boom);
- no bright, ringing component anywhere in the tail.

It is a hypothesis to test by ear, not a definition.

**What the materials absorb** (absorption coefficients, 125 Hz to 4 kHz in octaves):

| Material | 125 | 250 | 500 | 1k | 2k | 4k | Source |
| --- | --- | --- | --- | --- | --- | --- | --- |
| Heavy carpet on concrete | 0.02 | 0.06 | 0.14 | 0.37 | 0.60 | 0.65 | [Sengpiel](https://sengpielaudio.com/calculator-RT60Coeff.htm) |
| Velour drape, 18 oz/yd² | 0.05 | 0.12 | 0.35 | 0.45 | 0.40 | 0.44 | [SFU Handbook for Acoustic Ecology](https://www.sfu.ca/sonic-studio-webdav/handbook/Absorption_Coefficient.html) |
| Plywood panel, 3/8" | 0.28 | 0.22 | 0.17 | 0.09 | 0.10 | 0.11 | [Sengpiel](https://sengpielaudio.com/calculator-RT60Coeff.htm) |

Carpet and fabric take the highs: little below 500 Hz, much above 1 kHz. Thin wood panels do the opposite. They
flex and absorb the lows, and reflect the highs. A room lined with all three therefore has mids that last longest,
highs that die early, and lows held back a little. That is the shape Cushion's four decay times aim at (DECAY,
LOW under 1, WARMTH).

**Getting the decay times right matters.** Prawda, Schlecht and Välimäki note that a 5% error in reverberation time
can be audible. They used a graphic equaliser per delay line for accurate control
([Improved Reverberation Time Control for Feedback Delay Networks](https://dafx.de/paper-archive/details/JbPmKKJc3yrN_fd36-MBoQ),
DAFx 2019; abstract read). Cushion uses three first-order shelves per line instead: cheaper, and smooth, but only
approximate. DESIGN.md reports how far the measured decay times are from their targets.

**The early decay.** Listeners' sense of reverberance follows the early decay time (EDT, the first 10 dB) at least
as much as T30, the later slope. A tail whose early decay is much faster than its late one sounds like a short
reverb with a faint long fringe: it "dies quickly" and then lingers. "The sound doesn't die that quickly" reads as a
request for one slope, EDT close to T30.

## 4. Studying a percept like this with listeners

The meters above can show that a tail has no ringing modes and fuses quickly. They cannot show that it sounds like a
woody room, or like a cushion. Sensory research has methods that let listeners' own words and contrasts lead,
rather than a fixed questionnaire. They fit an ethnographer's way of working.

**Repertory grid technique.** It comes from Kelly's personal construct psychology. A listener hears sounds in
threes, says how two are alike and differ from the third, and those *constructs* become the scales each sound is
rated on. Berg and Rumsey used it to elicit spatial attributes of reproduced sound. They found it could extract
attributes that largely matched other studies', and stressed noting which part of the auditory scene an attribute
refers to
([Identification of Perceived Spatial Attributes of Recordings by Repertory Grid Technique and Other Methods](https://openresearch.surrey.ac.uk/esploro/outputs/conferencePresentation/Identification-of-Perceived-Spatial-Attributes-of/99515869702346),
AES 106th, 1999, and the papers that followed; abstracts read).

**Individual vocabulary profiling.** Lokki and colleagues had each assessor develop their own attributes for
concert halls. They then rated the halls on them and derived sensory profiles that explained preferences
([Disentangling preference ratings of concert hall acoustics using subjective sensory profiles](https://users.aalto.fi/~ktlokki/Publs/JASA_lokki2012.pdf),
JASA 132(5), 2012). The most prominent dimensions they found were distance, loudness, reverberance, definition and
clarity.

**A caveat on words.** Choisel and Wickelmaier compared the repertory grid with a method that needs no words at all.
Listeners judge triads, and a structure of features is derived from the judgements (formal concept analysis). Direct
verbal elicitation depends on listeners' ability to name what they hear
([Extraction of auditory features and elicitation of attributes for the assessment of multichannel reproduced sound](https://www.mathpsy.uni-tuebingen.de/wickelmaier/pubs/ChoiselWickelmaier2006JAES.pdf),
JAES 54(9), 2006). "Warmth" and "cushion" are words that point at something without describing it. A non-verbal
method may find the structure before the words do.

DESIGN.md, "Listening", proposes a small plan built on these.

## What remains open

- **Whether "no ringing by the meter" is "not metallic to the ear".** The ringing measure here (spectral peaks
  standing out from their neighbourhood) is a proxy, motivated by the modal-excitation work. It has not been checked
  against listeners. Schroeder's reverberator scores low on it while sounding metallic; its problem is the other
  cause, sparse echoes, which the echo density measure catches. The two are meant to be read together.
- **What "warm" is.** See section 3: a hypothesis, to be tested by ear.
- **The early reflections' character.** Their timing follows a room's statistics (density growing as t²). Their
  colouring (three groups, darker with time) is a guess at what fabric does to later bounces, not a measurement of a
  room.
