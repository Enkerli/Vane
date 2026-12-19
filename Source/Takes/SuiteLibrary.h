#pragma once
// The Enkerli suite library folder: where a kept take is announced to the rest of the suite.
//
// Every piece of the suite keeps its saves in one shared folder, one envelope file per item in items/
// (music-suite docs/LIBRARY_SPEC.md §3). Where it is and how a file goes in are the suite's shared rules,
// Source/SuiteLibrary.hpp: a byte-identical copy of music-suite packages/library/native/SuiteLibrary.hpp,
// which the GloriArp and Consort plugins and the MIDIcurator and ProgGenie plugins use too:
//
//   macOS, iOS  ~/Library/Application Support/MTILT/Library   (on iPad, inside the suite's App Group once
//               useAppGroup() finds it, otherwise inside the app's or plugin's own sandbox)
//   Linux       $XDG_DATA_HOME/mtilt/library, else ~/.local/share/mtilt/library
//   Windows     %APPDATA%\MTILT\Library
//   ENKERLI_LIBRARY_DIR, when set, wins; a folder set in code (setLibraryDir, for tests) wins over that.
//
// The take itself stays in its folder under Music/Vane/Takes, where the Finder and a DAW can see it. The
// library item only describes it (kind clip, format vane-take) and says where the folder is, so MIDIcurator,
// the Take Player and a search can find it. A save never replaces an item: an existing file is refused.
// Not for the audio thread.
#include <juce_core/juce_core.h>

#include "../SuiteLibrary.hpp"

