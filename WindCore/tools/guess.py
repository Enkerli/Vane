import warnings; warnings.filterwarnings("ignore")
"""Guess a WindCore patch from a recording in one step, then let the search refine it.

   usage:
     guess.py train [out=build/guess] [n=8000] [epochs=80] [jobs=4] [seed=1]
         Makes its own lessons (random patches, each playing a bench phrase moved and reshaped at random),
         trains a small network to go from the sound back to the patch, and checks it on a phrase and
         patches it never saw. Writes model.pt, lessons.npz, report.md.

     guess.py <take.mid> <take audio> [model=build/guess/model.pt] [refine=20] [pop=16] [out=build/guess/<name>]
         Guesses a patch for a take two ways (the network alone, one render; and a checked shortlist: the network's
         guess and the 24 lessons that sounded nearest, each rendered with the take's notes and the closest kept,
         about 27 renders), then (refine > 0) runs match.py's search for that many generations from the shortlist's
         pick and, for comparison, from the default. Writes report.md, .wav and .controls.json for each, and presets.

Why it exists. match.py searches from WindCore's default for every take (1,600 renders for the Dio Smoothie
take) and keeps nothing it learned for the next one. Published work on synthesizer sound matching points to a
better order: train a network on pairs the synthesizer makes for itself (a patch and its sound, as many as
needed), let it guess in one step, then refine with a search or a spectral loss (Yee-King, Fedden and
d'Inverno 2018: networks trained on self-rendered presets matched a DX7 about as well as a day-long search,
in near real time; Masuda and Saito 2021, 2023: a parameter loss on synthetic pairs first, a spectral loss
on real sounds after; Esling et al. 2020, FlowSynth: a learned map between sounds and parameters, also driven
by voice). This is that order, small enough for a laptop: a two-layer network over sound_profile.py's numbers.

What the network sees. The take's sound profile (sound_profile.py) and, beside it, the profile of WindCore's
default patch playing the same notes and breath. The second one tells it what the phrase alone does to the
numbers (register, breath range, note lengths), so what is left is the patch. Lessons are augmented the
same way: every lesson's phrase is a bench phrase transposed and with its breath rescaled at random.

What it does not do. It never hears a take during training: every lesson is WindCore's own sound, made here.
Nothing leaves the machine.
"""
import sys, os, json, glob, time
import numpy as np
from multiprocessing import Pool

HERE = os.path.dirname(os.path.abspath(__file__)); sys.path.insert(0, HERE)
import wc, match, listen, sound_profile as sp

BENCH = os.path.join(wc.ROOT, "bench", "playing")
HELD_OUT_PHRASE = "D-high-leaps"           # never used for lessons; the check plays it


# ---------------------------------------------------------------- phrases and patches

def bench_phrases(include_held=False):
    fs = sorted(glob.glob(os.path.join(BENCH, "*.mid")))
    return [f for f in fs if include_held or HELD_OUT_PHRASE not in f]

def vary(events, rng):
    """The same phrase, moved by up to a fifth either way, its breath scaled 0.6 to 1.25 (capped at 1)."""
    t = int(rng.integers(-7, 8)); g = float(rng.uniform(0.6, 1.25))
    out = []
    for e in events:
        if e[1] in ("on", "off"): out.append((e[0], e[1], e[2] + t))
        elif e[1] == "breath": out.append((e[0], e[1], min(1.0, e[2] * g)))
        else: out.append(e)
    return out

def free_controls():
    return [k for k in match.default_patch() if k not in match.LIFE]

def random_patch(rng, free):
    """Uniform over every free control, as the published self-rendered datasets do."""
    return dict(match.default_patch(), **{k: float(rng.uniform()) for k in free})


# ---------------------------------------------------------------- one lesson: (target profile, phrase reference) -> patch

def lesson(args):
    path, seed = args
    rng = np.random.default_rng(seed); free = free_controls()
    ev = vary(wc.midi_events(path), rng)
    p = random_patch(rng, free)
    try:
        x = match.render(ev, p); r = match.render(ev, match.default_patch())
        if np.sqrt(np.mean(x ** 2)) < 1e-5: return None
        a, b = sp.of_audio(x, ev), sp.of_audio(r, ev)
        if a[-1] < 0.3: return None                   # the patch hardly speaks on this phrase: nothing to learn
        return np.concatenate([a, b]), np.array([p[k] for k in free])
    except Exception:
        return None

