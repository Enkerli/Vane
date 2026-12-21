import warnings; warnings.filterwarnings("ignore")
"""Check match.py where the answer is known: a hidden patch plays the take, and the search starts from the default.

   usage: match_check.py take.mid [out=DIR] [gens=40] [pop=16] [seed=1] [hidden=controls.json] [hold=A,D]

The target is WindCore itself, set to a hidden patch and played with the take's own notes and breath, so
three things can be measured as the search goes: the distance to the take, the distance on phrases the search
never heard (the bench takes named in hold=, rendered with the same hidden patch), and how far the patch
still is from the hidden one (mean of |fitted - hidden| over the controls searched, 0..1).
"""
import sys, os, json, glob
import numpy as np
HERE = os.path.dirname(os.path.abspath(__file__)); sys.path.insert(0, HERE)
import wc, match

# A patch far from the default on purpose: covered holes and a dark bell, a soft reed, a breathy, heavy air,
# an ee mouth, a lazy finger, a slow bloom, and Vane's filter closing it down unless breath opens it. Positions 0..1, as Vane's Wind controls.
HIDDEN = dict(mouth=0.85, mouthDepth=0.7, bite=0.35, response=0.75, weight=0.6, air=0.55, reed=0.25, chamber=0.7,
              baffle=0.3, cone=0.65, holes=0.2, bell=0.25, body=0.8, bodySize=0.35, fingers=0.55, tongue=0.4,
              chiff=0.6, chiffColor=0.3, bloom=0.6, scoop=0.5, keyNoise=0.3, vibrato=0.3, slur=0.4,
              **{"vane.cutoff": 0.62, "vane.res": 0.3, "vane.breath": 0.75})   # Vane's filter near 2.5 kHz, opened by breath

def main(argv):
    pos = [a for a in argv if "=" not in a]; kv = dict(a.split("=", 1) for a in argv if "=" in a)
    if not pos: sys.exit(__doc__)
    mid = pos[0]; out = kv.get("out", os.path.join(wc.ROOT, "build", "match", "check")); os.makedirs(out, exist_ok=True)
    wc.build()
    start = match.default_patch()
    hidden = dict(start, **(json.load(open(kv["hidden"])) if "hidden" in kv else HIDDEN))
    free = [k for k in start if k not in match.LIFE]
    events = wc.midi_events(mid)
    tgt_audio = match.render(events, hidden)
    wc.write_wav16(os.path.join(out, "target-hidden-patch.wav"), tgt_audio * 0.5 / np.abs(tgt_audio).max(), match.RATE)
    tgt = match.Target(events, tgt_audio)
    bench = os.path.join(wc.ROOT, "bench", "playing")
    hold = []
    for letter in kv.get("hold", "A,D").split(","):
        f = sorted(glob.glob(os.path.join(bench, letter + "-*.mid")))[0]
        ev = wc.midi_events(f); hold.append((ev, match.Target(ev, match.render(ev, hidden))))
    hist, best = match.fit(events, tgt, start, free, int(kv.get("gens", 40)), int(kv.get("pop", 16)), int(kv.get("seed", 1)),
                           int(kv.get("jobs", os.cpu_count() or 4)), hold, out, truth=hidden)
    json.dump({k: round(v, 4) for k, v in best.items()}, open(os.path.join(out, "fitted.controls.json"), "w"), indent=1)
    json.dump(hidden, open(os.path.join(out, "hidden.controls.json"), "w"), indent=1)
    match.svg_curve(hist, os.path.join(out, "curve.svg"), "Hidden patch: distance by generation")
    for name, p in (("start", start), ("fitted", best)):
        for j, (ev, _) in enumerate(hold):
            x = match.render(ev, p); wc.write_wav16(os.path.join(out, "held-%d-%s.wav" % (j + 1, name)), x * 0.5 / np.abs(x).max(), match.RATE)
    for j, (ev, _) in enumerate(hold):
        x = match.render(ev, hidden); wc.write_wav16(os.path.join(out, "held-%d-hidden.wav" % (j + 1)), x * 0.5 / np.abs(x).max(), match.RATE)
    print("wrote", out)

if __name__ == "__main__":
    main(sys.argv[1:])
