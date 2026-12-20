import warnings; warnings.filterwarnings("ignore")
"""Steer a patch toward a take by ear: a page on your own computer where you hear candidates and rank them.

   usage: steer.py take.mid take-audio [out=DIR] [port=8765] [start=controls.json] [chain=vane|windcore] [words=DIR]
   then open http://localhost:8765 (any browser; nothing leaves the machine, the page talks only to this script)

A round goes like this. The search (match.py's CMA-ES) draws a generation of patches, scores them with
listen.py's measures under the weights you set, and shows four: its current best and three others spread
across what it is trying. You hear each against the take, see its spectrogram and how each measure compares
with the start, and put them in order. Your order is what the search learns from in that round: CMA-ES only
needs a ranking, so your ear takes the place of the score. Between your rounds you can let it run a few
rounds on its own, with the weights you chose.

Ways to steer, all on the page:
  - rank the four (your order moves the search);
  - "none of these": the search widens and tries further out;
  - weights: which measures count (shape, brightness with breath, tilt, attack, noise, level), for the rounds
    it runs on its own;
  - pin: hold a control where it is, so the search leaves it alone;
  - keep: save a candidate as a Vane preset and its controls (out/kept/);
  - back: return to the search as it was before your last round;
  - lean toward a word: with words= (the folder teach.py keeps words in, or the suite's Teach a word page's
    words/patches folder), a word you've taught (glassy, woody...)
    is added to the score, as strongly as you set it, so the search looks for patches near the take that the word
    also scores high. Each candidate shows its score for the word.

Every round, ranking and keep is written to out/choices.jsonl, a choice record in the suite's sense: what was
offered, what you kept, in what order, with the measures. That log is what a later model learns your ear from.
"""
import sys, os, json, time, copy, threading
import numpy as np
from http.server import ThreadingHTTPServer, BaseHTTPRequestHandler
from multiprocessing import Pool
HERE = os.path.dirname(os.path.abspath(__file__)); sys.path.insert(0, HERE)
import wc, match, listen, words


def _lean_score(args):
    """The take's score, less a share of a word's score when leaning toward a word (the word heard on words.PHRASE)."""
    events, patch, tgt, word, strength = args
    d = match._score((events, patch, tgt))
    if word is None or strength <= 0 or d >= 99: return d
    try:
        _, f = words.render_features(patch)
    except Exception:
        return d
    if f["speaks"] < 0.85: return d + 1.0
    return d - strength * 0.15 * float(np.clip(word.score(words.vector(f)), -4, 4))


