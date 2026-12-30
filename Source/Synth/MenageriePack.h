#pragma once
// Menagerie: the suite's synth engines (mtilt-suite packages/menagerie, CC0) as one of Vane's sound sources.
//
// Menagerie holds sixteen engines behind one voice contract; fourteen of them stand alone (Clair is already
// its own source here, and a Fieldwork study needs its study). Here they are one built-in reed-model pack
// (ReedModelPack.h) with one model, "Menagerie", in the same Sound source choice as WindCore and Clair. Its
// parameters choose the engine and one of its presets, morph toward a second preset of the same engine,
// let the sound drift around where it was set (a slow random walk that keeps coming home), and trim the
// level. It plays through Vane's own note handling: rigs, Transpose, tunings, mono and legato, unison and
// rotating chords.
//
// How the voices drive it. Each sounding voice, and each of its unison or chord voices ("slots"), gets a
// lane: one Menagerie voice of the engine chosen when its note started. The control frames the voices post
// every 32 samples become that voice's own calls: a note at the exact pitch Vane asks for (tuning, bend and
// modulation included) when the gate opens, then its pitch as a bend from there, pressure (and the Breath
// macro, once a breath controller has spoken), CC74 slide as the engine's modulation, and its key up when
// the gate closes. Mono legato hands the sounding lanes to the new note, which slurs there. A change of
// engine lets the old engine's notes ring out while new notes start on the new one.
//
// The sound is the kit's: Menagerie.hpp is the one copy the suite keeps (packages/menagerie/cpp), found
// through the mtilt-suite checkout that holds Vane's page (CMakeLists.txt). Each preset carries the trim
// that sets it to the kit's loudness; Menagerie Level adds to that.
#include "Synth/ReedModelPack.h"
#include <Menagerie.hpp>
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <memory>
#include <vector>

namespace vane::menageriepack
{
    namespace mg = menagerie;

    // The engines offered: Menagerie's own, in its order, without the three it borrows (Clair and WindCore, sources
    // of their own here; a Fieldwork study, which needs the study it learned).
    inline const std::vector<int>& engines()
    {
        static const std::vector<int> e = [] {
            std::vector<int> v;
            for (int i = 0; i < mg::kEngineCount; ++i)
                if (! mg::kEngines[i].needsStudy && std::strcmp (mg::kEngines[i].id, "clair") != 0
                    && std::strcmp (mg::kEngines[i].id, "windcore") != 0) v.push_back (i);
            return v;
        }();
        return e;
    }

    // The most presets any offered engine has: the Preset parameter's range (an engine with fewer stops at its last).
    // Morph To counts from 1 (0 is none), so its numbers are the Preset parameter's plus one.
    inline int maxPresets()
    {
        int n = 1;
        for (int e : engines()) n = std::max (n, mg::kEngines[e].presetCount);
        return n;
    }

    struct ParamIds
    {
        static constexpr const char* engine = "menagerieEngine";
        static constexpr const char* preset = "menageriePreset";
        static constexpr const char* morphTo = "menagerieMorphTo";
        static constexpr const char* morph = "menagerieMorph";
        static constexpr const char* drift = "menagerieDrift";
        static constexpr const char* driftRate = "menagerieDriftRate";
        static constexpr const char* level = "menagerieLevel";
    };

    class Pack final : public vane::reedpack::Pack
    {
    public:
        static constexpr int kLanes = 16;

        void attach (juce::AudioProcessorValueTreeState& s) override
        {
            pEngine = s.getRawParameterValue (ParamIds::engine);
            pPreset = s.getRawParameterValue (ParamIds::preset);
            pMorphTo = s.getRawParameterValue (ParamIds::morphTo);
            pMorph = s.getRawParameterValue (ParamIds::morph);
            pDrift = s.getRawParameterValue (ParamIds::drift);
            pDriftRate = s.getRawParameterValue (ParamIds::driftRate);
            pLevel = s.getRawParameterValue (ParamIds::level);
            pMono = s.getRawParameterValue ("monoMode");
        }

