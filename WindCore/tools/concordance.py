import warnings; warnings.filterwarnings("ignore")
"""Which measure points toward the right patch? A check that needs no training and no listening.

   usage: concordance.py [phrase.mid] [out=build/concordance] [refs=8] [jobs=4] [seed=1] [room=0]

The question behind it. match.py's first fit got worse to the ear while its number improved (Alex,
2026-12-20): the number was measuring the wrong thing. Before trusting any measure to steer a search, check
whether it ranks patches in the right order. Recent work on spectral losses for synthesizer parameter
estimation (2026, "Rethinking Magnitude Compression in Spectral Losses for DDSP Parameter Estimation") calls
this concordance: how often a measure says that the nearer of two patches (nearer in the controls) is also
the nearer in sound. It predicted which loss would train best on every system they tried, before training.
A related 2025 study (Evaluating Sound Similarity Metrics for Differentiable, Iterative Sound-Matching) found
that which measure works best depends on the synthesizer, so it has to be checked on WindCore itself.

What it does, for WindCore playing one phrase:

  1. Concordance. Around several reference patches, it makes candidates at known distances in the controls
     (0.03 to 0.3 per control on average, in random directions) and asks each measure how far each candidate
     sounds from the reference. For every two candidates at different distances, the measure agrees if it
     puts the nearer one nearer. 50% is a coin toss; 100% always right. Read near (small moves, what a search
     does at the end) and far (big moves, what a search does at the start).
  2. Who hears what. It moves one group of controls at a time (player, mouthpiece, horn, hands, Vane's filter
     and breath curve) by different amounts and reports how strongly each measure follows that group's move
     (Spearman correlation). A measure that hears nothing of the horn can't steer the horn.
  3. Drift. Does the reference's own patch still sound nearest to the reference? With room=, it may not: a
     measure can order candidates well and still have its lowest point somewhere else, which is where a
     search ends up. That is how a fit can improve its number and get worse to the ear.

Measures compared: match.py's first measure (whole frames, mel), each of listen.py's named measures, and the
full sound profile (sound_profile.py, every number standardized). Writes report.md and concordance.json.

room=1.2 adds a plain room (1.2 s of decay) to the reference sound only, the way Alex's Dio Smoothie take rings
on between notes while WindCore stops with the breath: which measures still point the right way then?
"""
import sys, os, json, glob, itertools, time
import numpy as np
from multiprocessing import Pool

HERE = os.path.dirname(os.path.abspath(__file__)); sys.path.insert(0, HERE)
import wc, match, listen, sound_profile as sp

RADII = (0.03, 0.06, 0.1, 0.15, 0.2, 0.3)
LIFE = match.LIFE


def groups():
    c = json.load(open(os.path.join(wc.ROOT, "character.json")))["controls"]
    out = {}
    for x in c:
        if x["id"] in LIFE: continue
        out.setdefault(x["group"], []).append(x["id"])
    out["vane filter + breath"] = ["vane.cutoff", "vane.res", "vane.breath", "breath.curve"]
    return out


def with_room(x, seconds, seed=7):
    """The sound with a plain room after it: decaying noise, 60 dB down after `seconds`, mixed at a third. Used with
    room= to ask what a measure does when the take rings on between notes and the render does not."""
    n = int(seconds * match.RATE); rng = np.random.default_rng(seed)
    ir = rng.standard_normal(n) * np.exp(-6.9 * np.arange(n) / n); ir /= np.sqrt(np.sum(ir ** 2))
    N = 1 << int(np.ceil(np.log2(len(x) + n)))
    wet = np.fft.irfft(np.fft.rfft(x, N) * np.fft.rfft(ir, N), N)[:len(x) + n]
    dry = np.concatenate([x, np.zeros(n)])
    return dry + 0.33 * wet * np.sqrt(np.mean(x ** 2) / max(1e-12, np.mean(wet[:len(x)] ** 2)))


REF = lambda x: x


