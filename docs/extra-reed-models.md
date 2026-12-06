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
  - In `VANE_EXTRA`, `models` (the model names Sound source offers, in that order; the others stay hidden
    unless a sound uses one) and `wavetable: false` (Sound source does not offer the wavetable). A build
    made around its own instrument uses these so its panel offers that instrument, not Vane's models.
  - In a model's `VANE_MODEL_INFO` entry, `playing()`: a line of HTML for Design › Playing › Voices, to say
    how the model plays several notes.

## The pack

`Source/Synth/ReedModelPack.h` has the interface. A source file in the folder registers one pack:

```cpp
static const vane::reedpack::Registrar registrar ({
    juce::StringArray { "First model", "Second model" },   // added to the Waveguide Model choices
    addParameters,                                         // its own parameters
    [] { return std::unique_ptr<vane::reedpack::Pack> (new MyPack()); },
    { { "PanelKey", "parameterId" } },                     // panel keys for those parameters
    nullptr,                                               // optional: translate its older saves
    "First model" });                                      // optional: the model a new instance starts on

extern "C" void vane_extra_models_link() {}   // required, in this same file
```

`vane_extra_models_link()` keeps the file in the plug-ins. They link Vane's shared code as a static
library, and a linker drops an object file nothing calls into: a file whose only job is a static
`Registrar` would be left out. The plug-in would then load without the pack's models, while the self
tests and renders still had them. Vane calls this function, so the file is always linked. A pack
without it fails to link.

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

## Installing beside Vane

A build with extra models has Vane's identity unless told otherwise, so installing it replaces Vane. To keep
both, give the build its own identity (CMakeLists.txt, "Identity"):

```sh
cmake -S . -B build-variant -DVANE_EXTRA_MODELS_DIR=/path/to/pack \
      -DVANE_PRODUCT_NAME="Vane Plus" -DVANE_PLUGIN_CODE=VApl -DVANE_FX_PLUGIN_CODE=VApf \
      -DVANE_BUNDLE_ID=com.example.VanePlus -DVANE_ICON_DIR=/path/to/icons \
      -DVANE_BUILD_CUSHION=OFF
```

- **Names:** `VANE_PRODUCT_NAME` names the plugin, its app and its bundles; `VANE_FX_PRODUCT_NAME`
  defaults to that name plus " FX".
- **Codes:** `VANE_PLUGIN_CODE` and `VANE_FX_PLUGIN_CODE` are the AU subtypes (four characters, at least one
  capital); JUCE derives the VST3 ids from them. `VANE_BUNDLE_ID` and `VANE_FX_BUNDLE_ID` (default: the
  bundle id plus "FX") are also the CLAP ids.
- **Data:** `VANE_DATA_FOLDER` (default: the product name) holds presets, profiles, chord sets, the panel's
  settings and takes, so the two builds keep separate libraries. Preset files are the same format: copy
  one across to open it in the other build.
- **Icon:** `VANE_ICON_DIR` holds `vane-1024.png` and `vane-128.png`.
- **Sessions:** hosts remember a plugin by its codes, so a session saved with one build opens in that build.

The page learns the name it runs under from `window.__VANE_PRODUCT__`.