        // Every offered engine's lanes are made here, so choosing an engine on the audio thread allocates nothing.
        void prepare (double sampleRate, int maxBlockSize) override
        {
            mg::prepare();
            sr = sampleRate;
            const auto& es = engines();
            sets.clear();
            sets.resize (es.size());
            for (size_t k = 0; k < es.size(); ++k)
            {
                auto& set = sets[k];
                set.engine = es[k];
                mg::fill (set.engine, static_cast<const mg::real*> (nullptr), set.params.data());
                for (auto& v : set.voices)
                {
                    v.reset (mg::makeVoice (set.engine, (mg::real) sampleRate));
                    if (v) v->setParams (set.params.data());
                }
            }
            scratch.assign ((size_t) std::max (512, maxBlockSize), 0.0f);
            for (auto& l : lanes) l = Lane {};
            nPending = 0;
            chosen = -1; settled = {};
        }

        void beginBlock (const vane::reedpack::BlockInfo& info) override
        {
            ++block;
            breathSeen = info.breathSeen;
            if (sets.empty()) return;
            const int k = juce::jlimit (0, (int) sets.size() - 1, (int) std::lround (load (pEngine, 0.0f)));
            auto& set = sets[(size_t) k];
            const auto& e = mg::kEngines[set.engine];
            const int pa = juce::jlimit (0, std::max (0, e.presetCount - 1), (int) std::lround (load (pPreset, 0.0f)));
            const int pbRaw = (int) std::lround (load (pMorphTo, 0.0f));
            const int pb = pbRaw > 0 ? juce::jlimit (0, std::max (0, e.presetCount - 1), pbRaw - 1) : -1;
            const float t = juce::jlimit (0.0f, 1.0f, load (pMorph, 0.0f));
            const float width = juce::jlimit (0.0f, 1.0f, load (pDrift, 0.0f)) * 0.3f;   // the page's widest drift
            const float rate = juce::jlimit (0.01f, 4.0f, load (pDriftRate, 0.3f));

            // Where the sound is set: the preset, or on its way to the second one.
            const Settled now { k, pa, pb, pb >= 0 ? t : 0.0f };
            if (! (now == settled))
            {
                mg::real a[mg::kMaxParams] {}, b[mg::kMaxParams] {};
                mg::fill (set.engine, e.presetCount > 0 ? e.presets[pa].values : static_cast<const double*> (nullptr), a);
                if (pb >= 0)
                {
                    mg::fill (set.engine, e.presets[pb].values, b);
                    mg::morphParams (set.engine, a, b, (mg::real) now.t, set.home.data());
                }
                else std::copy (a, a + mg::kMaxParams, set.home.begin());
                const double la = e.presetCount > 0 ? e.presets[pa].level : 0.0, lb = pb >= 0 ? e.presets[pb].level : la;
                set.levelDb = la + (lb - la) * now.t;
                // A new engine or preset starts the walk from home; a morph keeps it walking where it is.
                if (now.engine != settled.engine || now.a != settled.a || now.b != settled.b) set.walking = false;
                settled = now;
                set.dirty = true;
            }
            if (width > 0.0f)
            {
                if (! set.walking) { set.drift.start (set.engine, set.home.data(), (mg::real) width, (mg::real) rate, 11u + (uint32_t) k); set.walking = true; }
                set.drift.setWidth ((mg::real) width);
                set.drift.setRate ((mg::real) rate);
                mg::real tmp[mg::kMaxParams];
                set.drift.step ((mg::real) info.numSamples / (mg::real) sr, tmp);
                // The walk's own offset, laid on where the sound is set now (so a morph under a drift still moves).
                for (int i = 0; i < e.paramCount; ++i)
                {
                    const auto& q = e.params[i];
                    const mg::real off = set.drift.unitAt (i) - set.drift.homeAt (i);
                    set.params[(size_t) i] = off == 0 ? set.home[(size_t) i] : mg::fromUnit (q, mg::toUnit (q, set.home[(size_t) i]) + off);
                }
                set.dirty = true;
            }
            else if (set.walking) { set.walking = false; set.dirty = true; std::copy (set.home.begin(), set.home.end(), set.params.begin()); }
            else if (set.dirty) std::copy (set.home.begin(), set.home.end(), set.params.begin());
            if (set.dirty)
            {
                for (auto& v : set.voices) if (v) v->setParams (set.params.data());
                set.dirty = false;
            }
            chosen = k;
            gain = (float) (0.5 * std::pow (10.0, (set.levelDb + (double) load (pLevel, 0.0f)) / 20.0));
            mono = pMono != nullptr && pMono->load() > 0.5f;
        }

