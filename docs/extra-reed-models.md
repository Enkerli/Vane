# Extra reed models

A build of Vane can add reed models of its own after MiniSax and WindCore, from a folder outside this
repository:

```bash
cmake -B build -DVANE_EXTRA_MODELS_DIR=/path/to/folder
```

Without the option, Vane has only its own models, and none of the code below does anything.

## The folder

- **`CMakeLists.txt`** defines an INTERFACE library named `vane_extra_models`. Its sources are compiled
  into every target that builds the processor (the plugins, Standalone, VanePerfRender, VaneSelfTest...),
  so the pack's registration is always present.
- **`vane_extra_models_tests`**, an optional INTERFACE library, holds self tests; it goes into VaneSelfTest only.
- **`panel.js`**, if present, is built into the plugin and run in the panel before the page's own scripts.
  It can set:
  - `window.VANE_EXTRA`: `{patch, fmt, range, intKeys, says}` for its controls' defaults, value formats,
    ranges, whole-number controls and model descriptions;
  - `window.VANE_MODEL_INFO`: each model's range and its groups of controls in Design;
  - `window.VANE_CHOICE` and `window.VANE_CTL`: labels for choices and controls.

## The pack

`Source/Synth/ReedModelPack.h` has the interface. A source file in the folder registers one pack:

```cpp
static const vane::reedpack::Registrar registrar ({
    juce::StringArray { "First model", "Second model" },   // added to the Waveguide Model choices
    addParameters,                                         // its own parameters
    [] { return std::unique_ptr<vane::reedpack::Pack> (new MyPack()); },
    { { "PanelKey", "parameterId" } },                     // panel keys for those parameters
    nullptr });                                            // optional: translate its older saves
```

A pack's models take **control frames**, not samples:

- **Posting:** the sounding voice posts breath, gate, pitch and tone settings every 32 samples, for itself
  and for each of its unison or chord voices.
- **Rendering:** the pack renders everything into the output after the voices, in time order. It can run
  one shared engine that the voices hand over (a monophonic instrument), or one engine per voice.
- **Pitch:** it arrives as the note's target pitch with bend and modulation, without Vane's glide, because
  such a model slurs by itself.
- **Fallback:** if `playable()` says no (a CPU guard, say), the voices play MiniSax instead.

## Numbering

The models are numbered after MiniSax (0) and WindCore (1), in the order the packs register. Saves
carry the model's name, so a preset made with an extra model opens on it in any build that has it. In a
build without it, the preset opens on WindCore and the player is told.
