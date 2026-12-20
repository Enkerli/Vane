import warnings; warnings.filterwarnings("ignore")
"""Teach a word for patches: a page on your own computer that asks "Which is glassier?" and learns what you mean.

   usage: teach.py [start=controls.json] [out=DIR] [port=8768] [jobs=4] [chain=vane|windcore]
   then open http://localhost:8768 (any browser; nothing leaves the machine, the page talks only to this script)

Type a word (glassy, woody, breathy, hollow...). The page plays patches, each on the same short phrase
(words.PHRASE), with a picture of its spectrum, and asks one of:

  Which is more <word>?            two patches; A, B, about the same, or can't say
  Which is the most <word>?        four patches; your pick counts as beating the other three
  Is this <word>?                  one patch; yes or no
  Show me the most <word>          it plays the three of twelve new patches it scores highest and the lowest; you say yes or no
  Look for a more <word> patch     it searches past the patches it asked about, for the one it scores highest, and plays it

After each answer it says what the word means so far, in features with names ("more upper partials, less breath
noise in the top, a quicker attack"), and how often it agrees with your answers when each is left out. Keep saves
a patch as a Vane preset (WindCore on, with Vane's filter) and its controls, in out/kept/.

The patches start around start= (a kept or fitted patch's controls.json, or WindCore's defaults), and every control
can move, the Life controls (wobble, shimmer, drift, vibrato rate) included, since a word can be about them.

A word is a file, out/<word>.json: its answers, the features of the patches it was asked about, the weights. The
patches are in out/patches.json, so a word can be taught over several sittings. Every answer also goes to
out/choices.jsonl, a choice record of kind "describe". Vane's steer.py (words=out) can lean toward a word while it
fits a patch to a take.
"""
import sys, os, json, time, threading, re
import numpy as np
from http.server import ThreadingHTTPServer, BaseHTTPRequestHandler
HERE = os.path.dirname(os.path.abspath(__file__)); sys.path.insert(0, HERE)
import wc, match, words


