#include "PresetManager.h"
#include "VaneIdentity.h"
#include "Synth/ReedModel.h"
#if VANE_HAS_FACTORY_PRESETS
 #include "BinaryDataPresets.h"
#endif

PresetManager::PresetManager(juce::AudioProcessorValueTreeState& a)
    : apvts(a)
{
    installFactoryPresets();
}

int PresetManager::installFactoryPresets() const
{
    int written = 0;
#if VANE_HAS_FACTORY_PRESETS
    const auto dir = getPresetsDirectory();
    for (int i = 0; i < BinaryDataPresets::namedResourceListSize; ++i)
    {
        const auto name = juce::String (BinaryDataPresets::originalFilenames[i]);
        const auto file = dir.getChildFile (name);
        if (file.existsAsFile()) continue;   // kept: it may have been edited
        int size = 0;
        const char* data = BinaryDataPresets::getNamedResource (BinaryDataPresets::namedResourceList[i], size);
        if (data == nullptr || size <= 0) continue;
        if (! dir.exists()) dir.createDirectory();
        if (file.replaceWithData (data, (size_t) size)) ++written;
    }
#endif
    return written;
}

juce::File PresetManager::getPresetsDirectory() const
{
    return juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory)
               .getChildFile(VANE_DATA_FOLDER)
               .getChildFile("Presets");
}

void PresetManager::savePreset(const juce::String& name)
{
    auto dir = getPresetsDirectory();
    if (!dir.exists())
        dir.createDirectory();

    // Stamp the name into the state so it's saved in the file AND in the live
    // state (so a DAW project that captures this state shows the right preset).
    apvts.state.setProperty("presetName", name, nullptr);

    // Presets reference the wavetable library by hash — strip the embedded bytes
    // from the saved COPY so reusing one table across presets isn't redundant.
    // (The live state keeps wavetableData, so DAW projects stay self-contained.)
    auto state = apvts.copyState();
    state.removeProperty("wavetableData", nullptr);
    vane::reedmodel::stampName(state);

    auto file = dir.getChildFile(name + fileExtension);
    auto xml  = state.createXml();
    if (xml && xml->writeTo(file)) {
        currentPresetName = name;
        noteLatest (name);
    }
}

void PresetManager::loadPreset(const juce::String& name)
{
    auto file = getPresetsDirectory().getChildFile(name + fileExtension);
    if (!file.existsAsFile())
        return;

    auto xml = juce::XmlDocument::parse(file);
    if (xml && xml->hasTagName(apvts.state.getType())) {
        if (applyState) applyState(*xml);
        else { vane::reedmodel::upgrade(*xml); apvts.replaceState(juce::ValueTree::fromXml(*xml)); }
        apvts.state.setProperty("presetName", name, nullptr);   // authoritative name
        currentPresetName = name;
        noteLatest (name);
    }
}

// ── The latest preset (see the header) ────────────────────────────────────────

juce::File PresetManager::getLatestPresetNote() const
{
    return getPresetsDirectory().getParentDirectory().getChildFile ("LastPreset.txt");
}

void PresetManager::noteLatest (const juce::String& name) const
{
    if (name.isEmpty()) return;
    const auto note = getLatestPresetNote();
    note.getParentDirectory().createDirectory();
    note.replaceWithText (name);
}

juce::StringArray PresetManager::factoryPresetNames()
{
    juce::StringArray names;
#if VANE_HAS_FACTORY_PRESETS
    for (int i = 0; i < BinaryDataPresets::namedResourceListSize; ++i)
        names.add (juce::String (BinaryDataPresets::originalFilenames[i])
                       .upToLastOccurrenceOf (fileExtension, false, true));
#endif
    return names;
}

juce::String PresetManager::chooseLatest (const juce::String& noted,
                                          const juce::Array<PresetFile>& files,
                                          const juce::StringArray& factoryNames)
{
    if (noted.isNotEmpty())
        for (const auto& f : files)
            if (f.name == noted) return noted;

    const PresetFile* newest = nullptr;
    for (const auto& f : files)
    {
        if (factoryNames.contains (f.name)) continue;
        if (newest == nullptr || f.saved > newest->saved
            || (f.saved == newest->saved && f.name < newest->name))   // a tie: the same pick each time
            newest = &f;
    }
    return newest != nullptr ? newest->name : juce::String();
}