class Session:
    def __init__(self, mid, audio, out, start, free, jobs, words_dir=None):
        self.words_dir = words_dir; self.word = None; self.strength = 0.0
        self.out = out; os.makedirs(os.path.join(out, "cands"), exist_ok=True); os.makedirs(os.path.join(out, "kept"), exist_ok=True)
        self.events = wc.midi_events(mid); self.audio = audio
        self.tgt = match.Target(self.events, match.read_audio(audio))
        self.start = dict(start); self.free = list(free); self.pinned = set()
        R0 = match.features(match.render(self.events, self.start)); self.tgt.align(R0); self.tgt.set_start(R0)
        self.es = match.CMA([self.start[k] for k in self.free], 0.15, 16, 1)
        self.pool = Pool(jobs); self.lock = threading.Lock()
        self.round = 0; self.cands = []; self.undo = []; self.kept = []; self.log = open(os.path.join(out, "choices.jsonl"), "a")
        self.history = []
        self.write_audio("take", match.read_audio(audio)); self.spectrogram("take", self.tgt.F)
        self.start_view = self.view(self.start, "start")
        self.new_round()

    # -- files the page plays and shows
    def write_audio(self, name, x):
        wc.write_wav16(os.path.join(self.out, "cands", name + ".wav"), 0.5 * x / max(1e-6, np.abs(x).max()), match.RATE)

    def spectrogram(self, name, F):
        try:
            import matplotlib; matplotlib.use("Agg"); import matplotlib.pyplot as plt
        except ImportError:
            return None
        fig = plt.figure(figsize=(7, 1.6)); a = fig.add_axes([0, 0, 1, 1]); a.axis("off")
        F = F - np.percentile(F, 99.5)
        a.imshow(np.maximum(F.T, -70), origin="lower", aspect="auto", cmap="magma")
        fig.savefig(os.path.join(self.out, "cands", name + ".png"), dpi=70); plt.close(fig)
        return name + ".png"

    def patch_of(self, x):
        p = dict(self.start, **{k: float(v) for k, v in zip(self.free, x)})
        for k in self.pinned: p[k] = self.start[k]
        return p

    def view(self, patch, name):
        x = match.render(self.events, patch); F = match.features(x)
        self.write_audio(name, x); self.spectrogram(name, F)
        _, d = self.tgt.distance(F, detail=True)
        ratios = {k: round(d[k] / max(d["start_" + k], 1e-3), 2) for k in listen.MEASURES}
        ws = None
        if self.word is not None:
            _, wf = words.render_features(patch); ws = round(self.word.score(words.vector(wf)), 2) if wf["speaks"] >= 0.85 else None
        return dict(id=name, audio="cands/%s.wav" % name, image="cands/%s.png" % name, score=d["score"], ratios=ratios, word=ws,
                    patch={k: round(v, 3) for k, v in patch.items()})

    # -- the search
    def scores(self, X):
        cands = [self.patch_of(x) for x in X]
        w = self.word if self.strength > 0 else None
        return cands, np.array(self.pool.map(_lean_score, [(self.events, c, self.tgt, w, self.strength) for c in cands]))

    def new_round(self):
        """Draw a generation, score it, and show four: the best and three spread across the rest."""
        self.round += 1
        X = self.es.ask(); cands, f = self.scores(X)
        order = list(np.argsort(f)); pick = [order[0]] + [order[int(q * (len(order) - 1))] for q in (0.3, 0.6, 0.9)]
        self.X, self.f = X, f
        self.cands = [dict(self.view(cands[i], "r%03d-%d" % (self.round, j)), index=int(i)) for j, i in enumerate(pick)]

    def auto(self, gens):
        for _ in range(gens):
            X = self.es.ask(); cands, f = self.scores(X); self.es.tell(f)
            self.history.append(float(f.min()))
        self.new_round()

    def rank(self, order):
        """Your order of the four shown: they go to the top of the generation's ranking, in your order."""
        self.undo.append(copy.deepcopy(self.es))
        shown = [self.cands[int(i)]["index"] for i in order]
        rest = [i for i in np.argsort(self.f) if i not in shown]
        f = np.empty(len(self.f)); f[shown + rest] = np.arange(len(self.f))
        self.es.tell(f)
        self.record("rank", order=[self.cands[int(i)]["id"] for i in order])
        self.new_round()

    def none(self):
        self.undo.append(copy.deepcopy(self.es))
        self.es.s = min(0.5, self.es.s * 1.6)
        self.record("none-of-these"); self.new_round()

    def back(self):
        if self.undo: self.es = self.undo.pop(); self.record("back"); self.new_round()

    def keep(self, i):
        c = self.cands[int(i)]; name = "kept-%02d" % (len(self.kept) + 1)
        json.dump(c["patch"], open(os.path.join(self.out, "kept", name + ".controls.json"), "w"), indent=1)
        match.write_preset(os.path.join(self.out, "kept", name + ".vanepreset"), "Steered " + name, c["patch"])
        self.kept.append(dict(name=name, round=self.round, ratios=c["ratios"]))
        self.record("keep", id=c["id"], name=name)

    def set_weights(self, w):
        self.tgt.weights.update({k: float(v) for k, v in w.items() if k in listen.MEASURES})
        self.record("weights", weights=dict(self.tgt.weights))

    def word_list(self):
        if not self.words_dir or not os.path.isdir(self.words_dir): return []
        out = []
        for f in sorted(os.listdir(self.words_dir)):
            if not f.endswith(".json") or f == "patches.json": continue
            try:
                d = json.load(open(os.path.join(self.words_dir, f)))
                if d.get("kind") == "descriptor" and d.get("domain") in ("patch", "patches") and d.get("answers"): out.append(d["word"])
            except Exception:
                pass
        return out

    def set_lean(self, word, strength):
        """Lean toward a taught word (or none), as strongly as strength (0 to 2)."""
        self.strength = float(np.clip(strength, 0, 2))
        if not word or word not in self.word_list(): self.word = None; self.strength = 0.0
        else: self.word = words.Word(word, os.path.join(self.words_dir, word.replace(" ", "-") + ".json"))
        self.record("lean", word=self.word.word if self.word else None, strength=self.strength)
        self.new_round()

    def set_pinned(self, names):
        self.pinned = set(n for n in names if n in self.start); self.record("pin", pinned=sorted(self.pinned))

    def record(self, kind, **kv):
        row = dict(t=time.strftime("%Y-%m-%dT%H:%M:%S"), kind=kind, round=self.round, take=os.path.basename(self.audio),
                   offered=[dict(id=c["id"], ratios=c["ratios"], score=c["score"]) for c in self.cands], **kv)
        self.log.write(json.dumps(row) + "\n"); self.log.flush()

    def state(self):
        return dict(round=self.round, take=dict(audio="cands/take.wav", image="cands/take.png"), start=self.start_view,
                    cands=self.cands, weights=self.tgt.weights, pinned=sorted(self.pinned), controls=self.free,
                    kept=self.kept, spread=round(float(self.es.s), 3), history=self.history[-60:], can_back=bool(self.undo),
                    words=self.word_list(), word=self.word.word if self.word else None, strength=self.strength,
                    meaning=self.word.meaning(4) if self.word else [])


