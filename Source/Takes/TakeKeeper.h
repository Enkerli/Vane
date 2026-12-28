#pragma once
#include "VaneIdentity.h"
#include "SuiteLibrary.h"
#include "KeepCall.h"
#include "KeepAnswer.h"
#include "GroupTake.h"
// The take keeper: Vane remembers the last two minutes of what it heard (MIDI, as it arrived after anything
// in front of it such as Flue) and what it played (its audio output), so a phrase can be kept after it was
// played. Keep writes a take: the MIDI, the audio and the settings that made it.
//
//   <Music>/Vane/Takes/<date time> <Sound>/   (iPad: <App Group>/Takes/Vane/..., else <Documents>/Takes/...)
//   Each file is named after the folder ("<date time> <Sound>.mid" and so on, since 2026-12-20), so a file
//   that leaves its folder still says which take it is; below, "take" stands for that name. Takes kept
//   before then use take.mid, take.wav, take.vanepreset and take.json, and still open (takeFile()).
//     take.mid         the MIDI as it arrived, as a type-0 file; it starts with a marker naming the Sound,
//                      at the host's tempo when it has one (else 120 bpm) and its time signature if it has
//                      one, its times matching take.wav
//     take.wav         Vane's output, 16-bit stereo, at the session's sample rate
//     take.vanepreset  the Sound as the take starts (a preset: loads anywhere a preset does)
//     sounds/          when the Sound changed during the take (another preset, or an edit): each one, as
//                      "<nn> <m-ss> <Sound>.vanepreset", also marked in take.mid where it happened
//     take.json        what the take is: Sound, length, when, the files, the Sounds and when they start
//
// Then Keep announces the take to the suite library (SuiteLibrary.h): one small item, kind clip, format
// vane-take, with take.json and the folder's path, so MIDIcurator, the Take Player and a search can find it.
// The files stay where they are. A take is kept even when the library can't be written; take.json's answer
// then says why ("libraryError"), else names the item ("libraryItem").
//
// "The last phrase" is everything since a note started after at least two seconds without notes, until the
// last sound (plus a short tail), at most the buffer. Threads: the audio thread writes the rings; keep() runs
// on the message thread, copies what it needs while the audio thread keeps writing ahead of it, and writes
// the files on a background thread.
//
// Once a take is written, Keep also leaves a keep call (KeepCall.h) for the stretch it kept, on the shared clock
// (ClockMarks.h), so a piece after Vane that keeps its own memory (Cushion) adds its lanes to the same take:
// Cushion's wet and dry sound. take.json's answer names the call ("keepCall"), else says why there is none
// ("keepCallError").
//
// Group takes (LIBRARY_SPEC §8.5, GroupTake.h). With a Group set, Keep writes a group take instead:
//   <MTILT>/Takes/Groups/<date time> <group>/  with "<folder>.json" (an mtilt-take manifest naming the group),
//   "<folder>.mid" (type 1: tempo in track 0, the MIDI in track 1), "<folder>.wav", state/<piece>/ (the Sounds),
//   then a call inviting the group's members, open for 20 s after the take's end. The library item is written
//   once the take has closed (closeDue(), from the message thread).
// And Vane answers other pieces' group calls as a member (answer()): the same stretch out of its memory, as
//   "<folder> <member>.mid" and ".wav", state/<member>/, and lanes/<member>.json, where <member> is "vane" or
//   "frankensax" (numbered when several answer: "frankensax-2"). Only the lanes that hold something are listed;
//   a member that heard and played nothing adds nothing.
#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_core/juce_core.h>
#include <atomic>
#include <cmath>
#include <cstdlib>
#include <deque>
#include <functional>
#include <thread>
#include <vector>

namespace vane
{
class TakeKeeper
{
    // (first: the member functions below use them)
    struct MidiEvent { int64_t pos = 0; uint8_t size = 0; uint8_t bytes[3] {}; };
    struct SoundAt { int64_t pos = 0; juce::String name, state; bool edit = false; };
    struct Take { int64_t startNs = 0, endNs = 0; bool clockKnown = false; double sr = 48000.0, bpm = 120.0; int meterNum = 0, meterDen = 0; bool fromHost = false; int64_t start = 0; int frames = 0; std::vector<int16_t> audio; std::vector<MidiEvent> midi;
                  juce::String sound, state; juce::Time when; std::vector<SoundAt> sounds; };   // sounds: pos from the take's start

public:
    static constexpr double kSeconds = 120.0;                 // audio and MIDI kept (memory: ~23 MB at 48 kHz)
    static constexpr int    kMidiEvents = 1 << 16;

    void prepare (double sampleRate)
    {
        sr = sampleRate > 0 ? sampleRate : 48000.0;
        cap = (int64_t) (kSeconds * sr);
        audio.assign ((size_t) cap * 2, 0);
        midiRing.assign (kMidiEvents, {});
        total.store (0); midiCount.store (0); notesHeld = 0;
        lastActive.store (-(int64_t) (10 * sr)); phraseStart.store (0);
        sounds.clear();
        clock.reset (sr);
    }

