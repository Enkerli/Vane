#!/usr/bin/env python3
"""Write Clair's six sounds as Vane presets (.vanepreset), from the suite's own list.

    python3 Assets/presets/Clair/make_presets.py [path/to/mtilt-suite]

Clair EP's six sounds (Clearwater, Velvet Current, Ice Lantern, Pocket Wire, Air Choir,
Orbit Glass) come from mtilt-suite packages/clair/patches.json, the file the suite builds
from the kit (CC0). The suite is found as Vane's build finds it: the path given, else
MTILT_SUITE, else a sibling checkout named mtilt-suite or music-suite.

Each preset is Vane with its defaults and Clair as the sound source (Waveguide on, the
model named "Clair": a saved model's name wins over its number), with Clair's seventeen
numbers set. Nothing else: no rig, so a sound keeps the controller setup Vane starts with,
and the routing is today's (routingV 2), so the old fixed routes are not read.
"""
import json, os, sys
from xml.sax.saxutils import quoteattr

HERE = os.path.dirname(os.path.abspath(__file__))
VANE = os.path.normpath(os.path.join(HERE, "..", "..", ".."))

# Clair's numbers, in clair::Patch's order, and their Vane parameter ids (Source/Synth/ClairPack.h).
KEYS = ["body", "bell", "ratio", "stretch", "strike", "decay", "ring", "release", "shimmer",
        "space", "tremolo", "sustain", "slide", "press", "breath", "velocity", "trim"]

# The waveguideModel index in a build with no extra packs (MiniSax, WindCore, Clair). Only a
# fallback: Vane loads the model by the name in reedModel.
CLAIR_INDEX = 2


def suite_dir():
    cands = sys.argv[1:2] + [os.environ.get("MTILT_SUITE", ""),
                             os.path.join(VANE, "..", "mtilt-suite"), os.path.join(VANE, "..", "music-suite")]
    for c in cands:
        if c and os.path.isfile(os.path.join(c, "packages", "clair", "patches.json")):
            return c
    sys.exit("mtilt-suite with packages/clair/patches.json not found: give its path")


def write(name, patch):
    params = {"waveguideOn": 1.0, "waveguideModel": float(CLAIR_INDEX)}
    for k in KEYS:
        params["clair" + k[0].upper() + k[1:]] = float(patch[k])
    preset = f"Clair {name}"
    attrs = {"presetName": preset, "reedModel": "Clair", "routingV": "2"}
    head = " ".join(f"{k}={quoteattr(v)}" for k, v in attrs.items())
    body = "\n".join(f'  <PARAM id="{k}" value="{v}"/>' for k, v in sorted(params.items()))
    path = os.path.join(HERE, f"{preset}.vanepreset")
    with open(path, "w", encoding="utf-8") as f:
        f.write(f'<?xml version="1.0" encoding="UTF-8"?>\n\n<Vane {head}>\n{body}\n</Vane>\n')
    return path


if __name__ == "__main__":
    with open(os.path.join(suite_dir(), "packages", "clair", "patches.json"), encoding="utf-8") as f:
        sounds = json.load(f)
    for name, patch in sounds.items():
        print("wrote", os.path.relpath(write(name, patch)))