        void noteStart (const void* voice, int, int, bool legato) override
        {
            if (legato)
            {
                // Mono legato: the new note takes over the sounding note's lanes and slurs there.
                const void* from = nullptr;
                int64_t newest = -1;
                for (auto& l : lanes)
                    if (l.voice != nullptr && l.voice != voice && l.slot == 0 && l.down && l.used > newest) { from = l.voice; newest = l.used; }
                if (from != nullptr)
                {
                    for (auto& l : lanes)
                        if (l.voice == from) { l.voice = voice; l.renote = true; }
                    return;
                }
            }
            freeVoice (voice, 0);
            addPending (voice);
        }

        void post (const void* voice, int slot, int, const vane::reedpack::Frame& fr) override
        {
            const double hz = (double) fr.basePitchHz * (double) fr.pitchMul;
            if (! (hz > 1.0) || ! std::isfinite (hz) || chosen < 0) return;
            const bool gate = fr.in.gate > 0.5f;
            Lane* l = find (voice, slot);
            if (l == nullptr)
            {
                const bool may = (slot == 0 && hasPending (voice)) || (slot > 0 && find (voice, 0) != nullptr);
                if (! may || ! gate) return;
                l = allocate();
                l->voice = voice; l->slot = slot;
                if (slot == 0) removePending (voice);
            }
            const double pitch = 69.0 + 12.0 * std::log2 (hz / 440.0);
            const float press = std::max (fr.pressure, breathSeen ? fr.breathMacro : 0.0f);
            mg::Voice* v = laneVoice (*l);
            if (gate)
            {
                if (! l->down || l->renote)
                {
                    const bool slur = l->renote && l->down && v != nullptr && v->isOn();
                    if (! slur) { l->set = chosen; v = laneVoice (*l); }   // a new strike plays the engine chosen now
                    if (v == nullptr) return;
                    l->note = pitch;
                    v->setExpr (mg::kBend, 0);
                    v->setExpr (mg::kPress, press);
                    v->setExpr (mg::kMod, fr.slide);
                    v->noteOn ((mg::real) pitch, (mg::real) juce::jlimit (0.01f, 1.0f, fr.velocity), slur);
                    l->down = true; l->renote = false; l->used = ++serial;
                    l->panL = fr.panL; l->panR = fr.panR;
                }
                else if (v != nullptr)
                {
                    v->setExpr (mg::kBend, (mg::real) (pitch - l->note));
                    v->setExpr (mg::kPress, press);
                    v->setExpr (mg::kMod, fr.slide);
                }
            }
            else if (l->down) keyUp (*l);
        }

        void releaseSlots (const void* voice, int fromSlot) override { freeVoice (voice, fromSlot); }

        void release (const void* voice) override
        {
            freeVoice (voice, 0);
            removePending (voice);
        }

        void render (float* L, float* R, int numSamples) override
        {
            // Every lane whose voice still sounds, on the engine its note started on (a changed engine rings out).
            for (auto& l : lanes)
            {
                mg::Voice* v = laneVoice (l);
                if (v == nullptr || ! (v->active() || v->isOn())) continue;
                for (int done = 0; done < numSamples;)
                {
                    const int n = std::min (numSamples - done, (int) scratch.size());
                    std::fill (scratch.begin(), scratch.begin() + n, 0.0f);
                    v->render (scratch.data(), 0, n);
                    const float gl = gain * l.panL, gr = gain * l.panR;
                    for (int i = 0; i < n; ++i)
                    {
                        const float x = softClip (scratch[(size_t) i]);
                        if (R != nullptr) { L[done + i] += x * gl; R[done + i] += x * gr; }
                        else L[done + i] += x * 0.5f * (gl + gr);
                    }
                    done += n;
                }
            }
        }