    // Message thread: the Sound playing from now on (a preset just loaded, or an edit that settled).
    // Keep puts every Sound heard during a take beside it.
    void noteSound (const juce::String& name, const juce::String& stateXml, bool edit)
    {
        if (cap <= 0) return;
        const int64_t pos = total.load (std::memory_order_acquire);
        sounds.push_back ({ pos, name, stateXml, edit });
        // Keep what the buffer still covers, plus the Sound playing as it starts.
        while (sounds.size() > 1 && sounds[1].pos <= pos - cap) sounds.pop_front();
        while (sounds.size() > 256) sounds.pop_front();
    }

    // Audio thread: the host's tempo (0 or nothing: none). take.mid is written at this tempo because a DAW
    // places an imported MIDI file by beats: a file written at 120 bpm comes into a 132 bpm project 10% short,
    // and no longer lines up with take.wav. Its times stay the same seconds either way.
    void setTempo (double bpm) { hostBpm.store (bpm >= 20.0 && bpm <= 999.0 ? bpm : 0.0, std::memory_order_relaxed); }
    // Audio thread: the host's time signature (0: none), written beside the tempo so the bars line up too.
    void setMeter (int numerator, int denominator)
    {
        const bool ok = numerator >= 1 && numerator <= 64 && denominator >= 1 && denominator <= 64 && (denominator & (denominator - 1)) == 0;
        hostMeter.store (ok ? numerator * 100 + denominator : 0, std::memory_order_relaxed);
    }

    // Audio thread, before rendering: this block's incoming MIDI (short messages only).
    void addMidi (const juce::MidiBuffer& midi)
    {
        if (cap <= 0) return;
        const int64_t base = total.load (std::memory_order_relaxed);
        clock.mark (base, enkerli::steadyNanos());   // where the block starts on the shared clock, for the keep call
        for (const auto meta : midi)
        {
            const auto& m = meta.getMessage();
            if (m.getRawDataSize() > 3) continue;
            const int64_t pos = base + meta.samplePosition;
            if (m.isNoteOn())
            {
                if (notesHeld == 0 && pos - lastActive.load (std::memory_order_relaxed) > (int64_t) (2.0 * sr))
                    phraseStart.store (pos, std::memory_order_relaxed);
                ++notesHeld;
            }
            else if (m.isNoteOff()) notesHeld = juce::jmax (0, notesHeld - 1);
            else if (m.isAllNotesOff() || m.isAllSoundOff()) notesHeld = 0;
            const int64_t n = midiCount.load (std::memory_order_relaxed);
            auto& e = midiRing[(size_t) (n % kMidiEvents)];
            e.pos = pos; e.size = (uint8_t) m.getRawDataSize();
            std::memcpy (e.bytes, m.getRawData(), e.size);
            midiCount.store (n + 1, std::memory_order_release);
        }
    }

    // Audio thread, after rendering: Vane's final output.
    void addAudio (const float* L, const float* R, int n)
    {
        if (cap <= 0) return;
        const int64_t t0 = total.load (std::memory_order_relaxed);
        float peak = 0.0f;
        for (int i = 0; i < n; ++i)
        {
            const float l = L[i], r = R != nullptr ? R[i] : l;
            peak = juce::jmax (peak, std::abs (l), std::abs (r));
            const size_t k = (size_t) ((t0 + i) % cap) * 2;
            audio[k]     = (int16_t) juce::jlimit (-32767.0f, 32767.0f, l * 32767.0f);
            audio[k + 1] = (int16_t) juce::jlimit (-32767.0f, 32767.0f, r * 32767.0f);
        }
        if (notesHeld > 0 || peak > 1.0e-3f) lastActive.store (t0 + n, std::memory_order_relaxed);
        total.store (t0 + n, std::memory_order_release);
    }

    struct Request { double seconds = 0.0; juce::String soundName; juce::String stateXml;   // seconds 0 = the last phrase
                     juce::String group, title, instance, label; };   // a group take when group isn't empty; instance: this plugin's id;
                                                                      // label: who played it (the host's track name), else the build's name
    // Message thread. Calls done(json) on the message thread when the files are written, or with an error.
    void keep (const Request& req, std::function<void (juce::var)> done)
    {
        if (cap <= 0) { done (error ("nothing to keep yet")); return; }
        const int64_t now = total.load (std::memory_order_acquire);
        const int64_t oldest = juce::jmax ((int64_t) 0, now - cap + (int64_t) sr);   // one second of margin: the audio thread writes on
        int64_t start, end = now;
        if (req.seconds > 0) start = now - (int64_t) (req.seconds * sr);
        else
        {
            start = phraseStart.load() - (int64_t) (0.3 * sr);
            end = juce::jmin (now, lastActive.load() + (int64_t) (1.5 * sr));
            if (end <= start) { done (error ("no phrase heard yet")); return; }
        }
        start = juce::jmax (start, oldest);
        if (end - start < (int64_t) (0.1 * sr)) { done (error ("nothing heard yet")); return; }

        auto take = collect (start, end, req.soundName, req.stateXml);
        if (keepcall::groupSlug (req.group).isNotEmpty())
        {
            const auto group = req.group.trim(), title = req.title.trim(), instance = req.instance, label = req.label.trim();
            std::thread ([take, done, group, title, instance, label] {
                auto json = writeGroup (*take, group, title, instance, label);
                juce::MessageManager::callAsync ([json, done] { done (json); });
            }).detach();
            return;
        }
        std::thread ([take, done] {
            auto json = write (*take);
            juce::MessageManager::callAsync ([json, done] { done (json); });
        }).detach();
    }