class Teacher:
    def __init__(self, out, start, jobs):
        self.out = out
        for d in ("audio", "kept"): os.makedirs(os.path.join(out, d), exist_ok=True)
        self.start = dict(start); self.jobs = jobs; self.keys = list(start)
        self.rng = np.random.default_rng(int(time.time()))
        pf = os.path.join(out, "patches.json")
        self.patches = json.load(open(pf)) if os.path.exists(pf) else {}
        self.feats = {}
        self.n = max([int(k[1:]) for k in self.patches] + [0])
        self.word = None; self.question = None; self.history = []; self.kept = []
        self.log = open(os.path.join(out, "choices.jsonl"), "a"); self.lock = threading.Lock()

    # -- patches
    def save_patches(self): json.dump(self.patches, open(os.path.join(self.out, "patches.json"), "w"))

    def hear(self, key, x, f):
        wc.write_wav16(os.path.join(self.out, "audio", key + ".wav"), 0.5 * x / max(1e-6, np.abs(x).max()), match.RATE)
        try:
            import matplotlib; matplotlib.use("Agg"); import matplotlib.pyplot as plt
            F = match.features(x); F = F - np.percentile(F, 99.5)
            fig = plt.figure(figsize=(7, 1.4)); a = fig.add_axes([0, 0, 1, 1]); a.axis("off")
            a.imshow(np.maximum(F.T, -70), origin="lower", aspect="auto", cmap="magma")
            fig.savefig(os.path.join(self.out, "audio", key + ".png"), dpi=70); plt.close(fig)
        except ImportError:
            pass
        self.feats[key] = words.vector(f)
        if self.word: self.word.add_item(key, self.feats[key])

    def add(self, patch, x=None, f=None):
        if x is None: x, f = words.render_features(patch)
        self.n += 1; key = "P%04d" % self.n
        self.patches[key] = {k: round(float(v), 4) for k, v in patch.items()}; self.hear(key, x, f)
        return key

    def ensure(self, key):
        """Audio and features for a patch from an earlier sitting."""
        if key in self.feats or key not in self.patches: return
        x, f = words.render_features(self.patches[key]); self.hear(key, x, f)

    def fresh(self, n):
        got = [self.add(p, x, f) for p, x, f in words.pool(self.start, n, self.rng, jobs=self.jobs, keys=self.keys)]
        self.save_patches(); return got

    def askable(self): return [k for k in self.feats if k in self.patches]

    # -- words
    def set_word(self, word):
        word = re.sub(r"[^a-z0-9 -]", "", word.lower()).strip()[:40]
        if not word: return
        self.word = words.Word(word, os.path.join(self.out, word.replace(" ", "-") + ".json"))
        for k in list(self.word.items): self.ensure(k)
        for k, x in self.feats.items(): self.word.add_item(k, x)
        need = 24 - len(self.askable())
        if need > 0: self.fresh(need)
        self.word._norm(); self.history = [self.word.agreement()]; self.ask("pair")

    def ask(self, kind):
        keys = self.askable()
        if kind == "pair":
            pick = self.word.next_pair(keys, self.rng) if self.word.answers else tuple(self.rng.choice(keys, 2, replace=False))
            self.question = dict(kind="pair", ids=list(pick))
        elif kind == "best":
            self.question = dict(kind="best", ids=[str(k) for k in self.rng.choice(keys, 4, replace=False)])
        elif kind == "yes":
            self.question = dict(kind="yes", ids=[str(self.rng.choice(keys))])
        elif kind == "show":
            new = self.fresh(12); r = sorted(new, key=lambda k: -self.word.score(self.feats[k]))
            self.question = dict(kind="show", ids=r[:3] + r[-1:])
        elif kind == "search":
            base = max(keys, key=lambda k: self.word.score(self.feats[k]))       # from the patch it scores highest so far
            best, f = words.search(self.word, dict(self.patches[base]), self.keys, gens=15, pop=16,
                                   seed=int(self.rng.integers(1 << 30)), jobs=self.jobs, sigma=0.12)
            key = self.add(best); self.save_patches()
            self.question = dict(kind="search", ids=[key, base])

    def answer(self, body):
        q = self.question; w = self.word; a = body.get("answer")
        if q["kind"] == "pair":
            if a in (0, 1): w.more(q["ids"][a], q["ids"][1 - a])
            elif a == "same": w.same(*q["ids"])
        elif q["kind"] == "best" and a in range(len(q["ids"])):
            w.best(q["ids"][a], [k for i, k in enumerate(q["ids"]) if i != a])
        elif q["kind"] == "search" and a in (0, 1):
            w.more(q["ids"][a], q["ids"][1 - a])                                   # found against where it started
        elif q["kind"] in ("yes", "show") and isinstance(a, dict):
            for k, v in a.items():
                if k in q["ids"] and v in (True, False): w.yes(k, v)
        self.log.write(json.dumps(dict(t=time.strftime("%Y-%m-%dT%H:%M:%S"), kind="describe", domain="patch", word=w.word,
                                       question=q["kind"], offered=q["ids"], answer=a)) + "\n"); self.log.flush()
        self.history.append(w.agreement())
        nxt = body.get("next") or (q["kind"] if q["kind"] in ("pair", "best", "yes") else "pair")
        self.ask(nxt)

    def keep(self, key):
        if key not in self.patches: return
        name = "%s %s" % (self.word.word if self.word else "kept", key)
        match.write_preset(os.path.join(self.out, "kept", name + ".vanepreset"), name, self.patches[key])
        json.dump(self.patches[key], open(os.path.join(self.out, "kept", name + ".controls.json"), "w"), indent=1)
        self.kept.append(name)
        self.log.write(json.dumps(dict(t=time.strftime("%Y-%m-%dT%H:%M:%S"), kind="keep", domain="patch", word=self.word.word if self.word else None, id=key)) + "\n"); self.log.flush()

    def state(self):
        w = self.word; ids = self.question["ids"] if self.question else []
        cards = [dict(id=k, audio="audio/%s.wav" % k, image="audio/%s.png" % k,
                      **(dict(score=round(w.score(self.feats[k]), 2)) if w and w.answers else {})) for k in ids]
        known = sorted(f[:-5] for f in os.listdir(self.out) if f.endswith(".json") and f not in ("patches.json",))
        ag = self.history[-1] if self.history else None
        return dict(word=w.word if w else None, question=self.question, cards=cards, words=known, kept=self.kept,
                    answers=len(w.answers) if w else 0, meaning=w.meaning(6) if w else [],
                    agreement=None if ag is None else round(ag, 2))


