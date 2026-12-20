import warnings; warnings.filterwarnings("ignore")
"""Words for patches: what "glassy", "woody" or "breathy" mean to one musicker, learned from their answers.

The same method as the suite's tools/lines/describe.py (mtilt-suite, docs/DESCRIPTORS.md), for sounds: a word is a
score over named features of how a patch sounds, fitted to answers to small questions (which is more glassy, which
is the most glassy of four, is this glassy), asked where the word is least sure. The features have names, so the
word can say what it means so far ("more upper partials, less breath noise, a quicker attack"), and the musicker
can disagree with it by answering more.

Every patch is heard playing the same short phrase (PHRASE: a held note that swells and fades with breath, three
short notes, a held high note), so that differences come from the patch and not the playing. Features are read on
the frames where a note is held and sounding, as in listen.py.

  features(x)            the named features of one render of PHRASE
  Word(word, path)       a word: its answers, its weights, its file
  search(word, start)    look for patches the word scores higher than any it was asked about (CMA-ES, match.py's)

Nothing leaves the machine: a word is a JSON file of answers and features, kept where the musicker says.
"""
import os, sys, json, time
import numpy as np
HERE = os.path.dirname(os.path.abspath(__file__)); sys.path.insert(0, HERE)
import match, listen

RATE, HOP = match.RATE, match.HOP

# A short phrase every patch plays: a held C4 that swells and fades, three short notes, a held A4 at middle breath.
def phrase(base=60):
    ev = [(0.05, "breath", 0.0), (0.05, "on", base), (0.15, "breath", 0.25), (0.75, "breath", 0.9), (1.25, "breath", 0.35),
          (1.35, "breath", 0.0), (1.35, "off", base)]
    t = 1.5
    for n in (base + 4, base + 7, base + 12):
        ev += [(t, "on", n), (t, "breath", 0.0), (t + 0.02, "breath", 0.7), (t + 0.18, "breath", 0.7), (t + 0.2, "breath", 0.0), (t + 0.2, "off", n)]
        t += 0.25
    ev += [(t + 0.1, "on", base + 9), (t + 0.1, "breath", 0.0), (t + 0.14, "breath", 0.55), (t + 1.1, "breath", 0.55), (t + 1.15, "breath", 0.0),
           (t + 1.15, "off", base + 9), (t + 1.6, "end", 0)]
    return ev

PHRASE = phrase()

# (key, plain name, counted?) The plain name reads after "more" or "less".
FEATURES = [
    ("brightness", "brightness (spectral centre)"),
    ("air", "air above 4 kHz"),
    ("tilt", "top end against the bottom (spectral slope)"),
    ("purity", "purity (partials over noise)"),
    ("noise", "breath noise in the top (between the partials, above 1.5 kHz)"),
    ("upper", "upper partials (6th to 16th)"),
    ("fundamental", "fundamental"),
    ("hollow", "hollowness (odd partials over even)"),
    ("quick", "quickness of attack"),
    ("bite", "bite at the attack (brighter start)"),
    ("opens", "opening up with breath (brighter when blown harder)"),
    ("noisier", "noise rising with breath"),
    ("waver", "wavering (level and colour moving within a note)"),
    ("spread", "spread of the spectrum"),
    ("ring", "ring after a note ends"),
]
KEYS = [k for k, _ in FEATURES]
COUNTED = set()

NFFT = 4096


def _note_frames(events, n):
    """Per 10 ms frame: the MIDI note held (or -1), seconds since its start, the breath, and each note's end."""
    note, since, breath = listen.held_frames(events, n)
    pitch = {}; k = 0; ends = []
    for e in sorted(events, key=lambda e: e[0]):
        if e[1] == "on": pitch[k] = e[2]; k += 1
        if e[1] == "off": ends.append(e[0])
    return note, since, breath, pitch, ends


