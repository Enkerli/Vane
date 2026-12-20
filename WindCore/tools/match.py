import warnings; warnings.filterwarnings("ignore")
"""Move a WindCore patch toward a take: the take's own notes and breath, its recorded sound as the target.

   usage: match.py take.mid target.(wav|m4a|aif|mp3) [out=DIR] [gens=40] [pop=16] [seed=1]
                   [start=controls.json] [hold=other.mid:other.wav,...] [free=id,id,...] [jobs=4] [chain=vane|windcore] [name=...]
                   [measure=listen|mel] [w.shape=1 w.brightness=1 w.tilt=0.5 w.attack=0.5 w.noise=0.5 w.level=0.25] [guard=1]

What it does, in order:
  1. Reads the take's notes and breath (CC2, 14-bit when CC34 is there) and its recorded audio.
  2. Renders those notes and that breath through WindCore with a patch (the character controls, 0..1, the same
     numbers as Vane's Wind parameters; Vane's filter after it, with breath opening it; and a breath curve
     before it, as Flue would shape breath; chain=windcore leaves out the last two), and compares the two sounds frame by frame on a
     perceptual (mel) scale, after matching their levels. One number comes out: how far apart they are,
     in dB per band, averaged over the frames where something sounds.
  3. Changes the patch to bring that number down, generation by generation (CMA-ES, a search that learns
     which directions help), and keeps a render at a few steps along the way so the change can be heard.
  4. Measures how brightness and loudness follow breath in the target and in each render, since an
     expressive patch is one that answers breath the way the recording does.
  5. With hold=, measures other takes it never trained on: if the distance drops there too, the patch
     learned the sound, not one phrase.

Nothing leaves the machine; nothing is written outside out=. Writes:
  progress.json (every generation), fitted.controls.json, steps/*.wav, curve.svg, report.md,
  "<name> fitted.vanepreset" (WindCore on, filter open, the fitted Wind controls).
"""
import sys, os, json, time, subprocess, tempfile
import numpy as np
from multiprocessing import Pool

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import wc, listen

RATE = 24000                 # renders and features at 24 kHz: everything that shapes the patch is below 10 kHz
HOP, NFFT, NMEL = 240, 1024, 48
LIFE = ("wobble", "shimmer", "drift", "vibRate")      # random movement: nothing to learn from a recording


# ---------------------------------------------------------------- the patch: 27 controls, 0..1

def controls():
    with open(os.path.join(wc.ROOT, "character.json")) as f:
        return json.load(f)["controls"]

def default_position(c):
    lo, hi, d = float(c["lo"]), float(c["hi"]), float(c["default"])
    if c["scale"] == "log": return float(np.log(d / lo) / np.log(hi / lo))
    if c["scale"] in ("square", "sq"): return float(np.sqrt(max(0.0, (d - lo) / (hi - lo))))
    return (d - lo) / (hi - lo)

# Vane's filter after WindCore, as three more positions 0..1 (see --vane in cli/windcore-render.cpp):
# its cutoff (80 Hz to 20 kHz, log), its resonance (0 to 0.6) and the Breath to Cutoff amount (-1 to 1).
# Before it: the breath curve, as Flue or the Breath Router would shape it (breath ** curve, curve 0.1 to 4, log;
# straight at 0.624). Not written into the Vane preset: it belongs to whatever shapes breath upstream.
CURVE_LO, CURVE_HI = 0.1, 4.0
STRAIGHT = round(float(np.log(1 / CURVE_LO) / np.log(CURVE_HI / CURVE_LO)), 4)
CHAIN = {"vane.cutoff": 1.0, "vane.res": 0.0, "vane.breath": 0.5, "breath.curve": STRAIGHT}
def breath_curve(patch): return CURVE_LO * (CURVE_HI / CURVE_LO) ** float(np.clip(patch.get("breath.curve", STRAIGHT), 0, 1))
def chain_values(patch):
    return (80.0 * 250.0 ** float(np.clip(patch.get("vane.cutoff", 1.0), 0, 1)),
            0.6 * float(np.clip(patch.get("vane.res", 0.0), 0, 1)),
            2.0 * float(np.clip(patch.get("vane.breath", 0.5), 0, 1)) - 1.0)

def default_patch(chain=True):
    p = {c["id"]: round(default_position(c), 4) for c in controls()}
    if chain: p.update(CHAIN)
    return p