    // Who this Vane is when it answers a group's call.
    struct Member { juce::String group, label, trackName, trackColour, instance, soundName, stateXml; };
    // Message thread: answers a call from another piece of this Vane's group with the same stretch out of its memory.
    // False when it doesn't answer (another group, not invited, its own call, closed, or before the memory reaches);
    // else done(add-on) is called on the message thread once the files are written (or with "error" or "skipped").
    bool answer (const keepcall::Call& c, const Member& me, std::function<void (juce::var)> done)
    {
        if (cap <= 0 || c.from == me.instance || ! keepcall::invites (c, false)) return false;
        if (c.groupId.isEmpty() || ! keepcall::groupsMatch (me.group, c.groupId) || keepcall::groupSlug (me.group).isEmpty()) return false;
        if (c.answerBy > 0 && enkerli::steadyNanos() > c.answerBy) return false;
        int64_t end = 0, start = 0;
        if (! clock.position (c.end, end)) return false;   // over before the memory reaches
        const int64_t wanted = clock.position (c.start, start) ? start : end - (int64_t) ((double) (c.end - c.start) * sr / 1.0e9);
        const int64_t now = total.load (std::memory_order_acquire);
        const int64_t oldest = juce::jmax ((int64_t) 0, now - cap + (int64_t) sr);
        end = juce::jmin (end, now);
        start = juce::jmax (wanted, oldest);
        if (end - start < (int64_t) (0.1 * sr)) return false;
        auto take = collect (start, end, me.soundName, me.stateXml);
        const double late = (double) (start - wanted) / sr;
        std::thread ([take, c, me, late, done] {
            auto json = writeMember (c, *take, me, late);
            juce::MessageManager::callAsync ([json, done] { done (json); });
        }).detach();
        return true;
    }

    // Message thread: a group take this Vane kept, to close (write its library item) once its call's answerBy passes.
    void closeLater (const juce::File& dir, int64_t answerBy) { if (dir.isDirectory()) toClose.push_back ({ dir, answerBy }); }
    void closeDue (bool all = false)
    {
        for (auto it = toClose.begin(); it != toClose.end();)
        {
            if (! all && enkerli::steadyNanos() < it->answerBy) { ++it; continue; }
            juce::String why;
           #ifdef JucePlugin_VersionString
            grouptake::close (it->dir, JucePlugin_VersionString, why);
           #else
            grouptake::close (it->dir, {}, why);
           #endif
            it = toClose.erase (it);
        }
    }

private:
    struct Closing { juce::File dir; int64_t answerBy = 0; };
    std::vector<Closing> toClose;   // message thread


    // Message thread: copies [start, end) of the memory (sound, MIDI, the Sounds) for writing elsewhere.
    std::shared_ptr<Take> collect (int64_t start, int64_t end, const juce::String& soundName, const juce::String& stateXml)
    {
        const int64_t now = total.load (std::memory_order_acquire);
        auto take = std::make_shared<Take>();
        take->sr = sr; take->start = start;
        if (const double b = hostBpm.load (std::memory_order_relaxed); b > 0.0) { take->bpm = b; take->fromHost = true; }
        if (const int m = hostMeter.load (std::memory_order_relaxed); m > 0) { take->meterNum = m / 100; take->meterDen = m % 100; } take->frames = (int) (end - start);
        take->audio.resize ((size_t) take->frames * 2);
        for (int64_t f = start; f < end; ++f)
        {
            const size_t k = (size_t) (f % cap) * 2, d = (size_t) (f - start) * 2;
            take->audio[d] = audio[k]; take->audio[d + 1] = audio[k + 1];
        }
        const int64_t mc = midiCount.load (std::memory_order_acquire);
        for (int64_t i = juce::jmax ((int64_t) 0, mc - kMidiEvents); i < mc; ++i)
        {
            const auto& e = midiRing[(size_t) (i % kMidiEvents)];
            if (e.pos >= start && e.pos < end) take->midi.push_back (e);
        }
        take->sound = soundName.isNotEmpty() ? soundName : juce::String ("Unsaved Sound");
        take->state = stateXml;
        // The Sound playing as the take starts, then each change during it.
        {
            int first = -1;
            for (int i = 0; i < (int) sounds.size(); ++i) if (sounds[(size_t) i].pos <= start) first = i;
            for (int i = juce::jmax (0, first); i < (int) sounds.size(); ++i)
            {
                const auto& sn = sounds[(size_t) i];
                if (sn.pos >= end) break;
                take->sounds.push_back ({ juce::jmax ((int64_t) 0, sn.pos - start), sn.name, sn.state, sn.edit && i != first });
            }
            if (! take->sounds.empty())
            {
                take->state = take->sounds.front().state;
                if (take->sounds.front().name.isNotEmpty()) take->sound = take->sounds.front().name;
            }
        }
        take->when = juce::Time::getCurrentTime();
        take->clockKnown = clock.time (start, take->startNs) && clock.time (end, take->endNs);
        juce::ignoreUnused (now);
        return take;
    }
public:

