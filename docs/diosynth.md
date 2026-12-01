# Playing Vane with a Diosynth

Measured with Manifold's probe (2026-11-28) on Alex's unit, and the fixes Vane
needed for it.

## What the Dio sends

| | |
|---|---|
| Channel | 5 (as set on the unit) |
| Breath | CC2 at 400 msg/s, **repeated on CC11** with the same value; only ≈ 86 distinct levels |
| Notes | legato: the new note-on arrives 4–7 ms *before* the old note-off |
| Pitch bend | coarse (mostly MSB steps of 3); meant as a ±2 st bend |
| Other | MIDI clock continuously; CC21, 22, 25, 26, 27 from controls not yet identified |

## In Vane

1. **Controller: Diosynth.** Pick it in Controllers (rig instance, channel
   `any` or `5`). It's a standard (non-MPE) controller: breath on CC2, Mono on.
2. **Pitch bend is 2 st now.** Vane used to treat only channel 1 as non-MPE,
   so a wind on channel 5 bent by the MPE range (48 st). The rig now marks
   every channel of an `mpe:false` instance as standard, and those notes use
   **Pitchbend Range** (`nonMPEPBRange`, 2 st). MPE controllers are
   unchanged.
3. **Keep Expression out of the VCA.** Vane's Expression CC defaults to CC11,
   and the Dio puts breath there too. Routes sum into the VCA, so
   Breath → VCA plus Expression → VCA clips at about half breath. The Dio
   presets leave every Expression route off.
4. **14-bit breath.** Vane now pairs CC n with CC n+32 (MIDI 1.0), so the
   Breath Router's 14-bit CC2 + CC34 arrives as one smooth control. Map the
   Breath route to **CC2**, never CC34. MIDI-learn now skips an LSB.

## Presets

`Assets/presets/Diosynth/` (written by `make_presets.py` from Alex's
*BasicWindSynthDioSmoothie*):

| Preset | |
|---|---|
| Dio Smoothie | the patch as played, RC glide 9 ms |
| Dio Smoothie Dry | same, no glide, a drier room |
| Dio WindCore Reed | the same routes on WindCore |

Install by copying the `.vanepreset` files to `~/Library/Vane/Presets/` on macOS
(JUCE's user application data folder is `~/Library` there), or the `Vane/Presets`
folder under the user application data directory elsewhere (`~/.config` on Linux,
`AppData/Roaming` on Windows).

## Smoother breath: Flue in front

The Dio's breath steps are audible on breath-to-filter patches. The simplest fix is
**[Flue](https://github.com/Enkerli/Flue)**, the breath and bite MIDI effect (AU MIDI FX, VST3, CLAP),
on the same track as Vane and before it (Logic: the MIDI FX slot; Bitwig: a note FX before the
instrument). It starts on its Diosynth preset:
- **Breath:** smoothed and dequantized, then sent as 14-bit CC2 (Vane reads it as one control).
- **The CC11 copy:** dropped, so Expression routes can stay as they are.
- **Fingering flubs:** held back by the key delay (30 ms is a good start), with legato kept legato.
- **Bite:** shaped into pitch bend, with a rest point, deadzone, curve and range. Use range 2 to match Vane's 2 st for standard controllers.

A session that worked (Bitwig, 2026-11-29) used these Flue settings:
- key delay 30 ms, flubs under 40 ms;
- bend ±1.3 st, deadzone 0.175, curve 2.65.

Without a plugin host, the suite's **Breath Router** page (`music-suite/examples/breath-router`) does the
same between the Dio and an IAC bus. Flue's panel *is* that page.

The Dio's MIDI channel is set on the instrument. It was measured on 5, then seen on 1, so the rig's
**ch any** is the safe choice.