# ---------------------------------------------------------------- audio in, features

def read_audio(path):
    """Any file ffmpeg reads, as mono float at RATE."""
    cmd = ["ffmpeg", "-loglevel", "error", "-i", path, "-ac", "1", "-ar", str(RATE), "-f", "f32le", "-"]
    raw = subprocess.run(cmd, check=True, capture_output=True).stdout
    return np.frombuffer(raw, "<f4").astype(float)

def mel_bank():
    mel = lambda f: 2595 * np.log10(1 + f / 700.0)
    imel = lambda m: 700 * (10 ** (m / 2595.0) - 1)
    edges = imel(np.linspace(mel(60), mel(10000), NMEL + 2))
    bins = np.fft.rfftfreq(NFFT, 1.0 / RATE)
    W = np.zeros((NMEL, len(bins)))
    for i in range(NMEL):
        a, b, c = edges[i], edges[i + 1], edges[i + 2]
        W[i] = np.clip(np.minimum((bins - a) / (b - a), (c - bins) / (c - b)), 0, None)
    return W, edges[1:-1]

BANK, CENTRES = mel_bank()

def features(x):
    """Mel levels in dB per 10 ms frame, shape [frames, bands]."""
    x = np.concatenate([x, np.zeros(NFFT)])
    n = 1 + (len(x) - NFFT) // HOP
    idx = np.arange(NFFT)[None, :] + HOP * np.arange(n)[:, None]
    S = np.abs(np.fft.rfft(x[idx] * np.hanning(NFFT), axis=1)) ** 2
    return 10 * np.log10(BANK @ S.T + 1e-12).T

def loudness(F): return 10 * np.log10(np.sum(10 ** (F / 10), axis=1) + 1e-12)

def brightness(F):
    """Spectral centre of the mel levels, in semitones above 60 Hz."""
    p = 10 ** (F / 10); st = 12 * np.log2(CENTRES / 60.0)
    return np.sum(p * st, axis=1) / (np.sum(p, axis=1) + 1e-12)


class Target:
    """A recorded take's sound, ready to compare with renders of the same notes and breath."""
    def __init__(self, events, audio, shift=None, mode="listen", weights=None, guard=True):
        self.events = events
        self.F = features(audio)
        self.ref = np.percentile(loudness(self.F), 99)
        self.breath = breath_track(events, len(self.F))
        self.shift = 0 if shift is None else shift
        self.mode = mode                              # "listen": listen.py's measures; "mel": the first, whole-frame measure
        self.weights = dict(listen.DEFAULT_WEIGHTS, **(weights or {}))
        self.guard = guard                            # a measure that ends worse than it started costs extra
        self.d0 = None; self._tp = None

    def profile(self):
        if self._tp is None or self._tp[0] != self.shift:
            self._tp = (self.shift, listen.Profile(self.F, self.events, CENTRES, self.shift))
        return self._tp[1]

    def measures(self, R):
        """listen.py's named measures for a render (its mel frames) against this take."""
        return listen.compare(self.profile(), listen.Profile(R, self.events, CENTRES))

    def set_start(self, R):
        """The starting patch's measures: every later score is a share of these."""
        self.d0 = self.measures(R); return self.d0

    def align(self, R):
        """Frames to move the target by so its loudness lines up with a render's (within half a second)."""
        a, b = loudness(self.F), loudness(R)
        a = np.maximum(a, self.ref - 50); b = np.maximum(b, b.max() - 50)
        a, b = a - a.mean(), b - b.mean(); best, arg = -1e18, 0
        for s in range(-50, 51):
            n = min(len(a), len(b)) - abs(s)
            v = float(np.dot(a[max(0, s):max(0, s) + n], b[max(0, -s):max(0, -s) + n])) / n
            if v > best: best, arg = v, s
        self.shift = arg; return arg

    def frames(self, R):
        """The target and a render cut to the same frames, the target moved by its shift."""
        s = self.shift; T = self.F
        T = T[s:] if s >= 0 else np.vstack([np.full((-s, T.shape[1]), T.min()), T])
        n = min(len(T), len(R)); return T[:n], R[:n], self.breath[:n]

    def distance(self, R, detail=False):
        if self.mode == "listen":
            d = self.measures(R); d0 = self.d0 or d
            f = listen.score(d, d0, self.weights)
            if self.guard:
                f += 0.5 * sum(listen.worse(d, d0, self.weights).values())
            if not detail: return f
            return f, dict(score=round(f, 3), **{k: round(v, 3) for k, v in d.items()},
                           **{"start_" + k: round(v, 3) for k, v in d0.items()})
        return self.mel_distance(R, detail)

    def mel_distance(self, R, detail=False):
        T, R, br = self.frames(R)
        floor = self.ref - 60
        T = np.maximum(T, floor)
        lt, lr = loudness(T), loudness(np.maximum(R, -200))
        on = lt > self.ref - 40
        if on.sum() < 10: return (99.0, {}) if detail else 99.0
        R = np.maximum(R + float(np.median(lt[on] - lr[on])), floor)       # match levels, then the same floor
        d = float(np.mean(np.abs(R[on] - T[on])))
        silent = (~on) & (loudness(R) > self.ref - 30)                       # sounding where the take is quiet
        d += 0.5 * float(np.mean(silent))
        if not detail: return d
        return d, dict(distance=round(d, 3),
                       spectrum=round(float(np.mean(np.abs(R[on].mean(0) - T[on].mean(0)))), 3),
                       breath_response=breath_response(T[on], R[on], br[on]))