PAGE = r"""<!DOCTYPE html><html lang="en"><head><meta charset="utf-8"><title>Steer a patch</title>
<meta name="viewport" content="width=device-width, initial-scale=1">
<style>
body{font-family:-apple-system,system-ui,sans-serif;max-width:980px;margin:1.2rem auto;padding:0 1rem;color:#222}
h1{font-size:1.3rem;margin:.2rem 0} .muted{color:#666;font-size:.9rem}
.card{border:1px solid #ccc;border-radius:8px;padding:.6rem;margin:.5rem 0;display:grid;grid-template-columns:3rem 1fr 15rem;gap:.6rem;align-items:center}
.card img,.take img{width:100%;height:70px;object-fit:fill;border-radius:4px;background:#111}
.card audio,.take audio{width:100%}
.rank{font-size:1.6rem;text-align:center;font-weight:600;cursor:pointer;border-radius:6px;padding:.3rem;background:#eee}
.bars div{display:flex;align-items:center;gap:.3rem;font-size:.75rem} .bars span{width:4.6rem}
.bars i{display:inline-block;height:8px;border-radius:2px} button{font-size:.95rem;padding:.35rem .8rem;margin:.2rem .2rem .2rem 0}
.row{display:flex;flex-wrap:wrap;gap:1rem;align-items:center} label{font-size:.85rem}
details{margin:.6rem 0} .pins{columns:4;font-size:.8rem}
@media (prefers-color-scheme: dark){body{background:#181818;color:#e8e8e8}.card{border-color:#444}.rank{background:#333}.muted{color:#aaa}}
</style></head><body>
<h1>Steer a patch toward the take</h1>
<p class="muted">Click the four candidates in order, best first (click again to clear), then <b>Use my order</b>. Bars show each measure against the start: under the line is closer to the take, over it is further.</p>
<div class="take"><b>The take</b><img id="takeimg"><audio id="takeaudio" controls></audio></div>
<div id="cands"></div>
<div class="row">
 <button id="use">Use my order</button><button id="none">None of these</button><button id="back">Back</button>
 <button id="auto">Let it run</button><label><input id="gens" type="number" value="5" min="1" max="50" style="width:3.5rem"> rounds on its own</label>
 <span class="muted" id="info"></span>
</div>
<details><summary>What counts when it runs on its own</summary><div id="weights" class="row"></div></details>
<details id="leanbox"><summary>Lean toward a word</summary><div class="row"><select id="lean"></select>
 <label>how much <input id="strength" type="range" min="0" max="2" step="0.25" value="1"></label><button id="setlean">Use</button>
 <span class="muted" id="leaninfo"></span></div></details>
<details><summary>Pin controls (the search leaves them alone)</summary><div id="pins" class="pins"></div></details>
<div id="kept" class="muted"></div>
<script>
const M=["shape","brightness","tilt","attack","noise","level"];
let S=null, order=[];
async function call(path, body){const r=await fetch(path,{method:body?"POST":"GET",headers:{"Content-Type":"application/json"},body:body?JSON.stringify(body):undefined});S=await r.json();order=[];draw();}
function bars(r){return M.map(k=>{const v=r[k], w=Math.min(110,Math.max(2,v*50)), c=v<=1?"#2a9d5c":"#d9534f";
 return `<div><span>${k}</span><i style="width:${w}px;background:${c}"></i>${v.toFixed(2)}</div>`}).join("")}
function draw(){
 document.getElementById("takeimg").src=S.take.image+"?"+S.round; document.getElementById("takeaudio").src=S.take.audio;
 document.getElementById("cands").innerHTML=S.cands.map((c,i)=>`<div class="card"><div class="rank" data-i="${i}">${order.includes(i)?order.indexOf(i)+1:"·"}</div>
  <div><img src="${c.image}?${S.round}"><audio controls src="${c.audio}?${S.round}"></audio></div>
  <div class="bars">${bars(c.ratios)}${c.word!==null&&c.word!==undefined?`<div class="muted">${S.word}: ${c.word}</div>`:""}<button data-keep="${i}">Keep</button></div></div>`).join("");
 document.querySelectorAll(".rank").forEach(e=>e.onclick=()=>{const i=+e.dataset.i;order=order.includes(i)?order.filter(x=>x!==i):[...order,i];draw();});
 document.querySelectorAll("[data-keep]").forEach(e=>e.onclick=()=>call("/keep",{i:+e.dataset.keep}));
 document.getElementById("info").textContent=`round ${S.round}, spread ${S.spread}`+(S.history.length?`, best score on its own ${S.history[S.history.length-1].toFixed(3)}`:"");
 document.getElementById("back").disabled=!S.can_back;
 document.getElementById("weights").innerHTML=M.map(k=>`<label>${k} <input type="range" min="0" max="2" step="0.25" value="${S.weights[k]}" data-w="${k}"> ${S.weights[k]}</label>`).join("");
 document.querySelectorAll("[data-w]").forEach(e=>e.onchange=()=>call("/weights",{[e.dataset.w]:+e.value}));
 document.getElementById("pins").innerHTML=S.controls.map(k=>`<label><input type="checkbox" data-p="${k}" ${S.pinned.includes(k)?"checked":""}> ${k}</label><br>`).join("");
 document.querySelectorAll("[data-p]").forEach(e=>e.onchange=()=>call("/pin",{pinned:[...document.querySelectorAll("[data-p]:checked")].map(x=>x.dataset.p)}));
 document.getElementById("leanbox").style.display=S.words.length?"block":"none";
 document.getElementById("lean").innerHTML=`<option value="">no word</option>`+S.words.map(w=>`<option ${w===S.word?"selected":""}>${w}</option>`).join("");
 document.getElementById("leaninfo").textContent=S.word?`leaning toward ${S.word} (${S.strength}): ${S.meaning.map(m=>m.says).join(", ")}`:"";
 document.getElementById("kept").textContent=S.kept.length?"Kept: "+S.kept.map(k=>`${k.name} (round ${k.round})`).join(", ")+" — in the kept folder as Vane presets":"";
}
document.getElementById("use").onclick=()=>{if(order.length<2){alert("Click at least two candidates, best first.");return;}
 const rest=[0,1,2,3].filter(i=>!order.includes(i)); call("/rank",{order:[...order,...rest]});};
document.getElementById("setlean").onclick=()=>{document.getElementById("info").textContent="rendering…";call("/lean",{word:document.getElementById("lean").value,strength:+document.getElementById("strength").value});};
document.getElementById("none").onclick=()=>call("/none",{});
document.getElementById("back").onclick=()=>call("/back",{});
document.getElementById("auto").onclick=()=>{document.getElementById("info").textContent="running…";call("/auto",{gens:+document.getElementById("gens").value});};
call("/state");
</script></body></html>"""


