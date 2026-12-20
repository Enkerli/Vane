"""What to listen for when a patch is compared with a take: named measures of how the spectrum moves.

match.py's first measure compared whole spectrograms frame by frame, level matched. On Alex's Dio Smoothie
take that was mostly a comparison of gaps: the take keeps ringing between notes (Vane's release and room),
WindCore stops when the breath stops, so the search spent itself on sustain and got worse to the ear
(Alex, 2026-12-20). These measures look only at what the instrument does while a note is held and breathed,
leave level out unless asked, and look at movement: how the spectrum changes with breath and over a note.

Each measure is a distance between the take and a render (0 = the same):

  shape       the spectrum's shape in held notes, level removed from every frame (dB per mel band)
  brightness  how the spectral centre moves with breath, soft to full, its average left out (semitones)
  tilt        how the spectrum's slope moves with breath, its average left out (dB per octave)
  attack      how the spectral centre moves over a note's first 120 ms, against the note's own middle (semitones)
  noise       how noisy the held sound is (spectral flatness), by breath (log ratio)
  level       how loudness moves with breath, its average left out (dB). Weighted low, so it is guarded but does not lead

match.py scores a patch as the weighted sum of each measure divided by its value for the starting patch,
so 1.0 means "as far as where it started" for every measure, and a musicker's weights say which ones count.

By default only shape counts. On a hidden patch (match_check.py, 2026-12-20), fitting by shape alone brought
two phrases the search never heard 64 to 70% closer, and most of the movement measures followed; fitting by all
of them at once matched the one phrase better and the unheard ones worse, since a ten-second take holds too few
frames per breath level to pin a movement down. So the movement measures are shown, guarded and weighted by
choice (in steer.py, by the musicker), rather than leading on their own.
"""
import numpy as np

RATE, HOP = 24000, 240
MEASURES = ("shape", "brightness", "tilt", "attack", "noise", "level")
DEFAULT_WEIGHTS = dict(shape=1.0, brightness=0.0, tilt=0.0, attack=0.0, noise=0.0, level=0.0)
BREATH_BINS = (0.1, 0.3, 0.5, 0.7, 1.01)
# The smallest difference worth hearing in each measure (its unit): a share of the start is taken against at
# least this much, so a measure that starts near zero can't swing the score on noise.
FLOORS = dict(shape=1.5, brightness=0.5, tilt=0.5, attack=0.3, noise=0.25, level=1.5)


def held_frames(events, n, min_breath=0.08):
    """For each frame: the index of the note held then (or -1), and seconds since that note started.
    A note counts as held from its note-on to its note-off while breath is above min_breath."""
    t = np.arange(n) * HOP / RATE
    bt = [e[0] for e in events if e[1] == "breath"]; bv = [e[2] for e in events if e[1] == "breath"]
    breath = np.interp(t, bt, bv) if bt else np.ones(n)
    note = -np.ones(n, int); since = np.zeros(n)
    on = {}; k = 0
    for e in sorted(events, key=lambda e: e[0]):
        if e[1] == "on": on[e[2]] = (e[0], k); k += 1
        elif e[1] == "off" and e[2] in on:
            s, idx = on.pop(e[2]); m = (t >= s) & (t < e[0]) & (breath > min_breath)
            note[m] = idx; since[m] = t[m] - s
    return note, since, breath


def frame_measures(F, centres):
    """Per frame: level (dB), shape (dB per band, frame max at 0, floor -60), centre (semitones above 60 Hz),
    tilt (dB per octave, fitted over the bands within 50 dB of the frame's top), flatness (0..1)."""
    level = 10 * np.log10(np.sum(10 ** (F / 10), axis=1) + 1e-12)
    shape = np.maximum(F - F.max(axis=1, keepdims=True), -60.0)
    p = 10 ** (F / 10); st = 12 * np.log2(centres / 60.0)
    centre = np.sum(p * st, axis=1) / (np.sum(p, axis=1) + 1e-12)
    oct_ = np.log2(centres); oc = oct_ - oct_.mean()
    w = shape > -50
    tilt = np.array([np.polyfit(oc[m], s[m], 1)[0] if m.sum() > 4 else 0.0 for s, m in zip(shape, w)])
    flat = np.exp(np.mean(np.log(p + 1e-20), axis=1)) / (np.mean(p, axis=1) + 1e-20)
    return dict(level=level, shape=shape, centre=centre, tilt=tilt, flat=flat)


def by_breath(values, breath, mask):
    """Mean of values in each breath bin, where there are enough frames; NaN where not."""
    out = []
    for lo, hi in zip(BREATH_BINS[:-1], BREATH_BINS[1:]):
        m = mask & (breath >= lo) & (breath < hi)
        out.append(float(np.mean(values[m])) if m.sum() >= 5 else np.nan)
    return np.array(out)


