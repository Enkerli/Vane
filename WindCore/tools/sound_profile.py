"""One sound, one fixed list of numbers: what WindCore's patch does to a played phrase, whatever the phrase.

guess.py learns to go from these numbers back to a patch, and concordance.py checks which of them point
toward the right patch. They are built so that two different phrases played with the same patch give
nearly the same numbers: everything is read only where a note is held and breathed (listen.py's rule), and
gathered by breath level and by note, not by time.

What the list holds (93 numbers):

  by breath level (four bins, soft to full, listen.BREATH_BINS):
    shape     the spectrum's shape, level removed, pooled into 16 bands (dB under the frame's top)
    centre    the spectral centre (semitones above 60 Hz)
    tilt      the spectrum's slope (dB per octave)
    noise     spectral flatness, as a log
    level     loudness, relative to the fullest bin heard (how much louder it gets with breath)
    heard     1 where that breath bin had enough frames, 0 where its numbers were filled in from a neighbour
  over a note (the note-level expression of MIDI-DDSP, Wu et al. 2022, read from WindCore's own sound):
    attack    the spectral centre in four 30 ms windows from the note's start, against its middle (listen.py)
    wobble    how much loudness moves inside a held note (dB, standard deviation), and how much brightness moves
    peak      where in the note the loudness peaks (0 = start, 1 = end): crescendo or decrescendo
    chiff     how noisy the first 40 ms are against the note's middle (log flatness difference)
  speaks      the share of held frames where the instrument actually sounds

Nothing here is learned; it is the vocabulary the learners use.
"""
import numpy as np
import listen, match

POOL = 16                                   # mel bands pooled 48 -> 16
NB = len(listen.BREATH_BINS) - 1            # breath bins


def _pool(shape):
    return shape.reshape(shape.shape[0], POOL, -1).mean(axis=2)


def _fill(rows):
    """rows: [NB, k] with NaN rows where a breath bin wasn't heard. Fill each from the nearest heard bin."""
    heard = np.isfinite(rows).all(axis=1)
    if not heard.any():
        return np.zeros_like(rows), heard
    idx = np.where(heard)[0]
    out = rows.copy()
    for b in range(len(rows)):
        if not heard[b]:
            out[b] = rows[idx[np.argmin(np.abs(idx - b))]]
    return out, heard


def note_stats(p):
    """MIDI-DDSP-style note expression, averaged over notes held at least 200 ms."""
    lv, ce, fl = p.m["level"], p.m["centre"], np.log(p.m["flat"] + 1e-9)
    wob_l, wob_c, peak, chiff = [], [], [], []
    for k in np.unique(p.note[p.note >= 0]):
        m = (p.note == k) & p.voiced
        if m.sum() < 20 or p.since[m].max(initial=0) < 0.2:
            continue
        body = m & (p.since >= 0.08)
        if body.sum() < 8:
            continue
        wob_l.append(np.std(lv[body])); wob_c.append(np.std(ce[body]))
        t = p.since[m]; peak.append(float(t[np.argmax(lv[m])] / max(t.max(), 1e-3)))
        start = m & (p.since < 0.04)
        if start.sum():
            chiff.append(fl[start].mean() - fl[body].mean())
    f = lambda v: float(np.mean(v)) if v else 0.0
    return np.array([f(wob_l), f(wob_c), f(peak), f(chiff)])


def profile_vector(F, events, shift=0):
    """F: mel frames from match.features(audio). events: the phrase's notes and breath. Returns the list above."""
    p = listen.Profile(F, events, match.CENTRES, shift)
    h = p.held
    shape = _pool(p.m["shape"])
    lv = p.m["level"]
    per_bin = []
    for lo, hi in zip(listen.BREATH_BINS[:-1], listen.BREATH_BINS[1:]):
        m = h & (p.breath >= lo) & (p.breath < hi)
        if m.sum() >= 5:
            per_bin.append(np.concatenate([shape[m].mean(0), [p.m["centre"][m].mean(), p.m["tilt"][m].mean(),
                                                               np.log(p.m["flat"][m] + 1e-9).mean(), lv[m].mean()]]))
        else:
            per_bin.append(np.full(POOL + 4, np.nan))
    rows, heard = _fill(np.array(per_bin))
    rows[:, -1] -= rows[:, -1].max()                      # level relative to the fullest bin
    attack = np.nan_to_num(p.attack, nan=0.0)
    speaks = float(np.mean(p.voiced[p.note >= 0])) if (p.note >= 0).any() else 0.0
    return np.concatenate([rows.ravel(), heard.astype(float), attack, note_stats(p), [speaks]])


def names():
    """A name for every number in the list, for reports."""
    out = []
    for b in range(NB):
        out += ["b%d.shape%02d" % (b, i) for i in range(POOL)] + ["b%d.%s" % (b, k) for k in ("centre", "tilt", "noise", "level")]
    out += ["b%d.heard" % b for b in range(NB)]
    out += ["attack%d" % i for i in range(4)] + ["wobble.level", "wobble.centre", "peak", "chiff", "speaks"]
    return out


def of_audio(audio, events):
    return profile_vector(match.features(audio), events)