def move(rng, ref, keys, radius):
    """ref moved in a random direction over keys, so the mean |change| over keys is radius (before clipping)."""
    v = rng.standard_normal(len(keys)); v *= radius / np.mean(np.abs(v))
    p = dict(ref)
    for k, dv in zip(keys, v): p[k] = float(np.clip(ref[k] + dv, 0, 1))
    return p


def all_measures(args):
    """Every measure's distance between a reference render and a candidate render, on the same phrase."""
    ev, ref_audio, cand = args
    try:
        x = match.render(ev, cand)
        if np.sqrt(np.mean(x ** 2)) < 1e-5: return None
        R = match.features(x)
        t_listen = match.Target(ev, ref_audio); t_listen.shift = 0
        d = t_listen.measures(R)
        t_mel = match.Target(ev, ref_audio, mode="mel"); t_mel.shift = 0
        d["mel (first measure)"] = t_mel.mel_distance(R)
        d["profile"] = sp.profile_vector(R, ev)
        return d
    except Exception:
        return None


def concord(dist, measure):
    """Share of candidate pairs at different distances that the measure orders the same way."""
    agree = total = 0
    for (ra, ma), (rb, mb) in itertools.combinations(zip(dist, measure), 2):
        if abs(ra - rb) < 1e-9 or not (np.isfinite(ma) and np.isfinite(mb)): continue
        total += 1; agree += (ma - mb) * (ra - rb) > 0
    return agree / total if total else float("nan")


def spearman(a, b):
    a, b = np.asarray(a, float), np.asarray(b, float)
    ok = np.isfinite(a) & np.isfinite(b)
    if ok.sum() < 4 or np.ptp(b[ok]) == 0: return float("nan")
    ra, rb = np.argsort(np.argsort(a[ok])), np.argsort(np.argsort(b[ok]))
    return float(np.corrcoef(ra, rb)[0, 1])