def make_lessons(n, jobs, seed, phrases):
    args = [(phrases[i % len(phrases)], seed * 100003 + i) for i in range(n)]
    with Pool(jobs) as pool:
        rows = [r for r in pool.imap_unordered(lesson, args, chunksize=16) if r is not None]
    X = np.array([r[0] for r in rows]); Y = np.array([r[1] for r in rows])
    return X, Y


# ---------------------------------------------------------------- the network

def build_net(d_in, d_out):
    import torch.nn as nn
    return nn.Sequential(nn.Linear(d_in, 256), nn.GELU(), nn.Dropout(0.1),
                         nn.Linear(256, 256), nn.GELU(), nn.Dropout(0.1),
                         nn.Linear(256, d_out), nn.Sigmoid())

class Guesser:
    """A few small networks trained from different seeds; the guess is their average, pulled toward the middle
    for controls the sound did not reveal (heard: 0 = not at all, 1 = fully, per control)."""
    def __init__(self, mu, sd, nets, free, middle=None, heard=None):
        self.mu, self.sd, self.nets, self.free = mu, sd, nets, free
        self.middle = np.full(len(free), 0.5) if middle is None else middle
        self.heard = np.ones(len(free)) if heard is None else heard

    def predict(self, X, raw=False):
        import torch
        Z = torch.tensor((np.atleast_2d(X) - self.mu) / self.sd, dtype=torch.float32)
        with torch.no_grad():
            P = np.mean([n.eval()(Z).numpy() for n in self.nets], axis=0)
        return P if raw else self.middle + self.heard * (P - self.middle)

    def save(self, path):
        import torch
        torch.save(dict(mu=self.mu, sd=self.sd, free=self.free, d_in=len(self.mu), d_out=len(self.free),
                        middle=self.middle, heard=self.heard, nets=[n.state_dict() for n in self.nets]), path)

    @staticmethod
    def load(path):
        import torch
        s = torch.load(path, weights_only=False)
        nets = []
        for sd in s["nets"]:
            n = build_net(s["d_in"], s["d_out"]); n.load_state_dict(sd); nets.append(n)
        return Guesser(s["mu"], s["sd"], nets, s["free"], s.get("middle"), s.get("heard"))