def breath_track(events, n):
    """Breath (0..1) at each frame, joined by straight lines as the renderer does."""
    t = [e[0] for e in events if e[1] == "breath"]; v = [e[2] for e in events if e[1] == "breath"]
    if not t: return np.zeros(n)
    return np.interp(np.arange(n) * HOP / RATE, t, v)

def breath_response(T, R, br):
    """How brightness (semitones) and loudness (dB) change from soft to full breath, target and render."""
    if len(br) < 20 or np.ptp(br) < 0.1: return {}
    def slope(y): return float(np.polyfit(br, y, 1)[0])
    return dict(target_brightness=round(slope(brightness(T)), 2), render_brightness=round(slope(brightness(R)), 2),
                target_loudness=round(slope(loudness(T)), 2), render_loudness=round(slope(loudness(R)), 2))


# ---------------------------------------------------------------- rendering a patch

def render(events, patch):
    if "breath.curve" in patch:
        g = breath_curve(patch); events = [(e[0], e[1], max(0.0, e[2]) ** g) if e[1] == "breath" else e for e in events]
    ctl = {k: float(np.clip(v, 0, 1)) for k, v in patch.items() if not k.startswith(("vane.", "breath."))}
    extra = ["--vane", "%.3f,%.4f,%.4f" % chain_values(patch)] if any(k.startswith("vane.") for k in patch) else None
    return wc.render(events, controls=ctl, rate=RATE, extra=extra)

def _score(args):
    events, patch, tgt = args
    try:
        x = render(events, patch)
        if not np.all(np.isfinite(x)) or np.sqrt(np.mean(x ** 2)) < 1e-5: return 99.0
        return tgt.distance(features(x))
    except Exception:
        return 99.0


# ---------------------------------------------------------------- CMA-ES, written out (no extra package)

