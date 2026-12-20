import warnings; warnings.filterwarnings("ignore")
"""Guess a WindCore patch from a recording in one step, then let the search refine it.

   usage:
     guess.py train [out=build/guess] [n=8000] [epochs=80] [jobs=4] [seed=1]
         Makes its own lessons (random patches, each playing a bench phrase moved and reshaped at random),
         trains a small network to go from the sound back to the patch, and checks it on a phrase and
         patches it never saw. Writes model.pt, lessons.npz, report.md.

     guess.py <take.mid> <take audio> [model=build/guess/model.pt] [refine=20] [pop=16] [out=build/guess/<name>]
         Guesses a patch for a take, renders it, and (refine > 0) runs match.py's search from the guess.
         Writes guess.controls.json, refined.controls.json, presets, report.md and audio.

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
    """A few small networks trained from different seeds; the guess is their average."""
    def __init__(self, mu, sd, nets, free):
        self.mu, self.sd, self.nets, self.free = mu, sd, nets, free

    def predict(self, X):
        import torch
        Z = torch.tensor((np.atleast_2d(X) - self.mu) / self.sd, dtype=torch.float32)
        with torch.no_grad():
            return np.mean([n.eval()(Z).numpy() for n in self.nets], axis=0)

    def save(self, path):
        import torch
        torch.save(dict(mu=self.mu, sd=self.sd, free=self.free, d_in=len(self.mu), d_out=len(self.free),
                        nets=[n.state_dict() for n in self.nets]), path)

    @staticmethod
    def load(path):
        import torch
        s = torch.load(path, weights_only=False)
        nets = []
        for sd in s["nets"]:
            n = build_net(s["d_in"], s["d_out"]); n.load_state_dict(sd); nets.append(n)
        return Guesser(s["mu"], s["sd"], nets, s["free"])

def train(X, Y, free, epochs=80, members=4, seed=1, log=print):
    import torch
    torch.set_num_threads(max(1, os.cpu_count() or 1))
    mu, sd = X.mean(0), X.std(0) + 1e-3
    Z = torch.tensor((X - mu) / sd, dtype=torch.float32); T = torch.tensor(Y, dtype=torch.float32)
    nets = []
    for m in range(members):
        torch.manual_seed(seed * 17 + m)
        net = build_net(X.shape[1], Y.shape[1]); opt = torch.optim.AdamW(net.parameters(), 2e-3, weight_decay=1e-4)
        sched = torch.optim.lr_scheduler.CosineAnnealingLR(opt, epochs)
        for ep in range(epochs):
            net.train(); perm = torch.randperm(len(Z))
            for i in range(0, len(Z), 128):
                b = perm[i:i + 128]
                loss = ((net(Z[b]) - T[b]) ** 2).mean()
                opt.zero_grad(); loss.backward(); opt.step()
            sched.step()
        nets.append(net)
        log("  network %d of %d trained" % (m + 1, members))
    return Guesser(mu, sd, nets, free)


# ---------------------------------------------------------------- guessing for a take

def guess_patch(g, events, audio):
    """The network's patch for a recorded sound played with these notes and breath."""
    ref = sp.of_audio(match.render(events, match.default_patch()), events)
    tgt = sp.profile_vector(match.features(audio), events)
    y = g.predict(np.concatenate([tgt, ref]))[0]
    return dict(match.default_patch(), **{k: float(v) for k, v in zip(g.free, y)})

def measures(events, audio, patch):
    """listen.py's named measures, raw (not as a share of a start), between a recorded sound and a patch."""
    t = match.Target(events, audio)
    R = match.features(match.render(events, patch)); t.align(R)
    return t.measures(R)


# ---------------------------------------------------------------- the check on unseen phrase and patches