juce::String PresetManager::getLatestPresetName() const
{
    juce::Array<PresetFile> files;
    for (const auto& f : getPresetsDirectory().findChildFiles (juce::File::findFiles, false,
                                                               juce::String ("*") + fileExtension))
        files.add ({ f.getFileNameWithoutExtension(), f.getLastModificationTime() });

    const auto note = getLatestPresetNote();
    const auto noted = note.existsAsFile() ? note.loadFileAsString().trim() : juce::String();
    return chooseLatest (noted, files, factoryPresetNames());
}

bool PresetManager::loadLatestPreset()
{
    const auto name = getLatestPresetName();
    if (name.isEmpty()) return false;
    loadPreset (name);
    return currentPresetName == name;
}

juce::var PresetManager::factsFromState(const juce::XmlElement& stateIn)
{
    juce::XmlElement state (stateIn);
    vane::reedmodel::upgrade (state);   // the model this build would play it on
    auto param = [&state] (const char* id, double fallback) {
        if (auto* p = state.getChildByAttribute ("id", id)) return p->getDoubleAttribute ("value", fallback);
        return fallback;
    };
    auto* o = new juce::DynamicObject();
    o->setProperty ("ctrl", state.getStringAttribute ("controllerName"));
    o->setProperty ("mono", param ("monoMode", 0.0) > 0.5);
    const bool reed = param ("waveguideOn", 0.0) > 0.5;
    o->setProperty ("reed", reed);
    if (reed)
    {
        const auto& n = vane::reedmodel::names();
        o->setProperty ("model", n[juce::jlimit (0, n.size() - 1, juce::roundToInt (param ("waveguideModel", 0.0)))]);
    }
    else o->setProperty ("wavetable", state.getStringAttribute ("wavetableName"));
    o->setProperty ("voice", param ("voiceTongue", 0.0) > 0.5 || juce::roundToInt (param ("voicePitch", 0.0)) != 0);
    o->setProperty ("tuning", state.getStringAttribute ("tuningSource", "mts"));
    o->setProperty ("tuningId", state.getStringAttribute ("internalTuningId"));
    return juce::var (o);
}

juce::var PresetManager::getPresetFacts(const juce::String& name) const
{
    const auto file = getPresetsDirectory().getChildFile (name + fileExtension);
    const auto when = file.getLastModificationTime();
    auto it = factsCache.find (name);
    if (it != factsCache.end() && it->second.when == when) return it->second.facts;
    juce::var facts;
    if (auto xml = juce::XmlDocument::parse (file)) facts = factsFromState (*xml);
    factsCache[name] = { when, facts };
    return facts;
}

void PresetManager::deletePreset(const juce::String& name)
{
    getPresetsDirectory().getChildFile(name + fileExtension).deleteFile();
    if (currentPresetName == name)
        currentPresetName = {};
}

bool PresetManager::importFromClipboard()
{
    auto text = juce::SystemClipboard::getTextFromClipboard();
    if (text.isEmpty()) return false;

    // Validate the XML root tag — prevents silently importing unrelated clipboard
    // content (e.g. a URL or stray text) as a preset.
    auto xml = juce::XmlDocument::parse(text);
    if (!xml || !xml->hasTagName(apvts.state.getType())) return false;

    if (applyState) applyState(*xml);
    else { vane::reedmodel::upgrade(*xml); apvts.replaceState(juce::ValueTree::fromXml(*xml)); }
    // Clear name: state is live in memory but not persisted to disk yet.
    // The editor shows "-- init --" until the user saves with a name.
    currentPresetName.clear();
    return true;
}

void PresetManager::exportToClipboard()
{
    auto state = apvts.copyState();
    vane::reedmodel::stampName(state);
    auto xml = state.createXml();
    if (xml)
        juce::SystemClipboard::copyTextToClipboard(xml->toString());
}

juce::StringArray PresetManager::getPresetNames() const
{
    juce::StringArray names;
    // Non-recursive: presets live directly in the Presets/ directory, no sub-folders.
    auto files = getPresetsDirectory()
                     .findChildFiles(juce::File::findFiles, false,
                                     juce::String("*") + fileExtension);
    for (const auto& f : files)
        names.add(f.getFileNameWithoutExtension());
    // Case-insensitive alphabetical order so "Breathy Pad" and "breathy pad" sort together.
    names.sort(false /* caseSensitive */);
    return names;
}