    static inline juce::File folderOverride;   // tests write somewhere else
    static juce::File takesFolder()
    {
        if (folderOverride != juce::File()) return folderOverride;
       #if JUCE_IOS
        // In the suite's App Group (useAppGroup() set it): <group>/Takes/<build name>, where the Take Player and
        // every other suite app look. Without the group, the app's own Documents/Takes, as before.
        if (! vane::suitelib::shared::sharedContainerSlot().empty())
            return vane::suitelib::toFile (vane::suitelib::shared::takesDir()).getChildFile (VANE_DATA_FOLDER);
        return juce::File::getSpecialLocation (juce::File::userDocumentsDirectory).getChildFile ("Takes");
       #else
        return juce::File::getSpecialLocation (juce::File::userMusicDirectory).getChildFile (VANE_DATA_FOLDER).getChildFile ("Takes");
       #endif
    }

    // The takes on disk, newest first (at most 50), as the panel lists them.
    static juce::var list()
    {
        juce::Array<juce::File> dirs = takesFolder().findChildFiles (juce::File::findDirectories, false);
        std::sort (dirs.begin(), dirs.end(), [] (const juce::File& a, const juce::File& b) { return a.getFileName() > b.getFileName(); });
        juce::Array<juce::var> out;
        for (auto& d : dirs)
        {
            auto j = juce::JSON::parse (takeFile (d, ".json", "take.json"));
            if (auto* o = j.getDynamicObject()) { o->setProperty ("path", d.getFullPathName()); out.add (j); }
            if (out.size() >= 50) break;
        }
        return out;
    }

private:

    static juce::var error (const juce::String& why)
    {
        auto* o = new juce::DynamicObject(); o->setProperty ("error", why); return juce::var (o);
    }

public:
    /** One of a take folder's files: "<folder name><ext>" (since 2026-12-20), else the older name. */
    static juce::File takeFile (const juce::File& dir, const juce::String& ext, const juce::String& older)
    {
        const auto own = dir.getChildFile (dir.getFileName() + ext);
        return own.existsAsFile() || ! dir.getChildFile (older).existsAsFile() ? own : dir.getChildFile (older);
    }

private:
    // ── Writing a group take, and a member's part of one ─────────────────────────────────────────────────────
    static juce::String pieceId() { return juce::String (VANE_DATA_FOLDER).toLowerCase().removeCharacters (" "); }   // "vane", "frankensax"
    static double round3 (double x) { return std::round (x * 1000.0) / 1000.0; }

    struct Held { bool notes = false, breath = false, expression = false, pressure = false, sound = false; int noteCount = 0; };
    static Held whatIsIn (const Take& t)
    {
        Held h;
        for (const auto& e : t.midi)
        {
            const int st = e.bytes[0] & 0xF0;
            if (st == 0x90 && e.size >= 3 && e.bytes[2] > 0) { h.notes = true; ++h.noteCount; }
            else if (st == 0xB0 && e.size >= 3 && e.bytes[1] == 2)  h.breath = true;
            else if (st == 0xB0 && e.size >= 3 && e.bytes[1] == 11) h.expression = true;
            else if (st == 0xD0) h.pressure = true;
        }
        for (auto x : t.audio) if (std::abs ((int) x) > 3) { h.sound = true; break; }   // (-80 dB)
        return h;
    }