        // For the self test.
        int lanesDown() const noexcept { int n = 0; for (const auto& l : lanes) n += l.down; return n; }
        int engineChosen() const noexcept { return chosen < 0 ? -1 : sets[(size_t) chosen].engine; }
        const mg::real* settings() const noexcept { return chosen < 0 ? nullptr : sets[(size_t) chosen].params.data(); }

    private:
        struct Lane
        {
            const void* voice = nullptr;   // null: free
            int slot = -1, set = -1;       // set: the engine (its place in sets) this lane's note plays
            double note = 60;
            bool down = false, renote = false;
            float panL = 1.0f, panR = 1.0f;
            int64_t used = 0, freed = 0;
        };
        struct Set
        {
            int engine = 0;
            std::array<mg::real, mg::kMaxParams> home {}, params {};
            std::array<std::unique_ptr<mg::Voice>, kLanes> voices;
            mg::Drift drift;
            bool walking = false, dirty = true;
            double levelDb = 0;
        };
        struct Settled
        {
            int engine = -1, a = -1, b = -1; float t = 0;
            bool operator== (const Settled& o) const noexcept { return engine == o.engine && a == o.a && b == o.b && t == o.t; }
        };

        static float load (const std::atomic<float>* p, float d) noexcept { return p != nullptr ? p->load() : d; }
        static float softClip (float x) noexcept { return x / (1.0f + std::abs (x) * 0.25f); }

        mg::Voice* laneVoice (const Lane& l) const noexcept
        {
            if (l.set < 0 || l.set >= (int) sets.size()) return nullptr;
            return sets[(size_t) l.set].voices[(size_t) (&l - lanes.data())].get();
        }

        void keyUp (Lane& l)
        {
            if (auto* v = laneVoice (l)) v->noteOff();
            l.down = false; l.renote = false;
        }

        void freeVoice (const void* voice, int fromSlot)
        {
            for (auto& l : lanes)
                if (l.voice == voice && l.slot >= fromSlot)
                {
                    if (l.down) keyUp (l);
                    l.voice = nullptr; l.slot = -1; l.freed = ++serial;
                }
        }

        Lane* find (const void* voice, int slot) noexcept
        {
            for (auto& l : lanes) if (l.voice == voice && l.slot == slot) return &l;
            return nullptr;
        }

        // A free lane whose sound has ended, the one let go longest ago; then any free lane; with none free,
        // the oldest whose key is up, else the oldest of all (its note is let go first).
        Lane* allocate()
        {
            Lane* best = nullptr;
            for (auto& l : lanes)
            {
                auto* v = laneVoice (l);
                if (l.voice == nullptr && (v == nullptr || ! v->active()) && (best == nullptr || l.freed < best->freed)) best = &l;
            }
            if (best == nullptr)
                for (auto& l : lanes) if (l.voice == nullptr && (best == nullptr || l.freed < best->freed)) best = &l;
            if (best == nullptr)
                for (auto& l : lanes) if (! l.down && (best == nullptr || l.used < best->used)) best = &l;
            if (best == nullptr)
                for (auto& l : lanes) if (best == nullptr || l.used < best->used) best = &l;
            if (best->down) keyUp (*best);
            const int64_t freed = best->freed;
            const int set = best->set;
            *best = Lane {};
            best->freed = freed; best->set = set;
            return best;
        }

        void addPending (const void* v) { if (! hasPending (v) && nPending < (int) pending.size()) pending[(size_t) nPending++] = v; }
        bool hasPending (const void* v) const noexcept { for (int i = 0; i < nPending; ++i) if (pending[(size_t) i] == v) return true; return false; }
        void removePending (const void* v) noexcept
        {
            for (int i = 0; i < nPending; ++i)
                if (pending[(size_t) i] == v) { pending[(size_t) i] = pending[(size_t) --nPending]; return; }
        }