def movement(a, b):
    """Distance between two curves over breath bins, each with its own mean taken out (how it moves, not where)."""
    ok = np.isfinite(a) & np.isfinite(b)
    if ok.sum() < 2: return 0.0
    a, b = a[ok] - a[ok].mean(), b[ok] - b[ok].mean()
    return float(np.mean(np.abs(a - b)))


def attack_curve(centre, note, since, voiced):
    """Spectral centre in four 30 ms windows at the start of each note held at least 200 ms, minus that note's
    centre from 120 to 200 ms; averaged over notes."""
    rows = []
    for k in np.unique(note[note >= 0]):
        m = (note == k) & voiced
        if since[m].max(initial=0) < 0.2: continue
        mid = m & (since >= 0.12) & (since < 0.2)
        if mid.sum() < 3: continue
        ref = centre[mid].mean(); row = []
        for lo in (0.0, 0.03, 0.06, 0.09):
            w = m & (since >= lo) & (since < lo + 0.03)
            row.append(centre[w].mean() - ref if w.sum() else np.nan)
        rows.append(row)
    return np.nanmean(np.array(rows), axis=0) if rows else np.full(4, np.nan)


class Profile:
    """Everything these measures need from one sound played with one take's notes and breath."""
    def __init__(self, F, events, centres, shift=0):
        if shift > 0: F = F[shift:]
        elif shift < 0: F = np.vstack([np.full((-shift, F.shape[1]), F.min()), F])
        self.F = F; n = len(F)
        self.note, self.since, self.breath = held_frames(events, n)
        self.m = frame_measures(F, centres)
        top = np.percentile(self.m["level"], 99)
        self.voiced = self.m["level"] > top - 45
        self.held = (self.note >= 0) & self.voiced
        h = self.held
        self.curves = dict(brightness=by_breath(self.m["centre"], self.breath, h), tilt=by_breath(self.m["tilt"], self.breath, h),
                           noise=by_breath(np.log(self.m["flat"] + 1e-9), self.breath, h), level=by_breath(self.m["level"], self.breath, h))
        self.attack = attack_curve(self.m["centre"], self.note, self.since, self.voiced)


def compare(t, r):
    """Each measure's distance between a take's profile and a render's (same notes, same frames). Every
    measure is read on the frames where the take holds a note, in both sounds, so a small change in the
    patch can't move the frames being compared."""
    n = min(len(t.F), len(r.F)); h = t.held[:n]
    out = {}
    out["shape"] = float(np.mean(np.abs(t.m["shape"][:n][h] - r.m["shape"][:n][h]))) if h.sum() > 10 else 60.0
    br = t.breath[:n]
    pairs = dict(brightness=("centre", lambda v: v), tilt=("tilt", lambda v: v),
                 noise=("flat", lambda v: np.log(v + 1e-9)), level=("level", lambda v: v))
    for k, (key, f) in pairs.items():
        out[k] = movement(t.curves[k], by_breath(f(r.m[key][:n]), br, h))
    ra = attack_curve(r.m["centre"][:n], t.note[:n], t.since[:n], t.voiced[:n])
    ok = np.isfinite(t.attack) & np.isfinite(ra)
    out["attack"] = float(np.mean(np.abs(t.attack[ok] - ra[ok]))) if ok.any() else 0.0
    # held frames where the take sounds and the render does not: the instrument didn't speak
    out["silent"] = float(np.mean(h & ~r.voiced[:n]))
    return out


def scale(k, d0):
    return max(d0.get(k, 0.0), FLOORS.get(k, 1e-3))

def score(d, d0, weights):
    """One number: each measure as a share of where the start was (or of its floor, if the start was closer than
    that), weighted; a held note that doesn't speak costs."""
    tot = wsum = 0.0
    for k, w in weights.items():
        if w <= 0 or k not in d: continue
        tot += w * d[k] / scale(k, d0); wsum += w
    return tot / max(wsum, 1e-9) + 4.0 * d.get("silent", 0.0)

def worse(d, d0, weights, tolerance=0.25):
    """How far, in floor units beyond a tolerance, each weighted measure ended up worse than it started."""
    return {k: (d[k] - d0[k]) / FLOORS.get(k, 1.0) - tolerance for k, w in weights.items()
            if w > 0 and k in d and (d[k] - d0[k]) / FLOORS.get(k, 1.0) > tolerance}


def describe(t):
    """Plain numbers about one profile, for a report: how bright it is and how that moves with breath."""
    c = t.curves
    return dict(brightness_by_breath=[None if not np.isfinite(v) else round(float(v), 1) for v in c["brightness"]],
                tilt_by_breath=[None if not np.isfinite(v) else round(float(v), 1) for v in c["tilt"]],
                attack=[None if not np.isfinite(v) else round(float(v), 2) for v in t.attack])