namespace vane::suitelib
{

namespace shared = enkerli::suitelib;

inline juce::File toFile (const shared::fs::path& p)
{
    if (p.empty()) return {};
    const auto u = p.u8string();
    return juce::File (juce::String::fromUTF8 (reinterpret_cast<const char*> (u.c_str())));
}

/** Keeps the library in this folder instead (tests); an invalid File goes back to the usual place. */
inline void setLibraryDir (const juce::File& dir)
{
    shared::setLibraryDir (dir == juce::File() ? shared::fs::path() : shared::fs::path (dir.getFullPathName().toStdString()));
}

/** On iPad, keeps the library in the suite's App Group (ENKERLI_APP_GROUP), the folder every suite app and its
    AUv3 share, and copies in any items this app kept in its own folder before. Elsewhere, or when the group's
    folder is not there (an unsigned build, an App ID without the group), it changes nothing and returns false,
    so the library stays in the app's own folder. The processor calls it once, before anything reads the library. */
inline bool useAppGroup()
{
   #if JUCE_IOS && defined (ENKERLI_APP_GROUP)
    static const bool inUse = []
    {
        const auto container = juce::File::getContainerForSecurityApplicationGroupIdentifier (ENKERLI_APP_GROUP);
        if (! container.isDirectory())
            return false;
        const auto own = shared::itemsDir();
        shared::setSharedContainer (container.getFullPathName().toStdString());
        shared::copyNewItemsFrom (own);
        return true;
    }();
    return inUse;
   #else
    return false;
   #endif
}

/** The library folder (it may not exist yet). An invalid File when no home is known. */
inline juce::File libraryDir() { return toFile (shared::libraryDir()); }
inline juce::File itemsDir()   { return toFile (shared::itemsDir()); }

/** The suite's rule for an item's file name: letters, digits, '.', '-', '_', ending in .json, no leading dot. */
inline bool safeFileName (const juce::String& name) { return shared::safeFileName (name.toStdString()); }

/** Writes a new item file; returns its name, or an empty string with `error` set. Never replaces a file. */
inline juce::String writeNewItem (const juce::String& name, const juce::var& item, juce::String& error)
{
    std::string why;
    if (! shared::writeNewItem (name.toStdString(), juce::JSON::toString (item).toStdString(), why))
    {
        error = juce::String::fromUTF8 (why.c_str());
        return {};
    }
    return name;
}

/** The library item that announces a kept take: kind clip, format vane-take, the take's own take.json and its
 *  folder as the payload. Facets carry what a list shows and a search filters by. `app` is "vane" for every
 *  build, since every build reads and writes the same formats; `product` names the build that kept it
 *  ("Vane", or "Frankensax": Vane built with the private reed models under its own name, VANE_DATA_FOLDER),
 *  in a facet, a tag and the title, so a Frankensax take is findable as one and not only by its Sound's name. */
inline juce::var takeItem (const juce::var& takeJson, const juce::File& folder, const juce::String& version = {},
                           const juce::String& product = "Vane")
{
    const auto when = juce::Time::fromISO8601 (takeJson.getProperty ("when", "").toString());
    const auto sound = takeJson.getProperty ("sound", "").toString();
    const bool otherBuild = product.isNotEmpty() && product != "Vane";
    auto* facets = new juce::DynamicObject();
    facets->setProperty ("product", product.isNotEmpty() ? product : juce::String ("Vane"));
    facets->setProperty ("sound", sound);
    facets->setProperty ("seconds", std::round ((double) takeJson.getProperty ("seconds", 0.0) * 10.0) / 10.0);
    facets->setProperty ("bpm", std::round ((double) takeJson.getProperty ("bpm", 120.0) * 100.0) / 100.0);
    facets->setProperty ("tempoFrom", takeJson.getProperty ("tempoFrom", "default"));
    if (takeJson.hasProperty ("timeSignature")) facets->setProperty ("meter", takeJson.getProperty ("timeSignature", ""));
    facets->setProperty ("notes", (int) takeJson.getProperty ("notes", 0));
    facets->setProperty ("audio", true);
    facets->setProperty ("localOnly", true);   // your own playing: kept here, never published by the library

    auto* generator = new juce::DynamicObject();
    generator->setProperty ("app", "vane");
    if (version.isNotEmpty()) generator->setProperty ("version", version);
    auto* provenance = new juce::DynamicObject();
    provenance->setProperty ("license", "NOASSERTION");
    provenance->setProperty ("generator", juce::var (generator));

    auto* payload = new juce::DynamicObject();
    // "~/…" rather than /Users/<name>/…: the item travels (iCloud, a shared zip, a bug report), and the
    // account name shouldn't go with it. Readers resolve "~/" (shared::findTakeFolder). Audit 2026-12-13, finding 2.
    payload->setProperty ("folder", juce::String (shared::folderForItem (folder.getFullPathName().toStdString())));
    payload->setProperty ("take", takeJson);

    auto* o = new juce::DynamicObject();
    o->setProperty ("envelope", "enkerli-library-item");
    o->setProperty ("envelopeVersion", 1);
    o->setProperty ("id", juce::Uuid().toDashedString());
    o->setProperty ("kind", "clip");
    o->setProperty ("format", "vane-take");
    o->setProperty ("formatVersion", 1);
    o->setProperty ("title", (otherBuild ? product + ": " : juce::String()) + sound + ", " + when.formatted ("%Y-%m-%d %H:%M"));
    o->setProperty ("creator", "user");
    o->setProperty ("app", "vane");
    o->setProperty ("savedAt", juce::Time::getCurrentTime().toISO8601 (true));
    o->setProperty ("provenance", juce::var (provenance));
    o->setProperty ("facets", juce::var (facets));
    juce::Array<juce::var> tags { "take" };
    if (otherBuild) tags.add (product.toLowerCase());
    o->setProperty ("tags", juce::var (tags));
    o->setProperty ("payload", juce::var (payload));
    return juce::var (o);
}

/** "vane-take-2026-12-12-14-03-05-1a2b3c4d.json": the take's time, then the start of the item's id. */
inline juce::String takeFileName (const juce::var& item, const juce::var& takeJson)
{
    const auto when = juce::Time::fromISO8601 (takeJson.getProperty ("when", "").toString());
    return "vane-take-" + when.formatted ("%Y-%m-%d-%H-%M-%S") + "-"
         + item.getProperty ("id", "").toString().removeCharacters ("-").substring (0, 8) + ".json";
}

} // namespace vane::suitelib
