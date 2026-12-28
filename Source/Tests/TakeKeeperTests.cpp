#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_events/juce_events.h>
#include "Takes/TakeKeeper.h"
#include <chrono>
#include <thread>

// Keep the last phrase: the MIDI, the audio and the settings land in a take folder.
class TakeKeeperTests : public juce::UnitTest
{
public:
    TakeKeeperTests() : juce::UnitTest ("TakeKeeper", "Vane") {}

    void runTest() override
    {
        auto dir = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("vane-takes-test");
        dir.deleteRecursively(); vane::TakeKeeper::folderOverride = dir;
        auto lib = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("vane-takes-test-library");
        lib.deleteRecursively(); vane::suitelib::setLibraryDir (lib);
        const double sr = 48000.0; const int block = 480;
        vane::TakeKeeper k; k.prepare (sr);
        // 3 s of silence, then a phrase of two notes over 2 s, then 3 s of silence
        juce::AudioBuffer<float> buf (2, block);
        k.noteSound ("Test Sound", "<Vane/>", false);   // playing from the start
        for (int b = 0; b < (int) (8.0 * sr) / block; ++b)
        {
            const double t = b * block / sr;
            juce::MidiBuffer m;
            if (b == (int) (3.0 * sr) / block) m.addEvent (juce::MidiMessage::noteOn (1, 60, (juce::uint8) 100), 10);
            if (b == (int) (4.0 * sr) / block) { m.addEvent (juce::MidiMessage::noteOff (1, 60), 0); m.addEvent (juce::MidiMessage::noteOn (1, 62, (juce::uint8) 100), 0); }
            if (b == (int) (5.0 * sr) / block) m.addEvent (juce::MidiMessage::noteOff (1, 62), 0);
            k.addMidi (m);
            if (b == (int) (4.0 * sr) / block) k.noteSound ("Other Sound", "<Vane other=\"1\"/>", false);   // patch surfing mid-phrase
            if (b == (int) (4.5 * sr) / block) k.noteSound ("Other Sound", "<Vane other=\"2\"/>", true);    // then an edit
            const bool sounding = t >= 3.0 && t < 5.2;
            for (int i = 0; i < block; ++i) { const float v = sounding ? 0.5f * (float) std::sin (2.0 * juce::MathConstants<double>::pi * 440.0 * (b * block + i) / sr) : 0.0f;
                buf.setSample (0, i, v); buf.setSample (1, i, v); }
            k.addAudio (buf.getReadPointer (0), buf.getReadPointer (1), block);
        }
        juce::var got; bool done = false;
        k.keep ({ 0.0, "Test Sound", "<Vane/>" }, [&] (juce::var j) { got = j; done = true; });
        for (int i = 0; i < 200 && ! done; ++i) juce::MessageManager::getInstance()->runDispatchLoopUntil (20);

        beginTest ("the last phrase is kept, with its MIDI, audio and settings");
        expect (done, "the take was written");
        expect (! got.hasProperty ("error"), got.getProperty ("error", "").toString());
        const double secs = (double) got.getProperty ("seconds", 0.0);
        expect (secs > 2.0 && secs < 4.5, "phrase length " + juce::String (secs));   // 3.0-0.3 .. 5.2+1.5
        expectEquals ((int) got.getProperty ("notes", 0), 2);
        const juce::File take (got.getProperty ("path", "").toString());
        // Every file is named after the take's folder (Alex, 2026-12-20), none of them "take.*".
        const auto own = [&take] (const char* ext) { return take.getChildFile (take.getFileName() + ext); };
        expect (own (".wav").getSize() > 44, "<take>.wav written");
        expect (own (".mid").getSize() > 20, "<take>.mid written");
        expect (own (".json").existsAsFile(), "<take>.json written");
        expectEquals (own (".vanepreset").loadFileAsString(), juce::String ("<Vane/>"));
        expect (take.findChildFiles (juce::File::findFiles, false, "take.*").isEmpty(), "no file is called take.*");
        expect (vane::TakeKeeper::takeFile (take, ".mid", "take.mid") == own (".mid"), "takeFile finds <take>.mid");
        { juce::MidiFile mf; juce::FileInputStream in (own (".mid")); expect (mf.readFrom (in), "<take>.mid reads back");
          int ons = 0; for (auto* e : *mf.getTrack (0)) if (e->message.isNoteOn()) ++ons; expectEquals (ons, 2); }

        beginTest ("every Sound played during the take is kept, where it started");
        {
            const auto* sounds = got.getProperty ("sounds", {}).getArray();
            expect (sounds != nullptr && sounds->size() == 3, "three Sounds");
            if (sounds != nullptr && sounds->size() == 3)
            {
                expectEquals ((*sounds)[0].getProperty ("name", "").toString(), juce::String ("Test Sound"));
                expectEquals ((*sounds)[1].getProperty ("name", "").toString(), juce::String ("Other Sound"));
                expect (! (bool) (*sounds)[1].getProperty ("edit", true));
                expect ((bool) (*sounds)[2].getProperty ("edit", false));
                expectWithinAbsoluteError ((double) (*sounds)[1].getProperty ("at", 0.0), 4.0 - (3.0 - 0.3), 0.05);
                expectEquals (take.getChildFile ((*sounds)[2].getProperty ("file", "").toString()).loadFileAsString(), juce::String ("<Vane other=\"2\"/>"));
            }
            juce::MidiFile mf; juce::FileInputStream in (own (".mid")); mf.readFrom (in);
            int marks = 0; for (auto* e : *mf.getTrack (0)) if (e->message.isTextMetaEvent() && e->message.getTextFromTextMetaEvent().contains ("Other Sound")) ++marks;
            expectEquals (marks, 2);
        }

        beginTest ("Keep announces the take to the suite library");
        {
            const auto name = got.getProperty ("libraryItem", "").toString();
            expect (name.startsWith ("vane-take-") && vane::suitelib::safeFileName (name), "item file " + name + " " + got.getProperty ("libraryError", "").toString());
            const auto item = juce::JSON::parse (lib.getChildFile ("items").getChildFile (name));
            expectEquals (item.getProperty ("envelope", "").toString(), juce::String ("enkerli-library-item"));
            expectEquals (item.getProperty ("kind", "").toString(), juce::String ("clip"));
            expectEquals (item.getProperty ("format", "").toString(), juce::String ("vane-take"));
            expectEquals (item.getProperty ("app", "").toString(), juce::String ("vane"));
            expect (item.getProperty ("id", "").toString().length() >= 8, "an id");
            // A build under another name (Frankensax) puts that name first in the title, by design (takeItem).
            const juce::String product (VANE_DATA_FOLDER);
            const auto titleStart = (product.isEmpty() || product == "Vane") ? juce::String ("Test Sound, ")
                                                                            : product + ": Test Sound, ";
            expect (item.getProperty ("title", "").toString().startsWith (titleStart), item.getProperty ("title", "").toString());
            const auto facets = item.getProperty ("facets", {});
            expectEquals (facets.getProperty ("sound", "").toString(), juce::String ("Test Sound"));
            expectEquals (facets.getProperty ("product", "").toString(), juce::String (VANE_DATA_FOLDER));
            expectEquals ((int) facets.getProperty ("notes", 0), 2);
            expect ((bool) facets.getProperty ("localOnly", false));
            const auto payload = item.getProperty ("payload", {});
            expectEquals (payload.getProperty ("folder", "").toString(), got.getProperty ("path", "").toString());
            expectEquals (payload.getProperty ("take", {}).getProperty ("sound", "").toString(), juce::String ("Test Sound"));
            expect (! payload.getProperty ("take", {}).hasProperty ("path"), "take.json as written, without the answer's extras");
            expect (! item.hasProperty ("payloadRef"), "exactly one of payload / payloadRef");
            expectEquals (payload.getProperty ("take", {}).getProperty ("product", "").toString(), juce::String (VANE_DATA_FOLDER));
        }

        beginTest ("A take kept by Frankensax says so: product facet, tag and title");
        {
            auto* t = new juce::DynamicObject();
            t->setProperty ("sound", "Frankensax (Sylphyo)");
            t->setProperty ("when", "2026-12-14T03:00:00.000Z");
            const auto item = vane::suitelib::takeItem (juce::var (t), dir, "1.0", "Frankensax");
            expectEquals (item.getProperty ("facets", {}).getProperty ("product", "").toString(), juce::String ("Frankensax"));
            expect (item.getProperty ("title", "").toString().startsWith ("Frankensax: Frankensax (Sylphyo), "), item.getProperty ("title", "").toString());
            const auto* tags = item.getProperty ("tags", {}).getArray();
            expect (tags != nullptr && tags->contains ("frankensax"), "tagged frankensax");
            expectEquals (item.getProperty ("app", "").toString(), juce::String ("vane"));   // same formats as Vane
            const auto plain = vane::suitelib::takeItem (juce::var (t), dir, "1.0");
            expect (! plain.getProperty ("title", "").toString().startsWith ("Vane: "), "plain Vane keeps its titles");
            expectEquals (plain.getProperty ("tags", {}).getArray()->size(), 1);
        }

        beginTest ("Keep leaves a call, so Cushion can add its sound to the same take");
        {
            const auto id = got.getProperty ("keepCall", "").toString();
            expect (id.isNotEmpty(), "a call: " + got.getProperty ("keepCallError", "").toString());
            const auto calls = vane::keepcall::recent();
            expect (calls.size() == 1, "one call in the library's calls folder");
            if (calls.size() == 1)
            {
                expectEquals (calls[0].id, id);
                expectEquals (calls[0].piece, juce::String ("vane"));
                expectEquals (calls[0].take.getFullPathName(), got.getProperty ("path", "").toString());
                expect (calls[0].end > calls[0].start, "a stretch of time on the shared clock");
            }
        }

        beginTest ("the takes list finds it");
        auto list = vane::TakeKeeper::list();
        expectEquals (list.size(), 1);
        expectEquals (list[0].getProperty ("sound", "").toString(), juce::String ("Test Sound"));

        beginTest ("asking for the last seconds keeps that much");
        done = false; k.keep ({ 5.0, "Test Sound", "" }, [&] (juce::var j) { got = j; done = true; });
        for (int i = 0; i < 200 && ! done; ++i) juce::MessageManager::getInstance()->runDispatchLoopUntil (20);
        expectWithinAbsoluteError ((double) got.getProperty ("seconds", 0.0), 5.0, 0.02);

        beginTest ("take.mid is written at the host's tempo, its times still those of take.wav");
        {
            vane::TakeKeeper t; t.prepare (sr); t.setTempo (132.0); t.setMeter (3, 4);
            for (int b = 0; b < (int) (6.0 * sr) / block; ++b)
            {
                juce::MidiBuffer m;
                if (b == (int) (2.0 * sr) / block) m.addEvent (juce::MidiMessage::noteOn (1, 60, (juce::uint8) 100), 0);
                if (b == (int) (4.0 * sr) / block) m.addEvent (juce::MidiMessage::noteOff (1, 60), 0);
                t.addMidi (m);
                for (int i = 0; i < block; ++i) { const float v = (b * block >= 2.0 * sr && b * block < 4.0 * sr) ? 0.3f : 0.0f; buf.setSample (0, i, v); buf.setSample (1, i, v); }
                t.addAudio (buf.getReadPointer (0), buf.getReadPointer (1), block);
            }
            done = false; t.keep ({ 0.0, "Tempo", "" }, [&] (juce::var j) { got = j; done = true; });
            for (int i = 0; i < 200 && ! done; ++i) juce::MessageManager::getInstance()->runDispatchLoopUntil (20);
            expectWithinAbsoluteError ((double) got.getProperty ("bpm", 0.0), 132.0, 0.001);
            expectEquals (got.getProperty ("timeSignature", "").toString(), juce::String ("3/4"));
            expectEquals (got.getProperty ("tempoFrom", "").toString(), juce::String ("host"));
            juce::MidiFile mf; const juce::File dir2 (got.getProperty ("path", "").toString());
            juce::FileInputStream in (vane::TakeKeeper::takeFile (dir2, ".mid", "take.mid")); mf.readFrom (in);
            double tempo = 0.0, on = -1.0, off = -1.0, onBeat = -1.0;
            int num = 0, den = 0;
            for (auto* e : *mf.getTrack (0)) if (e->message.isTempoMetaEvent()) tempo = 60.0 / e->message.getTempoSecondsPerQuarterNote();
            for (auto* e : *mf.getTrack (0)) if (e->message.isTimeSignatureMetaEvent()) e->message.getTimeSignatureInfo (num, den);
            expectEquals (num, 3); expectEquals (den, 4);
            for (auto* e : *mf.getTrack (0)) if (e->message.isNoteOn()) onBeat = e->message.getTimeStamp() / 960.0;
            mf.convertTimestampTicksToSeconds();
            for (auto* e : *mf.getTrack (0)) { if (e->message.isNoteOn()) on = e->message.getTimeStamp(); if (e->message.isNoteOff()) off = e->message.getTimeStamp(); }
            expectWithinAbsoluteError (tempo, 132.0, 0.001);
            expectWithinAbsoluteError (on, 0.3, 0.001);          // the take starts 0.3 s before the first note, as take.wav does
            expectWithinAbsoluteError (off - on, 2.0, 0.001);
            expectWithinAbsoluteError (onBeat, 0.3 * 132.0 / 60.0, 0.002);   // in beats at the project's tempo
        }

        beginTest ("a take is kept even when the library can't be written");
        {
            const auto blocker = lib.getChildFile ("blocked");
            blocker.replaceWithText ("a file where the folder would go");
            vane::suitelib::setLibraryDir (blocker);
            done = false; k.keep ({ 2.0, "Test Sound", "" }, [&] (juce::var j) { got = j; done = true; });
            for (int i = 0; i < 200 && ! done; ++i) juce::MessageManager::getInstance()->runDispatchLoopUntil (20);
            expect (! got.hasProperty ("error"), "the take itself was written");
            expect (got.getProperty ("libraryError", "").toString().isNotEmpty(), "and the answer says why the library wasn't");
            vane::suitelib::setLibraryDir (lib);
        }

        beginTest ("a group take: Keep in a group writes it in Takes/Groups and invites the members");
        {
            const auto groups = dir.getChildFile ("Groups");
            vane::TakeKeeper::groupsOverride = groups;
            // Two instances in real time (the shared clock has to move with the samples): the caller and a member,
            // both playing from 1 s to 3 s; a third in another group.
            vane::TakeKeeper caller, member, stranger;
            for (auto* t : { &caller, &member, &stranger }) { t->prepare (sr); t->noteSound ("Alto", "<Vane alto=\"1\"/>", false); }
            auto next = std::chrono::steady_clock::now();
            for (int b = 0; b < (int) (4.5 * sr) / block; ++b)
            {
                const double t = b * block / sr;
                juce::MidiBuffer m;
                if (b == (int) (1.0 * sr) / block) m.addEvent (juce::MidiMessage::noteOn (1, 67, (juce::uint8) 90), 0);
                if (b == (int) (2.0 * sr) / block) m.addEvent (juce::MidiMessage::controllerEvent (1, 2, 80), 0);
                if (b == (int) (3.0 * sr) / block) m.addEvent (juce::MidiMessage::noteOff (1, 67), 0);
                for (int i = 0; i < block; ++i) { const float v = (t >= 1.0 && t < 3.0) ? 0.3f * (float) std::sin (0.05 * (b * block + i)) : 0.0f; buf.setSample (0, i, v); buf.setSample (1, i, v); }
                for (auto* k2 : { &caller, &member, &stranger }) { k2->addMidi (m); k2->addAudio (buf.getReadPointer (0), buf.getReadPointer (1), block); }
                next += std::chrono::milliseconds (10);
                std::this_thread::sleep_until (next);
            }
            vane::TakeKeeper::Request req { 0.0, "Alto", "<Vane alto=\"1\"/>" };
            req.group = "Horns"; req.title = "Bridge"; req.instance = "caller-1";
            done = false; caller.keep (req, [&] (juce::var j) { got = j; done = true; });
            for (int i = 0; i < 200 && ! done; ++i) juce::MessageManager::getInstance()->runDispatchLoopUntil (20);
            expect (! got.hasProperty ("error"), got.getProperty ("error", "").toString());
            const juce::File g (got.getProperty ("path", "").toString());
            expect (g.getParentDirectory() == groups, "in Takes/Groups: " + g.getFullPathName());
            expect (g.getFileName().endsWith (" Bridge"), "named after its title: " + g.getFileName());
            const auto manifest = juce::JSON::parse (g.getChildFile (g.getFileName() + ".json"));
            expectEquals (manifest.getProperty ("format", "").toString(), juce::String ("mtilt-take"));
            expectEquals (manifest.getProperty ("group", {}).getProperty ("id", "").toString(), juce::String ("horns"));
            expectEquals (manifest.getProperty ("group", {}).getProperty ("call", "").toString(), got.getProperty ("keepCall", "").toString());
            expectEquals (manifest.getProperty ("files", {}).getProperty ("midi", "").toString(), g.getFileName() + ".mid");
            expect (g.getChildFile (g.getFileName() + ".wav").getSize() > 44, "its own sound");
            expect (g.getChildFile ("state/" + juce::String (VANE_DATA_FOLDER).toLowerCase().removeCharacters (" ") + "/take.vanepreset").existsAsFile(), "its Sound under state/");
            juce::StringArray kinds;
            if (const auto* lanes = manifest.getProperty ("lanes", {}).getArray()) for (const auto& l : *lanes) kinds.add (l.getProperty ("kind", "").toString());
            expect (kinds.contains ("notes") && kinds.contains ("breath") && kinds.contains ("audio") && ! kinds.contains ("pressure"),
                    "only the lanes that hold something: " + kinds.joinIntoString (","));

            vane::keepcall::Call call;
            for (const auto& c : vane::keepcall::recent()) if (c.id == got.getProperty ("keepCall", "").toString()) call = c;
            expect (call.groupId == "horns" && call.invite == "members" && call.answerBy > call.end && call.from == "caller-1" && call.title == "Bridge",
                    "the call names the group, invites members, says when it closes and who wrote it");
            expect (call.answerBy > enkerli::steadyNanos() + (int64_t) 15'000'000'000, "and members still have their time when they read it");
            {
                const int64_t now = enkerli::steadyNanos(), end = now - (int64_t) 60'000'000'000;
                expect (vane::keepcall::answerByFrom (end, now) == now + (int64_t) 20'000'000'000,
                        "a phrase kept a minute after it ended: the answers close 20 s after the call, not before it");
                expect (vane::keepcall::answerByFrom (now, now - 5, 20.0) == now + (int64_t) 20'000'000'000, "else 20 s after the end");
            }

            vane::TakeKeeper::Member me; me.group = "horns"; me.label = "Tenor"; me.instance = "member-1"; me.soundName = "Tenor sound";
            juce::var part; bool answered = false;
            expect (member.answer (call, me, [&] (juce::var j) { part = j; answered = true; }), "a member of the group answers");
            for (int i = 0; i < 200 && ! answered; ++i) juce::MessageManager::getInstance()->runDispatchLoopUntil (20);
            expect (! part.hasProperty ("error") && ! part.hasProperty ("skipped"), part.getProperty ("error", part.getProperty ("skipped", "")).toString());
            const auto stem = juce::String (VANE_DATA_FOLDER).toLowerCase().removeCharacters (" ");
            const auto addOn = juce::JSON::parse (g.getChildFile ("lanes/" + stem + ".json"));
            expectEquals (addOn.getProperty ("member", {}).getProperty ("label", "").toString(), juce::String ("Tenor"));
            expectEquals (addOn.getProperty ("member", {}).getProperty ("group", "").toString(), juce::String ("horns"));
            const auto mid = addOn.getProperty ("files", {}).getProperty ("midi", "").toString();
            expect (mid == g.getFileName() + " " + stem + ".mid" && g.getChildFile (mid).getSize() > 20, "its MIDI, named after the take: " + mid);
            { juce::MidiFile mf; juce::FileInputStream in (g.getChildFile (mid)); expect (mf.readFrom (in) && mf.getNumTracks() == 2, "type 1, the MIDI in track 1");
              int ons = 0; if (mf.getNumTracks() == 2) for (auto* e : *mf.getTrack (1)) if (e->message.isNoteOn()) ++ons; expectEquals (ons, 1); }
            juce::String stemRole;
            if (const auto* lanes = addOn.getProperty ("lanes", {}).getArray())
                for (const auto& l : *lanes) if (l.getProperty ("kind", "") == "audio") stemRole = l.getProperty ("role", "").toString();
            expectEquals (stemRole, juce::String ("stem"));

            vane::TakeKeeper::Member other = me; other.group = "Strings"; other.instance = "stranger-1";
            expect (! stranger.answer (call, other, [] (juce::var) {}), "another group's member doesn't");
            vane::TakeKeeper::Member self = me; self.instance = "caller-1";
            expect (! caller.answer (call, self, [] (juce::var) {}), "the caller doesn't answer its own call");

            caller.closeLater (g, (juce::int64) got.getProperty ("answerByNs", 0));
            caller.closeDue (true);
            juce::var item;
            for (const auto& f : lib.getChildFile ("items").findChildFiles (juce::File::findFiles, false, "group-take-*.json")) item = juce::JSON::parse (f);
            expectEquals (item.getProperty ("format", "").toString(), juce::String ("mtilt-take"));
            expectEquals (item.getProperty ("facets", {}).getProperty ("group", "").toString(), juce::String ("Horns"));
            expectEquals (item.getProperty ("facets", {}).getProperty ("members", "").toString(), stem + "," + stem);
            vane::TakeKeeper::groupsOverride = juce::File();
        }

        dir.deleteRecursively(); vane::TakeKeeper::folderOverride = juce::File();
        lib.deleteRecursively(); vane::suitelib::setLibraryDir ({});
    }
};

static TakeKeeperTests takeKeeperTests;