def serve(session, port):
    class H(BaseHTTPRequestHandler):
        def log_message(self, *a): pass
        def send(self, body, ctype="application/json", code=200):
            b = body if isinstance(body, bytes) else body.encode()
            self.send_response(code); self.send_header("Content-Type", ctype); self.send_header("Content-Length", str(len(b)))
            self.send_header("Cache-Control", "no-store"); self.end_headers(); self.wfile.write(b)
        def do_GET(self):
            path = self.path.split("?")[0]
            if path == "/": return self.send(PAGE, "text/html; charset=utf-8")
            if path == "/state":
                with session.lock: return self.send(json.dumps(session.state()))
            if path.startswith("/cands/") and ".." not in path:
                f = os.path.join(session.out, path.lstrip("/"))
                if os.path.isfile(f):
                    return self.send(open(f, "rb").read(), "audio/wav" if f.endswith(".wav") else "image/png")
            self.send("not found", "text/plain", 404)
        def do_POST(self):
            body = json.loads(self.rfile.read(int(self.headers.get("Content-Length", 0))) or b"{}")
            with session.lock:
                if self.path == "/rank": session.rank(body["order"])
                elif self.path == "/none": session.none()
                elif self.path == "/back": session.back()
                elif self.path == "/auto": session.auto(max(1, min(50, int(body.get("gens", 5)))))
                elif self.path == "/keep": session.keep(body["i"])
                elif self.path == "/weights": session.set_weights(body)
                elif self.path == "/pin": session.set_pinned(body.get("pinned", []))
                elif self.path == "/lean": session.set_lean(body.get("word"), body.get("strength", 1.0))
                return self.send(json.dumps(session.state()))
    srv = ThreadingHTTPServer(("127.0.0.1", port), H)          # this computer only
    print("open http://localhost:%d   (Ctrl-C to stop; choices go to %s)" % (port, os.path.join(session.out, "choices.jsonl")))
    srv.serve_forever()


def main(argv):
    pos = [a for a in argv if "=" not in a]; kv = dict(a.split("=", 1) for a in argv if "=" in a)
    if len(pos) < 2: sys.exit(__doc__)
    mid, audio = pos[:2]
    name = os.path.basename(os.path.dirname(os.path.abspath(mid))) if os.path.basename(mid) == "take.mid" else os.path.splitext(os.path.basename(mid))[0]
    out = kv.get("out", os.path.join(wc.ROOT, "build", "steer", name))
    wc.build()
    start = match.default_patch(kv.get("chain", "vane") == "vane")
    if "start" in kv: start.update(json.load(open(kv["start"])))
    free = [k for k in start if k not in match.LIFE]
    print("rendering the first round…")
    serve(Session(mid, audio, out, start, free, int(kv.get("jobs", os.cpu_count() or 4)), kv.get("words")), int(kv.get("port", 8765)))


if __name__ == "__main__":
    main(sys.argv[1:])