    // A type-1 MIDI file: track 0 the tempo, time signature and a marker; track 1 the MIDI, starting at the take's start.
    static bool writeMidi1 (const juce::File& f, const Take& t, double bpm, const juce::String& marker)
    {
        const int usPerQuarter = juce::roundToInt (60.0e6 / (bpm >= 20.0 ? bpm : 120.0));
        const double ticksPerSecond = 960.0 * 1.0e6 / usPerQuarter;
        juce::MidiMessageSequence meta, notes;
        meta.addEvent (juce::MidiMessage::tempoMetaEvent (usPerQuarter), 0.0);
        if (t.meterNum > 0) meta.addEvent (juce::MidiMessage::timeSignatureMetaEvent (t.meterNum, t.meterDen), 0.0);
        meta.addEvent (juce::MidiMessage::textMetaEvent (6, marker), 0.0);
        for (size_t i = 1; i < t.sounds.size(); ++i)
            meta.addEvent (juce::MidiMessage::textMetaEvent (6, (t.sounds[i].edit ? "Edited: " : "Sound: ") + t.sounds[i].name),
                           (double) t.sounds[i].pos / t.sr * ticksPerSecond);
        for (const auto& e : t.midi)
            notes.addEvent (juce::MidiMessage (e.bytes, e.size), (double) (e.pos - t.start) / t.sr * ticksPerSecond);
        notes.updateMatchedPairs();
        juce::MidiFile mf; mf.setTicksPerQuarterNote (960); mf.addTrack (meta); mf.addTrack (notes);
        f.deleteFile();
        juce::FileOutputStream fos (f);
        return fos.openedOk() && mf.writeTo (fos, 1);
    }

    // The Sound as the take starts, as `presetRel`, and each change after it under `soundsRel`; the list of them.
    static juce::Array<juce::var> writeSounds (const juce::File& base, const Take& t, const juce::String& presetRel, const juce::String& soundsRel)
    {
        juce::Array<juce::var> list;
        if (t.state.isNotEmpty()) { base.getChildFile (presetRel).getParentDirectory().createDirectory(); base.getChildFile (presetRel).replaceWithText (t.state); }
        for (size_t i = 0; i < t.sounds.size(); ++i)
        {
            const auto& sn = t.sounds[i];
            const double at = (double) sn.pos / t.sr;
            juce::String file = presetRel;
            if (i > 0 && sn.state.isNotEmpty())
            {
                const int secs = (int) at;
                file = soundsRel + juce::String ((int) i).paddedLeft ('0', 2) + " " + juce::String (secs / 60) + "-" + juce::String (secs % 60).paddedLeft ('0', 2)
                     + " " + juce::File::createLegalFileName (sn.name.isNotEmpty() ? sn.name : juce::String ("Unsaved Sound")).substring (0, 60) + ".vanepreset";
                base.getChildFile (file).getParentDirectory().createDirectory();
                base.getChildFile (file).replaceWithText (sn.state);
            }
            auto* so = new juce::DynamicObject();
            so->setProperty ("at", round3 (at)); so->setProperty ("name", sn.name); so->setProperty ("edit", sn.edit); so->setProperty ("file", file);
            list.add (juce::var (so));
        }
        return list;
    }

    // The lanes a take's own files hold: notes and controllers (track 1 of `midi`), and its sound.
    static juce::Array<juce::var> lanesFor (const Held& h, const juce::String& idStem, const juce::String& name, const juce::String& wav,
                                            const juce::String& role, double start, double seconds)
    {
        juce::Array<juce::var> lanes;
        auto lane = [&] (const juce::String& id, const juce::String& kind, const juce::String& n, int cc)
        {
            auto* o = new juce::DynamicObject();
            o->setProperty ("id", idStem + "-" + id); o->setProperty ("kind", kind); o->setProperty ("name", n); o->setProperty ("track", 1);
            if (cc >= 0) o->setProperty ("cc", cc);
            lanes.add (juce::var (o));
        };
        if (h.notes)      lane ("notes", "notes", name, -1);
        if (h.breath)     lane ("breath", "breath", name + " breath", 2);
        if (h.expression) lane ("expression", "expression", name + " expression", 11);
        if (h.pressure)   lane ("pressure", "pressure", name + " pressure", -1);
        if (h.sound)
        {
            auto* o = new juce::DynamicObject();
            o->setProperty ("id", idStem + "-out"); o->setProperty ("kind", "audio"); o->setProperty ("role", role);
            o->setProperty ("name", name + " (sound)"); o->setProperty ("file", wav);
            o->setProperty ("start", round3 (start)); o->setProperty ("seconds", round3 (seconds));
            lanes.add (juce::var (o));
        }
        return lanes;
    }

    static juce::var stateBlock (const Take& t, const juce::String& presetRel, const juce::Array<juce::var>& sounds, const juce::String& changesRel)
    {
        auto* st = new juce::DynamicObject();
        st->setProperty ("preset", t.sound);
        st->setProperty ("edited", ! t.sounds.empty() && t.sounds.front().edit);
        if (t.state.isNotEmpty()) st->setProperty ("file", presetRel);
        if (sounds.size() > 1) { st->setProperty ("changes", changesRel); st->setProperty ("sounds", juce::var (sounds)); }
        return juce::var (st);
    }