class CMA:
    """Covariance matrix adaptation (Hansen 2016, the standard settings), on [0, 1] per control."""
    def __init__(self, x0, sigma, pop, seed):
        self.n = n = len(x0); self.m = np.array(x0, float); self.s = sigma; self.lam = pop
        self.mu = pop // 2; w = np.log(self.mu + 0.5) - np.log(np.arange(1, self.mu + 1)); self.w = w / w.sum()
        self.mueff = 1 / np.sum(self.w ** 2)
        self.cc = (4 + self.mueff / n) / (n + 4 + 2 * self.mueff / n); self.cs = (self.mueff + 2) / (n + self.mueff + 5)
        self.c1 = 2 / ((n + 1.3) ** 2 + self.mueff)
        self.cmu = min(1 - self.c1, 2 * (self.mueff - 2 + 1 / self.mueff) / ((n + 2) ** 2 + self.mueff))
        self.ds = 1 + 2 * max(0, np.sqrt((self.mueff - 1) / (n + 1)) - 1) + self.cs
        self.pc = np.zeros(n); self.ps = np.zeros(n); self.C = np.eye(n); self.chiN = np.sqrt(n) * (1 - 1 / (4 * n) + 1 / (21 * n * n))
        self.rng = np.random.default_rng(seed); self.g = 0

    def ask(self):
        self.D, self.B = np.linalg.eigh(self.C); self.D = np.sqrt(np.maximum(self.D, 1e-20))
        self.z = self.rng.standard_normal((self.lam, self.n))
        self.y = self.z @ (self.B * self.D).T
        return np.clip(self.m + self.s * self.y, 0, 1)

    def tell(self, f):
        order = np.argsort(f); yw = self.w @ self.y[order[:self.mu]]
        self.m = np.clip(self.m + self.s * yw, 0, 1); self.g += 1
        Cinv = self.B @ np.diag(1 / self.D) @ self.B.T
        self.ps = (1 - self.cs) * self.ps + np.sqrt(self.cs * (2 - self.cs) * self.mueff) * Cinv @ yw
        hs = np.linalg.norm(self.ps) / np.sqrt(1 - (1 - self.cs) ** (2 * self.g)) < (1.4 + 2 / (self.n + 1)) * self.chiN
        self.pc = (1 - self.cc) * self.pc + hs * np.sqrt(self.cc * (2 - self.cc) * self.mueff) * yw
        Y = self.y[order[:self.mu]]
        self.C = ((1 - self.c1 - self.cmu) * self.C + self.c1 * (np.outer(self.pc, self.pc) + (not hs) * self.cc * (2 - self.cc) * self.C)
                  + self.cmu * (Y.T * self.w) @ Y)
        self.s *= np.exp((self.cs / self.ds) * (np.linalg.norm(self.ps) / self.chiN - 1))
        self.s = float(np.clip(self.s, 1e-3, 0.5))


# ---------------------------------------------------------------- the search

def fit(events, tgt, start, free, gens=40, pop=16, seed=1, jobs=4, hold=(), out=None, truth=None, log=print):
    """Bring the patch toward the target. Returns the history (one row per generation)."""
    patch = dict(start)
    R0 = features(render(events, patch)); tgt.align(R0); tgt.set_start(R0)
    for h in hold:
        H0 = features(render(h[0], patch)); h[1].align(H0); h[1].set_start(H0)
    es = CMA([patch[k] for k in free], 0.18, pop, seed)
    best_f, best = _score((events, patch, tgt)), dict(patch)
    steps = sorted({0, 1, 3, 6, 12, 25, gens})
    hist = []
    def note(g, f):
        row = dict(gen=g, renders=g * pop + 1, distance=round(f, 3), patch={k: round(best[k], 4) for k in free})
        if hold: row["held_out"] = [round(_score((ev, best, t)), 3) for ev, t in hold]
        if truth: row["patch_error"] = round(float(np.mean([abs(best[k] - truth[k]) for k in free])), 4)
        hist.append(row)
        if out and g in steps:
            x = render(events, best); os.makedirs(os.path.join(out, "steps"), exist_ok=True)
            wc.write_wav16(os.path.join(out, "steps", "gen%03d.wav" % g), x * 0.5 / max(1e-6, np.abs(x).max()), RATE)
        msg = ("gen %3d  score %5.3f (1 = the start)" if tgt.mode == "listen" else "gen %3d  distance %6.2f dB") % (g, f)
        if hold: msg += "   held out " + " ".join("%6.2f" % v for v in row["held_out"])
        if truth: msg += "   patch error %.3f" % row["patch_error"]
        log(msg)
        if out:
            with open(os.path.join(out, "progress.json"), "w") as fh: json.dump(hist, fh, indent=1)
    note(0, best_f)
    with Pool(jobs) as pool:
        for g in range(1, gens + 1):
            X = np.vstack([es.ask(), es.m[None, :]])          # the generation, and the search's own centre
            cands = [dict(patch, **{k: float(v) for k, v in zip(free, x)}) for x in X]
            f = np.array(pool.map(_score, [(events, c, tgt) for c in cands]))
            es.tell(f[:-1])
            i = int(np.argmin(f))
            if f[i] < best_f: best_f, best = float(f[i]), cands[i]
            note(g, best_f)
    return hist, best


# ---------------------------------------------------------------- outputs