def features(x, events=PHRASE):
    """The named features of one render. Returns a dict with KEYS, and "speaks" (share of held frames sounding)."""
    F = match.features(x); n = len(F)
    note, since, breath, pitch, ends = _note_frames(events, n)
    m = listen.frame_measures(F, match.CENTRES)
    top = np.percentile(m["level"], 99); voiced = m["level"] > top - 45
    heldm = note >= 0; held = heldm & voiced
    out = dict(speaks=float(held.sum() / max(1, heldm.sum())))
    if held.sum() < 20:
        return dict(out, **{k: 0.0 for k in KEYS})
    p = 10 ** (F / 10)
    out["brightness"] = float(np.mean(m["centre"][held]))
    hi = match.CENTRES > 4000
    out["air"] = float(np.mean(10 * np.log10(p[held][:, hi].sum(1) / p[held].sum(1) + 1e-9)))
    out["tilt"] = float(np.mean(m["tilt"][held]))
    st = 12 * np.log2(match.CENTRES / 60.0)
    spread = np.sqrt(np.sum(p * (st[None, :] - m["centre"][:, None]) ** 2, 1) / (p.sum(1) + 1e-12))
    out["spread"] = float(np.mean(spread[held]))

    # partials: a long window in the middle of each held note longer than 0.3 s, harmonics of the note's pitch
    win = np.hanning(NFFT); freqs = np.fft.rfftfreq(NFFT, 1 / RATE)
    pur, nz, up, fund, hol = [], [], [], [], []
    for k in np.unique(note[held]):
        fr = np.where((note == k) & voiced & (since > 0.15))[0]
        if len(fr) < 15: continue
        f0 = 440.0 * 2 ** ((pitch[int(k)] - 69) / 12.0)
        for c in fr[len(fr) // 4::max(1, len(fr) // 6)][:5]:
            s = c * HOP; seg = x[s:s + NFFT]
            if len(seg) < NFFT: continue
            S = np.abs(np.fft.rfft(seg * win)) ** 2
            band = (freqs > 0.7 * f0) & (freqs < 10000)
            h = np.zeros(16)
            near = np.zeros_like(band)
            for j in range(1, 17):
                fj = j * f0
                if fj > 10000: break
                w = np.abs(freqs - fj) < max(0.03 * fj, 2.5 * RATE / NFFT)
                h[j - 1] = S[w].sum(); near |= w
            tot = S[band].sum() + 1e-18; hs = h.sum() + 1e-18
            pur.append(10 * np.log10(S[band & near].sum() / max(S[band & ~near].sum(), 1e-18)))
            top = band & (freqs > 1500)
            nz.append(10 * np.log10(max(S[top & ~near].sum(), 1e-18) / max(S[top & near].sum(), 1e-18)))
            up.append(10 * np.log10(h[5:].sum() / hs + 1e-9))
            fund.append(10 * np.log10(h[0] / hs + 1e-9))
            hol.append(10 * np.log10((h[2] + h[4] + h[6] + 1e-18) / (h[1] + h[3] + h[5] + 1e-18)))
    out["purity"] = float(np.mean(pur)) if pur else 0.0
    out["noise"] = float(np.clip(np.mean(nz), -60, 30)) if nz else 0.0
    out["upper"] = float(np.mean(up)) if up else -30.0
    out["fundamental"] = float(np.mean(fund)) if fund else 0.0
    out["hollow"] = float(np.clip(np.mean(hol), -30, 30)) if hol else 0.0

    # attack: time for each note to reach 80% of its held level (dB scale: within 2 dB), and how much brighter it starts
    times, bites = [], []
    for k in np.unique(note[heldm]):
        fr = np.where(note == k)[0]
        if len(fr) < 10: continue
        lv = m["level"][fr]; ref = np.percentile(lv, 80)
        reach = np.argmax(lv > ref - 2.0); times.append(1000.0 * (since[fr][reach] + 0.005))
        early = (since[fr] < 0.04); mid = (since[fr] >= 0.08) & (since[fr] < 0.16) & voiced[fr]
        if early.any() and mid.any(): bites.append(m["centre"][fr][early].mean() - m["centre"][fr][mid].mean())
    out["quick"] = float(-np.log(np.mean(times) + 1.0)) if times else -6.0
    out["bite"] = float(np.mean(bites)) if bites else 0.0

    # with breath: how brightness and noise move between soft and full, on the swelling note
    if np.ptp(breath[held]) > 0.2:
        out["opens"] = float(np.polyfit(breath[held], m["centre"][held], 1)[0])
        out["noisier"] = float(np.polyfit(breath[held], np.log(m["flat"][held] + 1e-9), 1)[0])
    else:
        out["opens"] = out["noisier"] = 0.0

    # wavering: frame to frame movement of level and colour inside held notes, after a short smoothing
    wv = []
    for k in np.unique(note[held]):
        fr = np.where((note == k) & voiced & (since > 0.12))[0]
        if len(fr) < 12: continue
        lv, ce = m["level"][fr], m["centre"][fr]
        sm = lambda v: np.convolve(v, np.ones(9) / 9, "same")
        wv.append(np.std((lv - sm(lv))[4:-4]) + np.std((ce - sm(ce))[4:-4]))
    out["waver"] = float(np.log(np.mean(wv) + 1e-3)) if wv else 0.0

    # ring: level 60 to 120 ms after each note ends, against the level just before
    rings = []
    for t in ends:
        a = int(t * RATE / HOP)
        if a - 5 < 0 or a + 12 >= n: continue
        rings.append(np.mean(m["level"][a + 6:a + 12]) - np.mean(m["level"][a - 5:a]))
    out["ring"] = float(np.clip(np.mean(rings), -80, 0)) if rings else -80.0
    return out


def vector(f): return np.array([f[k] for k in KEYS], float)


def render_features(patch, events=PHRASE):
    x = match.render(events, patch)
    if not np.all(np.isfinite(x)): return x, dict(speaks=0.0, **{k: 0.0 for k in KEYS})
    return x, features(x, events)


class Word:
    """One descriptor: its answers, and the score fitted to them (Bradley-Terry for comparisons, logistic for yes/no,
    one weight per named feature, pulled toward zero so a few answers can't say much)."""
    def __init__(self, word, path=None, l2=1.0):
        self.word = word; self.path = path; self.l2 = l2
        self.items = {}; self.answers = []
        self.w = np.zeros(len(KEYS)); self.b = 0.0; self.mu = np.zeros(len(KEYS)); self.sd = np.ones(len(KEYS))
        if path and os.path.exists(path): self.load()

    def now(self): return time.strftime("%Y-%m-%dT%H:%M:%S")
    def add_item(self, key, x): self.items[key] = np.asarray(x, float)
    def more(self, a, b): self.answers.append(("pair", a, b, self.now())); self.fit()
    def best(self, winner, others):
        for o in others: self.answers.append(("pair", winner, o, self.now()))
        self.fit()
    def yes(self, a, is_it): self.answers.append(("yes", a, bool(is_it), self.now())); self.fit()
    def same(self, a, b): self.answers.append(("same", a, b, self.now())); self.save()

    def _norm(self):
        X = np.array(list(self.items.values()))
        if len(X) > 1: self.mu, self.sd = X.mean(0), X.std(0) + 1e-3

    def z(self, x): return (np.asarray(x, float) - self.mu) / self.sd

    def fit(self, answers=None, iters=200, save=True):
        self._norm(); ans = self.answers if answers is None else answers
        rows, ys = [], []
        for a in ans:
            if a[0] == "pair" and a[1] in self.items and a[2] in self.items:
                rows.append(np.append(self.z(self.items[a[1]]) - self.z(self.items[a[2]]), 0.0)); ys.append(1.0)
            elif a[0] == "yes" and a[1] in self.items:
                rows.append(np.append(self.z(self.items[a[1]]), 1.0)); ys.append(1.0 if a[2] else 0.0)
        d = len(KEYS) + 1; th = np.zeros(d)
        if rows:
            A = np.array(rows); y = np.array(ys); R = self.l2 * np.eye(d); R[-1, -1] = 1e-3
            for _ in range(iters):
                p = 1 / (1 + np.exp(-A @ th)); g = A.T @ (p - y) + R @ th
                H = A.T @ (A * (p * (1 - p))[:, None]) + R
                step = np.linalg.solve(H, g); th -= step
                if np.max(np.abs(step)) < 1e-6: break
        self.w, self.b = th[:-1], th[-1]
        if save and self.path and answers is None: self.save()
        return self

    def score(self, x): return float(self.z(x) @ self.w)
    def is_it(self, x): return 1 / (1 + np.exp(-(self.score(x) + self.b)))

    def agreement(self):
        """Leave-one-out: of the comparisons answered, the share the word calls right without that answer."""
        pairs = [i for i, a in enumerate(self.answers) if a[0] == "pair"]
        if len(pairs) < 4: return None
        right = 0
        for i in pairs:
            w = Word(self.word, l2=self.l2); w.items = self.items; w.fit(self.answers[:i] + self.answers[i + 1:])
            a = self.answers[i]; right += w.score(self.items[a[1]]) > w.score(self.items[a[2]])
        return right / len(pairs)

    def meaning(self, top=5):
        names = dict(FEATURES); order = np.argsort(-np.abs(self.w))[:top]
        return [dict(feature=KEYS[i], weight=round(float(self.w[i]), 2), says=("more " if self.w[i] > 0 else "less ") + names[KEYS[i]])
                for i in order if abs(self.w[i]) > 0.05]

    def next_pair(self, keys, rng):
        """Ask where the word is unsure (scores close) and the answer says something (features far apart)."""
        if len(keys) < 2: return None
        best, pick = -1e9, None
        for _ in range(400):
            a, b = rng.choice(len(keys), 2, replace=False)
            za, zb = self.z(self.items[keys[a]]), self.z(self.items[keys[b]])
            v = float(np.linalg.norm(za - zb)) - 2.5 * abs(float((za - zb) @ self.w))
            if v > best: best, pick = v, (keys[a], keys[b])
        return pick

    def save(self):
        if not self.path: return
        json.dump(dict(word=self.word, kind="descriptor", domain="patch", phrase="words.PHRASE", features=KEYS,
                       weights=[round(float(v), 4) for v in self.w], threshold=round(float(-self.b), 4),
                       mean=[round(float(v), 4) for v in self.mu], sd=[round(float(v), 4) for v in self.sd],
                       answers=self.answers, items={k: [round(float(v), 4) for v in x] for k, x in self.items.items()}),
                  open(self.path, "w"), indent=1)

    def load(self):
        d = json.load(open(self.path))
        if d.get("features") and d["features"] != KEYS: raise SystemExit("%s was taught with other features" % self.path)
        self.items = {k: np.array(v) for k, v in d.get("items", {}).items()}
        self.answers = [tuple(a) for a in d.get("answers", [])]
        self.fit(save=False) if self.answers else self._norm()


# ---------------------------------------------------------------- patches to ask about, and a search for more

def pool(start, n, rng, spread=0.22, jobs=4, keys=None):
    """n patches around start (some near, some far), each heard on PHRASE; the ones that speak."""
    keys = keys or list(start)
    out = []
    from multiprocessing import Pool as P
    with P(jobs) as pp:
        while len(out) < n:
            cands = []
            for i in range(max(8, n - len(out))):
                s = spread * (0.5 + rng.random() * 1.5)
                p = dict(start); p.update({k: float(np.clip(start[k] + s * rng.standard_normal(), 0, 1)) for k in keys})
                cands.append(p)
            for p, (x, f) in zip(cands, pp.map(render_features, cands)):
                if f["speaks"] > 0.85: out.append((p, x, f))
    return out[:n]


def _search_score(args):
    patch, w = args
    try:
        _, f = render_features(patch)
    except Exception:
        return 99.0, None
    if f["speaks"] < 0.85: return 99.0, None
    z = w.z(vector(f))
    # stay near the sounds the word was taught on: outside them a straight line says little
    return -float(z @ w.w) + 0.5 * float(np.sum(np.maximum(np.abs(z) - 2.5, 0) ** 2)), f


def search(w, start, keys, gens=20, pop=16, seed=1, jobs=4, sigma=0.15, log=None):
    """Patches the word scores highest, starting from start and moving only keys (CMA-ES)."""
    from multiprocessing import Pool as P
    es = match.CMA([start[k] for k in keys], sigma, pop, seed); best = (1e9, dict(start), None)
    with P(jobs) as pp:
        for g in range(gens):
            X = es.ask(); cands = [dict(start, **{k: float(v) for k, v in zip(keys, x)}) for x in X]
            res = pp.map(_search_score, [(c, w) for c in cands])
            f = np.array([r[0] for r in res]); es.tell(f)
            i = int(np.argmin(f))
            if f[i] < best[0]: best = (float(f[i]), cands[i], res[i][1])
            if log: log(g, -best[0])
    return best[1], best[2]
