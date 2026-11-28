#!/usr/bin/env python3
"""Write the Diosynth presets (.vanepreset) from one base patch plus variants.

    python3 Assets/presets/Diosynth/make_presets.py

The base is Alex's "BasicWindSynthDioSmoothie" (2026-11-28), kept value for
value. Only non-default parameters are listed: on load, Vane's APVTS
replaceState() resets any parameter missing from the file to its default,
which is also what the empty <PARAM id="..."/> entries in a saved preset mean.

What makes these "Dio-friendly" (docs/diosynth.md has the why):
  · controller = Diosynth, a standard (non-MPE) rig instance, so its pitch bend
    means nonMPEPBRange (2 st), not the MPE 48 st;
  · breath alone drives the VCA. The Dio repeats breath on CC11, Vane's default
    Expression CC, so every Expression route stays off (otherwise the VCA sees
    breath twice and clips at half breath);
  · mono, breath on CC2.
"""
import json, os
from xml.sax.saxutils import quoteattr

HERE = os.path.dirname(os.path.abspath(__file__))

BASE = {
    "breathVCACurve": 0.0, "breathVCAamt": 1.0, "chorusDepth": 0.0, "chorusRate": 0.5,
    "exprVCACurve": 0.0, "exprVCAamt": 1.0, "filterCutoff": 469.6696166992188, "filterMode": 0.0,
    "filterRes": 0.1633315086364746, "flangeDepth": 0.0, "flangeRate": 0.300000011920929,
    "glideTime": 9.0, "inharmAmt": 0.0, "macroBreathCC": 2.0, "macroBreathSrc": 0.0,
    "macroExprCC": 11.0, "macroExprSrc": 0.0, "masterTune": 0.0, "monoMode": 1.0, "noiseType": 0.0,
    "nonMPEPBRange": 2.0, "oscDetune": 0.0, "oscFoldAmt": 0.0, "oscMorphPos": 1.0, "oscNoiseMix": 0.0,
    "oscPulseWidth": 0.5, "outputLevel": 0.7999999523162842, "pitchbendRange": 48.0,
    "pressVCACurve": 0.0, "pressVCAamt": 0.5,
    # legacy fixed routes (kept as saved; current presets read the modSlot* set below)
    "slot0Amt": 0.8999999761581421, "slot0Curve": 0.0, "slot0Dst": 0.0, "slot0Src": 0.0,
    "slot1Amt": 0.9770637154579163, "slot1Curve": 1.0, "slot1Dst": 1.0, "slot1Src": 1.0,
    "slot2Amt": 0.2000000029802322, "slot2Curve": 1.0, "slot2Dst": 0.0, "slot2Src": 0.0,
    "slot3Amt": 0.25, "slot3Curve": 1.0, "slot3Dst": 0.0, "slot3Src": 0.0,
    "slot4Amt": 0.6609858870506287, "slot4Curve": 1.0, "slot4Dst": 2.0, "slot4Src": 1.0,
    "slot5Amt": 0.1500000059604645, "slot5Curve": 1.0, "slot5Dst": 0.0, "slot5Src": 0.0,
    **{f"slot{n}{k}": 0.0 for n in (6, 7, 8, 9, 10, 11) for k in ("Amt", "Curve", "Dst", "Src")},
    "stereoWidth": 0.0, "unisonCount": 0.0, "unisonDetune": 9.999999046325684,
    "veloCutoffAmt": 0.1500000059604645, "veloCutoffCurve": 0.0, "velocityMix": 0.0,
    "breathCutoffAmt": 0.25, "breathResAmt": 0.1500000059604645, "cc74CutoffAmt": 0.8999999761581421,
    "glideCurve": 2.0, "glideMode": 1.0,
    # mod slots (0 is the default Breath -> VCA 1.0; 4 is Breath -> Cutoff exp at 1.0)
    "modSlot1_amt": 0.2999999523162842, "modSlot1_dst": 10.0, "modSlot1_en": 1.0, "modSlot1_scale": 0.0, "modSlot1_src": 1.0,
    "modSlot2_amt": 0.0, "modSlot2_en": 1.0, "modSlot2_scale": 0.0, "modSlot2_src": 0.0,
    "modSlot3_amt": 0.0, "modSlot3_dst": 0.0, "modSlot3_en": 1.0, "modSlot3_scale": 0.0, "modSlot3_src": 0.0,
    "modSlot4_amt": 1.0, "modSlot4_en": 1.0, "modSlot4_scale": 0.0,
    **{f"modSlot{n}_{k}": v for n in (5, 6, 8) for k, v in
       (("amt", 0.0), ("curve", 0.0), ("dst", 0.0), ("en", 1.0), ("scale", 0.0), ("src", 0.0))},
    "modSlot7_amt": 0.1499999761581421, "modSlot7_src": 1.0,
    "modSlot9_amt": 0.2027732133865356, "modSlot9_dst": 1.0, "modSlot9_en": 1.0, "modSlot9_scale": 0.0, "modSlot9_src": 6.0,
    "modSlot10_amt": 0.0, "modSlot10_curve": 0.0, "modSlot10_dst": 0.0, "modSlot10_src": 0.0,
    "modSlot11_amt": 0.0, "modSlot11_dst": 0.0, "modSlot11_src": 0.0,
    "oscFold": 0.0, "oscPW": 0.5, "pressCutoffAmt": 0.2000000029802322,
    "roomMix": 0.8147072196006775, "roomSize": 0.9204704165458679,
    "slideFoldAmt": 0.0, "slideInharmAmt": 0.0, "slideNoiseAmt": 0.0,
    "transientChoice": 9.0, "transientDamping": 0.8652219176292419, "transientDecay": 34.54987716674805,
    "transientDynamics": 1.0, "transientMorph": 34.71696090698242, "transientResonate": 0.8865372538566589,
    "transientVariation": 0.8085868954658508, "unisonMode": 1.0, "unisonVoices": 0.0,
}

