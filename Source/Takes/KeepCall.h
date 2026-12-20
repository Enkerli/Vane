#pragma once
// The keep call: how one piece's Keep asks the others to keep the same stretch of time into the same take.
//
// When a piece has written a take, it leaves a small call in the suite library folder (SuiteLibrary.h):
//
//   <library>/calls/keep-<yyyy-mm-dd-hh-mm-ss>-<id>.json
//   { "format": "mtilt-keep-call", "formatVersion": 1, "id": "...", "piece": "vane", "when": "<ISO 8601>",
//     "take": "<the take folder's full path>", "clock": "steady", "start": <ns>, "end": <ns> }
//
// start and end are on the shared clock (ClockMarks.h): the same moments for every piece on this computer.
// Any piece that keeps a rolling memory (Cushion) looks for calls about ten times a second, cuts the same
// stretch out of its own memory and adds its lanes to the take folder as an add-on, lanes/<piece>.json, with its
// files beside the take's manifest. It never touches the manifest, so pieces answering at once can't overwrite each other.
// No piece talks to another directly: the folder is the meeting point, which works whether the pieces run in one
// host process or several. On iPadOS each app and plugin has its own folder until the suite has an App Group,
// so a call reaches only the pieces inside the same sandbox.
//
// Calls are kept a day: whoever writes one clears the older ones. Not for the audio thread.
#include "SuiteLibrary.h"
#include "ClockMarks.h"

#include <juce_core/juce_core.h>
#include <vector>

namespace vane::keepcall
{
inline juce::File callsDir()
{
    const auto d = suitelib::libraryDir();
    return d == juce::File() ? d : d.getChildFile ("calls");
}

struct Call
{
    juce::String id, piece;
    juce::File take;
    int64_t start = 0, end = 0;   // ns on the shared clock
    juce::Time when;
};

/** Leaves a call for the take in `takeFolder` (start, end: the shared clock). Returns the call's id, or an empty
 *  string with `error` set. */
inline juce::String write (const juce::File& takeFolder, int64_t start, int64_t end, const juce::String& piece, juce::String& error)
{
    const auto dir = callsDir();
    if (dir == juce::File()) { error = "no home folder to keep the library in"; return {}; }
    if (! dir.createDirectory()) { error = "could not make " + dir.getFullPathName(); return {}; }
    // clear calls older than a day
    for (const auto& f : dir.findChildFiles (juce::File::findFiles, false, "keep-*.json"))
        if (f.getLastModificationTime() < juce::Time::getCurrentTime() - juce::RelativeTime::days (1)) f.deleteFile();

    const auto now = juce::Time::getCurrentTime();
    const auto id = juce::Uuid().toDashedString();
    auto* o = new juce::DynamicObject();
    o->setProperty ("format", "mtilt-keep-call");
    o->setProperty ("formatVersion", 1);
    o->setProperty ("id", id);
    o->setProperty ("piece", piece);
    o->setProperty ("when", now.toISO8601 (true));
    o->setProperty ("take", takeFolder.getFullPathName());
    o->setProperty ("clock", "steady");
    o->setProperty ("start", (juce::int64) start);
    o->setProperty ("end", (juce::int64) end);
    const auto name = "keep-" + now.formatted ("%Y-%m-%d-%H-%M-%S") + "-" + id.removeCharacters ("-").substring (0, 8) + ".json";
    // written beside, then renamed: a reader never sees half a call
    const auto tmp = dir.getChildFile ("." + name + ".tmp"), f = dir.getChildFile (name);
    if (! tmp.replaceWithText (juce::JSON::toString (juce::var (o))) || ! tmp.moveFileTo (f)) { tmp.deleteFile(); error = "could not write " + f.getFullPathName(); return {}; }
    return id;
}

/** A call file read back; false when it isn't one (or names no take folder with a manifest in it). */
inline bool read (const juce::File& f, Call& c)
{
    const auto j = juce::JSON::parse (f);
    if (j.getProperty ("format", "").toString() != "mtilt-keep-call" || (int) j.getProperty ("formatVersion", 0) != 1) return false;
    if (j.getProperty ("clock", "").toString() != "steady") return false;
    const auto path = j.getProperty ("take", "").toString();
    if (path.isEmpty() || ! juce::File::isAbsolutePath (path)) return false;
    c.take = juce::File (path);
    // Its manifest: named after the folder (Vane since 2026-12-20, and any piece that follows), or take.json.
    if (! c.take.isDirectory() || ! (c.take.getChildFile (c.take.getFileName() + ".json").existsAsFile()
                                     || c.take.getChildFile ("take.json").existsAsFile())) return false;
    c.id = j.getProperty ("id", "").toString();
    c.piece = j.getProperty ("piece", "").toString();
    c.start = (juce::int64) j.getProperty ("start", 0);
    c.end = (juce::int64) j.getProperty ("end", 0);
    c.when = juce::Time::fromISO8601 (j.getProperty ("when", "").toString());
    return c.id.isNotEmpty() && c.end > c.start;
}

/** The calls left in the last `minutes`, oldest first. */
inline std::vector<Call> recent (double minutes = 5.0)
{
    std::vector<Call> out;
    const auto dir = callsDir();
    if (dir == juce::File() || ! dir.isDirectory()) return out;
    const auto since = juce::Time::getCurrentTime() - juce::RelativeTime::minutes (minutes);
    auto files = dir.findChildFiles (juce::File::findFiles, false, "keep-*.json");
    files.sort();   // (by name: by time)
    for (const auto& f : files)
    {
        if (f.getLastModificationTime() < since) continue;
        Call c;
        if (read (f, c)) out.push_back (c);
    }
    return out;
}

/** A file name in `folder` that isn't taken yet: "<stem><ext>", else "<stem>-2<ext>", "<stem>-3<ext>"... */
inline juce::File freeName (const juce::File& folder, const juce::String& stem, const juce::String& ext)
{
    auto f = folder.getChildFile (stem + ext);
    for (int i = 2; f.exists() && i < 100; ++i) f = folder.getChildFile (stem + "-" + juce::String (i) + ext);
    return f;
}
} // namespace vane::keepcall
