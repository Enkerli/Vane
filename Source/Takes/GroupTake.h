#pragma once
// Group takes (LIBRARY_SPEC §8.5): one take folder whose lanes come from several pieces, cut from the same stretch on
// the shared clock. The piece that pressed Keep (the caller) writes the folder and its manifest, then a keep call
// inviting the members of its group; each member adds its part (lanes/<member>.json and its files, KeepAnswer.h).
// After the call's answerBy the take is closed, and the caller writes its one library item, with the members.
//
//   <MTILT>/Takes/Groups/<yyyy-mm-dd hh-mm-ss> <group or title>/   (iPad: in the App Group)
//
// Not for the audio thread.
#include "SuiteLibrary.h"
#include "KeepCall.h"

#include <juce_core/juce_core.h>
#include <algorithm>
#include <cmath>

namespace vane::grouptake
{
/** Where every group take is kept, whichever piece pressed Keep. */
inline juce::File groupsFolder()
{
    return suitelib::toFile (suitelib::shared::takesDir()).getChildFile ("Groups");
}

/** The manifest of a take folder: "<folder>.json", else take.json. */
inline juce::File manifestOf (const juce::File& dir)
{
    const auto own = dir.getChildFile (dir.getFileName() + ".json");
    return own.existsAsFile() || ! dir.getChildFile ("take.json").existsAsFile() ? own : dir.getChildFile ("take.json");
}

/** The pieces that added to a take (each lanes/<member>.json piece), in the order they answered, and their lane kinds. */
inline void membersOf (const juce::File& dir, juce::StringArray& pieces, juce::StringArray& kinds)
{
    auto files = dir.getChildFile ("lanes").findChildFiles (juce::File::findFiles, false, "*.json");
    std::sort (files.begin(), files.end(), [] (const juce::File& a, const juce::File& b) { return a.getCreationTime() < b.getCreationTime(); });
    for (const auto& f : files)
    {
        const auto a = juce::JSON::parse (f);
        const auto piece = a.getProperty ("piece", "").toString();
        if (piece.isEmpty()) continue;
        pieces.add (piece);
        if (const auto* lanes = a.getProperty ("lanes", {}).getArray())
            for (const auto& l : *lanes) kinds.addIfNotAlreadyThere (l.getProperty ("kind", "").toString());
    }
}

/** The library item for a closed group take: kind clip, format mtilt-take, with the group and its members. */
inline juce::var item (const juce::var& manifest, const juce::File& dir, const juce::String& version)
{
    juce::StringArray pieces, kinds;
    if (const auto* lanes = manifest.getProperty ("lanes", {}).getArray())
        for (const auto& l : *lanes) kinds.addIfNotAlreadyThere (l.getProperty ("kind", "").toString());
    membersOf (dir, pieces, kinds);
    kinds.removeEmptyStrings();
    const auto group = manifest.getProperty ("group", {});
    const auto piece = manifest.getProperty ("piece", "").toString();

    auto* facets = new juce::DynamicObject();
    facets->setProperty ("piece", piece);
    facets->setProperty ("seconds", std::round ((double) manifest.getProperty ("seconds", 0.0) * 10.0) / 10.0);
    facets->setProperty ("group", group.getProperty ("name", "").toString());
    juce::StringArray all { piece };
    all.addArray (pieces);
    facets->setProperty ("members", all.joinIntoString (","));
    facets->setProperty ("lanes", kinds.joinIntoString (","));
    facets->setProperty ("localOnly", true);   // your own playing: kept here, never published by the library

    auto* generator = new juce::DynamicObject();
    generator->setProperty ("app", "vane");
    if (version.isNotEmpty()) generator->setProperty ("version", version);
    auto* provenance = new juce::DynamicObject();
    provenance->setProperty ("license", "NOASSERTION");
    provenance->setProperty ("generator", juce::var (generator));
    auto* payload = new juce::DynamicObject();
    payload->setProperty ("folder", juce::String (suitelib::shared::folderForItem (dir.getFullPathName().toStdString())));
    payload->setProperty ("take", manifest);

    const auto when = juce::Time::fromISO8601 (manifest.getProperty ("when", "").toString());
    auto* o = new juce::DynamicObject();
    o->setProperty ("envelope", "enkerli-library-item");
    o->setProperty ("envelopeVersion", 1);
    o->setProperty ("id", juce::Uuid().toDashedString());
    o->setProperty ("kind", "clip");
    o->setProperty ("format", "mtilt-take");
    o->setProperty ("formatVersion", 1);
    o->setProperty ("title", manifest.getProperty ("title", group.getProperty ("name", "Group take")).toString() + ", " + when.formatted ("%Y-%m-%d %H:%M"));
    o->setProperty ("creator", "user");
    o->setProperty ("app", "vane");
    o->setProperty ("savedAt", juce::Time::getCurrentTime().toISO8601 (true));
    o->setProperty ("provenance", juce::var (provenance));
    o->setProperty ("facets", juce::var (facets));
    o->setProperty ("tags", juce::var (juce::Array<juce::var> { "take", "group" }));
    o->setProperty ("payload", juce::var (payload));
    return juce::var (o);
}

/** Closes a group take: writes its library item, once. Returns the item's file name, or empty with `error` set. */
inline juce::String close (const juce::File& dir, const juce::String& version, juce::String& error)
{
    const auto manifest = juce::JSON::parse (manifestOf (dir));
    if (! manifest.isObject()) { error = "no manifest in " + dir.getFullPathName(); return {}; }
    const auto it = item (manifest, dir, version);
    const auto when = juce::Time::fromISO8601 (manifest.getProperty ("when", "").toString());
    const auto name = "group-take-" + when.formatted ("%Y-%m-%d-%H-%M-%S") + "-"
                    + it.getProperty ("id", "").toString().removeCharacters ("-").substring (0, 8) + ".json";
    return suitelib::writeNewItem (name, it, error);
}
} // namespace vane::grouptake
