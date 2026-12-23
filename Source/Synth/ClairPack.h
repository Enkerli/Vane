#pragma once
// Clair: the suite's Clair EP (mtilt-suite packages/clair, CC0) as one of Vane's sound sources.
//
// Clair is a sample-free electric piano: two phase-modulation pairs on one fundamental, a short struck
// partial, and a small room of its own. Here it is a built-in reed-model pack (ReedModelPack.h), so it
// sits in the same Sound source choice as WindCore and the others, keeps its name in saved sounds, and
// plays through Vane's own note handling: rigs, Transpose, tunings (MTS-ESP or internal), mono and
// legato, unison and rotating chords, a voice on the audio input.
//
// How the voices drive it. Each sounding voice, and each of its unison or chord voices ("slots"), gets
// one of Clair's MPE member channels (a lane). The control frames the voices post every 32 samples become
// Clair's own MIDI on that lane: a note-on with the note's velocity when the gate opens, pitch bend for the
// exact pitch Vane asks for (tuning, bend and modulation included; +/-48 semitones on the lane), channel
// pressure, CC74 slide, and a note-off when the gate closes (key up, or Voice Tongue at a consonant). The
// Breath macro goes to Clair's breath (CC2) once that macro's own source has spoken on this instance, so
// a keyboard with no breath controller plays Clair as the kit does.
//
// Mono legato: the new note takes over the old note's lanes and Clair slurs to it (its own legato glide,
// over Vane's Glide Time); in poly, every note strikes. The sustain pedal is Vane's: a held note keeps
// its gate open.
//
// The sound itself is the kit's, sample for sample: Clair.hpp is the one copy the suite keeps
// (packages/clair/cpp), found through the mtilt-suite checkout that holds Vane's page (CMakeLists.txt).
// Its seventeen numbers are Vane parameters (clairBody ... clairTrim), with the kit's ranges; the six
// sounds of the kit are Vane presets (Assets/presets/Clair).
#include "Synth/ReedModelPack.h"
#include <Clair.hpp>
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstring>
#include <vector>

namespace vane::clairpack
{
    // Clair's numbers as Vane parameters, in clair::Patch's order: id, display name (plain ASCII), unit.
    struct ParamInfo { const char* id; const char* name; const char* ui; };
    static constexpr ParamInfo kParams[clair::Patch::kCount] = {
        { "clairBody",     "Clair Body",              "ClairBody"     },
        { "clairBell",     "Clair Bell",              "ClairBell"     },
        { "clairRatio",    "Clair Tine Ratio",        "ClairRatio"    },
        { "clairStretch",  "Clair Stretch",           "ClairStretch"  },
        { "clairStrike",   "Clair Strike",            "ClairStrike"   },
        { "clairDecay",    "Clair Decay (s)",         "ClairDecay"    },
        { "clairRing",     "Clair Ring (s)",          "ClairRing"     },
        { "clairRelease",  "Clair Release (s)",       "ClairRelease"  },
        { "clairShimmer",  "Clair Shimmer",           "ClairShimmer"  },
        { "clairSpace",    "Clair Space",             "ClairSpace"    },
        { "clairTremolo",  "Clair Tremolo",           "ClairTremolo"  },
        { "clairSustain",  "Clair Sustain",           "ClairSustain"  },
        { "clairSlide",    "Clair Slide Response",    "ClairSlide"    },
        { "clairPress",    "Clair Pressure Response", "ClairPress"    },
        { "clairBreath",   "Clair Breath Response",   "ClairBreath"   },
        { "clairVelocity", "Clair Velocity Response", "ClairVelocity" },
        { "clairTrim",     "Clair Level",             "ClairTrim"     },
    };

    class Pack final : public vane::reedpack::Pack
    {
    public:
        static constexpr int kLanes = 15;          // Clair's lower-zone member channels (MIDI channels 2..16)
        static constexpr int kMaxEvents = 8192;    // a block's MIDI for Clair (a 4096-sample block of 15 busy lanes fits)
        static constexpr int kMaxPending = 64;

        void attach (juce::AudioProcessorValueTreeState& s) override
        {
            for (int k = 0; k < clair::Patch::kCount; ++k) pParam[(size_t) k] = s.getRawParameterValue (kParams[k].id);
            pMono = s.getRawParameterValue ("monoMode");
            pGlide = s.getRawParameterValue ("glideTime");
        }