    static juce::var skipped (const juce::String& why) { auto* o = new juce::DynamicObject(); o->setProperty ("skipped", why); return juce::var (o); }

public:
    // (any thread) A member's part of a group take: its files, beside the take's, and lanes/<member>.json listing them.
    static juce::var writeMember (const keepcall::Call& c, const Take& t, const Member& me, double lateSeconds)
    {
        const auto h = whatIsIn (t);
        if (! h.notes && ! h.breath && ! h.expression && ! h.pressure && ! h.sound) return skipped ("nothing heard or played then");
        juce::String why;
        const auto addOn = keepanswer::reserveAddOn (c.take, pieceId(), why);
        if (addOn == juce::File()) return error (why);
        const auto stem = addOn.getFileNameWithoutExtension();           // "frankensax", "frankensax-2"...
        const auto files = c.take.getFileName() + " " + stem;             // each file says which take it is
        const auto label = me.label.isNotEmpty() ? me.label : me.trackName.isNotEmpty() ? me.trackName
                                                 : keepanswer::numberedLabel (VANE_DATA_FOLDER, stem);
        const double seconds = (double) t.frames / t.sr;
        const auto midName = files + ".mid", wavName = files + ".wav";
        const auto stateDir = "state/" + stem + "/";
        if (! writeMidi1 (c.take.getChildFile (midName), t, c.hostBpm > 0 ? c.hostBpm : t.bpm, label + ": " + t.sound))
            return error ("could not write " + midName);
        if (h.sound && ! keepanswer::writeWav (c.take.getChildFile (wavName), t.audio, t.frames, t.sr))
            return error ("could not write " + wavName);
        const auto sounds = writeSounds (c.take, t, stateDir + "take.vanepreset", stateDir + "sounds/");

        auto* o = new juce::DynamicObject();
        o->setProperty ("format", "mtilt-take-lanes");
        o->setProperty ("formatVersion", 1);
        o->setProperty ("piece", pieceId());
        o->setProperty ("call", c.id);
        o->setProperty ("when", juce::Time::getCurrentTime().toISO8601 (true));
        o->setProperty ("member", keepanswer::member (label, me.group, {}, me.trackName, me.trackColour));
        auto* f = new juce::DynamicObject();
        f->setProperty ("midi", midName);
        o->setProperty ("files", juce::var (f));
        o->setProperty ("lanes", juce::var (lanesFor (h, stem, label, wavName, "stem", lateSeconds, seconds)));
        o->setProperty ("state", stateBlock (t, stateDir + "take.vanepreset", sounds, stateDir + "sounds/"));
        auto* align = new juce::DynamicObject();
        align->setProperty ("clock", "steady");
        o->setProperty ("align", juce::var (align));
        if (lateSeconds > 0) o->setProperty ("lateSeconds", round3 (lateSeconds));
        o->setProperty ("notes", h.noteCount);
        juce::var json (o);
        if (! addOn.replaceWithText (juce::JSON::toString (json))) return error ("could not write " + addOn.getFullPathName());
        return json;
    }