def svg_curve(hist, path, title, unit="dB"):
    W, H, L, B = 640, 300, 56, 40
    series = [("this take", [r["distance"] for r in hist], "#2a6fdb")]
    if hist and "held_out" in hist[0]:
        for j in range(len(hist[0]["held_out"])):
            series.append(("held-out take %d" % (j + 1), [r["held_out"][j] for r in hist], "#d9822b"))
    ys = [v for _, s, _ in series for v in s if v < 90]
    lo, hi = min(ys) * 0.95, max(ys) * 1.05; n = max(1, len(hist) - 1)
    X = lambda i: L + (W - L - 16) * i / n; Y = lambda v: 16 + (H - B - 16) * (hi - min(v, hi)) / (hi - lo)
    out = ['<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 %d %d" font-family="sans-serif" font-size="12">' % (W, H),
           '<text x="%d" y="12">%s</text>' % (L, title)]
    for k in range(5):
        v = lo + (hi - lo) * k / 4
        out.append('<line x1="%d" x2="%d" y1="%.1f" y2="%.1f" stroke="#ccc"/><text x="4" y="%.1f">%.2f %s</text>' % (L, W - 16, Y(v), Y(v), Y(v) + 4, v, unit))
    for name, s, col in series:
        pts = " ".join("%.1f,%.1f" % (X(i), Y(v)) for i, v in enumerate(s))
        out.append('<polyline fill="none" stroke="%s" stroke-width="2" points="%s"/>' % (col, pts))
    for j, (name, _, col) in enumerate(series):
        out.append('<rect x="%d" y="%d" width="10" height="10" fill="%s"/><text x="%d" y="%d">%s</text>' % (W - 170, 24 + 16 * j, col, W - 155, 33 + 16 * j, name))
    out.append('<text x="%d" y="%d">generation (16 renders each)</text></svg>' % (W // 2 - 60, H - 8))
    with open(path, "w") as f: f.write("\n".join(out))

def write_preset(path, name, patch):
    """A Vane preset: WindCore as the source, the fitted Wind controls, Vane's filter with the fitted cutoff,
    resonance and Breath to Cutoff (mod slot 4, exponential, as Vane's factory routing has it). The other
    routes that would move the filter or the level (slide, expression, pressure, velocity, breath to
    resonance) are set to 0, since the take's sound was matched without them. Mono, breath on CC2."""
    cut, res, amt = chain_values(patch)
    wind = {"wind" + k[0].upper() + k[1:]: round(float(v), 5) for k, v in patch.items() if not k.startswith(("vane.", "breath."))}
    params = {"waveguideOn": 1.0, "waveguideModel": 1.0, "filterMode": 0.0, "filterCutoff": round(cut, 2), "filterRes": round(res, 4),
              "oscNoiseMix": 0.0, "oscFoldAmt": 0.0, "roomMix": 0.0, "monoMode": 1.0, "macroBreathCC": 2.0, "macroExprSrc": 0.0,
              "modSlot4_src": 1.0, "modSlot4_dst": 1.0, "modSlot4_curve": 1.0, "modSlot4_en": 1.0, "modSlot4_amt": round(amt, 4),
              **{"modSlot%d_amt" % n: 0.0 for n in (1, 2, 3, 5, 6, 7, 8, 9)}, **wind}
    body = "\n".join('  <PARAM id="%s" value="%s"/>' % kv for kv in sorted(params.items()))
    with open(path, "w", encoding="utf-8") as f:
        f.write('<?xml version="1.0" encoding="UTF-8"?>\n\n<Vane presetName="%s" routingV="2">\n%s\n</Vane>\n' % (name, body))


def spectrograms(out, audio, events, start, best):
    """The take, the start and the fitted patch as three spectrograms in one picture (needs matplotlib)."""
    try:
        import matplotlib; matplotlib.use("Agg"); import matplotlib.pyplot as plt
    except ImportError:
        return
    rows = [("the take", features(read_audio(audio))), ("start", features(render(events, start))), ("fitted", features(render(events, best)))]
    fig, ax = plt.subplots(3, 1, figsize=(11, 6.6), sharex=True)
    for a, (title, F) in zip(ax, rows):
        F = F - np.percentile(F, 99.5)
        a.imshow(np.maximum(F.T, -70), origin="lower", aspect="auto", cmap="magma", extent=[0, len(F) * HOP / RATE, 0, NMEL])
        a.set_title(title, fontsize=9, loc="left"); a.set_yticks([])
    ax[-1].set_xlabel("seconds"); plt.tight_layout(); plt.savefig(os.path.join(out, "spectrograms.png"), dpi=80); plt.close(fig)


def main(argv):
    pos = [a for a in argv if "=" not in a]; kv = dict(a.split("=", 1) for a in argv if "=" in a)
    if len(pos) < 2: sys.exit(__doc__)
    mid, audio = pos[:2]; name = kv.get("name") or os.path.splitext(os.path.basename(mid))[0]
    if name == "take": name = os.path.basename(os.path.dirname(os.path.abspath(mid)))      # a take folder's take.mid
    out = kv.get("out", os.path.join(wc.ROOT, "build", "match", name)); os.makedirs(out, exist_ok=True)
    wc.build()
    start = default_patch(kv.get("chain", "vane") == "vane")
    if "start" in kv: start.update(json.load(open(kv["start"])))
    free = kv["free"].split(",") if "free" in kv else [k for k in start if k not in LIFE]
    events = wc.midi_events(mid)
    mode = kv.get("measure", "listen")
    weights = {k[2:]: float(v) for k, v in kv.items() if k.startswith("w.")}
    guard = kv.get("guard", "1") != "0"
    tgt = Target(events, read_audio(audio), mode=mode, weights=weights, guard=guard)
    hold = []
    for pair in filter(None, kv.get("hold", "").split(",")):
        m, a = pair.split(":"); ev = wc.midi_events(m); hold.append((ev, Target(ev, read_audio(a), mode=mode, weights=weights, guard=guard)))
    t0 = time.time()
    hist, best = fit(events, tgt, start, free, int(kv.get("gens", 40)), int(kv.get("pop", 16)), int(kv.get("seed", 1)),
                     int(kv.get("jobs", os.cpu_count() or 4)), hold, out)
    _, before = tgt.distance(features(render(events, start)), detail=True)
    _, after = tgt.distance(features(render(events, best)), detail=True)
    json.dump({k: round(v, 4) for k, v in best.items()}, open(os.path.join(out, "fitted.controls.json"), "w"), indent=1)
    write_preset(os.path.join(out, name + " fitted.vanepreset"), name + " fitted", best)
    svg_curve(hist, os.path.join(out, "curve.svg"), "Score against the recorded take, by generation",
              "" if mode == "listen" else "dB")
    spectrograms(out, audio, events, start, best)
    with open(os.path.join(out, "report.md"), "w") as f:
        f.write("# %s: WindCore moved toward the recording\n\n" % name)
        f.write("%d generations, %d renders, %.0f s. Measure: %s.\n\n" % (len(hist) - 1, hist[-1]["renders"], time.time() - t0, mode))
        if mode == "listen":
            w = tgt.weights
            f.write("| measure (listen.py) | weight | start | fitted | fitted / start |\n|---|---|---|---|---|\n")
            worse = []
            for k in listen.MEASURES + ("silent",):
                a, b = before.get(k), after.get(k)
                r = (b / a) if a else float("nan")
                if k in listen.worse(after, before, w): worse.append(k)
                f.write("| %s | %s | %.3f | %.3f | %.2f |\n" % (k, w.get(k, "-"), a, b, r))
            f.write("\nScore %.3f at the start, %.3f fitted (lower is closer).\n" % (before["score"], after["score"]))
            f.write("Measures that ended worse than they started: %s.\n\n" % (", ".join(worse) if worse else "none"))
        else:
            f.write("| | start | fitted |\n|---|---|---|\n")
            for k in ("distance", "spectrum"): f.write("| %s (dB) | %s | %s |\n" % (k, before.get(k), after.get(k)))
        if hold: f.write("| held-out takes | %s | %s |\n" % (hist[0]["held_out"], hist[-1]["held_out"]))
        if "breath.curve" in best:
            f.write("\nBreath curve to set upstream (Flue or the Breath Router): breath to the power %.2f "
                    "(1 is straight, under 1 lifts soft breath).\n" % breath_curve(best))
        cut, res, amt = chain_values(best)
        f.write("Vane's filter: cutoff %.0f Hz, resonance %.2f, Breath to Cutoff %.2f.\n" % (cut, res, amt))
        f.write("\n## Controls that moved most\n\n| control | start | fitted |\n|---|---|---|\n")
        for k in sorted(free, key=lambda k: -abs(best[k] - start[k]))[:10]:
            f.write("| %s | %.2f | %.2f |\n" % (k, start[k], best[k]))
    print("wrote", out)


if __name__ == "__main__":
    main(sys.argv[1:])