ANCHORS = {f"modSlot{n}_anchors": "0.5000,0.5000;" for n in (1, 2, 3, 5, 6, 8, 9)}
ANCHORS["modSlot4_anchors"] = "0.5000,0.2700;"

RIG = {"instances": [{"ctrl": "Diosynth", "mode": "", "notes": True, "mod": True, "ch": "any"}]}

PRESETS = {
    # Alex's patch as played, glide on (RC, 9 ms).
    "Dio Smoothie": {},
    # Same, no glide (the clean test case), and a drier room.
    "Dio Smoothie Dry": {"glideTime": 0.0, "roomMix": 0.35},
    # The same routes on WindCore (Waveguide on, model 1). Breath still opens the
    # cutoff; WindCore takes breath as its own embouchure, so the patch speaks
    # from nothing and brightens with breath.
    "Dio WindCore Reed": {"waveguideOn": 1.0, "waveguideModel": 1.0, "glideTime": 0.0, "roomMix": 0.45},
}


def write(name, overrides):
    params = {**BASE, **overrides}
    attrs = {"chordSeqs": "3,7;7,12,10;5,9", "presetName": name, "controllerName": "Diosynth",
             "rig": json.dumps(RIG, separators=(",", ":")), **ANCHORS}
    head = " ".join(f"{k}={quoteattr(v)}" for k, v in attrs.items())
    body = "\n".join(f'  <PARAM id="{k}" value="{v}"/>' for k, v in sorted(params.items()))
    path = os.path.join(HERE, f"{name}.vanepreset")
    with open(path, "w", encoding="utf-8") as f:
        f.write(f'<?xml version="1.0" encoding="UTF-8"?>\n\n<Vane {head}>\n{body}\n</Vane>\n')
    return path


if __name__ == "__main__":
    for name, over in PRESETS.items():
        print("wrote", os.path.relpath(write(name, over)))