PAGE = r"""<!DOCTYPE html><html lang="en"><head><meta charset="utf-8"><title>Teach a word for patches</title>
<meta name="viewport" content="width=device-width, initial-scale=1">
<style>
body{font-family:-apple-system,system-ui,sans-serif;max-width:900px;margin:1.2rem auto;padding:0 1rem;color:#222}
h1{font-size:1.3rem;margin:.2rem 0}.muted{color:#666;font-size:.9rem}.q{font-size:1.25rem;margin:1rem 0 .4rem}
.card{border:1px solid #ccc;border-radius:8px;padding:.6rem;margin:.5rem 0}.card b{font-size:1.1rem}
.card img{width:100%;height:64px;object-fit:fill;border-radius:4px;background:#111} audio{width:100%}
button{font-size:1rem;padding:.4rem .9rem;margin:.2rem .3rem .2rem 0}.row{display:flex;flex-wrap:wrap;gap:.8rem;align-items:center}
.meaning li{margin:.15rem 0}.pos{color:#2a9d5c}.neg{color:#d9534f} button.small{font-size:.8rem;padding:.2rem .5rem}
@media (prefers-color-scheme: dark){body{background:#181818;color:#e8e8e8}.card{border-color:#444}.muted{color:#aaa}}
</style></head><body>
<h1>Teach a word for patches</h1>
<p class="muted">Every patch plays the same phrase: a held note that swells and fades, three short notes, a held high note.</p>
<div class="row"><label>Word <input id="word" list="words" placeholder="glassy" style="width:10rem"><datalist id="words"></datalist></label>
 <button id="go">Start</button><span class="muted" id="info"></span></div>
<div id="ask"></div>
<div class="row" id="more" style="display:none"><span class="muted">Ask me:</span>
 <button data-next="pair">which of two</button><button data-next="best">the most, of four</button><button data-next="yes">is this one</button>
 <button data-next="show">Show me the most</button><button data-next="search">Look for a more … patch</button></div>
<div id="meaning"></div><p id="kept" class="muted"></p>
<script>
let S=null;
async function call(path, body, msg){document.getElementById("info").textContent=msg||"rendering patches…";
 const r=await fetch(path,{method:body?"POST":"GET",headers:{"Content-Type":"application/json"},body:body?JSON.stringify(body):undefined});S=await r.json();draw();}
function card(c,label,extra){return `<div class="card"><b>${label}</b> ${c.score!==undefined?`<span class="muted">(${S.word} so far: ${c.score})</span>`:""}
 <img src="${c.image}"><audio controls src="${c.audio}"></audio>${extra||""} <button class="small" data-keep="${c.id}">Keep as a Vane preset</button></div>`;}
function draw(){
 document.getElementById("words").innerHTML=S.words.map(w=>`<option>${w}</option>`).join("");
 document.getElementById("info").textContent=S.word?`${S.answers} answers`+(S.agreement!==null?`, agrees with ${Math.round(S.agreement*100)}% of them when each is left out`:""):"";
 document.getElementById("more").style.display=S.word?"flex":"none";
 const sb=document.querySelector('[data-next="search"]'); if(S.word)sb.textContent=`Look for a more ${S.word} patch`;
 const q=S.question, w=S.word, A=document.getElementById("ask"); if(!q){A.innerHTML="";return;}
 if(q.kind==="pair"){A.innerHTML=`<div class="q">Which is more ${w}?</div>`+card(S.cards[0],"A")+card(S.cards[1],"B")+
  `<button data-a="0">A</button><button data-a="1">B</button><button data-a="same">About the same</button><button data-a="skip">Can't say</button>`;}
 else if(q.kind==="search"){A.innerHTML=`<div class="q">It looked for a more ${w} patch, starting from the one it scored highest. Which is more ${w}?</div>`+
  card(S.cards[0],"What it found")+card(S.cards[1],"Where it started")+`<button data-a="0">What it found</button><button data-a="1">Where it started</button><button data-a="skip">Can't say</button>`;}
 else if(q.kind==="best"){A.innerHTML=`<div class="q">Which is the most ${w}?</div>`+S.cards.map((c,i)=>card(c,"ABCD"[i],`<button data-a="${i}">This one</button>`)).join("");}
 else{const lab=q.kind==="show"?["Its pick","Second","Third","Its least"]:["This one"];
  A.innerHTML=`<div class="q">${q.kind==="show"?`The new patches it finds most ${w}, and the least. Is each one ${w}?`:`Is this ${w}?`}</div>`+
  S.cards.map((c,i)=>card(c,lab[i],`<label><input type="radio" name="y${i}" value="yes"> yes</label> <label><input type="radio" name="y${i}" value="no"> no</label>`)).join("")+`<button id="send">Send</button>`;
  document.getElementById("send").onclick=()=>{const a={};S.cards.forEach((c,i)=>{const v=document.querySelector(`input[name=y${i}]:checked`);if(v)a[c.id]=v.value==="yes";});call("/answer",{answer:a});};}
 A.querySelectorAll("[data-a]").forEach(b=>b.onclick=()=>{const v=b.dataset.a;call("/answer",{answer:(v==="same"||v==="skip")?v:+v});});
 A.querySelectorAll("[data-keep]").forEach(b=>b.onclick=()=>call("/keep",{id:b.dataset.keep},"saving…"));
 document.getElementById("meaning").innerHTML=S.meaning.length?`<p class="q">What ${w} means so far</p><ul class="meaning">`+
  S.meaning.map(m=>`<li class="${m.weight>0?"pos":"neg"}">${m.says} (${m.weight})</li>`).join("")+"</ul>":"";
 document.getElementById("kept").textContent=S.kept.length?"Kept as Vane presets (in the kept folder): "+S.kept.join(", "):"";
}
document.getElementById("go").onclick=()=>call("/word",{word:document.getElementById("word").value});
document.querySelectorAll("[data-next]").forEach(b=>b.onclick=()=>call("/ask",{kind:b.dataset.next},b.dataset.next==="search"?"searching (about half a minute)…":undefined));
call("/state");
</script></body></html>"""


