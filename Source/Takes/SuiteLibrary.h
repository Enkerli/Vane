#pragma once
// The Enkerli suite library folder: where a kept take is announced to the rest of the suite.
//
// Every plugin of the suite keeps its saves in one shared folder, one envelope file per item in items/
// (music-suite docs/LIBRARY_SPEC.md §3). It is found the same way as music-suite's
// plugins/gloriarp-dpf/core/SuiteLibrary.hpp, which writes it too, and midicurator-plugin's
// Source/SuiteLibrary.h, which reads it:
//
//   macOS, iOS  ~/Library/Application Support/Enkerli/Library   (on iOS, inside the app's or plugin's own sandbox)
//   Linux       $XDG_DATA_HOME/enkerli/library, else ~/.local/share/enkerli/library
//   Windows     %APPDATA%\Enkerli\Library
//   ENKERLI_LIBRARY_DIR, when set, wins.
//
// The take itself stays in its folder under Music/Vane/Takes, where the Finder and a DAW can see it. The
// library item only describes it (kind clip, format vane-take) and says where the folder is, so MIDIcurator,
// the Take Player and a search can find it. A save never replaces an item: an existing file is refused.
// Not for the audio thread.
#include <juce_core/juce_core.h>

namespace vane::suitelib
{

inline juce::File dirOverride;   // tests write somewhere else

inline juce::String env (const char* name) { return juce::SystemStats::getEnvironmentVariable (name, {}); }

/** The library folder (it may not exist yet). An invalid File when no home is known. */
inline juce::File libraryDir()
{
    if (dirOverride != juce::File()) return dirOverride;
    const auto over = env ("ENKERLI_LIBRARY_DIR");
    if (over.isNotEmpty() && juce::File::isAbsolutePath (over)) return juce::File (over);
   #if JUCE_WINDOWS
    const auto appdata = env ("APPDATA");
    return appdata.isEmpty() ? juce::File() : juce::File (appdata).getChildFile ("Enkerli").getChildFile ("Library");
   #elif JUCE_MAC || JUCE_IOS
    const auto home = env ("HOME");
    return home.isEmpty() ? juce::File() : juce::File (home).getChildFile ("Library/Application Support/Enkerli/Library");
   #else
    const auto xdg = env ("XDG_DATA_HOME");
    if (xdg.isNotEmpty() && juce::File::isAbsolutePath (xdg)) return juce::File (xdg).getChildFile ("enkerli").getChildFile ("library");
    const auto home = env ("HOME");
    return home.isEmpty() ? juce::File() : juce::File (home).getChildFile (".local/share/enkerli/library");
   #endif
}

inline juce::File itemsDir()
{
    const auto d = libraryDir();
    return d == juce::File() ? d : d.getChildFile ("items");
}

/** The suite's rule for an item's file name: letters, digits, '.', '-', '_', ending in .json, no leading dot. */
inline bool safeFileName (const juce::String& name)
{
    if (name.length() < 6 || name.length() > 120 || name.startsWithChar ('.') || ! name.endsWith (".json") || name.contains (".."))
        return false;
    return name.containsOnly ("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.-_");
}

/** Writes a new item file; returns its name, or an empty string with `error` set. Never replaces a file. */
inline juce::String writeNewItem (const juce::String& name, const juce::var& item, juce::String& error)
{
    if (! safeFileName (name)) { error = "not a library file name"; return {}; }
    const auto dir = itemsDir();
    if (dir == juce::File()) { error = "no home folder to keep the library in"; return {}; }
    if (! dir.createDirectory()) { error = "could not make " + dir.getFullPathName(); return {}; }
    const auto f = dir.getChildFile (name);
    if (f.exists()) { error = "the library already has " + name; return {}; }
    if (! f.replaceWithText (juce::JSON::toString (item))) { error = "could not write " + f.getFullPathName(); return {}; }
    return name;
}

/** The library item that announces a kept take: kind clip, format vane-take, the take's own take.json and its
 *  folder as the payload. Facets carry what a list shows and a search filters by. `app` is "vane" for every
 *  build (Frankensax is a Sound played in Vane, named in the sound facet). */
inline juce::var takeItem (const juce::var& takeJson, const juce::File& folder, const juce::String& version = {})
{
    const auto when = juce::Time::fromISO8601 (takeJson.getProperty ("when", "").toString());
    const auto sound = takeJson.getProperty ("sound", "").toString();
    auto* facets = new juce::DynamicObject();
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
    payload->setProperty ("folder", folder.getFullPathName());
    payload->setProperty ("take", takeJson);

    auto* o = new juce::DynamicObject();
    o->setProperty ("envelope", "enkerli-library-item");
    o->setProperty ("envelopeVersion", 1);
    o->setProperty ("id", juce::Uuid().toDashedString());
    o->setProperty ("kind", "clip");
    o->setProperty ("format", "vane-take");
    o->setProperty ("formatVersion", 1);
    o->setProperty ("title", sound + ", " + when.formatted ("%Y-%m-%d %H:%M"));
    o->setProperty ("creator", "user");
    o->setProperty ("app", "vane");
    o->setProperty ("savedAt", juce::Time::getCurrentTime().toISO8601 (true));
    o->setProperty ("provenance", juce::var (provenance));
    o->setProperty ("facets", juce::var (facets));
    o->setProperty ("tags", juce::var (juce::Array<juce::var> { "take" }));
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
