#pragma once
// Cushion's factory presets: rooms of the same kind (wood, carpet, fabric) from a practice booth to a softened
// chapel, and a few uses (a section's glue, a soloist's halo, a send). The plugin offers them as its programs,
// so a host's preset menu lists them (AUM, Logic, a DAW's factory presets), and the panel's PRESET menu too.
// Each is a whole cushion::Params (MIX included; the engine is always the live reverb). Starting points, written
// from the knobs' meanings and the measurements (docs/DESIGN.md), not yet judged by ear.
#include "CushionReverb.h"

namespace cushion::presets
{
struct Preset
{
    const char* name;   // ASCII (a host shows it)
    const char* what;   // one line for the panel's hint
    Params p;
};

//                                     mix    size  decay  low   warmth air   early diff  pre   motion width tone  seed
inline const Preset kAll[] = {
    { "Rehearsal room", "the default: a small woody room with carpet and fabric panels.",
      { 0.30f, 0.50f, 1.10f, 0.90f, 0.60f, 1.00f, 0.70f, 0.60f, 6.0f, 0.35f, 0.80f, 0.50f, 1 } },
    { "Practice booth", "a padded booth: close walls, a short and dark answer.",
      { 0.22f, 0.10f, 0.45f, 0.80f, 0.70f, 0.90f, 0.80f, 0.50f, 2.0f, 0.25f, 0.60f, 0.50f, 1 } },
    { "Small studio", "a treated room, a little air around a close sound.",
      { 0.20f, 0.30f, 0.70f, 0.85f, 0.65f, 1.00f, 0.60f, 0.60f, 4.0f, 0.30f, 0.70f, 0.50f, 3 } },
    { "Large rehearsal room", "the same room, bigger: a band room with wood panels.",
      { 0.30f, 0.85f, 1.60f, 0.90f, 0.55f, 1.00f, 0.65f, 0.65f, 12.0f, 0.40f, 0.90f, 0.50f, 1 } },
    { "Softened chapel", "a long, wide room, its stone hidden behind curtains.",
      { 0.32f, 1.00f, 2.60f, 1.00f, 0.45f, 1.10f, 0.50f, 0.75f, 20.0f, 0.50f, 1.00f, 0.55f, 5 } },
    { "Felt-lined", "fabric everywhere: the highs and the air die early, the tail is dark.",
      { 0.30f, 0.50f, 1.20f, 0.80f, 0.90f, 0.70f, 0.55f, 0.80f, 6.0f, 0.35f, 0.80f, 0.35f, 1 } },
    { "Bright wood", "less carpet, more wood: the highs linger, the walls are clearer.",
      { 0.28f, 0.55f, 1.20f, 0.85f, 0.30f, 1.10f, 0.75f, 0.50f, 8.0f, 0.35f, 0.85f, 0.62f, 2 } },
    { "Section glue", "mostly the near walls, little tail: a section heard in one place.",
      { 0.18f, 0.40f, 0.80f, 0.85f, 0.60f, 1.00f, 0.90f, 0.70f, 3.0f, 0.30f, 0.90f, 0.50f, 1 } },
    { "Soloist's halo", "the attack left clear (a late answer, few reflections), a wide tail behind it.",
      { 0.25f, 0.70f, 1.80f, 0.85f, 0.60f, 1.00f, 0.35f, 0.80f, 30.0f, 0.45f, 1.00f, 0.50f, 4 } },
    { "Rehearsal room (send)", "the default room, all wet: for a send or an aux bus.",
      { 1.00f, 0.50f, 1.10f, 0.90f, 0.60f, 1.00f, 0.70f, 0.60f, 6.0f, 0.35f, 0.80f, 0.50f, 1 } },
};

inline constexpr int kCount = (int) (sizeof (kAll) / sizeof (kAll[0]));
} // namespace cushion::presets
