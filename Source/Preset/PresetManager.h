#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include <functional>
#include <map>

// Saves and loads named presets to/from disk as XML files.
//
// Storage: ~/Library/Vane/Presets/<name>.vanepreset
//          (juce::File::userApplicationDataDirectory / "Vane" / "Presets")
//
// Format: the raw APVTS ValueTree serialised to XML — identical to what
// getStateInformation() already produces, so the files are portable and
// human-readable.
//
// Thread model: all public methods must be called from the message thread.
// loadPreset() calls apvts.replaceState() which is not audio-thread safe.
class PresetManager
{
public:
    static constexpr const char* fileExtension = ".vanepreset";

    explicit PresetManager(juce::AudioProcessorValueTreeState& apvts);

    // Save the current APVTS state under this name (overwrites if it exists).
    void savePreset(const juce::String& name);

    // Load a preset by name.  No-op if the file does not exist.
    void loadPreset(const juce::String& name);

    // Delete a preset file.  currentPresetName is cleared if it matched.
    void deletePreset(const juce::String& name);

    // ── The latest preset ─────────────────────────────────────────────────────
    // The app reopens on what it last played (JUCE's standalone keeps its own state).
    // A new plug-in instance has no such memory, so every load or save of a preset,
    // in the app or in any plug-in instance, notes its name in LastPreset.txt beside
    // the Presets folder, and a new instance starts on it (VaneProcessor's constructor).
    // A host's saved session still wins: its setStateInformation comes after and
    // replaces the whole state. Restoring a session or a clipboard import notes nothing.
    //
    // getLatestPresetName(): the noted preset if its file is still there; otherwise
    //   the most recently saved preset of the user's own (factory files left out, as
    //   their dates are only when they were installed); otherwise empty (defaults).
    // loadLatestPreset(): loads it. Returns false when there is none.
    juce::String getLatestPresetName() const;
    bool loadLatestPreset();
    juce::File getLatestPresetNote() const;

    // The choice itself, apart from the disk, for the tests: the noted name if it is
    // among the files, else the newest file not named in factoryNames, else empty.
    struct PresetFile { juce::String name; juce::Time saved; };
    static juce::String chooseLatest (const juce::String& noted,
                                      const juce::Array<PresetFile>& files,
                                      const juce::StringArray& factoryNames);

    // Alphabetically sorted list of all preset names (without extension).
    juce::StringArray getPresetNames() const;

    juce::File getPresetsDirectory() const;

    // The presets compiled in (VANE_FACTORY_PRESETS_DIR): each written into the presets
    // folder if it isn't there. Returns how many were written; none in a build without them.
    int installFactoryPresets() const;

    // What the panel's Sounds list needs to sort and describe a preset without loading it: its
    // controller, mono or poly, reed model or wavetable, voice input, tuning source. Read from the
    // file and kept until the file changes.
    juce::var getPresetFacts(const juce::String& name) const;
    static juce::var factsFromState(const juce::XmlElement& state);

    // The name of the last saved/loaded preset.  Falls back to the persisted
    // "presetName" state property so it survives a fresh instance (DAW reload),
    // where the member starts empty.
    juce::String getCurrentPresetName() const {
        if (currentPresetName.isNotEmpty()) return currentPresetName;
        return apvts.state.getProperty ("presetName", juce::String()).toString();
    }

    // ── Clipboard transfer ────────────────────────────────────────────────────
    // Both methods work via Universal Clipboard on Apple devices sharing the
    // same iCloud account — no USB or AirDrop setup required.
    //
    // importFromClipboard(): reads clipboard text, parses as Vane XML, and
    //   calls apvts.replaceState().  Returns true on success.  currentPresetName
    //   is cleared (state is live but not yet saved to disk).
    //   On iOS 14+, the OS shows a one-time "allow paste" permission prompt.
    //
    // exportToClipboard(): serialises the current APVTS state to XML and copies
    //   it to the clipboard.  On macOS the user can pipe to a .vanepreset file:
    //     pbpaste > ~/Library/Vane/Presets/MyPreset.vanepreset
    bool importFromClipboard();
    void exportToClipboard();

    // Set by the processor: applies a whole state (parameters + tuning, wavetable,
    // curves...). Without it, loads fall back to replacing the parameter state only.
    std::function<void (const juce::XmlElement&)> applyState;

private:
    void noteLatest (const juce::String& name) const;
    static juce::StringArray factoryPresetNames();

    juce::AudioProcessorValueTreeState& apvts;
    juce::String currentPresetName;
    struct Facts { juce::Time when; juce::var facts; };
    mutable std::map<juce::String, Facts> factsCache;   // message thread only
};