def main(argv):
    pos = [a for a in argv if "=" not in a]; kv = dict(a.split("=", 1) for a in argv if "=" in a)
    phrase = pos[0] if pos else os.path.join(wc.ROOT, "bench", "playing", "A-legato-run.mid")
    out = kv.get("out", os.path.join(wc.ROOT, "build", "concordance")); os.makedirs(out, exist_ok=True)
    jobs = int(kv.get("jobs", os.cpu_count() or 4)); rng = np.random.default_rng(int(kv.get("seed", 1)))
    wc.build(); t0 = time.time()
    ev = wc.midi_events(phrase)
    room = float(kv.get("room", 0))            # seconds of decay added to the reference only, as a take's room would
    global REF
    REF = (lambda x: with_room(x, room)) if room > 0 else (lambda x: x)
    base = match.default_patch(); free = [k for k in base if k not in LIFE]
    refs = [base] + [dict(base, **{k: float(rng.uniform(0.15, 0.85)) for k in free}) for _ in range(int(kv.get("refs", 8)) - 1)]

    # 1. concordance around each reference
    names = None; per_ref = []
    with Pool(jobs) as pool:
        for ref in refs:
            ref_audio = REF(match.render(ev, ref))
            cands = [(r, move(rng, ref, free, r)) for r in RADII for _ in range(6)]
            res = pool.map(all_measures, [(ev, ref_audio, c) for _, c in cands] + [(ev, ref_audio, ref)])
            res, own = res[:-1], res[-1]
            keep = [(r, c, d) for (r, c), d in zip(cands, res) if d is not None]
            if len(keep) < 10: continue
            P = np.array([d["profile"] for _, _, d in keep]); P0 = sp.profile_vector(match.features(ref_audio), ev)
            s = P.std(0) + 1e-3
            for (_, _, d), v in zip(keep, P): d["profile"] = float(np.sqrt(np.mean(((v - P0) / s) ** 2)))
            if own is not None: own["profile"] = float(np.sqrt(np.mean(((own["profile"] - P0) / s) ** 2)))
            dist = [float(np.mean([abs(c[k] - ref[k]) for k in free])) for _, c, _ in keep]
            names = names or [k for k in keep[0][2] if k != "silent"]
            row = {}
            for k in names:
                m = [d[k] for _, _, d in keep]
                near = [(a, b) for a, b in zip(dist, m) if a <= 0.11]; far = [(a, b) for a, b in zip(dist, m) if a >= 0.09]
                row[k] = dict(all=concord(dist, m), near=concord(*zip(*near)), far=concord(*zip(*far)),
                              drift=float(np.mean([v < own[k] for v in m])) if own is not None else float("nan"))
            per_ref.append(row)

        # 2. who hears what: one group at a time
        G = groups(); hears = {}
        for gname, keys in G.items():
            sizes, ms = [], {k: [] for k in names}
            for ref in refs[:4]:
                ref_audio = REF(match.render(ev, ref))
                cands = [(r, move(rng, ref, keys, r)) for r in RADII for _ in range(2)]
                res = pool.map(all_measures, [(ev, ref_audio, c) for _, c in cands])
                keep = [(r, c, d) for (r, c), d in zip(cands, res) if d is not None]
                if not keep: continue
                P = np.array([d["profile"] for _, _, d in keep]); P0 = sp.profile_vector(match.features(ref_audio), ev)
                s = P.std(0) + 1e-3
                for (_, _, d), v in zip(keep, P): d["profile"] = float(np.sqrt(np.mean(((v - P0) / s) ** 2)))
                for _, c, d in keep:
                    sizes.append(float(np.mean([abs(c[k] - ref[k]) for k in keys])))
                    for k in names: ms[k].append(d[k])
            hears[gname] = {k: spearman(sizes, ms[k]) for k in names}

    summary = {k: {w: float(np.nanmean([r[k][w] for r in per_ref])) for w in ("all", "near", "far", "drift")} for k in names}
    json.dump(dict(phrase=os.path.basename(phrase), refs=len(per_ref), concordance=summary, hears=hears),
              open(os.path.join(out, "concordance.json"), "w"), indent=1)
    order = sorted(names, key=lambda k: -summary[k]["all"])
    with open(os.path.join(out, "report.md"), "w") as f:
        f.write("# Which measure points toward the right patch%s\n\n" % (" (the reference rings on in a %.1f s room)" % room if room > 0 else ""))
        f.write("WindCore playing %s; %d reference patches, %d candidates each at known distances. Concordance: the share "
                "of candidate pairs that the measure orders the same way as the controls do (50%% = a coin toss). "
                "Near: moves of 0.11 or less per control; far: 0.09 or more. %.0f s.\n\n"
                % (os.path.basename(phrase), len(per_ref), 6 * len(RADII), time.time() - t0))
        f.write("Drift: the share of candidates the measure hears as closer to the reference than the reference's own patch. "
                "0% means the right patch is where the measure's lowest point is; anything above means a search will be pulled away "
                "from it, however well the measure orders patches.\n\n")
        f.write("| measure | all | near | far | drift |\n|---|---|---|---|---|\n")
        for k in order:
            f.write("| %s | %.0f%% | %.0f%% | %.0f%% | %.0f%% |\n" % (k, 100 * summary[k]["all"], 100 * summary[k]["near"],
                                                             100 * summary[k]["far"], 100 * summary[k]["drift"]))
        f.write("\n## Who hears what\n\nHow strongly each measure follows a move of one group of controls (Spearman, "
                "1 = always grows with the move, 0 = doesn't notice).\n\n| group | " + " | ".join(order) + " |\n|---|"
                + "---|" * len(order) + "\n")
        for gname, row in hears.items():
            f.write("| %s | " % gname + " | ".join("%.2f" % row[k] for k in order) + " |\n")
    print(open(os.path.join(out, "report.md")).read()); print("wrote", out)


if __name__ == "__main__":
    main(sys.argv[1:])