def serve(t, port):
    class H(BaseHTTPRequestHandler):
        def log_message(self, *x): pass
        def send(self, body, ctype="application/json", code=200):
            b = body if isinstance(body, bytes) else body.encode()
            self.send_response(code); self.send_header("Content-Type", ctype); self.send_header("Content-Length", str(len(b)))
            self.send_header("Cache-Control", "no-store"); self.end_headers(); self.wfile.write(b)
        def do_GET(self):
            path = self.path.split("?")[0]
            if path == "/": return self.send(PAGE, "text/html; charset=utf-8")
            if path == "/state":
                with t.lock: return self.send(json.dumps(t.state()))
            if path.startswith("/audio/") and ".." not in path:
                f = os.path.join(t.out, path.lstrip("/"))
                if os.path.isfile(f): return self.send(open(f, "rb").read(), "audio/wav" if f.endswith(".wav") else "image/png")
            self.send("not found", "text/plain", 404)
        def do_POST(self):
            body = json.loads(self.rfile.read(int(self.headers.get("Content-Length", 0))) or b"{}")
            with t.lock:
                try:
                    if self.path == "/word": t.set_word(body.get("word", ""))
                    elif self.path == "/ask" and t.word: t.ask(body.get("kind", "pair"))
                    elif self.path == "/answer" and t.word and t.question: t.answer(body)
                    elif self.path == "/keep": t.keep(body.get("id"))
                except Exception as e:
                    import traceback; traceback.print_exc(); return self.send(json.dumps(dict(t.state(), error=str(e))))
                return self.send(json.dumps(t.state()))
    srv = ThreadingHTTPServer(("127.0.0.1", port), H)          # this computer only
    print("open http://localhost:%d   (Ctrl-C to stop; words are kept in %s)" % (port, t.out)); srv.serve_forever()


def main(argv):
    kv = dict(a.split("=", 1) for a in argv if "=" in a)
    if any(a in ("-h", "--help") for a in argv): sys.exit(__doc__)
    wc.build()
    start = match.default_patch(kv.get("chain", "vane") == "vane")
    if "start" in kv: start.update(json.load(open(kv["start"])))
    out = kv.get("out", os.path.join(wc.ROOT, "build", "words"))
    serve(Teacher(out, start, int(kv.get("jobs", os.cpu_count() or 4))), int(kv.get("port", 8768)))


if __name__ == "__main__":
    main(sys.argv[1:])