        void prepare (double sampleRate, int maxBlockSize) override
        {
            synth.setSampleRate ((clair::real) sampleRate, 32);
            synth.zones (kLanes, 0, 48);               // channel 1 manages, 2..16 are members bending +/-48
            synth.setPatch (readPatch());
            lastPatch = readPatch();
            scratchL.assign ((size_t) std::max (512, maxBlockSize), 0.0f);
            scratchR.assign (scratchL.size(), 0.0f);
            events.resize ((size_t) kMaxEvents);
            nEvents = 0;
            for (auto& l : lanes) l = Lane {};
            nPending = 0;
            lastBreath = -1;
        }

        void beginBlock (const vane::reedpack::BlockInfo& info) override
        {
            ++block;
            nEvents = 0;
            active = info.model == 0;
            breathSeen = info.breathSeen;
            const clair::Patch p = readPatch();
            if (std::memcmp (&p, &lastPatch, sizeof p) != 0) { synth.setPatch (p); lastPatch = p; }   // glides while notes ring
            synth.setLegato (pMono != nullptr && pMono->load() > 0.5f);
            synth.setGlideMs ((clair::real) (pGlide != nullptr ? pGlide->load() : 0.0f));
        }

        void noteStart (const void* voice, int, int, bool legato) override
        {
            if (legato)
            {
                // Mono legato starts the new note on a new voice: it takes over the sounding note's lanes,
                // and its first frame moves them to the new pitch (Clair slurs there).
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

        void post (const void* voice, int slot, int pos, const vane::reedpack::Frame& fr) override
        {
            const double hz = (double) fr.basePitchHz * (double) fr.pitchMul;
            if (! (hz > 1.0) || ! std::isfinite (hz)) return;
            const bool gate = fr.in.gate > 0.5f;
            Lane* l = find (voice, slot);
            if (l == nullptr)
            {
                // A lane only for a note just started, or a new unison/chord voice of one that has its lane:
                // a voice whose lane went to a newer note stays silent rather than taking it back.
                const bool may = (slot == 0 && hasPending (voice)) || (slot > 0 && find (voice, 0) != nullptr);
                if (! may || ! gate) return;
                l = allocate (pos);
                l->voice = voice; l->slot = slot;
                if (slot == 0) removePending (voice);
            }
            l->lastPos = pos; l->lastBlock = block;
            const int ch = laneChannel (*l);
            const int press = juce::jlimit (0, 127, (int) std::lround (127.0f * fr.pressure));
            const int slide = juce::jlimit (0, 127, (int) std::lround (127.0f * fr.slide));
            if (gate)
            {
                if (! l->down || l->renote)
                {
                    const int note = noteFor (hz);
                    sendBend (*l, ch, pos, bendFor (hz, note));
                    if (press != l->press) { push (pos, (uint8_t) (0xD0 | ch), (uint8_t) press, 0, 2); l->press = press; }
                    if (slide != l->slide) { push (pos, (uint8_t) (0xB0 | ch), 74, (uint8_t) slide, 3); l->slide = slide; }
                    const int vel = juce::jlimit (1, 127, (int) std::lround (127.0f * fr.velocity));
                    double pan = clair::kUnset, level = clair::kUnset;
                    if (std::abs (fr.panL - fr.panR) > 1.0e-4f)   // a unison/chord voice: Vane's spread, not Clair's pan by pitch
                    {
                        const double s = std::max (1.0e-6, (double) fr.panL + (double) fr.panR);
                        pan = ((double) fr.panR - (double) fr.panL) / s;
                        level = std::sqrt (0.5 * ((double) fr.panL * fr.panL + (double) fr.panR * fr.panR));
                    }
                    push (pos, (uint8_t) (0x90 | ch), (uint8_t) note, (uint8_t) vel, 3, pan, level);
                    // A legato note: the old key lifts after the new one is down, so Clair glides (mono) and
                    // nothing is left ringing.
                    if (l->renote && l->down && l->note >= 0 && l->note != note)
                        push (pos, (uint8_t) (0x80 | ch), (uint8_t) l->note, 64, 3);
                    l->note = note; l->down = true; l->renote = false; l->used = ++serial;
                }
                else
                {
                    sendBend (*l, ch, pos, bendFor (hz, l->note));
                    if (press != l->press) { push (pos, (uint8_t) (0xD0 | ch), (uint8_t) press, 0, 2); l->press = press; }
                    if (slide != l->slide) { push (pos, (uint8_t) (0xB0 | ch), 74, (uint8_t) slide, 3); l->slide = slide; }
                }
            }
            else if (l->down)
                keyUp (*l, pos);
            // Breath: the instrument's, from the newest note's frames, once a breath controller has spoken.
            if (breathSeen && slot == 0)
            {
                const int b = juce::jlimit (0, 127, (int) std::lround (127.0f * fr.breathMacro));
                if (b != lastBreath) { push (pos, 0xB0, 2, (uint8_t) b, 3); lastBreath = b; }
            }
        }

        void releaseSlots (const void* voice, int fromSlot) override { freeVoice (voice, fromSlot); }

        void release (const void* voice) override
        {
            freeVoice (voice, 0);
            removePending (voice);
        }

        void render (float* L, float* R, int numSamples) override
        {
            if (nEvents == 0 && ! synth.anyLive()) return;   // nothing sounds: no cost
            // The voices posted one after another; Clair hears it all in time order.
            std::sort (events.begin(), events.begin() + nEvents,
                       [] (const Event& a, const Event& b) { return a.pos != b.pos ? a.pos < b.pos : a.seq < b.seq; });
            int e = 0, done = 0;
            while (done < numSamples)
            {
                while (e < nEvents && events[(size_t) e].pos <= done)
                {
                    const auto& ev = events[(size_t) e++];
                    synth.midi (ev.data, ev.size, ev.pan, ev.level);
                }
                int upTo = e < nEvents ? juce::jlimit (done + 1, numSamples, events[(size_t) e].pos) : numSamples;
                upTo = std::min (upTo, done + (int) scratchL.size());
                const int n = upTo - done;
                synth.render (scratchL.data(), scratchR.data(), (uint32_t) n);
                if (R != nullptr)
                    for (int i = 0; i < n; ++i) { L[done + i] += scratchL[(size_t) i]; R[done + i] += scratchR[(size_t) i]; }
                else
                    for (int i = 0; i < n; ++i) L[done + i] += 0.5f * (scratchL[(size_t) i] + scratchR[(size_t) i]);
                done = upTo;
            }
            while (e < nEvents) { const auto& ev = events[(size_t) e++]; synth.midi (ev.data, ev.size, ev.pan, ev.level); }
            nEvents = 0;
        }

        // For the self test: how many lanes hold a key down now.
        int lanesDown() const noexcept { int n = 0; for (const auto& l : lanes) n += l.down; return n; }

    private:
        struct Lane
        {
            const void* voice = nullptr;   // null: free
            int slot = -1, note = -1, bend = 8192, press = -1, slide = -1;
            bool down = false, renote = false;
            int64_t used = 0, freed = 0;   // when it last struck / was let go (least recently freed is reused first)
            int lastPos = 0; uint64_t lastBlock = 0;
        };
        struct Event { int pos = 0, seq = 0; uint8_t data[3] {}; int size = 0; double pan = clair::kUnset, level = clair::kUnset; };

        clair::Patch readPatch() const noexcept
        {
            clair::Patch p;
            clair::real* x = p.begin();
            for (int k = 0; k < clair::Patch::kCount; ++k)
                if (pParam[(size_t) k] != nullptr) x[k] = (clair::real) pParam[(size_t) k]->load();
            return clair::clamped (p);
        }

        int laneChannel (const Lane& l) const noexcept { return 1 + (int) (&l - lanes.data()); }   // 0-based channel 1..15

        static int noteFor (double hz) noexcept
        {
            return juce::jlimit (0, 127, (int) std::lround (69.0 + 12.0 * std::log2 (hz / 440.0)));
        }
        static int bendFor (double hz, int note) noexcept
        {
            const double semis = 12.0 * std::log2 (hz / (440.0 * std::pow (2.0, (note - 69) / 12.0)));
            return juce::jlimit (0, 16383, (int) std::lround (8192.0 + 8192.0 * semis / 48.0));
        }

        void sendBend (Lane& l, int ch, int pos, int bend)
        {
            if (bend == l.bend) return;
            push (pos, (uint8_t) (0xE0 | ch), (uint8_t) (bend & 127), (uint8_t) (bend >> 7), 3);
            l.bend = bend;
        }

        void keyUp (Lane& l, int pos)
        {
            push (pos, (uint8_t) (0x80 | laneChannel (l)), (uint8_t) juce::jmax (0, l.note), 64, 3);
            l.down = false; l.renote = false;
        }

        void freeVoice (const void* voice, int fromSlot)
        {
            for (auto& l : lanes)
                if (l.voice == voice && l.slot >= fromSlot)
                {
                    if (l.down) keyUp (l, l.lastBlock == block ? l.lastPos : 0);
                    l.voice = nullptr; l.slot = -1; l.freed = ++serial;
                }
        }

        Lane* find (const void* voice, int slot) noexcept
        {
            for (auto& l : lanes) if (l.voice == voice && l.slot == slot) return &l;
            return nullptr;
        }

        // A free lane, the one let go longest ago (its tail has had the most time); with none free, the
        // oldest lane whose key is up, else the oldest of all (its note is let go first).
        Lane* allocate (int pos)
        {
            Lane* best = nullptr;
            for (auto& l : lanes) if (l.voice == nullptr && (best == nullptr || l.freed < best->freed)) best = &l;
            if (best == nullptr)
                for (auto& l : lanes) if (! l.down && (best == nullptr || l.used < best->used)) best = &l;
            if (best == nullptr)
                for (auto& l : lanes) if (best == nullptr || l.used < best->used) best = &l;
            if (best->down) keyUp (*best, pos);
            const int64_t freed = best->freed;
            *best = Lane {};
            best->freed = freed;
            return best;
        }

        void push (int pos, uint8_t a, uint8_t b, uint8_t c, int size, double pan = clair::kUnset, double level = clair::kUnset)
        {
            if (nEvents >= kMaxEvents) return;   // a block beyond the queue: the rest of its control changes wait for the next
            auto& ev = events[(size_t) nEvents];
            ev.pos = std::max (0, pos); ev.seq = nEvents; ev.data[0] = a; ev.data[1] = b; ev.data[2] = c; ev.size = size;
            ev.pan = pan; ev.level = level;
            ++nEvents;
        }

        void addPending (const void* v) { if (! hasPending (v) && nPending < kMaxPending) pending[(size_t) nPending++] = v; }
        bool hasPending (const void* v) const noexcept { for (int i = 0; i < nPending; ++i) if (pending[(size_t) i] == v) return true; return false; }
        void removePending (const void* v) noexcept
        {
            for (int i = 0; i < nPending; ++i)
                if (pending[(size_t) i] == v) { pending[(size_t) i] = pending[(size_t) --nPending]; return; }
        }

        clair::Synth synth;
        clair::Patch lastPatch;
        std::array<std::atomic<float>*, clair::Patch::kCount> pParam {};
        std::atomic<float>* pMono = nullptr;
        std::atomic<float>* pGlide = nullptr;
        std::array<Lane, kLanes> lanes {};
        std::array<const void*, kMaxPending> pending {};
        int nPending = 0;
        std::vector<Event> events;
        int nEvents = 0;
        std::vector<float> scratchL, scratchR;
        uint64_t block = 0;
        int64_t serial = 0;
        int lastBreath = -1;
        bool active = false, breathSeen = false;
    };

    // The registration: one model, "Clair", its parameters and the page's keys for them.
    inline vane::reedpack::Registration registration()
    {
        vane::reedpack::Registration r;
        r.models = { "Clair" };
        r.addParameters = [] (juce::AudioProcessorValueTreeState::ParameterLayout& layout) {
            const clair::Patch d;   // Clearwater, the kit's first sound
            for (int k = 0; k < clair::Patch::kCount; ++k)
            {
                juce::NormalisableRange<float> range ((float) clair::kLimits[k][0], (float) clair::kLimits[k][1]);
                if (k == 5 || k == 6 || k == 7) range.setSkewForCentre (k == 5 ? 2.5f : k == 6 ? 0.8f : 0.4f);   // times: finer at the short end
                layout.add (std::make_unique<juce::AudioParameterFloat> (
                    juce::ParameterID { kParams[k].id, 1 }, kParams[k].name, range, (float) d.begin()[k]));
            }
        };
        r.create = [] { return std::make_unique<Pack>(); };
        for (const auto& p : kParams) r.panelKeys.push_back ({ p.ui, p.id });
        return r;
    }
}