def train(X, Y, free, epochs=80, members=6, seed=1, log=print):
    """Each network trains on 90% of the lessons and keeps the epoch that did best on the other 10%.
    Then, control by control, the guess is pulled toward the lessons' average as far as that control could not
    be heard on lessons held back (its R squared there): a control the sound doesn't reveal stays near the middle
    of its range instead of being guessed at random. Several controls can't be told apart from a phrase; the
    published sound-matching work says the same ("several answers can fit")."""
    import torch, copy
    torch.set_num_threads(max(1, os.cpu_count() or 1))
    mu, sd = X.mean(0), X.std(0) + 1e-3
    Z = torch.tensor((X - mu) / sd, dtype=torch.float32); T = torch.tensor(Y, dtype=torch.float32)
    rng = np.random.default_rng(seed); nets, r2s = [], []
    for m in range(members):
        torch.manual_seed(seed * 17 + m)
        idx = rng.permutation(len(Z)); va, tr = idx[:len(Z) // 10], idx[len(Z) // 10:]
        net = build_net(X.shape[1], Y.shape[1]); opt = torch.optim.AdamW(net.parameters(), 1e-3, weight_decay=1e-3)
        best, best_state = 1e9, None
        for ep in range(epochs):
            net.train(); perm = tr[torch.randperm(len(tr)).numpy()]
            for i in range(0, len(perm), 128):
                b = perm[i:i + 128]
                loss = ((net(Z[b]) - T[b]) ** 2).mean()
                opt.zero_grad(); loss.backward(); opt.step()
            net.eval()
            with torch.no_grad(): v = float(((net(Z[va]) - T[va]) ** 2).mean())
            if v < best: best, best_state = v, copy.deepcopy(net.state_dict())
        net.load_state_dict(best_state); nets.append(net)
        with torch.no_grad(): P = net(Z[va]).numpy()
        r2s.append(1 - ((P - Y[va]) ** 2).mean(0) / (Y[va].var(0) + 1e-9))
        log("  network %d of %d trained (held-back error %.4f)" % (m + 1, members, best))
    heard = np.clip(np.mean(r2s, axis=0), 0, 1)
    return Guesser(mu, sd, nets, free, Y.mean(0), heard)


# ---------------------------------------------------------------- guessing for a take

def profiles(events, audio):
    """The take's sound profile and the default patch's on the same notes and breath, side by side."""
    ref = sp.of_audio(match.render(events, match.default_patch()), events)
    return np.concatenate([sp.profile_vector(match.features(audio), events), ref])

def as_patch(g, y):
    return dict(match.default_patch(), **{k: float(v) for k, v in zip(g.free, y)})

def guess_patch(g, events, audio):
    """The network's patch for a recorded sound played with these notes and breath (one render: the reference)."""
    return as_patch(g, g.predict(profiles(events, audio))[0])

def checked_guess(g, events, audio, lessons=None, k=24, jobs=4):
    """The network's guess, its unshrunk version and the k lessons whose sound was nearest, each rendered with
    the take's own notes and breath and measured against the take; the best by guarded() wins (shape leads,
    and no other measure may end clearly worse than the default's).
    About k + 4 renders, against the hundreds a search from the default spends. Returns (patch, how many checked)."""
    v = profiles(events, audio)
    cands = [as_patch(g, g.predict(v)[0]), as_patch(g, g.predict(v, raw=True)[0])]
    if lessons is not None:
        X, Y = lessons
        d = np.sqrt(np.mean(((X - v) / g.sd) ** 2, axis=1))
        cands += [as_patch(g, Y[i]) for i in np.argsort(d)[:k]]
    with Pool(jobs) as pool:
        ms = pool.map(_measures, [(events, audio, c) for c in cands + [match.default_patch()]])
    d0 = ms[-1]
    scores = [guarded(m, d0) for m in ms[:-1]]
    return cands[int(np.argmin(scores))], len(cands) + 1

def guarded(m, d0, tolerance=0.25):
    """Shape leads (as a share of the default's); every other measure that ends worse than the default's by more
    than a quarter of its smallest audible step (listen.FLOORS) costs, so a pick can't buy a closer spectrum with
    a wrong attack or a brightness that moves the wrong way with breath."""
    if m is None: return 99.0
    s = m["shape"] / max(d0["shape"], listen.FLOORS["shape"])
    s += 0.5 * sum(max(0.0, (m[k] - d0[k]) / listen.FLOORS[k] - tolerance) for k in listen.MEASURES if k != "shape")
    return s + 4.0 * m["silent"]

def _measures(args):
    ev, audio, p = args
    try: return measures(ev, audio, p)
    except Exception: return None

def measures(events, audio, patch):
    """listen.py's named measures, raw (not as a share of a start), between a recorded sound and a patch."""
    t = match.Target(events, audio)
    R = match.features(match.render(events, patch)); t.align(R)
    return t.measures(R)

def load_lessons(path):
    if not os.path.exists(path): return None
    z = np.load(path); return z["X"], z["Y"]


# ---------------------------------------------------------------- the check on unseen phrase and patches

def check(g, lessons=None, n_patches=40, seed=99, jobs=4, log=print):
    """Random patches the network never saw, playing the held-out phrase. How close does each guess sound,
    against the default patch and against the middle of every range? Raw listen.py measures; patch error as
    the mean |guess - truth| per control."""
    rng = np.random.default_rng(seed); free = g.free
    path = [f for f in bench_phrases(True) if HELD_OUT_PHRASE in f][0]
    ev = wc.midi_events(path)
    rows = []
    for i in range(n_patches):
        p = random_patch(rng, free); x = match.render(ev, p)
        if sp.of_audio(x, ev)[-1] < 0.3: continue
        cands = dict(default=match.default_patch(), middle=as_patch(g, g.middle), guess=guess_patch(g, ev, x))
        if lessons is not None: cands["checked"] = checked_guess(g, ev, x, lessons, jobs=jobs)[0]
        row = {}
        for name, q in cands.items():
            m = measures(ev, x, q)
            row[name + "_err"] = float(np.mean([abs(q[k] - p[k]) for k in free]))
            for k in listen.MEASURES: row[name + "_" + k] = m[k]
        rows.append(row)
    agg = {k: float(np.mean([r[k] for r in rows])) for k in rows[0]}
    agg["n"] = len(rows)
    for name in ("guess", "checked"):
        if name + "_shape" in rows[0]:
            agg[name + "_closer"] = float(np.mean([r[name + "_shape"] < r["default_shape"] for r in rows]))
    log("check on %d unseen patches, phrase %s: shape %s" % (agg["n"], HELD_OUT_PHRASE, ", ".join(
        "%s %.2f dB" % (n, agg[n + "_shape"]) for n in ("default", "middle", "guess", "checked") if n + "_shape" in agg)))
    return agg


# ---------------------------------------------------------------- commands

def cmd_train(kv):
    out = kv.get("out", os.path.join(wc.ROOT, "build", "guess")); os.makedirs(out, exist_ok=True)
    wc.build()
    n, jobs, seed = int(kv.get("n", 8000)), int(kv.get("jobs", os.cpu_count() or 4)), int(kv.get("seed", 1))
    t0 = time.time(); free = free_controls()
    cache = os.path.join(out, "lessons.npz")
    if os.path.exists(cache) and kv.get("fresh") != "1":
        z = np.load(cache); X, Y = z["X"], z["Y"]
    else:
        X, Y = make_lessons(n, jobs, seed, bench_phrases())
        np.savez_compressed(cache, X=X, Y=Y)
    print("%d lessons in %.0f s" % (len(X), time.time() - t0))
    # how the guess improves with more lessons: the "learning from training" curve
    sizes = [s for s in (250, 1000, 4000, len(X)) if s <= len(X)]
    curve = []; epochs = int(kv.get("epochs", 80))
    for s in sizes:
        g = train(X[:s], Y[:s], free, epochs, members=6, seed=seed, log=lambda *_: None)
        c = check(g, (X[:s], Y[:s]), n_patches=int(kv.get("check", 40)), jobs=jobs)
        curve.append(dict(lessons=s, **{k: round(v, 3) for k, v in c.items()}))
    g.save(os.path.join(out, "model.pt"))
    json.dump(curve, open(os.path.join(out, "curve.json"), "w"), indent=1)
    with open(os.path.join(out, "report.md"), "w") as f:
        f.write("# Guessing a patch from its sound: training\n\n")
        f.write("%d lessons (random patches on bench phrases, moved and reshaped), %d controls, %d numbers per sound. "
                "Checked on %d patches it never saw, playing %s, a phrase it never saw. Shape: listen.py's spectrum shape in "
                "held notes (dB, lower is closer).\n\n" % (len(X), len(free), X.shape[1] // 2, curve[-1]["n"], HELD_OUT_PHRASE))
        f.write("| lessons | default | middle of every range | network guess (1 render) | checked shortlist (28 renders) | "
                "shortlist closer than default |\n|---|---|---|---|---|---|\n")
        for r in curve:
            f.write("| %d | %.2f | %.2f | %.2f | %.2f | %.0f%% |\n" % (r["lessons"], r["default_shape"], r["middle_shape"],
                    r["guess_shape"], r["checked_shape"], 100 * r["checked_closer"]))
        last = curve[-1]
        f.write("\nWith every lesson, other measures (default, network guess, checked shortlist): " + "; ".join(
            "%s %.2f, %.2f, %.2f" % (k, last["default_" + k], last["guess_" + k], last["checked_" + k])
            for k in listen.MEASURES if k != "shape") + ".\n\n")
        f.write("Patch error (mean distance from the hidden controls, 0..1): default %.3f, middle %.3f, guess %.3f, shortlist %.3f. "
                "Several controls can't be told apart from a phrase, so a patch can sound close while its controls differ.\n\n"
                % (last["default_err"], last["middle_err"], last["guess_err"], last["checked_err"]))
        f.write("How well each control is heard (R squared on lessons held back; 0 = not at all, then pulled to the middle):\n\n")
        f.write(", ".join("%s %.2f" % (k, h) for k, h in sorted(zip(free, g.heard), key=lambda t: -t[1])) + "\n")
    print("wrote", out, "in %.0f s" % (time.time() - t0))

def cmd_take(pos, kv):
    mid, audio_path = pos[:2]
    name = kv.get("name") or os.path.basename(os.path.dirname(os.path.abspath(mid)))
    model = kv.get("model", os.path.join(wc.ROOT, "build", "guess", "model.pt"))
    out = kv.get("out", os.path.join(wc.ROOT, "build", "guess", name)); os.makedirs(out, exist_ok=True)
    wc.build()
    g = Guesser.load(model); lessons = load_lessons(os.path.join(os.path.dirname(model), "lessons.npz"))
    jobs = int(kv.get("jobs", os.cpu_count() or 4)); refine = int(kv.get("refine", 20)); pop = int(kv.get("pop", 16))
    ev = wc.midi_events(mid); audio = match.read_audio(audio_path)
    d = match.default_patch(); q = guess_patch(g, ev, audio)
    c, n_checked = checked_guess(g, ev, audio, lessons, jobs=jobs)
    rows = [("default", "default", d, 0), ("network guess", "guess", q, 2), ("checked shortlist", "shortlist", c, n_checked + 1)]
    if refine > 0:
        for label, slug, start, cost in (("default, then %d generations" % refine, "default-refined", d, 0),
                                         ("shortlist, then %d generations" % refine, "shortlist-refined", c, n_checked + 1)):
            _, best = match.fit(ev, match.Target(ev, audio), start, g.free, refine, pop, 1, jobs, (), None, log=lambda *_: None)
            rows.append((label, slug, best, cost + refine * (pop + 1) + 1))
    x = audio / max(1e-6, np.abs(audio).max()) * 0.5
    wc.write_wav16(os.path.join(out, "take.wav"), x, match.RATE)
    with open(os.path.join(out, "report.md"), "w") as f:
        f.write("# %s: a guessed patch, and the search from it\n\n" % name)
        f.write("listen.py's measures against the recording, raw (lower is closer). Renders counts what each row cost.\n\n")
        f.write("| patch | renders | " + " | ".join(listen.MEASURES) + " | silent |\n|---|---|" + "---|" * (len(listen.MEASURES) + 1) + "\n")
        for label, slug, p, cost in rows:
            m = measures(ev, audio, p)
            f.write("| %s | %d | " % (label, cost) + " | ".join("%.2f" % m[k] for k in listen.MEASURES) + " | %.2f |\n" % m["silent"])
            r = match.render(ev, p); wc.write_wav16(os.path.join(out, slug + ".wav"), r * 0.5 / max(1e-6, np.abs(r).max()), match.RATE)
            json.dump({k: round(v, 4) for k, v in p.items()}, open(os.path.join(out, slug + ".controls.json"), "w"), indent=1)
            if slug != "default":
                match.write_preset(os.path.join(out, "%s %s.vanepreset" % (name, slug)), "%s %s" % (name, slug), p)
        f.write("\nControls the shortlist moved most from the default:\n\n| control | default | shortlist |\n|---|---|---|\n")
        for k in sorted(g.free, key=lambda k: -abs(c[k] - d[k]))[:10]:
            f.write("| %s | %.2f | %.2f |\n" % (k, d[k], c[k]))
    print(open(os.path.join(out, "report.md")).read()); print("wrote", out)

def main(argv):
    pos = [a for a in argv if "=" not in a]; kv = dict(a.split("=", 1) for a in argv if "=" in a)
    if pos[:1] == ["train"]: return cmd_train(kv)
    if len(pos) >= 2: return cmd_take(pos, kv)
    sys.exit(__doc__)

if __name__ == "__main__":
    main(sys.argv[1:])