        std::vector<Set> sets;
        std::array<Lane, kLanes> lanes {};
        std::array<const void*, 64> pending {};
        int nPending = 0;
        std::vector<float> scratch;
        std::atomic<float>* pEngine = nullptr; std::atomic<float>* pPreset = nullptr; std::atomic<float>* pMorphTo = nullptr;
        std::atomic<float>* pMorph = nullptr; std::atomic<float>* pDrift = nullptr; std::atomic<float>* pDriftRate = nullptr;
        std::atomic<float>* pLevel = nullptr; std::atomic<float>* pMono = nullptr;
        double sr = 48000.0;
        int chosen = -1;
        Settled settled;
        float gain = 0.5f;
        bool breathSeen = false, mono = false;
        uint64_t block = 0;
        int64_t serial = 0;
    };

    // The registration: one model, "Menagerie", its parameters and the page's keys for them.
    inline vane::reedpack::Registration registration()
    {
        vane::reedpack::Registration r;
        r.models = { "Menagerie" };
        r.addParameters = [] (juce::AudioProcessorValueTreeState::ParameterLayout& layout) {
            juce::StringArray names;
            for (int e : engines()) names.add (juce::String::fromUTF8 (mg::kEngines[e].name));
            const int fm = names.indexOf ("FM");
            layout.add (std::make_unique<juce::AudioParameterChoice> (
                juce::ParameterID { ParamIds::engine, 1 }, "Menagerie Engine", names, std::max (0, fm)));
            // The preset by its place in the engine's list, counted from 0 (shown from 1): FM's second is its Bell.
            layout.add (std::make_unique<juce::AudioParameterInt> (
                juce::ParameterID { ParamIds::preset, 1 }, "Menagerie Preset", 0, maxPresets() - 1, 1,
                juce::AudioParameterIntAttributes().withStringFromValueFunction ([] (int v, int) { return juce::String (v + 1); })));
            layout.add (std::make_unique<juce::AudioParameterInt> (
                juce::ParameterID { ParamIds::morphTo, 1 }, "Menagerie Morph To", 0, maxPresets(), 0,
                juce::AudioParameterIntAttributes().withStringFromValueFunction ([] (int v, int) { return v == 0 ? juce::String ("None") : juce::String (v); })));
            layout.add (std::make_unique<juce::AudioParameterFloat> (
                juce::ParameterID { ParamIds::morph, 1 }, "Menagerie Morph", juce::NormalisableRange<float> (0.0f, 1.0f), 0.0f));
            layout.add (std::make_unique<juce::AudioParameterFloat> (
                juce::ParameterID { ParamIds::drift, 1 }, "Menagerie Drift", juce::NormalisableRange<float> (0.0f, 1.0f), 0.0f));
            juce::NormalisableRange<float> rate (0.02f, 3.0f);
            rate.setSkewForCentre (0.3f);
            layout.add (std::make_unique<juce::AudioParameterFloat> (
                juce::ParameterID { ParamIds::driftRate, 1 }, "Menagerie Drift Rate", rate, 0.3f));
            layout.add (std::make_unique<juce::AudioParameterFloat> (
                juce::ParameterID { ParamIds::level, 1 }, "Menagerie Level (dB)", juce::NormalisableRange<float> (-24.0f, 12.0f), 0.0f));
        };
        r.create = [] { return std::make_unique<Pack>(); };
        r.panelKeys = {
            { "MenagerieEngine", ParamIds::engine }, { "MenageriePreset", ParamIds::preset },
            { "MenagerieMorphTo", ParamIds::morphTo }, { "MenagerieMorph", ParamIds::morph },
            { "MenagerieDrift", ParamIds::drift }, { "MenagerieDriftRate", ParamIds::driftRate },
            { "MenagerieLevel", ParamIds::level },
        };
        return r;
    }
}