    // (any thread) A group take kept by this Vane: the folder in Takes/Groups, its manifest and files, then the call.
    static inline juce::File groupsOverride;   // tests write somewhere else
    static juce::var writeGroup (const Take& t, const juce::String& group, const juce::String& title, const juce::String& instance,
                                 const juce::String& label = {})
    {
        const juce::String who = label.isNotEmpty() ? label : juce::String (VANE_DATA_FOLDER);
        const auto root = groupsOverride != juce::File() ? groupsOverride : grouptake::groupsFolder();
        root.createDirectory();
        const auto safe = juce::File::createLegalFileName (title.isNotEmpty() ? title : group).substring (0, 60);
        auto dir = root.getNonexistentChildFile (t.when.formatted ("%Y-%m-%d %H-%M-%S") + " " + safe, "", false);
        if (! dir.createDirectory()) return error ("could not create " + dir.getFullPathName());
        const auto stem = dir.getFileName();
        const auto midName = stem + ".mid", wavName = stem + ".wav", jsonName = stem + ".json";
        const auto stateDir = "state/" + pieceId() + "/";
        const auto h = whatIsIn (t);
        const double seconds = (double) t.frames / t.sr;
        writeMidi1 (dir.getChildFile (midName), t, t.bpm, who + ": " + t.sound);
        keepanswer::writeWav (dir.getChildFile (wavName), t.audio, t.frames, t.sr);
        const auto sounds = writeSounds (dir, t, stateDir + "take.vanepreset", stateDir + "sounds/");

        const int64_t answerBy = t.clockKnown ? keepcall::answerByFrom (t.endNs, enkerli::steadyNanos()) : 0;   // members have 20 s after the end, or after now
        auto* g = new juce::DynamicObject();
        g->setProperty ("id", keepcall::groupSlug (group));
        g->setProperty ("name", group);
        if (answerBy > 0)
            g->setProperty ("answerBy", (juce::Time::getCurrentTime() + juce::RelativeTime ((double) (answerBy - enkerli::steadyNanos()) / 1.0e9)).toISO8601 (true));

        auto* o = new juce::DynamicObject();
        o->setProperty ("format", "mtilt-take");
        o->setProperty ("formatVersion", 1);
        o->setProperty ("piece", pieceId());
        o->setProperty ("title", title.isNotEmpty() ? title : group);
        o->setProperty ("when", t.when.toISO8601 (true));
        o->setProperty ("seconds", round3 (seconds));
        auto* clk = new juce::DynamicObject();
        clk->setProperty ("bpm", std::round (t.bpm * 100.0) / 100.0);
        if (t.meterNum > 0) clk->setProperty ("meter", juce::String (t.meterNum) + "/" + juce::String (t.meterDen));
        clk->setProperty ("followed", t.fromHost);
        o->setProperty ("clock", juce::var (clk));
        auto* keepObj = new juce::DynamicObject();
        keepObj->setProperty ("reach", "since-change");   // the last phrase: since a note after two seconds of quiet
        o->setProperty ("keep", juce::var (keepObj));
        auto* f = new juce::DynamicObject();
        f->setProperty ("midi", midName);
        o->setProperty ("files", juce::var (f));
        o->setProperty ("lanes", juce::var (lanesFor (h, pieceId(), who, wavName, "main", 0.0, seconds)));
        o->setProperty ("group", juce::var (g));
        o->setProperty ("state", stateBlock (t, stateDir + "take.vanepreset", sounds, stateDir + "sounds/"));
        juce::var json (o);
        if (! dir.getChildFile (jsonName).replaceWithText (juce::JSON::toString (json))) return error ("could not write " + jsonName);

        // the call to the group's members, now that the folder has its manifest; then the manifest names it
        if (t.clockKnown)
        {
            keepcall::Extra x;
            x.group = group; x.invite = "members"; x.answerBy = answerBy; x.title = title; x.from = instance;
            if (t.fromHost) { x.bpm = t.bpm; if (t.meterNum > 0) x.meter = juce::String (t.meterNum) + "/" + juce::String (t.meterDen); }
            juce::String why;
            const auto call = keepcall::write (dir, t.startNs, t.endNs, pieceId(), why, x);
            if (call.isNotEmpty())
            {
                g->setProperty ("call", call);
                dir.getChildFile (jsonName).replaceWithText (juce::JSON::toString (json));
                o->setProperty ("keepCall", call);
                o->setProperty ("answerByNs", (juce::int64) answerBy);
            }
            else o->setProperty ("keepCallError", why);
        }
        else o->setProperty ("keepCallError", "the take's times on the shared clock aren't known");
        o->setProperty ("path", dir.getFullPathName());
        return json;
    }

private:
    static juce::var write (const Take& t)
    {
        const auto safe = juce::File::createLegalFileName (t.sound).substring (0, 60);
        takesFolder().createDirectory();
        auto dir = takesFolder().getNonexistentChildFile (t.when.formatted ("%Y-%m-%d %H-%M-%S") + " " + safe, "", false);
        if (! dir.createDirectory()) return error ("could not create " + dir.getFullPathName());
        // Every file named after the take's folder, so each still says which take it is out of its folder.
        const auto stem = dir.getFileName();
        const auto midName = stem + ".mid", wavName = stem + ".wav", presetName = stem + ".vanepreset", jsonName = stem + ".json";

        // audio
        {
            juce::AudioBuffer<float> buf (2, t.frames);
            for (int i = 0; i < t.frames; ++i)
            {
                buf.setSample (0, i, t.audio[(size_t) i * 2] / 32767.0f);
                buf.setSample (1, i, t.audio[(size_t) i * 2 + 1] / 32767.0f);
            }
            juce::WavAudioFormat wav;
            std::unique_ptr<juce::OutputStream> os (dir.getChildFile (wavName).createOutputStream());
            if (os != nullptr)
                if (auto* w = wav.createWriterFor (os.get(), t.sr, 2, 16, {}, 0)) { os.release(); std::unique_ptr<juce::AudioFormatWriter> wr (w); wr->writeFromAudioSampleBuffer (buf, 0, t.frames); }
        }
        // MIDI: 960 ticks per quarter at the take's tempo (120 bpm: 1920 ticks a second); a marker names the Sound
        // and its settings. Ticks a second come from the tempo as written (whole microseconds a quarter).
        const int usPerQuarter = juce::roundToInt (60.0e6 / t.bpm);
        const double ticksPerSecond = 960.0 * 1.0e6 / usPerQuarter;
        {
            juce::MidiMessageSequence seq;
            seq.addEvent (juce::MidiMessage::tempoMetaEvent (usPerQuarter), 0.0);
            if (t.meterNum > 0) seq.addEvent (juce::MidiMessage::timeSignatureMetaEvent (t.meterNum, t.meterDen), 0.0);
            seq.addEvent (juce::MidiMessage::textMetaEvent (6, "Vane take: " + t.sound + " (settings: " + presetName + ")"), 0.0);
            for (size_t i = 1; i < t.sounds.size(); ++i)
                seq.addEvent (juce::MidiMessage::textMetaEvent (6, (t.sounds[i].edit ? "Edited: " : "Sound: ") + t.sounds[i].name),
                              (double) t.sounds[i].pos / t.sr * ticksPerSecond);
            for (const auto& e : t.midi)
                seq.addEvent (juce::MidiMessage (e.bytes, e.size), (double) (e.pos - t.start) / t.sr * ticksPerSecond);
            seq.updateMatchedPairs();
            juce::MidiFile mf; mf.setTicksPerQuarterNote (960); mf.addTrack (seq);
            juce::FileOutputStream fos (dir.getChildFile (midName));
            if (fos.openedOk()) { fos.setPosition (0); fos.truncate(); mf.writeTo (fos, 0); }
        }
        if (t.state.isNotEmpty()) dir.getChildFile (presetName).replaceWithText (t.state);
        juce::Array<juce::var> soundList;
        for (size_t i = 0; i < t.sounds.size(); ++i)
        {
            const auto& sn = t.sounds[i];
            const double at = (double) sn.pos / t.sr;
            juce::String file = presetName;
            if (i > 0 && sn.state.isNotEmpty())
            {
                const int secs = (int) at;
                file = "sounds/" + juce::String ((int) i).paddedLeft ('0', 2) + " " + juce::String (secs / 60) + "-" + juce::String (secs % 60).paddedLeft ('0', 2)
                     + " " + juce::File::createLegalFileName (sn.name.isNotEmpty() ? sn.name : juce::String ("Unsaved Sound")).substring (0, 60) + ".vanepreset";
                dir.getChildFile ("sounds").createDirectory();
                dir.getChildFile (file).replaceWithText (sn.state);
            }
            auto* so = new juce::DynamicObject();
            so->setProperty ("at", at); so->setProperty ("name", sn.name); so->setProperty ("edit", sn.edit); so->setProperty ("file", file);
            soundList.add (juce::var (so));
        }

        auto* o = new juce::DynamicObject();
        o->setProperty ("product", VANE_DATA_FOLDER);   // "Vane", or the build's own name (Frankensax)
        o->setProperty ("sound", t.sound);
        o->setProperty ("when", t.when.toISO8601 (true));
        o->setProperty ("seconds", (double) t.frames / t.sr);
        o->setProperty ("bpm", 60.0e6 / usPerQuarter);   // take.mid's tempo
        o->setProperty ("tempoFrom", t.fromHost ? "host" : "default");   // "default": the host gave none, 120 bpm
        if (t.meterNum > 0) o->setProperty ("timeSignature", juce::String (t.meterNum) + "/" + juce::String (t.meterDen));
        o->setProperty ("notes", (int) std::count_if (t.midi.begin(), t.midi.end(), [] (const MidiEvent& e) { return (e.bytes[0] & 0xF0) == 0x90 && e.bytes[2] > 0; }));
        o->setProperty ("files", juce::var (juce::Array<juce::var> { midName, wavName, presetName }));
        if (soundList.size() > 1) o->setProperty ("sounds", juce::var (soundList));
        juce::var json (o);
        dir.getChildFile (jsonName).replaceWithText (juce::JSON::toString (json));
        {
           #ifdef JucePlugin_VersionString
            const juce::String version (JucePlugin_VersionString);
           #else
            const juce::String version;
           #endif
            juce::String why;
            const auto item = suitelib::takeItem (json, dir, version, VANE_DATA_FOLDER);   // written now, before path is added below
            const auto name = suitelib::writeNewItem (suitelib::takeFileName (item, json), item, why);
            if (name.isNotEmpty()) o->setProperty ("libraryItem", name);
            else                   o->setProperty ("libraryError", why);
        }
        o->setProperty ("path", dir.getFullPathName());
        // the call to the pieces that keep their own memory, now that the take folder holds take.json
        if (t.clockKnown)
        {
            juce::String why;
            const auto call = keepcall::write (dir, t.startNs, t.endNs, "vane", why);
            if (call.isNotEmpty()) o->setProperty ("keepCall", call);
            else                   o->setProperty ("keepCallError", why);
        }
        else o->setProperty ("keepCallError", "the take's times on the shared clock aren't known");
        return json;
    }

    double sr = 48000.0;
    int64_t cap = 0;
    std::vector<int16_t> audio;
    std::vector<MidiEvent> midiRing;
    std::atomic<int64_t> total { 0 }, midiCount { 0 }, lastActive { 0 }, phraseStart { 0 };
    std::atomic<double> hostBpm { 0.0 };
    std::atomic<int> hostMeter { 0 };
    enkerli::ClockMarks clock;
    int notesHeld = 0;
    std::deque<SoundAt> sounds;   // message thread only
};
} // namespace vane