def check(g, n_patches=40, seed=99, log=print):
    """Random patches the network never saw, playing the held-out phrase: how close does the guess sound,
    against the default patch? Raw listen.py measures; patch error as the mean |guess - truth| per control."""
    rng = np.random.default_rng(seed); free = g.free
    path = [f for f in bench_phrases(True) if HELD_OUT_PHRASE in f][0]
    ev = wc.midi_events(path); d = match.default_patch()
    rows = []
    for i in range(n_patches):
        p = random_patch(rng, free); x = match.render(ev, p)
        if sp.of_audio(x, ev)[-1] < 0.3: continue
        q = guess_patch(g, ev, x)
        md, mq = measures(ev, x, d), measures(ev, x, q)
        rows.append(dict(err_default=float(np.mean([abs(d[k] - p[k]) for k in free])),
                         err_guess=float(np.mean([abs(q[k] - p[k]) for k in free])),
                         **{"default_" + k: md[k] for k in listen.MEASURES}, **{"guess_" + k: mq[k] for k in listen.MEASURES}))
    agg = {k: float(np.mean([r[k] for r in rows])) for k in rows[0]}
    agg["n"] = len(rows)
    agg["guess_closer_shape"] = float(np.mean([r["guess_shape"] < r["default_shape"] for r in rows]))
    log("check on %d unseen patches, phrase %s: shape %.2f dB (default) -> %.2f dB (guess); patch error %.3f -> %.3f"
        % (agg["n"], HELD_OUT_PHRASE, agg["default_shape"], agg["guess_shape"], agg["err_default"], agg["err_guess"]))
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
    # how the error falls with more lessons: the "learning from training" curve
    sizes = [s for s in (250, 1000, 2000, 4000, len(X)) if s <= len(X)]
    curve = []
    for s in sizes:
        g = train(X[:s], Y[:s], free, int(kv.get("epochs", 80)), members=2 if s < len(X) else 4, seed=seed, log=lambda *_: None)
        c = check(g, n_patches=int(kv.get("check", 40)))
        curve.append(dict(lessons=s, **{k: round(v, 3) for k, v in c.items()}))
    g.save(os.path.join(out, "model.pt"))
    json.dump(curve, open(os.path.join(out, "curve.json"), "w"), indent=1)
    with open(os.path.join(out, "report.md"), "w") as f:
        f.write("# Guessing a patch from its sound: training\n\n")
        f.write("%d lessons (random patches on bench phrases, moved and reshaped), %d controls, %d numbers per sound. "
                "Checked on %d patches it never saw, playing %s, a phrase it never saw.\n\n"
                % (len(X), len(free), X.shape[1] // 2, curve[-1]["n"], HELD_OUT_PHRASE))
        f.write("| lessons | shape, default (dB) | shape, guess (dB) | guess closer | patch error, default | patch error, guess |\n|---|---|---|---|---|---|\n")
        for r in curve:
            f.write("| %d | %.2f | %.2f | %.0f%% | %.3f | %.3f |\n" % (r["lessons"], r["default_shape"], r["guess_shape"],
                    100 * r["guess_closer_shape"], r["err_default"], r["err_guess"]))
        last = curve[-1]
        f.write("\nOther measures with the most lessons (default -> guess): " + ", ".join(
            "%s %.2f -> %.2f" % (k, last["default_" + k], last["guess_" + k]) for k in listen.MEASURES if k != "shape") + ".\n")
    print("wrote", out, "in %.0f s" % (time.time() - t0))

def cmd_take(pos, kv):
    mid, audio_path = pos[:2]
    name = kv.get("name") or os.path.basename(os.path.dirname(os.path.abspath(mid)))
    out = kv.get("out", os.path.join(wc.ROOT, "build", "guess", name)); os.makedirs(out, exist_ok=True)
    wc.build()
    g = Guesser.load(kv.get("model", os.path.join(wc.ROOT, "build", "guess", "model.pt")))
    ev = wc.midi_events(mid); audio = match.read_audio(audio_path)
    d = match.default_patch(); q = guess_patch(g, ev, audio)
    rows = [("default", d), ("guess", q)]
    refine = int(kv.get("refine", 20)); pop = int(kv.get("pop", 16)); jobs = int(kv.get("jobs", os.cpu_count() or 4))
    if refine > 0:
        for label, start in (("default + %d generations" % refine, d), ("guess + %d generations" % refine, q)):
            tgt = match.Target(ev, audio)
            _, best = match.fit(ev, tgt, start, g.free, refine, pop, 1, jobs, (), None, log=lambda *_: None)
            rows.append((label, best))
    with open(os.path.join(out, "report.md"), "w") as f:
        f.write("# %s: a guessed patch, and the search from it\n\n" % name)
        f.write("Raw listen.py measures against the recording (lower is closer). Renders cost: the guess is 1 render; "
                "each generation is %d.\n\n" % (pop + 1))
        f.write("| patch | " + " | ".join(listen.MEASURES) + " | silent |\n|---|" + "---|" * (len(listen.MEASURES) + 1) + "\n")
        for label, p in rows:
            m = measures(ev, audio, p)
            f.write("| %s | " % label + " | ".join("%.2f" % m[k] for k in listen.MEASURES) + " | %.2f |\n" % m["silent"])
            slug = label.split(" ")[0] + ("-refined" if "generations" in label else "")
            x = match.render(ev, p); wc.write_wav16(os.path.join(out, slug + ".wav"), x * 0.5 / max(1e-6, np.abs(x).max()), match.RATE)
            json.dump({k: round(v, 4) for k, v in p.items()}, open(os.path.join(out, slug + ".controls.json"), "w"), indent=1)
        f.write("\nControls the guess moved most from the default:\n\n| control | default | guess |\n|---|---|---|\n")
        for k in sorted(g.free, key=lambda k: -abs(q[k] - d[k]))[:10]:
            f.write("| %s | %.2f | %.2f |\n" % (k, d[k], q[k]))
    match.write_preset(os.path.join(out, name + " guess.vanepreset"), name + " guess", q)
    if refine > 0:
        match.write_preset(os.path.join(out, name + " guess refined.vanepreset"), name + " guess refined", rows[-1][1])
    print(open(os.path.join(out, "report.md")).read()); print("wrote", out)

def main(argv):
    pos = [a for a in argv if "=" not in a]; kv = dict(a.split("=", 1) for a in argv if "=" in a)
    if pos[:1] == ["train"]: return cmd_train(kv)
    if len(pos) >= 2: return cmd_take(pos, kv)
    sys.exit(__doc__)

if __name__ == "__main__":
    main(sys.argv[1:])
