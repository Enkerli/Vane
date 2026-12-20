#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_events/juce_events.h>
#include "Takes/TakeKeeper.h"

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
        expectEquals (vane::TakeKeeper::takeFile (take, ".mid", "take.mid"), own (".mid"));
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

        dir.deleteRecursively(); vane::TakeKeeper::folderOverride = juce::File();
        lib.deleteRecursively(); vane::suitelib::setLibraryDir ({});
    }
};

static TakeKeeperTests takeKeeperTests;
