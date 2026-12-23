#include "PluginProcessor.h"
#include "Synth/ClairPack.h"
#include "Synth/MenageriePack.h"
#include "VaneIdentity.h"
#include "SuiteLibraryCloud.h"
#include <chrono>
#include "PluginEditor.h"
#if !VANE_HEADLESS
 #include "WebUI/WebVaneEditor.h"
#endif
#include <BinaryDataLibrary.h>
#include <cmath>    // std::log2 / std::isnan (chord-interval ratio parsing)
#include <limits>
#include <map>      // process-wide wavetable cache (hash -> built table)
#include <mutex>    // guards that cache
#include <memory>   // std::shared_ptr for shared, immutable cached tables

// The Voice input: on in Standalone and in Vane FX (the effect build, where it is the track's audio, stereo);
// in the instrument plugins it is a side chain hosts may switch on.
#if (defined(JucePlugin_Build_Standalone) && JucePlugin_Build_Standalone) || (defined(VANE_FX) && VANE_FX)
 #define VANE_VOICE_INPUT_ON_BY_DEFAULT true
#else
 #define VANE_VOICE_INPUT_ON_BY_DEFAULT false
#endif
#if defined(VANE_FX) && VANE_FX
 #define VANE_VOICE_INPUT_SET juce::AudioChannelSet::stereo()
#else
 #define VANE_VOICE_INPUT_SET juce::AudioChannelSet::mono()
#endif

// The reed-model packs every build has, after any a build adds (ReedModelPack.h packs()): Clair, the suite's EP,
// and Menagerie, the suite's other engines.
std::vector<vane::reedpack::Registration> vane::reedpack::builtIns()
{
    std::vector<Registration> r;
    r.push_back (vane::clairpack::registration());
    r.push_back (vane::menageriepack::registration());
    return r;
}

VaneProcessor::VaneProcessor()
    : AudioProcessor(BusesProperties()
#if ! JUCE_LINUX || (defined(VANE_FX) && VANE_FX)
        // Not in Vane on Linux, where an input would change the ports of its LV2 in saved sessions;
        // Vane FX has it everywhere, being nothing without it.
        // A voice to follow (docs/voice-input.md). Standalone only sees its main buses and starts with
        // input muted, so there it is on; plugin formats offer it as an input hosts may switch on.
        .withInput("Voice", VANE_VOICE_INPUT_SET, VANE_VOICE_INPUT_ON_BY_DEFAULT)
#endif
        .withOutput("Output", juce::AudioChannelSet::stereo(), true)),
      apvts(*this, nullptr, "Vane", createParameterLayout()),
      presetManager(apvts),
      profileManager(apvts)
{
    vane::suitelib::useAppGroup();   // on iPad: the suite's shared library folder, before anything reads it
   #if JUCE_IOS
    enkerliSuiteLibraryUseICloud();  // and, in the app, the suite's iCloud folder
   #endif
    presetManager.applyState = [this] (const juce::XmlElement& x) { loadStateXml (x); };
    // 15 voices: one per MPE member channel in the lower zone (channels 2–16).
    // MPESynthesiser has no "sound" concept — voices handle everything directly.
    //
    // All APVTS parameter pointers are obtained as LOCAL variables BEFORE the
    // voice-construction loop.  Do NOT use member variable pointers here.
    //
    // Pitfall: member pointers (pOutputLevel, pMacroBreathSrc …) are assigned
    // AFTER the voice loop below.  If you pass a member pointer into a voice
    // constructor, the voice receives the pre-assignment value — null — and
    // silently falls back to hard-coded defaults for pitchbend range, etc.
    // This was a real bug: all 15 voices played with ±2 st range regardless of
    // the parameter value because pPBRange was null inside every voice.
    auto* pMorphPos    = apvts.getRawParameterValue("oscMorphPos");
    auto* pPW          = apvts.getRawParameterValue("oscPW");
    auto* pDetune      = apvts.getRawParameterValue("oscDetune");
    auto* pCutoff      = apvts.getRawParameterValue("filterCutoff");
    auto* pRes         = apvts.getRawParameterValue("filterRes");
    auto* pFilterMode  = apvts.getRawParameterValue("filterMode");
    auto* pVeloMix     = apvts.getRawParameterValue("velocityMix");
    auto* pGlide       = apvts.getRawParameterValue("glideTime");
    auto* pMono        = apvts.getRawParameterValue("monoMode");
    auto* pPBRangeLocal       = apvts.getRawParameterValue("pitchbendRange");
    auto* pNonMPEPBRangeLocal = apvts.getRawParameterValue("nonMPEPBRange");
    auto* pGlideMode  = apvts.getRawParameterValue("glideMode");
    auto* pGlideCurve = apvts.getRawParameterValue("glideCurve");
    auto* pNoiseBlend = apvts.getRawParameterValue("noiseBlend");
    auto* pNoiseType  = apvts.getRawParameterValue("noiseType");
    auto* pFold       = apvts.getRawParameterValue("oscFold");
    auto* pInharm     = apvts.getRawParameterValue("oscInharm");
    auto* pSync       = apvts.getRawParameterValue("oscSync");
    for (int i = 0; i < 15; ++i)
        synth.addVoice(new SynthVoice(modMatrix, tuning,
                                      pMorphPos, pDetune, pPW, pCutoff, pRes, pFilterMode, pVeloMix,
                                      pGlide, &lastNoteHz, &lastVCALevel,
                                      &legatoGeneration, &lastOscPhase, &lastPmPhase, pMono,
                                      &lastFilterS1, &lastFilterS2, &lastCutoffHz,
                                      &meterPressure, &meterSlide, &meterPitchbend,
                                      pPBRangeLocal, pNonMPEPBRangeLocal,
                                      pGlideMode, pGlideCurve,
                                      pNoiseBlend, pNoiseType, pFold, pInharm, pSync));

    keepZoneAt.reserve(32);   // processBlock: never allocates
    // Lower zone: channel 1 is master, channels 2–16 are member channels
    juce::MPEZoneLayout zone;
    zone.setLowerZone(15);
    synth.setZoneLayout(zone);

    // Extra reed models (ReedModelPack.h): one pack per registration, its models after MiniSax and WindCore.
    {
        int first = vane::reedmodel::kFirstExtra;
        for (const auto& r : vane::reedpack::packs()) {
            PackSlot slot; slot.pack = r.create ? r.create() : nullptr; slot.first = first; slot.count = r.models.size();
            if (slot.pack != nullptr) {
                slot.pack->attach(apvts);
                for (int k = 0; k < slot.count && first + k < SynthVoice::kMaxModels; ++k) {
                    packForModel[(size_t) (first + k)] = slot.pack.get();
                    indexInPack[(size_t) (first + k)] = k;
                }
                reedPacks.push_back(std::move(slot));
            }
            first += r.models.size();
        }
        pWaveguideOnPack = apvts.getRawParameterValue("waveguideOn");
    }

    // Cache SynthVoice* once (avoid per-block dynamic_cast) for the per-voice meters.
    for (int i = 0; i < synth.getNumVoices(); ++i)
        voicePtrs.push_back(dynamic_cast<SynthVoice*>(synth.getVoice(i)));

    // Wire the transient library and APVTS pointers to every voice.
    // Must come after voicePtrs is populated and after the APVTS parameters
    // for the transient section exist (they were just added above).
    {
        auto* pTrGain    = apvts.getRawParameterValue("transientGain");
        auto* pTrDecay   = apvts.getRawParameterValue("transientDecay");
        auto* pTrChoice  = apvts.getRawParameterValue("transientChoice");
        auto* pTrTrigger = apvts.getRawParameterValue("transientTrigger");
        auto* pTrVar     = apvts.getRawParameterValue("transientVariation");
        auto* pTrFilt    = apvts.getRawParameterValue("transientFilter");
        auto* pTrDyn     = apvts.getRawParameterValue("transientDynamics");
        auto* pTrReso    = apvts.getRawParameterValue("transientResonate");
        auto* pTrDamp    = apvts.getRawParameterValue("transientDamping");
        auto* pTrMorph   = apvts.getRawParameterValue("transientMorph");
        auto* pUniV      = apvts.getRawParameterValue("unisonVoices");
        auto* pUniD      = apvts.getRawParameterValue("unisonDetune");
        auto* pUniW      = apvts.getRawParameterValue("unisonWidth");
        auto* pWgOn      = apvts.getRawParameterValue("waveguideOn");
        auto* pWgEmb     = apvts.getRawParameterValue("waveguideEmbouchure");
        auto* pWgStiff   = apvts.getRawParameterValue("waveguideReedStiffness");
        auto* pWgAper    = apvts.getRawParameterValue("waveguideReedAperture");
        auto* pWgDamp    = apvts.getRawParameterValue("waveguideBoreDamping");
        auto* pWgBell    = apvts.getRawParameterValue("waveguideBellBrightness");
        auto* pWgConical = apvts.getRawParameterValue("waveguideConical");
        auto* pWgNoise   = apvts.getRawParameterValue("waveguideBreathNoise");
        auto* pWgGrowl   = apvts.getRawParameterValue("waveguideGrowl");
        auto* pSbMode    = apvts.getRawParameterValue("synthBreathMode");
        auto* pSbAtk     = apvts.getRawParameterValue("synthBreathAttack");
        auto* pSbDec     = apvts.getRawParameterValue("synthBreathDecay");
        auto* pSbSus     = apvts.getRawParameterValue("synthBreathSustain");
        auto* pSbRel     = apvts.getRawParameterValue("synthBreathRelease");
        for (auto* v : voicePtrs) {
            if (v) {
                v->setTransientLibrary(&transientLib);
                v->setTransientParams(pTrGain, pTrDecay, pTrChoice, pTrTrigger, pTrVar, pTrFilt, pTrDyn,
                                      pTrReso, pTrDamp, pTrMorph);
                v->setWaveguideParams(pWgOn, pWgEmb, pWgStiff, pWgAper, pWgDamp,
                                      pWgBell, pWgConical, pWgNoise, pWgGrowl);
                v->setSynthBreathParams(pSbMode, pSbAtk, pSbDec, pSbSus, pSbRel, &sawRealExpression);
                v->setUnisonParams(pUniV, pUniD, pUniW);
                v->setUnisonHandoff(lastUnisonPhase.data(), &lastFilterRS1, &lastFilterRS2);
                v->setWaveguideHandoff(&lastWaveguideVoice);
                v->setTransposeParam(apvts.getRawParameterValue("transpose"));
                v->setWaveguideModel(apvts.getRawParameterValue("waveguideModel"));
                v->setWindCore(&windCharacter);
                v->setReedPacks(packForModel.data(), indexInPack.data(), SynthVoice::kMaxModels);
                v->setMasterBendRange(&masterBendRange, &perNoteBendRange);
                v->setStandardChannels(&routeStdMask, &hostMpe);
                v->setChannelBendRanges(channelBendRange.data());
                v->setVoiceParams(apvts.getRawParameterValue("voiceTongue"), apvts.getRawParameterValue("voiceChiff"), apvts.getRawParameterValue("voiceVowel"), apvts.getRawParameterValue("voiceBreath"), apvts.getRawParameterValue("voiceUpper"));
                v->setGlideLUT(glideLUT.data());
                v->setChordParams(apvts.getRawParameterValue("unisonMode"),
                                  chordSeq[0].data(), chordLen.data(), &chordRotIndex,
                                  &chordRotPlayed);
                v->setModOutSink(modOut.data());
            }
        }
    }

    pOutputLevel    = apvts.getRawParameterValue("outputLevel");
    pRoomMix        = apvts.getRawParameterValue("roomMix");
    pRoomSize       = apvts.getRawParameterValue("roomSize");
    pRoomTone       = apvts.getRawParameterValue("roomTone");
    pVowelEnable    = apvts.getRawParameterValue("vowelEnable");
    pVowelPos       = apvts.getRawParameterValue("vowelPos");
    pVowelFront     = apvts.getRawParameterValue("vowelFront");
    pVowelRound     = apvts.getRawParameterValue("vowelRound");
    pVowelAmount    = apvts.getRawParameterValue("vowelAmount");
    pVowelReso      = apvts.getRawParameterValue("vowelReso");
    pVowelMove      = apvts.getRawParameterValue("vowelMove");
    pVowelMode      = apvts.getRawParameterValue("vowelMode");
    pVoicePitch       = apvts.getRawParameterValue("voicePitch");
    pVoiceTranspose   = apvts.getRawParameterValue("voiceTranspose");
    pVoicePitchBend   = apvts.getRawParameterValue("voicePitchBend");
    pVoicePitchSlew   = apvts.getRawParameterValue("voicePitchSlew");
    pVoiceVowelRaw    = apvts.getRawParameterValue("voiceVowel");
    pWaveguideOnRaw2  = apvts.getRawParameterValue("waveguideOn");
    pVoiceMidiOut     = apvts.getRawParameterValue("voiceMidiOut");
    pNonMPEPBRangeRaw = apvts.getRawParameterValue("nonMPEPBRange");
    pMacroBreathSrc = apvts.getRawParameterValue("macroBreathSrc");
    pMacroBreathCC  = apvts.getRawParameterValue("macroBreathCC");
    pMacroExprSrc   = apvts.getRawParameterValue("macroExprSrc");
    pMacroExprCC    = apvts.getRawParameterValue("macroExprCC");
    for (int g = 0; g < ModSlots::NumAux; ++g)
        pAuxCC[(size_t) g] = apvts.getRawParameterValue("aux" + juce::String(g) + "_cc");


    // ── Generic mod-slot pool — the routing source of truth ───────────────────
    // 24 configurable slots.  Factory routing lives in the slot param DEFAULTS
    // (see createParameterLayout); the old fixed routes were removed.  Pre-slot
    // presets are reconstructed into slots on load (see setStateInformation).
    for (int n = 0; n < ModSlots::NumSlots; ++n) {
        const juce::String base = "modSlot" + juce::String(n);
        modMatrix.addSlot(apvts.getRawParameterValue(base + "_src"),
                          apvts.getRawParameterValue(base + "_dst"),
                          apvts.getRawParameterValue(base + "_amt"),
                          apvts.getRawParameterValue(base + "_curve"),
                          apvts.getRawParameterValue(base + "_scale"),
                          apvts.getRawParameterValue(base + "_en"));
    }

    parseLibraryManifest();   // parse the bundled factory table catalogue
    restoreGlideCurve();      // glide LUT → identity until a curve is drawn
    restoreChordSeqs();       // rotating-chord interval sequences (default until edited)

    // A new plug-in instance starts on the latest preset, as the app does (see
    // PresetManager::getLatestPresetName). The app is left to JUCE's standalone holder,
    // which brings back the state it last played. A host reopening a session calls
    // setStateInformation after this and replaces the whole state, so a saved project
    // keeps its own preset. Only in the plug-in build (JUCE_SHARED_CODE): the console
    // tools (renders, self-test) build the processor themselves and keep the defaults.
    // Not by wrapper type alone: a CLAP instance, made by clap-juce-extensions, has none.
   #if defined(JUCE_SHARED_CODE) && JUCE_SHARED_CODE
    constexpr bool pluginBuild = true;
   #else
    constexpr bool pluginBuild = false;
   #endif
    if (pluginBuild && wrapperType != wrapperType_Standalone)
    {
        presetManager.loadLatestPreset();
        stateNotifier.restored();   // the starting point, not an edit to report
    }

#if JUCE_DEBUG
    // Run unit tests on every Debug build so regressions surface immediately while
    // debugging in a host.  NOTE: in the assembled plugin/standalone these test TUs
    // can be dead-stripped from the shared-code static lib, so this is a developer
    // convenience only.  The authoritative pass/fail gate is the dedicated
    // VaneSelfTest console target (Tools/SelfTest), which compiles the tests in
    // directly and returns exit code == failure count.
    juce::UnitTestRunner runner;
    runner.setAssertOnFailure(false);
    runner.runAllTests();
    bool anyFailed = false;
    for (int i = 0; i < runner.getNumResults(); ++i) {
        if (auto* r = runner.getResult(i)) {
            DBG("[TEST] " << r->unitTestName << " / " << r->subcategoryName
                << ": " << r->passes << " passed, " << r->failures << " failed");
            if (r->failures > 0) anyFailed = true;
        }
    }
    jassert(!anyFailed);   // breaks in the debugger at the failing assertion
#endif
}

VaneProcessor::~VaneProcessor() { keepPoller.reset(); stopVirtualPorts(); closeAllSources(); }

juce::String VaneProcessor::stateXmlForTake()
{
    auto state = apvts.copyState();
    vane::reedmodel::stampName(state);
    state.setProperty("routingV", 2, nullptr);
    auto xml = state.createXml();
    return xml != nullptr ? xml->toString() : juce::String();
}

// What makes the Sound: every parameter, and the state's own properties (tuning, table, curves, chords),
// leaving out the embedded wavetable bytes (its hash is there).
juce::int64 VaneProcessor::soundFingerprint() const
{
    juce::uint64 h = 1469598103934665603ull;
    auto mix = [&h] (juce::uint64 v) { h = (h ^ v) * 1099511628211ull; };
    for (auto* prm : getParameters()) mix ((juce::uint64) juce::roundToInt (prm->getValue() * 1.0e6f));
    const auto& st = apvts.state;
    for (int i = 0; i < st.getNumProperties(); ++i)
    {
        const auto id = st.getPropertyName (i);
        if (id.toString() == "wavetableData" || id.toString() == "presetName") continue;
        mix ((juce::uint64) id.toString().hashCode64()); mix ((juce::uint64) st[id].toString().hashCode64());
    }
    mix ((juce::uint64) presetManager.getCurrentPresetName().hashCode64());
    return (juce::int64) h;
}

void VaneProcessor::watchSoundForTakes()
{
    const auto print = soundFingerprint();
    const auto name = presetManager.getCurrentPresetName();
    const double t = juce::Time::getMillisecondCounterHiRes() * 0.001;
    if (soundPrint == 0) { soundPrint = print; soundPrintName = name; takes.noteSound (name, stateXmlForTake(), false); return; }
    if (name != soundPrintName)
    {   // another preset: noted at once, where it starts
        soundPrint = print; soundPrintName = name; soundPending = false;
        takes.noteSound (name, stateXmlForTake(), false);
        return;
    }
    if (print != soundPrint)
    {
        if (! soundPending || print != pendingPrint) { if (! soundPending) pendingFirst = t; soundPending = true; pendingPrint = print; pendingSince = t; }
        // An edit is noted once it has settled for a second, or every three seconds while it goes on.
        if (t - pendingSince >= 1.0 || t - pendingFirst >= 3.0)
        {
            soundPrint = print; soundPending = false;
            takes.noteSound (name, stateXmlForTake(), true);
        }
    }
    else soundPending = false;
}

void VaneProcessor::keepTake (double seconds)
{
    vane::TakeKeeper::Request req;
    req.seconds = seconds;
    req.soundName = presetManager.getCurrentPresetName();
    req.stateXml = stateXmlForTake();
    req.group = takeGroupName;
    req.title = {};
    req.instance = instanceId;
    req.label = trackName;
    takes.keep (req, [this] (juce::var take) {
        // a group take closes once its members have had their time: then its library item is written
        if (take.hasProperty ("answerByNs")) takes.closeLater (juce::File (take.getProperty ("path", "").toString()), (juce::int64) take.getProperty ("answerByNs", 0));
        if (onTakeKept) onTakeKept (take);
    });
}

void VaneProcessor::updateTrackProperties (const TrackProperties& p)
{
    trackName = p.name.value_or (juce::String()).trim();
    trackColour = p.colourARGB.has_value() ? "#" + juce::String::toHexString ((int) (*p.colourARGB & 0xffffffu)).paddedLeft ('0', 6)
                                           : juce::String();
}

void VaneProcessor::answerGroupCalls()
{
    takes.closeDue();
    const auto calls = groupCalls.fresh();   // (read even without a group: setting one later doesn't answer old calls)
    if (takeGroupName.isEmpty()) return;
    for (const auto& c : calls)
    {
        vane::TakeKeeper::Member me;
        me.group = takeGroupName; me.trackName = trackName; me.trackColour = trackColour; me.instance = instanceId;
        me.soundName = presetManager.getCurrentPresetName(); me.stateXml = stateXmlForTake();
        takes.answer (c, me, [] (juce::var part) {
            if (part.hasProperty ("error")) DBG ("Vane: couldn't add its part to a group take: " << part.getProperty ("error", "").toString());
        });
    }
}

void VaneProcessor::prepareToPlay(double sampleRate, int samplesPerBlock)
{
    takes.prepare(sampleRate);
    if (pKeepCC == nullptr) pKeepCC = apvts.getRawParameterValue("keepCC");
    if (keepPoller == nullptr && ! isNonRealtime()) keepPoller = std::make_unique<KeepPoller>(*this);
    synth.setCurrentPlaybackSampleRate(sampleRate);
    modMatrix.prepare(sampleRate, samplesPerBlock);
    voiceTracker.prepare(sampleRate);
    voiceWasActive = false;
    voiceNotes.reset(); voiceMidi.ensureSize(4096); hostMidiKept.ensureSize(8192); voiceCC2 = voiceCC74 = -1;

    for (int i = 0; i < synth.getNumVoices(); ++i)
        if (auto* v = dynamic_cast<SynthVoice*>(synth.getVoice(i)))
            v->prepare(sampleRate, samplesPerBlock);
    for (auto& slot : reedPacks) slot.pack->prepare(sampleRate, samplesPerBlock);

    // 20 ms ramp so output-level automation never causes a zipper click.
    room.prepare(sampleRate);
    masterGain.reset(sampleRate, 0.020);
    masterGain.setCurrentAndTargetValue(pOutputLevel ? pOutputLevel->load() : 1.0f);
    formantL.prepare(sampleRate);
    formantR.prepare(sampleRate);

    // Oscillator::prepare() reset each voice to the built-in default; re-apply the
    // loaded table (if any) so it survives a sample-rate change.
    applyWavetableToVoices();

    // Spectrum analyser: Hann window (sample-rate independent).
    for (int i = 0; i < kSpecSize; ++i)
        specWindow[(size_t) i] = 0.5f - 0.5f * std::cos (juce::MathConstants<float>::twoPi
                                                         * (float) i / (float) (kSpecSize - 1));
    specPos = 0; specReady = false;
}

void VaneProcessor::pushSpectrumSamples (const float* x, int n)
{
    for (int i = 0; i < n; ++i) {
        specAccum[(size_t) specPos++] = x[i];
        if (specPos >= kSpecSize) { computeSpectrum(); specPos = 0; }
    }
}

void VaneProcessor::computeSpectrum()
{
    const double sr = getSampleRate();
    if (sr <= 0.0) return;

    for (int i = 0; i < kSpecSize; ++i) specWork[(size_t) i] = specAccum[(size_t) i] * specWindow[(size_t) i];
    std::fill (specWork.begin() + kSpecSize, specWork.end(), 0.0f);
    specFFT.performFrequencyOnlyForwardTransform (specWork.data());   // magnitudes in [0..kSpecSize/2]

    const float fmin = 30.0f;
    const float fmax = juce::jmax (8000.0f, (float) sr * 0.5f);
    const float norm = 2.0f / (float) kSpecSize;
    std::array<float, kSpecBins> binMax {};
    for (int k = 1; k <= kSpecSize / 2; ++k) {
        const float f = (float) k * (float) sr / (float) kSpecSize;
        if (f < fmin) continue;
        int b = (int) (std::log (f / fmin) / std::log (fmax / fmin) * (kSpecBins - 1) + 0.5f);
        b = juce::jlimit (0, kSpecBins - 1, b);
        binMax[(size_t) b] = juce::jmax (binMax[(size_t) b], specWork[(size_t) k]);
    }
    for (int b = 0; b < kSpecBins; ++b) {
        const float db = 20.0f * std::log10 (binMax[(size_t) b] * norm + 1.0e-9f);
        specBins[(size_t) b].store (juce::jlimit (0.0f, 1.0f, (db + 80.0f) / 80.0f),
                                    std::memory_order_relaxed);   // −80..0 dB → 0..1
    }
    specReady = true;
}

// ── Editable mod-curve anchors ──────────────────────────────────────────────
std::vector<std::pair<float, float>> VaneProcessor::parseAnchors (const juce::String& s)
{
    std::vector<std::pair<float, float>> pts;
    auto tokens = juce::StringArray::fromTokens (s, ";", "");
    for (auto& t : tokens) {
        auto xy = juce::StringArray::fromTokens (t.trim(), ",", "");
        if (xy.size() == 2)
            pts.emplace_back (xy[0].getFloatValue(), xy[1].getFloatValue());
    }
    return pts;
}

juce::String VaneProcessor::serializeAnchors (const std::vector<std::pair<float, float>>& pts)
{
    juce::String s;
    for (const auto& p : pts) s << juce::String (p.first, 4) << "," << juce::String (p.second, 4) << ";";
    return s;
}

void VaneProcessor::setSlotCurveAnchors (int slot, const std::vector<std::pair<float, float>>& pts)
{
    if (slot < 0 || slot >= ModSlots::NumSlots) return;
    apvts.state.setProperty ("modSlot" + juce::String (slot) + "_anchors",
                             serializeAnchors (pts), nullptr);
    modMatrix.setRouteCurve (slot, pts);   // slot N == route N (slots added in order)
}

void VaneProcessor::restoreAllSlotCurves()
{
    for (int n = 0; n < ModSlots::NumSlots; ++n) {
        const auto s = apvts.state.getProperty ("modSlot" + juce::String (n) + "_anchors", "").toString();
        modMatrix.setRouteCurve (n, parseAnchors (s));   // empty → LUT off (enum fallback)
    }
}

void VaneProcessor::setGlideAnchors (const std::vector<std::pair<float, float>>& pts)
{
    apvts.state.setProperty ("glideAnchors", serializeAnchors (pts), nullptr);
    ModMatrix::buildCurveLUT (pts, glideLUT);   // empty → identity (linear) trajectory
}

void VaneProcessor::restoreGlideCurve()
{
    ModMatrix::buildCurveLUT (parseAnchors (apvts.state.getProperty ("glideAnchors", "").toString()),
                              glideLUT);
}

// ── Rotating-chord sequences ────────────────────────────────────────────────
float VaneProcessor::parseChordInterval (const juce::String& token)
{
    const juce::String t = token.trim();
    if (t.isEmpty()) return std::numeric_limits<float>::quiet_NaN();

    // Just ratio "a:b" or "a/b" -> 12·log2(a/b).  e.g. 3:2 -> 7.0196 semitones.
    const int sep = t.containsChar (':') ? t.indexOfChar (':')
                  : t.containsChar ('/') ? t.indexOfChar ('/') : -1;
    if (sep >= 0) {
        const float a = t.substring (0, sep).trim().getFloatValue();
        const float b = t.substring (sep + 1).trim().getFloatValue();
        if (a > 0.0f && b > 0.0f)
            return 12.0f * std::log2 (a / b);
        return std::numeric_limits<float>::quiet_NaN();
    }

    // Decimal semitones ("7", "7.02", "-5").  Reject non-numeric junk: a bare "0"
    // is valid (unison), but "abc" yields 0.0 from getFloatValue, so require that
    // the token actually starts like a number.
    if (! (t.containsAnyOf ("0123456789")
           && (juce::CharacterFunctions::isDigit (t[0]) || t[0] == '-' || t[0] == '+' || t[0] == '.')))
        return std::numeric_limits<float>::quiet_NaN();
    return t.getFloatValue();
}

void VaneProcessor::setChordSeqs (const juce::String& serialized)
{
    apvts.state.setProperty ("chordSeqs", serialized, nullptr);
    for (auto& row : chordSeq) row.fill (0.0f);
    chordLen.fill (0);
    auto voices = juce::StringArray::fromTokens (serialized, ";", "");
    for (int j = 0; j < SynthVoice::kMaxUnison - 1 && j < voices.size(); ++j) {
        auto steps = juce::StringArray::fromTokens (voices[j].trim(), ",", "");
        int n = 0;
        for (auto& s : steps) {
            if (n >= SynthVoice::kChordSteps) break;
            const float semis = parseChordInterval (s);
            if (std::isnan (semis)) continue;                       // skip blanks / junk
            chordSeq[(size_t) j][(size_t) n++] = juce::jlimit (-48.0f, 48.0f, semis);
        }
        chordLen[(size_t) j] = n;
    }
}

juce::String VaneProcessor::chordSeqsString() const
{
    return apvts.state.getProperty ("chordSeqs", "").toString();
}

void VaneProcessor::restoreChordSeqs()
{
    // Default rotation if none saved: a gently rotating stacked voicing.
    const juce::String def = "3,4;7,5;10,9;12,7;5,3";
    setChordSeqs (apvts.state.getProperty ("chordSeqs", def).toString());
}

void VaneProcessor::parseLibraryManifest()
{
    library.clear();
    const juce::String json (BinaryDataLib::library_json,
                             (size_t) BinaryDataLib::library_jsonSize);
    auto root = juce::JSON::parse (json);
    const juce::Array<juce::var>* tables = nullptr;
    if (auto* obj = root.getDynamicObject())
        tables = obj->getProperty ("tables").getArray();
    if (tables == nullptr) return;
    for (const auto& t : *tables) {
        LibraryEntry e;
        e.id          = t["id"].toString();
        e.file        = t["file"].toString();
        e.title       = t["title"].toString();
        e.family      = t["family"].toString();
        e.morphIntent = t["morphIntent"].toString();
        e.license     = t["license"].toString();
        e.frameCount  = (int) t["frameCount"];
        if (auto* tagsArr = t["tags"].getArray())
            for (auto& tag : *tagsArr) e.tags.add (tag.toString());
        if (e.id.isNotEmpty()) library.add (e);
    }
}

// Map a source filename to the symbol juce_add_binary_data generates for it.
// JUCE replaces every character that is not a letter or digit with '_', and
// preserves the original case.  So "AKWF_violin.wav" -> "AKWF_violin_wav".
// (Must match BinaryDataBuilder exactly, or getNamedResource returns nullptr.)
static juce::String binaryDataSymbol (const juce::String& filename)
{
    juce::String s;
    for (auto c : filename)
        s << (juce::CharacterFunctions::isLetterOrDigit (c) ? c : (juce::juce_wchar) '_');
    return s;
}

// Binary-data lookup: manifest file name -> resource symbol (case preserved).
bool VaneProcessor::loadLibraryTable (const juce::String& id)
{
    // Derive the resource symbol from the manifest's file name, not the id:
    // ids are lowercase ("akwf_violin") but files keep case ("AKWF_violin.wav").
    juce::String resName;
    for (const auto& e : library)
        if (e.id == id) { resName = binaryDataSymbol (e.file); break; }
    if (resName.isEmpty()) return false;
    int sz = 0;
    const char* data = BinaryDataLib::getNamedResource (resName.toRawUTF8(), sz);
    if (data == nullptr || sz <= 0) return false;

    // Find the title for display.
    for (const auto& e : library) if (e.id == id) { activeWtName = e.title; break; }
    juce::MemoryBlock mb (data, (size_t) sz);
    const bool ok = setWavetableFromData (mb);
    if (ok) apvts.state.setProperty ("wavetableLibraryId", id, nullptr);
    return ok;
}

void VaneProcessor::applyWavetableToVoices()
{
    for (auto* v : voicePtrs)
        if (v != nullptr)
            v->setWavetable (activeWavetable);   // nullptr → built-in default (Oscillator falls back)
}

void VaneProcessor::wavetableDisplay (juce::Array<juce::var>& out, int n,
                                      float& frameOut, int& framesOut) const
{
    frameOut = 0.0f; framesOut = 0;
    const Wavetable* wt = activeWavetable;
    if (wt == nullptr || wt->numFrames() < 1) return;
    const int nf = wt->numFrames();
    framesOut = nf;

    // Live morph while a voice sounds; otherwise the knob position.
    bool sounding = false;
    for (auto* v : voicePtrs) if (v != nullptr && v->meterActive()) { sounding = true; break; }
    float m = meterMorph.load (std::memory_order_relaxed);
    if (! sounding) { if (auto* p = apvts.getRawParameterValue ("oscMorphPos")) m = p->load(); }
    m = juce::jlimit (0.0f, 1.0f, m);

    const float pos = m * (float) (nf - 1);
    int   iA   = (int) pos;
    if (iA > nf - 2) iA = (nf >= 2 ? nf - 2 : 0);
    const float blend = (nf >= 2) ? pos - (float) iA : 0.0f;
    frameOut = pos;

    const int top = Wavetable::kNumMipLevels - 1;   // full-bandwidth shape for display
    const int iB  = (nf >= 2) ? iA + 1 : iA;
    for (int p = 0; p < n; ++p) {
        const float ph = (float) p / (float) n;
        const float a = wt->read (iA, top, ph);
        const float b = wt->read (iB, top, ph);
        out.add (juce::var (a + blend * (b - a)));
    }
}

void VaneProcessor::wavetableFilmstrip (juce::Array<juce::var>& cols, int numCols,
                                        int pts, int& framesOut) const
{
    framesOut = 0;
    const Wavetable* wt = activeWavetable;
    if (wt == nullptr || wt->numFrames() < 1) return;
    const int nf = wt->numFrames();
    framesOut = nf;
    const int n   = juce::jmin (numCols, nf);
    const int top = Wavetable::kNumMipLevels - 1;
    for (int c = 0; c < n; ++c) {
        const int frame = (n > 1) ? (int) std::lround ((double) c / (n - 1) * (nf - 1)) : 0;
        juce::Array<juce::var> pcol;
        for (int p = 0; p < pts; ++p)
            pcol.add (juce::var (wt->read (frame, top, (float) p / (float) pts)));
        cols.add (juce::var (pcol));
    }
}

bool VaneProcessor::loadWavetable (const juce::File& file)
{
    juce::MemoryBlock mb;
    if (! file.loadFileAsData (mb)) return false;
    activeWtName = file.getFileNameWithoutExtension();
    return setWavetableFromData (mb);
}

// Content-addressed wavetable library: loaded tables are stored once here keyed
// by hash, so the same table across many presets is a single file.  Presets
// reference the hash; DAW projects still embed (self-contained).
static juce::File wavetableLibraryDir()
{
    auto d = juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory)
                 .getChildFile (VANE_DATA_FOLDER).getChildFile ("Wavetables");
    if (! d.exists()) d.createDirectory();
    return d;
}

// FNV-1a 64-bit content hash (dependency-free; juce::MD5 lives in juce_cryptography
// which we don't link).  64 bits is ample for dedup of a personal table library.
static juce::String hashBytes (const void* data, size_t n)
{
    const auto* p = static_cast<const uint8_t*> (data);
    uint64_t h = 1469598103934665603ull;
    for (size_t i = 0; i < n; ++i) { h ^= p[i]; h *= 1099511628211ull; }
    return juce::String::toHexString ((juce::int64) h).paddedLeft ('0', 16);
}

// Process-wide cache of built (band-limited, mip-mapped) wavetables.  Building a
// table runs an FFT mip-map pass per frame (Wavetable::build — 12 FFTs/frame);
// the same table recurs across plugin instances and every preset switch, so we
// build each exactly once — keyed by content hash + phase-align mode — and hand
// out the immutable, shared result.  Shared ownership also collapses N instances'
// copies of the same table to a single one in memory.  The built Wavetable is
// read-only after construction, so sharing it across instances and audio threads
// is safe.
static std::shared_ptr<const Wavetable> buildOrGetCachedWavetable (
        const juce::MemoryBlock& mb, bool phaseAlign, const juce::String& hash)
{
    static std::mutex cacheMutex;
    static std::map<juce::String, std::shared_ptr<const Wavetable>> cache;

    const juce::String key = hash + (phaseAlign ? "#pa" : "#raw");   // build differs by mode
    {
        const std::scoped_lock lock (cacheMutex);
        if (auto it = cache.find (key); it != cache.end()) return it->second;
    }

    // Build outside the lock (the FFT pass is the expensive part).  If two threads
    // race the same key they both build; emplace keeps whichever lands first and
    // the loser's copy is discarded — cheap and correct.
    auto built = std::make_shared<const Wavetable> (
        Wavetable::loadFromMemory (mb.getData(), mb.getSize(), Wavetable::kTableSize, phaseAlign));
    if (! built->isValid()) return nullptr;

    const std::scoped_lock lock (cacheMutex);
    return cache.emplace (key, std::move (built)).first->second;
}

bool VaneProcessor::setWavetableFromData (const juce::MemoryBlock& mb)
{
    const auto hash   = hashBytes (mb.getData(), mb.getSize());
    auto       shared = buildOrGetCachedWavetable (mb, wtPhaseAlign, hash);   // built once, then cached
    if (shared == nullptr) return false;

    activeWavetableHold = shared;            // keep the active table alive for this instance
    activeWavetable     = shared.get();      // raw ptr handed to voices
    activeWtFrames      = shared->numFrames();
    lastWtData          = mb;                // keep for phase-align rebuilds

    // Store once in the on-disk library (dedup) and record the reference.
    auto libFile = wavetableLibraryDir().getChildFile (hash + ".wav");
    if (! libFile.existsAsFile()) libFile.replaceWithData (mb.getData(), mb.getSize());

    apvts.state.setProperty ("wavetableHash", hash, nullptr);          // preset reference
    apvts.state.setProperty ("wavetableName", activeWtName, nullptr);
    apvts.state.setProperty ("wavetableData",                          // project self-containment
                             juce::Base64::toBase64 (mb.getData(), mb.getSize()), nullptr);

    applyWavetableToVoices();
    return true;
}

void VaneProcessor::restoreWavetableFromState()
{
    wtPhaseAlign = (bool) apvts.state.getProperty ("wavetablePhaseAlign", false);
    activeWtName = apvts.state.getProperty ("wavetableName", activeWtName).toString();

    // 1. Embedded bytes (DAW projects, and pre-library presets).
    const auto b64 = apvts.state.getProperty ("wavetableData", juce::String()).toString();
    if (b64.isNotEmpty()) {
        juce::MemoryOutputStream mos;
        if (juce::Base64::convertFromBase64 (mos, b64) && mos.getDataSize() > 0) {
            juce::MemoryBlock mb (mos.getData(), mos.getDataSize());
            if (setWavetableFromData (mb)) return;
        }
    }
    // 2. Reference by hash → resolve from the library (lean presets).
    const auto hash = apvts.state.getProperty ("wavetableHash", juce::String()).toString();
    if (hash.isNotEmpty()) {
        auto libFile = wavetableLibraryDir().getChildFile (hash + ".wav");
        juce::MemoryBlock mb;
        if (libFile.existsAsFile() && libFile.loadFileAsData (mb) && setWavetableFromData (mb))
            return;
    }
    // 3. Nothing available → built-in.
    useBuiltInWavetable();
}

void VaneProcessor::releaseResources() {}

bool VaneProcessor::isBusesLayoutSupported(const BusesLayout& layouts) const
{
    // The voice input is nothing, one channel or two (the two are averaged).
    const auto in = layouts.getMainInputChannelSet();
    return in.isDisabled() || in == juce::AudioChannelSet::mono() || in == juce::AudioChannelSet::stereo();
}

void VaneProcessor::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi)
{
    juce::ScopedNoDenormals noDenormals;
    takes.addMidi(midi);   // the MIDI as it arrived, for Keep
    if (auto* ph = getPlayHead())   // the host's tempo, so a kept take.mid opens in the DAW where it was played
        if (const auto pos = ph->getPosition())
        {
            if (const auto bpm = pos->getBpm()) takes.setTempo(*bpm);
            if (const auto sig = pos->getTimeSignature()) takes.setMeter(sig->numerator, sig->denominator);
        }
    voiceMidi.clear();
    const int   voicePitchMode = pVoicePitch != nullptr ? (int) std::lround(pVoicePitch->load()) : 0;
    const float pbRange = juce::jmax(1.0f, pNonMPEPBRangeRaw != nullptr ? pNonMPEPBRangeRaw->load() : 2.0f);
    // one VoiceNotes event as MIDI on channel 1, at sample `pos` of this block
    auto voiceEvent = [&] (const windcore::VoiceNotes::Event& ev, int pos) {
        using E = windcore::VoiceNotes::Event;
        if (ev.type == E::kNoteOn) {
            const int vel = juce::jlimit(1, 127, (int) std::lround(30.0f + 97.0f * voiceFollow));
            voiceMidi.addEvent(juce::MidiMessage::noteOn(1, juce::jlimit(0, 127, ev.note), (juce::uint8) vel), pos);
        } else if (ev.type == E::kNoteOff) {
            voiceMidi.addEvent(juce::MidiMessage::noteOff(1, juce::jlimit(0, 127, ev.note)), pos);
        } else if (ev.type == E::kBend) {
            const int pw = juce::jlimit(0, 16383, (int) std::lround(8192.0f + 8191.0f * juce::jlimit(-1.0f, 1.0f, ev.bend / pbRange)));
            voiceMidi.addEvent(juce::MidiMessage::pitchWheel(1, pw), pos);
        }
    };
    if (voicePitchMode == 0 && voiceNotes.note >= 0) {           // switched off with a note sounding
        voiceMidi.addEvent(juce::MidiMessage::noteOff(1, voiceNotes.note), 0);
        voiceMidi.addEvent(juce::MidiMessage::pitchWheel(1, 8192), 0);
        voiceNotes.reset();
    }

    // Voice input: follow the voice before the buffer is cleared (inputs share its first channels).
    // The tracker works sample by sample; its answers are published once per block.
    {
        auto& vin = modMatrix.voiceInput;
        auto* inBus = getBusCount(true) > 0 ? getBus(true, 0) : nullptr;
        const int nIn = (inBus != nullptr && inBus->isEnabled()) ? juce::jmin(inBus->getNumberOfChannels(), buffer.getNumChannels()) : 0;
        if (nIn > 0) {
            const int n = buffer.getNumSamples();
            const float* a = buffer.getReadPointer(0);
            const float* b = nIn > 1 ? buffer.getReadPointer(1) : nullptr;
            bool onset = false;
            double sumA = 0.0, sumB = 0.0;
            for (int i = 0; i < n; ++i) {
                const bool on1 = voiceTracker.process(b != nullptr ? 0.5f * (a[i] + b[i]) : a[i]);
                onset |= on1; voiceOnsetSinceFrame |= on1;
                sumA += a[i]; if (b != nullptr) sumB += b[i];
                if (voicePitchMode > 0 && voiceTracker.frameReady) {
                    voiceNotes.glide = voicePitchMode == 2;
                    voiceNotes.transpose = pVoiceTranspose != nullptr ? pVoiceTranspose->load() : 0.0f;
                    voiceNotes.bendAmount = pVoicePitchBend != nullptr ? pVoicePitchBend->load() : 0.4f;
                    voiceNotes.slew = 0.001f * (pVoicePitchSlew != nullptr ? pVoicePitchSlew->load() : 40.0f);
                    voiceNotes.bendRange = pbRange;
                    windcore::VoiceNotes::Event evs[3];
                    const int ne = voiceNotes.process(voiceTracker.pitchNote, voiceTracker.periodicity, voiceTracker.open,
                                                      (float) (voiceTracker.hopSeconds()), evs, voiceOnsetSinceFrame);
                    voiceOnsetSinceFrame = false;
                    for (int k = 0; k < ne; ++k) voiceEvent(evs[k], i);
                }
            }
            // the channels as control signals (Input 1, Input 2): the block's average, DC and all
            const float mA = n > 0 ? (float) (sumA / n) : 0.0f, mB = b != nullptr && n > 0 ? (float) (sumB / n) : mA;
            vin.in1.store(juce::jlimit(-1.0f, 1.0f, mA), std::memory_order_relaxed);
            vin.in2.store(juce::jlimit(-1.0f, 1.0f, mB), std::memory_order_relaxed);
            const bool open = voiceTracker.open;
            vin.active.store(true, std::memory_order_relaxed);
            vin.open.store(open, std::memory_order_relaxed);
            vin.onsetThisBlock.store(onset, std::memory_order_relaxed);
            // Voice Vowel: back to front along a vowel chart's diagonal, scaled to the range this voice has used
            // lately so a narrow-ranging voice (or a low one) still sweeps the whole 0..1.
            {
                const double blockSec = (double) n / juce::jmax(1.0, getSampleRate());
                const float x = windcore::VoiceTracker::frontAxis(voiceTracker.f1, voiceTracker.f2);
                if (open) {
                    const float k = (float) juce::jlimit(0.0, 1.0, blockSec / 8.0);   // the range relaxes over about 8 s
                    voiceFrontLo = x < voiceFrontLo ? x : voiceFrontLo + k * (x - voiceFrontLo);
                    voiceFrontHi = x > voiceFrontHi ? x : voiceFrontHi + k * (x - voiceFrontHi);
                    if (voiceFrontHi - voiceFrontLo < 0.7f) {   // never closer than 0.7 octave: a steady vowel stays put
                        const float mid = 0.5f * (voiceFrontLo + voiceFrontHi);
                        voiceFrontLo = mid - 0.35f; voiceFrontHi = mid + 0.35f;
                    }
                }
                vin.vowel.store(juce::jlimit(0.0f, 1.0f, (x - voiceFrontLo) / (voiceFrontHi - voiceFrontLo)), std::memory_order_relaxed);
                vin.f1.store(voiceTracker.f1, std::memory_order_relaxed);
                vin.f2.store(voiceTracker.f2, std::memory_order_relaxed);
                vin.f3.store(voiceTracker.f3, std::memory_order_relaxed);
                vin.f4.store(voiceTracker.f4, std::memory_order_relaxed);
                // loudness as breath: follows the voice quickly while the mouth is open, and is held through a closure
                // (a half second to let go) so the attack after "t" is as loud as the voice, not as the silence.
                const float lv = open ? juce::jlimit(0.0f, 1.0f, 1.0f + (voiceTracker.levelDb - voiceTracker.peakDb) / 30.0f) : 0.0f;
                const float tau = open ? 0.008f : 0.5f;
                voiceFollow += (1.0f - std::exp(-(float) blockSec / tau)) * (lv - voiceFollow);
                vin.follow.store(voiceFollow, std::memory_order_relaxed);
                // for the panel's display: the vowel only while it is being spoken, the brightness fading after a consonant
                meterVoiceVowel.store(open ? vin.vowel.load(std::memory_order_relaxed) : meterVoiceVowel.load(std::memory_order_relaxed), std::memory_order_relaxed);
                meterVoiceLevel.store(vin.level.load(std::memory_order_relaxed), std::memory_order_relaxed);
                meterVoiceBright.store(onset ? juce::jmin(1.0f, 2.5f * voiceTracker.onsetBright)
                                             : meterVoiceBright.load(std::memory_order_relaxed) * (float) std::exp(-blockSec / 0.12),
                                       std::memory_order_relaxed);
            }
            vin.level.store(open ? juce::jlimit(0.0f, 1.0f, 1.0f + (voiceTracker.levelDb - voiceTracker.peakDb) / 30.0f) : 0.0f,
                            std::memory_order_relaxed);
            if (onset) {
                vin.brightness.store(juce::jlimit(0.0f, 1.0f, 2.5f * voiceTracker.onsetBright), std::memory_order_relaxed);
                vin.onsetLevel.store(voiceTracker.onsetLevel, std::memory_order_relaxed);
            }
            voiceWasActive = true;
        } else if (voiceWasActive) {
            voiceTracker.reset();
            vin.active.store(false, std::memory_order_relaxed);
            vin.open.store(false, std::memory_order_relaxed);
            vin.onsetThisBlock.store(false, std::memory_order_relaxed);
            vin.level.store(0.0f, std::memory_order_relaxed);
            voiceFollow = 0.0f; vin.follow.store(0.0f, std::memory_order_relaxed);
            if (voiceNotes.note >= 0) {                           // the input went away with a note sounding
                voiceMidi.addEvent(juce::MidiMessage::noteOff(1, voiceNotes.note), 0);
                voiceMidi.addEvent(juce::MidiMessage::pitchWheel(1, 8192), 0);
            }
            voiceNotes.reset();
            vin.in1.store(0.0f, std::memory_order_relaxed); vin.in2.store(0.0f, std::memory_order_relaxed);
            meterVoiceLevel.store(0.0f, std::memory_order_relaxed); meterVoiceBright.store(0.0f, std::memory_order_relaxed);
            voiceWasActive = false;
        }
    }
    buffer.clear();
    // With Voice Pitch on, the voice owns the notes: notes from the host (a Note Receiver, a keyboard) are
    // dropped, so two note sources cannot fight over one mono voice; its controllers and expression stay.
    if (voicePitchMode > 0 && modMatrix.voiceInput.active.load(std::memory_order_relaxed)) {
        hostMidiKept.clear();
        for (const auto meta : midi) {
            const auto m = meta.getMessage();
            if (! m.isNoteOnOrOff()) hostMidiKept.addEvent(m, meta.samplePosition);
        }
        midi.swapWith(hostMidiKept);
    }
    // the voice's notes play the synth like any incoming MIDI (they are merged before the MIDI is read below)
    if (! voiceMidi.isEmpty()) midi.addEvents(voiceMidi, 0, buffer.getNumSamples(), 0);

    // WindCore: control positions to settings and tables (does nothing unless one moved).
    if (pWaveguideModelRaw == nullptr) {
        pWaveguideModelRaw = apvts.getRawParameterValue("waveguideModel");
        for (int k = 0; k < windcore::Character::kNum; ++k)
            pWindRaw[(size_t) k] = apvts.getRawParameterValue(windParamId(k));
    }
    if (pWaveguideModelRaw && vane::reedmodel::is (pWaveguideModelRaw->load(), vane::reedmodel::WindCore) && pWindRaw[0] != nullptr) {
        float v[windcore::Character::kNum];
        for (int k = 0; k < windcore::Character::kNum; ++k) v[k] = pWindRaw[(size_t) k]->load();
        windCharacter.set(v);
    }
    // Extra reed models: each pack reads its settings and hears which of its models plays this block,
    // before the voices render (they ask it whether that model may play). The whole block is then timed
    // for the packs (a CPU guard, say).
    for (auto& slot : reedPacks) {
        vane::reedpack::BlockInfo info;
        info.numSamples = buffer.getNumSamples();
        info.offline = isNonRealtime();
        for (const auto m : midi) if (m.getMessage().isNoteOn()) { info.noteOnInBlock = true; break; }
        const int m = pWaveguideModelRaw ? juce::roundToInt(pWaveguideModelRaw->load()) : -1;
        const bool wgOn = pWaveguideOnPack && pWaveguideOnPack->load() > 0.5f;
        info.model = wgOn && m >= slot.first && m < slot.first + slot.count ? m - slot.first : -1;
        info.voiceActive = modMatrix.voiceInput.active.load(std::memory_order_relaxed);
        info.voiceOpen = modMatrix.voiceInput.open.load(std::memory_order_relaxed);
        info.voiceVowel = voiceTracker.vowel;
        info.breathSeen = sawBreathSource;
        slot.pack->beginBlock(info);
    }
    struct PackTimer {
        std::vector<PackSlot>& packs; int n;
        std::chrono::steady_clock::time_point t0 = std::chrono::steady_clock::now();
        ~PackTimer() {
            if (packs.empty()) return;
            const double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
            for (auto& slot : packs) slot.pack->endBlock(secs, n);
        }
    } packTimer { reedPacks, buffer.getNumSamples() };

    // Read all incoming CCs, channel pressure, and master-channel pitchbend. Controller and
    // pressure values are collected here and reach the mod matrix where they happen, between
    // the render segments below.
    numControls = 0;
    keepZoneAt.clear();
    for (const auto meta : midi) {
        auto msg = meta.getMessage();
        const int  ch      = msg.getChannel();              // 1..16, or 0 if none
        const bool chValid = ch >= 1 && ch <= 16;
        // MIDI probe (diagnostics): count host-routed events + record channels.
        if (chValid) {
            midiProbe.events.fetch_add (1, std::memory_order_relaxed);
            midiProbe.channelMask.fetch_or (1u << (ch - 1), std::memory_order_relaxed);
            if (msg.isPitchWheel()) {
                midiProbe.bends.fetch_add (1, std::memory_order_relaxed);
                midiProbe.lastBend.store ((ch << 16) | msg.getPitchWheelValue(), std::memory_order_relaxed);
            }
        }
        // Rig routing: a channel only feeds the mod matrix if its "mod" role is on.
        const bool modOK = ! chValid
                        || (routeModMask.load (std::memory_order_relaxed) & (1u << (ch - 1)));
        // The Breath macro's own source speaking (for models that take breath only from a breath controller):
        // its CC, or pressure when the macro reads aftertouch or MPE pressure. Latched, like sawRealExpression.
        {
            const int bSrc = pMacroBreathSrc ? (int) std::lround(pMacroBreathSrc->load()) : 0;
            const int bCC  = pMacroBreathCC  ? (int) std::lround(pMacroBreathCC->load())  : 2;
            if ((bSrc == 0 && msg.isController() && msg.getControllerNumber() == bCC)
                || (bSrc != 0 && msg.isChannelPressure() && msg.getChannelPressureValue() > 0))
                sawBreathSource = true;
        }
        if (msg.isController()) {
            const int cc = msg.getControllerNumber();
            // Keep from a pedal or a button: the Keep CC going from below 64 to 64 or more.
            if (pKeepCC != nullptr) {
                const int kcc = (int) std::lround(pKeepCC->load());
                if (kcc > 0 && cc == kcc) {
                    const int v = msg.getControllerValue();
                    if (v >= 64 && keepCCPrev < 64) keepRequested.store(true);
                    keepCCPrev = v;
                }
            }
            // The host's MPE Configuration Message (RPN 6 on channel 1 or 16): from then on its member channels are
            // MPE, whatever the rig says (SynthVoice::isStandardChannel). Zero members turns MPE off again.
            if (chValid) {
                if (cc == 101) rpnMsb[ch - 1] = (uint8_t) msg.getControllerValue();
                else if (cc == 100) rpnLsb[ch - 1] = (uint8_t) msg.getControllerValue();
                else if (cc == 6 && rpnMsb[ch - 1] == 0 && rpnLsb[ch - 1] == 6 && (ch == 1 || ch == 16))
                {
                    hostMpe.store (msg.getControllerValue() > 0, std::memory_order_relaxed);
                    midiProbe.rpn6.fetch_add (1, std::memory_order_relaxed);
                    // MPE off (0 member channels on channel 1): JUCE's lower zone would then use channel 1
                    // only, and notes on 2..16 would be dropped. Vane keeps its 15-member zone instead (the
                    // synth's copy of the message asks for 15); hostMpe says MPE is off, so the rig decides
                    // which channels are standard, as before any MPE message.
                    if (ch == 1 && msg.getControllerValue() == 0 && keepZoneAt.size() < keepZoneAt.capacity())
                        keepZoneAt.push_back (meta.samplePosition);
                }
                // Pitch-bend sensitivity (RPN 0) on a channel: its notes bend by that range (CC 6 semitones,
                // CC 38 cents). A section sends 2 on each part's channel, MPE 48 on the member channels.
                else if (cc == 6 && rpnMsb[ch - 1] == 0 && rpnLsb[ch - 1] == 0)
                    channelBendRange[(size_t) (ch - 1)].store ((float) msg.getControllerValue(), std::memory_order_relaxed);
                else if (cc == 38 && rpnMsb[ch - 1] == 0 && rpnLsb[ch - 1] == 0)
                {
                    auto& r = channelBendRange[(size_t) (ch - 1)];
                    const float semis = std::floor (r.load (std::memory_order_relaxed));
                    if (semis > 0.0f || msg.getControllerValue() > 0)
                        r.store (semis + msg.getControllerValue() / 100.0f, std::memory_order_relaxed);
                }
            }
            // 14-bit pairs (CC n + CC n+32) become one control at 14 bits; every
            // CC is still stored on its own number too (MIDI/Cc14.h).
            // They reach the mod matrix where they happen, in the render segments below.
            if (modOK) {
                Cc14Pairer::Out outs[2];
                const int n = cc14.process (ch, cc, msg.getControllerValue(), outs);
                for (int i = 0; i < n; ++i) pushControl (meta.samplePosition, outs[i].cc, outs[i].value);
            }
            // Has a real wind controller ever spoken on this instance? Only the
            // breath and expression CCs count — CC74 streams from any MPE
            // keyboard whether or not the player is blowing, so counting it
            // would switch synthetic breath off for exactly the keyboard
            // players it exists for. Latching, never cleared: a controller that
            // goes quiet mid-session has not stopped existing, and flipping
            // back would make the reed speak by itself between phrases.
            {
                const int bCC = pMacroBreathCC ? (int) std::lround(pMacroBreathCC->load()) : 2;
                const int eCC = pMacroExprCC   ? (int) std::lround(pMacroExprCC->load())   : 11;
                if (cc == bCC || cc == eCC)
                    sawRealExpression.store(true, std::memory_order_relaxed);
            }
            // MIDI-learn: capture the first CC seen while armed — but EXCLUDE the
            // CCs already used by the fixed sources (CC74 = MPE timbre/slide, and
            // the breath/expression CCs), so just playing a note (which streams
            // CC74) doesn't false-capture. Aux controls are some other CC.
            if (ccLearnArm.load(std::memory_order_relaxed) >= 0) {
                const int breathCC = pMacroBreathCC ? (int) std::lround(pMacroBreathCC->load()) : 2;
                const int exprCC   = pMacroExprCC   ? (int) std::lround(pMacroExprCC->load())   : 11;
                // Nor the LSB half of a 14-bit pair (CC34 under a 14-bit breath on CC2).
                if (cc != 74 && cc != breathCC && cc != exprCC
                    && cc != breathCC + 32 && cc != exprCC + 32 && ! cc14.isPairedLsb (ch, cc)) {
                    ccLearnResult.store(cc, std::memory_order_relaxed);
                    ccLearnArm.store(-1, std::memory_order_relaxed);
                }
            }
        }
        else if (msg.isChannelPressure()) {
            if (modOK) pushControl (meta.samplePosition, -1, static_cast<float>(msg.getChannelPressureValue()) / 127.0f);
            // Pressure counts too — an MPE controller IS an expression source.
            if (msg.getChannelPressureValue() > 0)
                sawRealExpression.store(true, std::memory_order_relaxed);
        }
        else if (msg.isNoteOn())
            meterVelocity.store (msg.getFloatVelocity(), std::memory_order_relaxed);  // held until next note
        // Channel-1 (non-MPE) pitchbend is intentionally NOT captured here.
        //
        // Discovery: for master-channel notes, JUCE's MPEInstrument updates
        // note.totalPitchbendInSemitones at each PB event during renderNextBlock
        // but never writes note.pitchbend.  Reading note.pitchbend.asSignedFloat()
        // in notePitchbendChanged() always returns 0 — the note-on value.
        //
        // The old approach of capturing pitchbend to a shared atomic here and
        // reading it in the voice caused "trill" artifacts on the Sylphyo: the
        // shared value was updated once per block (block-rate), whereas JUCE
        // calls notePitchbendChanged() mid-block with sub-sample accuracy.
        //
        // The correct approach: SynthVoice reads totalPitchbendInSemitones / 2
        // directly from currentlyPlayingNote in notePitchbendChanged(), which
        // gives the same per-event accuracy as member-channel MPE pitchbend.
    }

    // Resolve macro source bindings before each render segment (below).
    // The choice param returns 0.0/1.0/2.0 — round before casting to int.
    auto resolveMacros = [&] {
        // Breath macro: 0=CC, 1=Aftertouch, 2=MPE Pressure (per-voice)
        int breathSrc = pMacroBreathSrc ? static_cast<int>(std::round(pMacroBreathSrc->load())) : 0;
        if (breathSrc == 2) {
            // Per-voice MPE pressure — setMacroSlot marks it as voice-backed so
            // evaluate() reads it from voiceVals, not from macroValues[].
            modMatrix.setMacroSlot(0, 0.0f, ModSourceID::MPE_Pressure);
        } else if (breathSrc == 1) {
            modMatrix.setMacroSlot(0, modMatrix.getAftertouch(), -1);
        } else {
            int breathCC = pMacroBreathCC ? static_cast<int>(std::round(pMacroBreathCC->load())) : 2;
            breathCC = juce::jlimit(0, 127, breathCC);
            modMatrix.setMacroSlot(0, modMatrix.getCCValue(breathCC), -1);
        }

        // Expression macro: 0=CC, 1=Aftertouch
        int exprSrc = pMacroExprSrc ? static_cast<int>(std::round(pMacroExprSrc->load())) : 0;
        if (exprSrc == 1) {
            modMatrix.setMacroSlot(1, modMatrix.getAftertouch(), -1);
        } else {
            int exprCC = pMacroExprCC ? static_cast<int>(std::round(pMacroExprCC->load())) : 11;
            exprCC = juce::jlimit(0, 127, exprCC);
            modMatrix.setMacroSlot(1, modMatrix.getCCValue(exprCC), -1);
        }
        // MacroPressure (2), MacroSlide (3), MacroPitchbend (4) are always per-voice;
        // their macroVoiceBacking is set correctly in ModMatrix's defaults — no action needed.
    };

    // Push aux global-source CC bindings to the matrix (controller profiles).
    for (int g = 0; g < ModSlots::NumAux; ++g)
        if (pAuxCC[(size_t) g])
            modMatrix.setAuxCC(g, static_cast<int>(std::lround(pAuxCC[(size_t) g]->load())));

    // Decay the published mod-output meters; the sounding voice overwrites them in
    // renderNextBlock, so they fade to 0 when nothing is playing (Stage Outputs).
    for (auto& m : modOut) m.store(m.load(std::memory_order_relaxed) * 0.8f, std::memory_order_relaxed);

    // Rig routing: a channel's note-ons sound only if its "notes" role is on.
    // Default mask 0xFFFF passes everything through unchanged (no extra copy).
    const uint16_t nmask = routeNotesMask.load (std::memory_order_relaxed);
    // The host turning MPE off (see keepZoneAt above): the synth's copy asks for 15 member channels.
    juce::MidiBuffer forSynth;
    const bool copyForSynth = nmask != 0xFFFF || ! keepZoneAt.empty();
    if (copyForSynth) {
        size_t zoneMsg = 0;
        for (const auto meta : midi) {
            auto m = meta.getMessage();
            if (m.isNoteOnOrOff()) {
                const int c = m.getChannel();
                if (c >= 1 && c <= 16 && ! (nmask & (1u << (c - 1)))) continue;  // drop note
            }
            if (zoneMsg < keepZoneAt.size() && m.isControllerOfType (6) && m.getChannel() == 1
                && m.getControllerValue() == 0 && meta.samplePosition == keepZoneAt[zoneMsg]) {
                m = juce::MidiMessage::controllerEvent (1, 6, 15);
                ++zoneMsg;
            }
            forSynth.addEvent (m, meta.samplePosition);
        }
    }
    const juce::MidiBuffer& synthMidi = copyForSynth ? forSynth : midi;

    // Render in segments split at controller / channel-pressure events, so voices see
    // breath and expression where they happen rather than the block's last value (a
    // 30 ms tongued breath dip vanished inside one 1024-sample block). Events closer
    // than kMinSegment to the segment start apply from that start (<= 1.5 ms early).
    {
        constexpr int kMinSegment = 64;
        const int n = buffer.getNumSamples();
        int segStart = 0;
        auto renderSegment = [&] (int start, int len) {
            if (len <= 0) return;
            resolveMacros();
            synth.renderNextBlock(buffer, synthMidi, start, len);
        };
        for (int e = 0; e < numControls; ++e) {
            const auto& c = controls[(size_t) e];
            const int pos = juce::jlimit (0, n, c.pos);
            if (pos - segStart >= kMinSegment) { renderSegment (segStart, pos - segStart); segStart = pos; }
            if (c.cc >= 0) modMatrix.setCCValue (c.cc, c.value);
            else           modMatrix.setAftertouch (c.value);
        }
        numControls = 0;
        renderSegment (segStart, n - segStart);
    }

    // Extra reed models: each pack adds what its models played this block, in time order from the
    // control frames the voices posted.
    for (auto& slot : reedPacks)
        slot.pack->render(buffer.getWritePointer(0), buffer.getNumChannels() > 1 ? buffer.getWritePointer(1) : nullptr,
                          buffer.getNumSamples());

    // ── Per-voice MPE snapshot for the per-note visualiser ─────────────────────
    for (int i = 0; i < (int) voicePtrs.size() && i < kNumVoices; ++i) {
        auto* v = voicePtrs[i];
        if (v == nullptr) continue;
        auto& m = voiceMeters[i];
        const bool on = v->meterActive();
        m.level.store(on ? v->meterLevel() : 0.0f, std::memory_order_relaxed);
        if (on) {
            meterMorph.store(v->meterMorph(), std::memory_order_relaxed);   // live morph for WT display
            m.noteHz  .store(v->meterNoteHz(),   std::memory_order_relaxed);
            m.pressure.store(v->meterPressure(), std::memory_order_relaxed);
            m.slide   .store(v->meterSlide(),    std::memory_order_relaxed);
            m.bend    .store(v->meterBend(),     std::memory_order_relaxed);
            m.bendSemis.store(v->meterBendSemis(), std::memory_order_relaxed);
            m.velocity.store(v->meterVelocity(), std::memory_order_relaxed);
        }
    }

    // Publish macro-resolved meter values for the editor (relaxed: stale by one block is fine).
    // CC-backed macros: macroValues[] was just written above by setMacroSlot().
    // Per-voice macros (pressure, slide, pitchbend): written by the last active voice callback.
    meterBreath.store(modMatrix.getMacroValue(0), std::memory_order_relaxed);  // MacroBreath
    meterExpr.store  (modMatrix.getMacroValue(1), std::memory_order_relaxed);  // MacroExpr

    // ── Global vowel/formant stage (post-mix, in series after the synth) ───────
    // One persistent filter → mono legato stays seamless (vs a per-voice formant
    // that restarts cold each note).  vowelPos = base + the sounding voice's
    // VowelPos modulation (published into modOut), so Breath→Vowel still drives it.
    const bool  vEn   = pVowelEnable && pVowelEnable->load() > 0.5f;
    const float vAmt  = vEn ? (pVowelAmount ? pVowelAmount->load() : 0.0f) : 0.0f;
    const float vOpen = std::clamp((pVowelPos ? pVowelPos->load() : 0.0f)
                        + modOut[ModDestID::VowelPos].load(std::memory_order_relaxed), 0.0f, 1.0f);
    const float vFrnt = pVowelFront ? pVowelFront->load() : 0.5f;
    const float vRnd  = pVowelRound ? pVowelRound->load() : 0.0f;
    const float vRes  = pVowelReso ? pVowelReso->load() : 0.5f;
    const float vMov  = pVowelMove ? pVowelMove->load() : 0.0f;
    const auto  vMode = (pVowelMode && pVowelMode->load() > 0.5f)
                        ? FormantFilter::Mode::Wah : FormantFilter::Mode::Vowel;
    formantL.setMode(vMode);  formantR.setMode(vMode);
    // Voice Vowel on a source with no mouth of its own (the oscillator, MiniSax): the voice's formants set this
    // filter's vowel (F1 opens it, F2 fronts it) at the Voice Vowel strength, level-matched. WindCore takes
    // the vowel into its own mouth instead (SynthVoice).
    float fOpen = vOpen, fFrnt = vFrnt, fAmt = vAmt; auto fMode = vMode; bool fMatch = false;
    {
        const float vv = pVoiceVowelRaw != nullptr ? pVoiceVowelRaw->load() : 0.0f;
        const bool wgOn = pWaveguideOnRaw2 != nullptr && pWaveguideOnRaw2->load() > 0.5f;
        const bool reedMouth = wgOn && pWaveguideModelRaw != nullptr && pWaveguideModelRaw->load() > 0.5f;   // WindCore
        if (vv > 0.001f && ! reedMouth && modMatrix.voiceInput.active.load(std::memory_order_relaxed)) {
            const auto& vin = modMatrix.voiceInput;
            const float f1 = vin.f1.load(std::memory_order_relaxed), f2 = vin.f2.load(std::memory_order_relaxed);
            // the filter's own ranges: F1 270..850 Hz, F2 700..2300 Hz (it keeps the last vowel through a rest)
            fOpen = juce::jlimit(0.0f, 1.0f, std::log2(juce::jmax(1.0f, f1) / 270.0f) / std::log2(850.0f / 270.0f));
            fFrnt = juce::jlimit(0.0f, 1.0f, std::log2(juce::jmax(1.0f, f2) / 700.0f) / std::log2(2300.0f / 700.0f));
            fAmt  = vv;
            fMode = FormantFilter::Mode::Vowel;
            fMatch = true;
        }
    }
    formantL.setMode(fMode);  formantR.setMode(fMode);
    formantL.setLevelMatch(fMatch);  formantR.setLevelMatch(fMatch);
    formantL.setParams(fOpen, fFrnt, vRnd, fAmt, vRes, vMov);
    formantR.setParams(fOpen, fFrnt, vRnd, fAmt, vRes, vMov);

    // Apply master output level per-sample so automation ramps smoothly, then the
    // formant (pass-through when amount==0).
    masterGain.setTargetValue(pOutputLevel ? pOutputLevel->load() : 1.0f);
    auto* L = buffer.getWritePointer(0);
    auto* R = buffer.getNumChannels() > 1 ? buffer.getWritePointer(1) : nullptr;
    for (int i = 0; i < buffer.getNumSamples(); ++i) {
        float g = masterGain.getNextValue();
        L[i] = formantL.process(L[i] * g);
        if (R) R[i] = formantR.process(R[i] * g);
    }

    // Room: the space the instrument sounds in (does nothing at mix 0).
    room.setParams(pRoomMix ? pRoomMix->load() : 0.0f, pRoomSize ? pRoomSize->load() : 0.35f, pRoomTone ? pRoomTone->load() : 0.5f);
    room.process(L, R, buffer.getNumSamples());
    takes.addAudio(L, R, buffer.getNumSamples());   // what Vane played, for Keep

    pushSpectrumSamples (L, buffer.getNumSamples());   // real FFT of the output

    // The master pitch-bend range as the host left it, for the voices' channel-1 bend (see SynthVoice).
    {
        const auto zone = synth.getZoneLayout().getLowerZone();
        masterBendRange.store(zone.isActive() ? (float) zone.masterPitchbendRange : 2.0f, std::memory_order_relaxed);
        perNoteBendRange.store(zone.isActive() ? (float) zone.perNotePitchbendRange : 48.0f, std::memory_order_relaxed);
    }

    // MIDI out: only what the voice made (incoming MIDI is not passed through). With Voice MIDI Out on, its
    // notes and bends, plus its expression: loudness as CC2 (breath), back-to-front vowel as CC74, the
    // brightness of each consonant as CC71.
    midi.clear();
    if (pVoiceMidiOut != nullptr && pVoiceMidiOut->load() > 0.5f && modMatrix.voiceInput.active.load(std::memory_order_relaxed)) {
        midi.addEvents(voiceMidi, 0, buffer.getNumSamples(), 0);
        const int cc2  = juce::jlimit(0, 127, (int) std::lround(127.0f * voiceFollow));
        const int cc74 = juce::jlimit(0, 127, (int) std::lround(127.0f * modMatrix.voiceInput.vowel.load(std::memory_order_relaxed)));
        const int last = juce::jmax(0, buffer.getNumSamples() - 1);
        if (cc2 != voiceCC2)   { midi.addEvent(juce::MidiMessage::controllerEvent(1, 2, cc2), last);   voiceCC2 = cc2; }
        if (cc74 != voiceCC74) { midi.addEvent(juce::MidiMessage::controllerEvent(1, 74, cc74), last); voiceCC74 = cc74; }
        if (modMatrix.voiceInput.onsetThisBlock.load(std::memory_order_relaxed))
            midi.addEvent(juce::MidiMessage::controllerEvent(1, 71, juce::jlimit(0, 127, (int) std::lround(127.0f * modMatrix.voiceInput.brightness.load(std::memory_order_relaxed)))), 0);
    }
}

juce::AudioProcessorEditor* VaneProcessor::createEditor()
{
#if VANE_HEADLESS
    return nullptr;   // headless (Linux/MODEP) — host renders controls from ports
#else
    // WebView UI (design_handoff v2).  The legacy native editor (VaneEditor) is
    // retained in the build for reference/fallback but no longer instantiated.
    return new WebVaneEditor(*this);
#endif
}

void VaneProcessor::getStateInformation(juce::MemoryBlock& dest)
{
    auto state = apvts.copyState();
    vane::reedmodel::stampName(state);
    // Routing-format version tag.  v2 = generic mod slots are the routing source
    // of truth.  Its absence on load marks a pre-slot preset to migrate.
    state.setProperty("routingV", 2, nullptr);
    if (takeGroupName.isNotEmpty()) state.setProperty("takeGroup", takeGroupName, nullptr);   // the session's, not a preset's
    auto xml = state.createXml();
    copyXmlToBinary(*xml, dest);
}

// Reconstruct the generic mod slots from a pre-slot preset's legacy fixed-route
// params (read straight from the loaded XML).  Only runs when routingV < 2.
void VaneProcessor::migrateLegacyRoutingToSlots(const juce::XmlElement& xml)
{
    struct Legacy { int src, dst; const char* amt; const char* curve; };
    // src: 1=Breath 2=Expr 3=Pressure 4=Slide 6=Velocity (ModSlots source choices)
    // dst: 0=VCA 1=Cutoff 2=Reso 4=Morph 5=PW 6=Fold 7=Noise 8=Inharm
    static const Legacy kLegacy[] = {
        { 1,0,"breathVCAamt","breathVCACurve" }, { 2,0,"exprVCAamt","exprVCACurve" },
        { 3,0,"pressVCAamt","pressVCACurve" },   { 4,1,"cc74CutoffAmt","cc74CutoffCurve" },
        { 1,1,"breathCutoffAmt","breathCutoffCurve" }, { 2,1,"breathCutoffAmt","exprCutoffCurve" },
        { 3,1,"pressCutoffAmt","pressCutoffCurve" },   { 1,2,"breathResAmt","breathResCurve" },
        { 2,2,"breathResAmt","exprResCurve" },         { 6,1,"veloCutoffAmt","veloCutoffCurve" },
        { 4,2,"cc74ResAmt","cc74ResCurve" },
        { 4,4,"slideMorphAmt","slideMorphCurve" }, { 3,4,"pressMorphAmt","pressMorphCurve" },
        { 1,4,"breathMorphAmt","breathMorphCurve" },
        { 4,5,"slidePWAmt","slidePWCurve" }, { 3,5,"pressPWAmt","pressPWCurve" }, { 1,5,"breathPWAmt","breathPWCurve" },
        { 4,6,"slideFoldAmt","slideFoldCurve" }, { 3,6,"pressFoldAmt","pressFoldCurve" }, { 1,6,"breathFoldAmt","breathFoldCurve" },
        { 4,7,"slideNoiseAmt","slideNoiseCurve" }, { 3,7,"pressNoiseAmt","pressNoiseCurve" }, { 1,7,"breathNoiseAmt","breathNoiseCurve" },
        { 4,8,"slideInharmAmt","slideInharmCurve" }, { 3,8,"pressInharmAmt","pressInharmCurve" }, { 1,8,"breathInharmAmt","breathInharmCurve" },
    };

    // Read a legacy param's value from the loaded XML (APVTS stores each param as
    // a <PARAM id=".." value=".."/> child); fall back to the live default.
    auto readParam = [&] (const char* id, double fallback) -> double {
        if (auto* el = xml.getChildByAttribute("id", id))
            return el->getDoubleAttribute("value", fallback);
        if (auto* p = apvts.getRawParameterValue(id))
            return p->load();
        return fallback;
    };
    auto setSlot = [&] (int n, int src, int dst, float amt, int curve) {
        const juce::String b = "modSlot" + juce::String(n);
        auto put = [&] (const juce::String& id, float actual) {
            if (auto* p = dynamic_cast<juce::RangedAudioParameter*>(apvts.getParameter(id)))
                p->setValueNotifyingHost(p->convertTo0to1(actual));
        };
        put(b + "_src",   (float) src);   put(b + "_dst",   (float) dst);
        put(b + "_amt",   amt);           put(b + "_curve", (float) curve);
    };

    int slot = 0;
    for (const auto& L : kLegacy) {
        if (slot >= ModSlots::NumSlots) break;
        const double amt = readParam(L.amt, 0.0);
        if (std::abs(amt) < 1.0e-4) continue;             // skip inactive routes
        const int curve = (int) std::lround(readParam(L.curve, 0.0));
        setSlot(slot++, L.src, L.dst, (float) amt, curve);
    }
    // Clear any remaining slots so stale (Off-but-leftover) state can't linger.
    for (; slot < ModSlots::NumSlots; ++slot)
        setSlot(slot, 0, 0, 0.0f, 0);
}

// The rig's channel routing as the panel last compiled it (setMidiRouting), or, for a state saved before it
// was kept, the notes and mod channels its rig names (which controllers are standard is the panel's catalog;
// such a state keeps channel 1 only until the panel opens). A state with neither accepts every channel.
void VaneProcessor::restoreMidiRouting()
{
    const auto& st = apvts.state;
    if (st.hasProperty ("routeNotes")) {
        setMidiRouting ((int) st.getProperty ("routeNotes"), (int) st.getProperty ("routeMod", 0xFFFF),
                        (int) st.getProperty ("routeStd", 0x0001), false);
        return;
    }
    const auto masks = vane::rigMasks (st.getProperty ("rig").toString());
    setMidiRouting (masks.notes, masks.mod, 0x0001, false);
}

void VaneProcessor::setStateInformation(const void* data, int size)
{
    stateNotifier.restored();   // a load is the new starting point, not an edit
    if (auto xml = getXmlFromBinary(data, size))
    {
        // the Group comes back with a session; a take's or a preset's state has none and leaves it as it is
        if (xml->hasAttribute ("takeGroup")) takeGroupName = xml->getStringAttribute ("takeGroup").substring (0, 40);
        xml->removeAttribute ("takeGroup");   // (never into the parameters' state, so never into a preset)
        loadStateXml(*xml);
    }
}

// Everything a saved state brings back, whatever its route (DAW project, preset browser,
// text or clipboard import): the parameters, then the state properties that live outside
// them (tuning source and table, wavetable, curves, chord sequences) and the legacy
// migrations. Loading presets used to replace the state only, so their tuning source
// (and wavetable, curves...) were ignored until the next project load.
void VaneProcessor::loadStateXml(const juce::XmlElement& loaded)
{
    if (!loaded.hasTagName(apvts.state.getType())) return;
    juce::XmlElement copy (loaded);   // upgrade() edits it
    juce::XmlElement* xml = &copy;

    vane::reedmodel::upgrade(*xml);   // the saved model's name wins over its number
    apvts.replaceState(juce::ValueTree::fromXml(*xml));

    // Restore tuning source + internal tuning selection.
    {
        const auto src = apvts.state.getProperty ("tuningSource", "mts").toString();
        if      (src == "internal") tuning.setTuningSource (TuningSource::Internal);
        else if (src == "off")      tuning.setTuningSource (TuningSource::Bypass);
        else                        tuning.setTuningSource (TuningSource::FollowMTS);
        tuning.setInternalTuning (apvts.state.getProperty ("internalTuningId",
                                                          TuningClient::kDefaultInternalId).toString());
    }
    // Rebuild the embedded wavetable (or fall back to the built-in) before the
    // param migrations below, which may early-return.
    restoreWavetableFromState();
    restoreAllSlotCurves();   // rebuild each slot's editable response-curve LUT
    restoreGlideCurve();      // rebuild the glide trajectory LUT
    restoreChordSeqs();       // rebuild rotating-chord sequences
    restoreMidiRouting();     // the rig's channels, before the panel is opened

    // ── Routing migration (pre-slot → generic slots) ─────────────────────────
    // Presets saved before the slot system carry no routingV tag and store the
    // routing in the old fixed-route params.  Reconstruct it into the slots.
    // (Runs first — the Phase-2 block below can early-return.)
    if (xml->getIntAttribute("routingV", 1) < 2)
        migrateLegacyRoutingToSlots(*xml);

    // ── Backward-compat migration for Phase 2 (oscMorphPos / oscPW) ──────────
    //
    // Phase 2 replaced the discrete oscWave choice (0=Sine 1=Tri 2=Saw
    // 3=Square 4=Noise) with a continuous oscMorphPos (0=Sine 1=Tri 2=Sqr
    // 3=Saw) and a phase-distortion pw (0.5 = identity).
    //
    // Two failure modes when loading old presets:
    //
    // The decisive test is whether oscMorphPos is PRESENT in the loaded XML:
    //
    //   • oscMorphPos ABSENT  → genuinely pre-Phase-2 preset.  Map the old
    //     oscWave index to a morph position and reset pw.
    //   • oscMorphPos PRESENT → post-Phase-2 preset; its value is authoritative
    //     and MUST be trusted, even if a stale oscWave child is still in the XML.
    //     (oscWave is no longer a registered parameter, but old project files /
    //     carried-over presets can still carry it.  Migrating off it here would
    //     clobber the user's saved morph — e.g. a deliberate Sine (morphPos 0)
    //     would be forced back to Saw because the leftover oscWave reads 2.)
    //
    //   A) oscWave present, oscMorphPos / oscPW absent:
    //      JUCE sets absent params to normalised 0.0 (range minimum, not the
    //      declared default).  Both new params end up at 0.0 → Sine + extreme
    //      narrow pulse.  Correct by mapping the old discrete index.
    //
    //   B) oscWave present, oscMorphPos / oscPW also present (value 0.0):
    //      The project was saved AFTER a bad initial load of the old preset —
    //      JUCE wrote the range-minimum values into the saved state.  The
    //      presence of oscWave in the XML is the reliable indicator that this
    //      was originally a pre-Phase-2 preset; treat it the same as (A).
    //
    // In both cases: if oscWave is in the XML, map it to morphPos and reset pw.
    //
    // Old oscWave:   0=Sine  1=Triangle  2=Saw  3=Square  4=Noise
    // New morph pos: 0=Sine  1=Triangle  2=Sqr  3=Saw     (Noise → Phase 3)
    const bool hasMorphPos = (xml->getChildByAttribute("id", "oscMorphPos") != nullptr);
    if (!hasMorphPos)
    {
        if (auto* oldWaveEl = xml->getChildByAttribute("id", "oscWave")) {
            float morphPos = 3.0f;   // default: Saw
            switch (static_cast<int>(oldWaveEl->getDoubleAttribute("value", 2.0))) {
                case 0: morphPos = 0.0f; break;   // Sine
                case 1: morphPos = 1.0f; break;   // Triangle
                case 2: morphPos = 3.0f; break;   // Saw
                case 3: morphPos = 2.0f; break;   // Square
                default: morphPos = 3.0f; break;  // Noise / unknown → Saw
            }
            // setValueNotifyingHost() takes a normalised [0,1] value.
            // oscMorphPos range [0,3] linear → divide by 3.
            // oscPW: use getDefaultValue() so this stays correct regardless of range/skew.
            //   With range [0.5, 0.999] skew 2: normalised default = 0.0 → actual 0.5. ✓
            if (auto* p = apvts.getParameter("oscMorphPos"))
                p->setValueNotifyingHost(morphPos / 3.0f);
            if (auto* p = apvts.getParameter("oscPW"))
                p->setValueNotifyingHost(p->getDefaultValue());
            return;   // genuinely old preset migrated.
        }
    }
    // oscMorphPos present (or no oscWave to migrate from): trust the loaded state.

    // Belt-and-suspenders: a preset with no oscWave but also no oscMorphPos/oscPW
    // (shouldn't exist in practice, but guards against partial saves).
    auto restoreDefault = [&](const char* id) {
        if (xml->getChildByAttribute("id", id) == nullptr)
            if (auto* p = apvts.getParameter(id))
                p->setValueNotifyingHost(p->getDefaultValue());
    };
    restoreDefault("oscMorphPos");
    restoreDefault("oscPW");
}

juce::AudioProcessorValueTreeState::ParameterLayout VaneProcessor::createParameterLayout()
{
    juce::AudioProcessorValueTreeState::ParameterLayout layout;

    // ── Output level ─────────────────────────────────────────────────────────
    // Linear 0..1 gain applied post-synth.  Default 0.8 gives ~2 dB headroom
    // before clipping into downstream effects.
    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{"outputLevel", 1}, "Output Level",
        juce::NormalisableRange<float>(0.0f, 1.0f, 0.0f, 0.5f), 0.8f));

    // ── Room ─────────────────────────────────────────────────────────────────
    // A small space after everything else: early reflections and a short diffuse
    // tail, as a close microphone hears an instrument in a room. Mix 0 = off.
    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{"roomMix", 1}, "Room Mix", juce::NormalisableRange<float>(0.0f, 1.0f), 0.0f));
    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{"roomSize", 1}, "Room Size", juce::NormalisableRange<float>(0.0f, 1.0f), 0.35f));
    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{"roomTone", 1}, "Room Tone", juce::NormalisableRange<float>(0.0f, 1.0f), 0.5f));

    // ── Filter ───────────────────────────────────────────────────────────────
    // Default 1200 Hz: slide neutral + full breath opens to ~3.5 kHz;
    // slide full-up hits 20 kHz, slide full-down hits ~53 Hz.
    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{"filterCutoff", 1}, "Filter Cutoff",
        juce::NormalisableRange<float>(20.0f, 20000.0f, 0.0f, 0.25f), 1200.0f));

    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{"filterRes", 1}, "Filter Resonance",
        juce::NormalisableRange<float>(0.0f, 1.0f), 0.3f));

    layout.add(std::make_unique<juce::AudioParameterChoice>(
        juce::ParameterID{"filterMode", 1}, "Filter Mode",
        juce::StringArray{"LP", "BP", "HP"}, 0));

    // ── Vowel / formant stage (in series after the SVF, per voice) ────────────────
    // A 3-band formant resonator morphing A→E→I→O→U.  Disabled by default (adds
    // CPU per voice).  vowelPos is a mod destination (Breath → Vowel = talkbox).
    layout.add(std::make_unique<juce::AudioParameterBool>(
        juce::ParameterID{"vowelEnable", 1}, "Vowel Enable", false));
    // Articulatory axes (vowel v2): Open (vowelPos, also the Wah sweep), Front,
    // Round — together they span the IPA vowel chart.  Open is the VowelPos mod
    // destination (Breath→Open = mouth opens with air).
    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{"vowelPos", 1}, "Vowel Open",     // close→open (F1) / Wah sweep
        juce::NormalisableRange<float>(0.0f, 1.0f), 0.5f));
    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{"vowelFront", 1}, "Vowel Front",  // back→front (F2)
        juce::NormalisableRange<float>(0.0f, 1.0f), 0.5f));
    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{"vowelRound", 1}, "Vowel Round",  // lip rounding (lowers F2/F3)
        juce::NormalisableRange<float>(0.0f, 1.0f), 0.0f));
    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{"vowelAmount", 1}, "Vowel Amount",
        juce::NormalisableRange<float>(0.0f, 1.0f), 1.0f));
    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{"vowelReso", 1}, "Vowel Bite",     // band Q / talkbox bite
        juce::NormalisableRange<float>(0.0f, 1.0f), 0.5f));
    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{"vowelMove", 1}, "Vowel Move",     // random drift depth
        juce::NormalisableRange<float>(0.0f, 1.0f), 0.0f));
    // Formant stage mode.  Vowel = 5-formant morph; Wah = single swept resonant
    // band (position = sweep, Bite = Q, Breath→Vowel = auto-wah).  Append-only.
    layout.add(std::make_unique<juce::AudioParameterChoice>(
        juce::ParameterID{"vowelMode", 1}, "Formant Mode",
        juce::StringArray{"Vowel", "Wah"}, 0));

    // ── Oscillator ───────────────────────────────────────────────────────────
    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{"oscDetune", 1}, "Osc Detune",
        juce::NormalisableRange<float>(-100.0f, 100.0f), 0.0f));

    // Continuous morph through Sine → Triangle → Square → Sawtooth.
    // Default 3.0 (Sawtooth) matches the original fixed-waveform default.
    // Modulated by OscWaveshape destination (×3 scale inside SynthVoice).
    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{"oscMorphPos", 1}, "Osc Morph",
        juce::NormalisableRange<float>(0.0f, 1.0f), 0.0f));   // normalised position across the table

    // Noise blend: 0 = pure wavetable, 1 = pure noise.  Applied pre-filter so the
    // noise shares the same filter character as the oscillator signal.
    // Modulated by OscNoiseMix destination (direct additive offset, clamped 0..1).
    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{"noiseBlend", 1}, "Noise Blend",
        juce::NormalisableRange<float>(0.0f, 1.0f, 0.0f, 0.5f), 0.0f));

    // Noise character: White = flat spectrum, Pink ≈ −3 dB/oct, Brown ≈ −6 dB/oct.
    layout.add(std::make_unique<juce::AudioParameterChoice>(
        juce::ParameterID{"noiseType", 1}, "Noise Type",
        juce::StringArray{"White", "Pink", "Brown"}, 0));

    // Wavefold depth: 0 = transparent, 1 = heavy folding (pre-filter).
    // Reflective triangle fold — multiplies harmonic content for West-Coast timbres.
    // LINEAR range: the perceptual curve lives in Oscillator::foldDrive() (an
    // exponential amount→drive map), so the knob position already tracks perceived
    // brightness evenly — a param skew here would double-curve it.
    // Modulated by OscFold destination (direct additive offset, clamped 0..1).
    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{"oscFold", 1}, "Wavefold",
        juce::NormalisableRange<float>(0.0f, 1.0f), 0.0f));

    // Inharmonicity (FM index): 0 = harmonic, 1 = strong metallic/bell.
    // Phase-modulates the table read at a √2 (irrational) modulator ratio, so the
    // sidebands are inharmonic.  Modulated by OscInharm destination (additive 0..1).
    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{"oscInharm", 1}, "Inharmonicity",
        juce::NormalisableRange<float>(0.0f, 1.0f), 0.0f));

    // Wavetable hard-sync / transpose ratio: 1 = off, up to 8× (formant sweep).
    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{"oscSync", 1}, "Osc Sync",
        juce::NormalisableRange<float>(1.0f, 8.0f), 1.0f));

    // ── Stereo unison ─────────────────────────────────────────────────────────
    // Detuned oscillator copies spread across the stereo field (Vane was dual-mono).
    layout.add(std::make_unique<juce::AudioParameterChoice>(
        juce::ParameterID{"unisonVoices", 1}, "Unison Voices",
        juce::StringArray{"1", "2", "3", "4", "6"}, 0));   // index → {1,2,3,4,6}
    // Voice mode: Detune (cents) or Chord (rotating intervals — Kilgore/Brecker).
    layout.add(std::make_unique<juce::AudioParameterChoice>(
        juce::ParameterID{"unisonMode", 1}, "Unison Mode",
        juce::StringArray{"Detune", "Chord"}, 0));
    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{"unisonDetune", 1}, "Unison Detune",
        juce::NormalisableRange<float>(0.0f, 50.0f), 14.0f));   // cents spread
    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{"unisonWidth", 1}, "Unison Width",
        juce::NormalisableRange<float>(0.0f, 1.0f), 0.7f));

    // Phase-distortion pulse width: 0.5 = identity (no warp), 0.999 = near-Dirac.
    //
    // Range [0.5, 0.999] — the PD warp is symmetric around 0.5, so the two halves
    // [0, 0.5) and (0.5, 1] produce mirror-image spectra.  We keep only the upper
    // half so modulation is unambiguous and the UI has a clear "identity" minimum.
    //
    // Skew factor 2 (quadratic): proportion² mapping → more resolution near 0.5
    // (subtle warp in the lower 70 % of the knob range) and compressed extreme
    // values toward the top — matching the "partly exponential" perceptual feel.
    //
    // Modulated by OscPulseWidth destination (direct additive offset, clamped to range).
    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{"oscPW", 1}, "Osc Pulse Width",
        juce::NormalisableRange<float>(0.5f, 0.999f, 0.0f, 2.0f), 0.5f));

    // ── Performance ──────────────────────────────────────────────────────────
    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{"glideTime", 1}, "Glide Time",
        juce::NormalisableRange<float>(0.0f, 2000.0f, 0.0f, 0.5f), 0.0f));

    // Fixed Time: glideTime = total ramp duration in ms (same for any interval).
    // Fixed Rate: glideTime = ms per semitone; an octave takes 12× longer.
    layout.add(std::make_unique<juce::AudioParameterChoice>(
        juce::ParameterID{"glideMode", 1}, "Glide Mode",
        juce::StringArray{"Fixed Time", "Fixed Rate"}, 0));

    // Linear:      constant pitch rate in semitones/ms (Multiplicative smoother).
    // Exponential: 1-pole IIR in log2(Hz) — even semitone feel across the keyboard.
    // RC:          1-pole IIR in linear Hz — true analog RC circuit; snappier in the
    //              high register (larger Hz gap), heavier in the bass.
    layout.add(std::make_unique<juce::AudioParameterChoice>(
        juce::ParameterID{"glideCurve", 1}, "Glide Curve",
        juce::StringArray{"Linear", "Exponential", "RC", "Bezier"}, 0));

    // TODO: masterTune is declared and saved in presets but is NOT yet applied
    // in SynthVoice::renderNextBlock.  To wire it up:
    //   1. Pass the raw pointer to SynthVoice alongside pDetune.
    //   2. In renderNextBlock, add it to totalSemitones (in cents / 100).
    //   3. Consider whether it should also offset baseHz before smoothedHz is set
    //      in noteStarted() so portamento and MTS are both affected.
    // Transpose: wind controllers send WRITTEN pitch; a tenor sax sounds a major
    // ninth lower (-14), an alto a major sixth lower (-9), a soprano a tone (-2).
    layout.add(std::make_unique<juce::AudioParameterInt>(
        juce::ParameterID{"transpose", 1}, "Transpose (semitones)", -24, 24, 0));
    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{"masterTune", 1}, "Master Tune (cents)",
        juce::NormalisableRange<float>(-100.0f, 100.0f), 0.0f));

    // 0.0 = pure wind/breath mode (VCA entirely from CC2/CC11/pressure)
    // 1.0 = pure keyboard mode  (velocity is the amplitude base)
    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{"velocityMix", 1}, "Velocity to VCA",
        juce::NormalisableRange<float>(0.0f, 1.0f), 0.0f));

    layout.add(std::make_unique<juce::AudioParameterBool>(
        juce::ParameterID{"monoMode", 1}, "Mono", false));

    // ── Transient / PCM sample ────────────────────────────────────────────────
    // A short one-shot PCM sample layered on note attacks for breath chiffs,
    // reed buzzes, or key clicks.  Default gain = 0 (off) so existing presets
    // are unaffected.  Modulated by the TransientLevel mod-matrix destination
    // (e.g. velocity → transient loudness for accent emphasis).
    {
        // Build the choice list from the live library so the saved index always
        // refers to the correct entry even as factory samples are added.
        // At construction time the library has only "None"; future factory
        // samples appended in TransientLibrary::TransientLibrary() extend it.
        const TransientLibrary stub;   // mirror of the real library (same ctor)
        layout.add(std::make_unique<juce::AudioParameterChoice>(
            juce::ParameterID{"transientChoice", 1}, "Transient Sample",
            stub.names(), 0));
    }

    // Gain 0..2: 0 = silent (off), 1 = unity relative to the base output level.
    // Allowing up to 2 (6 dB boost) means a quiet sample can punch through.
    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{"transientGain", 1}, "Transient Gain",
        juce::NormalisableRange<float>(0.0f, 2.0f, 0.0f, 0.5f), 0.0f));

    // Decay: exponential fade time from peak (1.0) after trigger.
    // 10 ms = very short click; 2000 ms = slowly fading attack sample.
    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{"transientDecay", 1}, "Transient Decay (ms)",
        juce::NormalisableRange<float>(10.0f, 2000.0f, 0.0f, 0.5f), 200.0f));

    // Trigger mode:
    //   0 = Always     — fires on every note-on (legato or not)
    //   1 = Non-legato — fires only when breath was off at note-on (default)
    layout.add(std::make_unique<juce::AudioParameterChoice>(
        juce::ParameterID{"transientTrigger", 1}, "Transient Trigger",
        juce::StringArray{"Always", "Non-legato"}, 1));

    // Variation: per-trigger round-robin amount (0 = identical every hit, 1 = max
    // gain/pitch/start jitter).  Breaks the "machine-gun" sameness of a fixed sample.
    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{"transientVariation", 1}, "Transient Variation",
        juce::NormalisableRange<float>(0.0f, 1.0f), 0.3f));

    // Filter route: when on, the transient passes through the voice's filter (same
    // cutoff/res) so the attack sits in the note's spectral space instead of being
    // pasted on post-filter.  Default on — the whole point of the coupling.
    layout.add(std::make_unique<juce::AudioParameterBool>(
        juce::ParameterID{"transientFilter", 1}, "Transient Filter Route", true));

    // Dynamics: how much the transient level follows the breath/VCA envelope.
    //   0 = fixed gain (pokes out above a breath-ramped note at the attack)
    //   1 = fully breath-tracked (never louder than the sustained sound; a fast
    //       breath rise lifts the transient while it rings = loud attack, a slow
    //       rise leaves it soft).  The fix for fixed-velocity wind controllers.
    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{"transientDynamics", 1}, "Transient Dynamics",
        juce::NormalisableRange<float>(0.0f, 1.0f), 0.75f));

    // Resonate: pitch-resonator depth.  Runs the transient noise through a comb
    // tuned to the played note (Karplus-Strong excitation) so the attack rings at
    // the note's pitch and fuses harmonically.  0 = dry noise, 1 = strong pluck.
    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{"transientResonate", 1}, "Transient Resonate",
        juce::NormalisableRange<float>(0.0f, 1.0f), 0.3f));

    // Damping: resonator loop damping — 0 = bright/metallic, 1 = dark/string-like.
    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{"transientDamping", 1}, "Transient Damping",
        juce::NormalisableRange<float>(0.0f, 1.0f), 0.5f));

    // Morph: note-body fade-in time under the transient (ms).  The oscillator
    // emerges from under the attack instead of starting alongside it (spectral
    // flux continuity).  0 = off.
    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{"transientMorph", 1}, "Transient Morph (ms)",
        juce::NormalisableRange<float>(0.0f, 50.0f, 0.0f, 0.7f), 12.0f));

    // ── Modulation route amounts ──────────────────────────────────────────────
    // How far each source sweeps its destination.  All are live parameters —
    // changing them mid-performance takes effect on the next audio block.

    // VCA route amounts — making all routes adjustable from the ModMatrix UI.
    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{"breathVCAamt", 1}, "Breath to VCA",
        juce::NormalisableRange<float>(0.0f, 1.0f), 1.0f));
    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{"exprVCAamt", 1}, "Expression to VCA",
        juce::NormalisableRange<float>(0.0f, 1.0f), 1.0f));
    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{"pressVCAamt", 1}, "Pressure to VCA",
        juce::NormalisableRange<float>(0.0f, 1.0f), 0.5f));

    // CC74 (slide): 0 = no filter movement, 1 = full ±5-octave sweep.
    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{"cc74CutoffAmt", 1}, "CC74 to Cutoff",
        juce::NormalisableRange<float>(0.0f, 1.0f), 0.9f));

    // Breath: how much CC2/CC11 brightens the filter (secondary to CC74).
    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{"breathCutoffAmt", 1}, "Breath to Cutoff",
        juce::NormalisableRange<float>(0.0f, 0.5f), 0.25f));

    // MPE pressure: per-note brightness add-on, independent of slide.
    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{"pressCutoffAmt", 1}, "Pressure to Cutoff",
        juce::NormalisableRange<float>(0.0f, 0.5f), 0.2f));

    // Velocity: initial timbre accent at note-on (tone, not loudness).
    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{"veloCutoffAmt", 1}, "Velocity to Cutoff",
        juce::NormalisableRange<float>(0.0f, 0.5f), 0.15f));

    // Breath → resonance: more air = more resonant peak.
    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{"breathResAmt", 1}, "Breath to Resonance",
        juce::NormalisableRange<float>(0.0f, 0.5f), 0.15f));

    // CC74 → resonance: slide also sweeps resonance.  Default 0 (off) so
    // players can dial it in as a separate texture layer.
    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{"cc74ResAmt", 1}, "CC74 to Resonance",
        juce::NormalisableRange<float>(0.0f, 0.5f), 0.0f));

    // ── Oscillator-timbre route amounts (per-voice, opt-in) ────────────────────
    // Slide (CC74) and Pressure → Morph / PW / Noise.  All default 0 (off).
    //
    // Range rationale (the mod is added to the base param inside SynthVoice):
    //   Morph: mods[OscWaveshape] is scaled ×3, so amount 1.0 with full slide
    //          sweeps the entire Sine→Saw span → range 0..1.
    //   PW:    mods[OscPulseWidth] is added directly to a [0.5,0.999] param, so
    //          amount 0.5 covers the full warp range → range 0..0.5.
    //   Noise: mods[OscNoiseMix] is added directly to a [0,1] param → range 0..1.
    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{"slideMorphAmt", 1}, "Slide to Morph",
        juce::NormalisableRange<float>(0.0f, 1.0f), 0.0f));
    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{"pressMorphAmt", 1}, "Pressure to Morph",
        juce::NormalisableRange<float>(0.0f, 1.0f), 0.0f));
    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{"slidePWAmt", 1}, "Slide to PW",
        juce::NormalisableRange<float>(0.0f, 0.5f), 0.0f));
    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{"pressPWAmt", 1}, "Pressure to PW",
        juce::NormalisableRange<float>(0.0f, 0.5f), 0.0f));
    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{"slideNoiseAmt", 1}, "Slide to Noise",
        juce::NormalisableRange<float>(0.0f, 1.0f), 0.0f));
    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{"pressNoiseAmt", 1}, "Pressure to Noise",
        juce::NormalisableRange<float>(0.0f, 1.0f), 0.0f));
    // Fold mod is added directly to a [0,1] param → range 0..1.
    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{"slideFoldAmt", 1}, "Slide to Fold",
        juce::NormalisableRange<float>(0.0f, 1.0f), 0.0f));
    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{"pressFoldAmt", 1}, "Pressure to Fold",
        juce::NormalisableRange<float>(0.0f, 1.0f), 0.0f));
    // Inharmonicity mod is added directly to a [0,1] param → range 0..1.
    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{"slideInharmAmt", 1}, "Slide to Inharm",
        juce::NormalisableRange<float>(0.0f, 1.0f), 0.0f));
    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{"pressInharmAmt", 1}, "Pressure to Inharm",
        juce::NormalisableRange<float>(0.0f, 1.0f), 0.0f));
    // Breath → osc-timbre amounts (ranges match each destination's scaling).
    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{"breathMorphAmt", 1}, "Breath to Morph",
        juce::NormalisableRange<float>(0.0f, 1.0f), 0.0f));
    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{"breathPWAmt", 1}, "Breath to PW",
        juce::NormalisableRange<float>(0.0f, 0.5f), 0.0f));
    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{"breathNoiseAmt", 1}, "Breath to Noise",
        juce::NormalisableRange<float>(0.0f, 1.0f), 0.0f));
    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{"breathFoldAmt", 1}, "Breath to Fold",
        juce::NormalisableRange<float>(0.0f, 1.0f), 0.0f));
    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{"breathInharmAmt", 1}, "Breath to Inharm",
        juce::NormalisableRange<float>(0.0f, 1.0f), 0.0f));

    // ── Modulation route curve shapes ─────────────────────────────────────────
    // One integer-stepped parameter per route (0=lin, 1=exp, 2=S).
    // These match the ModRoute::CurveShape enum values and are read by
    // ModMatrix::evaluate() via curveParam pointers.
    // Default values reflect the audio-design intent: VCA and slide routes are
    // linear; breath-to-filter routes are exponential for natural response.
    auto makeCurveParam = [&](const char* id, const char* name, float defaultVal) {
        layout.add(std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID{id, 1}, name,
            juce::NormalisableRange<float>(0.0f, 2.0f, 1.0f), defaultVal));
    };
    // IMPORTANT: display names must be pure ASCII — juce::String(const char*)
    // asserts on any byte > 127.  Use " to " not "→" (U+2192 = \xe2\x86\x92).
    makeCurveParam("breathVCACurve",    "Breath to VCA Curve",        0.0f); // lin
    makeCurveParam("exprVCACurve",      "Expr to VCA Curve",          0.0f); // lin
    makeCurveParam("pressVCACurve",     "Pressure to VCA Curve",      0.0f); // lin
    makeCurveParam("cc74CutoffCurve",   "CC74 to Cutoff Curve",       0.0f); // lin
    makeCurveParam("breathCutoffCurve", "Breath to Cutoff Curve",     1.0f); // exp
    makeCurveParam("exprCutoffCurve",   "Expr to Cutoff Curve",       1.0f); // exp
    makeCurveParam("pressCutoffCurve",  "Pressure to Cutoff Curve",   1.0f); // exp
    makeCurveParam("breathResCurve",    "Breath to Reso Curve",       1.0f); // exp
    makeCurveParam("exprResCurve",      "Expr to Reso Curve",         1.0f); // exp
    makeCurveParam("veloCutoffCurve",   "Velocity to Cutoff Curve",   0.0f); // lin
    makeCurveParam("cc74ResCurve",      "CC74 to Reso Curve",         0.0f); // lin
    // Oscillator-timbre route curves (default linear).
    makeCurveParam("slideMorphCurve",   "Slide to Morph Curve",       0.0f); // lin
    makeCurveParam("pressMorphCurve",   "Pressure to Morph Curve",    0.0f); // lin
    makeCurveParam("slidePWCurve",      "Slide to PW Curve",          0.0f); // lin
    makeCurveParam("pressPWCurve",      "Pressure to PW Curve",       0.0f); // lin
    makeCurveParam("slideNoiseCurve",   "Slide to Noise Curve",       0.0f); // lin
    makeCurveParam("pressNoiseCurve",   "Pressure to Noise Curve",    0.0f); // lin
    makeCurveParam("slideFoldCurve",    "Slide to Fold Curve",        0.0f); // lin
    makeCurveParam("pressFoldCurve",    "Pressure to Fold Curve",     0.0f); // lin
    makeCurveParam("slideInharmCurve",  "Slide to Inharm Curve",      0.0f); // lin
    makeCurveParam("pressInharmCurve",  "Pressure to Inharm Curve",   0.0f); // lin
    makeCurveParam("breathMorphCurve",  "Breath to Morph Curve",      0.0f); // lin
    makeCurveParam("breathPWCurve",     "Breath to PW Curve",         0.0f); // lin
    makeCurveParam("breathNoiseCurve",  "Breath to Noise Curve",      0.0f); // lin
    makeCurveParam("breathFoldCurve",   "Breath to Fold Curve",       0.0f); // lin
    makeCurveParam("breathInharmCurve", "Breath to Inharm Curve",     0.0f); // lin

    // ── Generic mod-slot pool — the routing source of truth ───────────────────
    // NumSlots configurable slots (source/dest/amount/curve).  The FACTORY routing
    // lives in the defaults of slots 0..9 (the old fixed routes, one per slot);
    // the rest default to OFF.  Source choices: Off/Breath/Expr/Pressure/Slide/
    // Pitchbend/Velocity; dest: VCA/Cutoff/Reso/Pitch/Morph/PW/Fold/Noise/Inharm;
    // curve: Lin/Exp/S.
    {
        struct SlotDef { int src, dst, curve; float amt; };
        // Mirrors the previous fixed factory routes exactly.
        static const SlotDef kFactory[] = {
            { 1, 0, 0, 1.00f },  // 0  Breath     → VCA     lin
            { 2, 0, 0, 1.00f },  // 1  Expression → VCA     lin
            { 3, 0, 0, 0.50f },  // 2  Pressure   → VCA     lin
            { 4, 1, 0, 0.90f },  // 3  Slide      → Cutoff  lin
            { 1, 1, 1, 0.25f },  // 4  Breath     → Cutoff  exp
            { 2, 1, 1, 0.25f },  // 5  Expression → Cutoff  exp
            { 3, 1, 1, 0.20f },  // 6  Pressure   → Cutoff  exp
            { 1, 2, 1, 0.15f },  // 7  Breath     → Reso    exp
            { 2, 2, 1, 0.15f },  // 8  Expression → Reso    exp
            { 6, 1, 0, 0.15f },  // 9  Velocity   → Cutoff  lin
            // Waveguide (MiniSax) default: real reed/bore instruments get
            // brighter as breath pressure rises, so give a fresh patch that
            // coupling out of the box — inert while Waveguide mode is off,
            // and freely reassignable/removable like any other slot.
            { 1, 17, 1, 0.30f }, // 10 Breath     → Wg Bell exp
        };
        constexpr int kNumFactory = (int) (sizeof (kFactory) / sizeof (kFactory[0]));

        juce::StringArray srcChoices, dstChoices, curveChoices;
        for (int i = 0; i < ModSlots::NumSourceChoices; ++i) srcChoices.add(ModSlots::kSourceNames[i]);
        for (int i = 0; i < ModSlots::NumDestChoices;   ++i) dstChoices.add(ModSlots::kDestNames[i]);
        for (int i = 0; i < ModSlots::NumCurveChoices;  ++i) curveChoices.add(ModSlots::kCurveNames[i]);

        for (int n = 0; n < ModSlots::NumSlots; ++n) {
            const SlotDef d = (n < kNumFactory) ? kFactory[n] : SlotDef{ 0, 0, 0, 0.0f };
            const juce::String base = "modSlot" + juce::String(n);
            const juce::String human = "Slot " + juce::String(n) + " ";
            // Matrix structural fields (source/dest/curve/scale/enable) are config,
            // not performance gestures: mark them non-automatable so they drop out
            // of the host's automation/addressing list (MODEP, Logic, …).  Presets
            // still save them (state save ignores the automatable flag); the WebView
            // still drives them via APVTS attachments.  Only the amounts (_amt) stay
            // automatable, as those are the live performance values.
            layout.add(std::make_unique<juce::AudioParameterChoice>(
                juce::ParameterID{ base + "_src", 1 },   human + "Source",      srcChoices,   d.src,
                juce::AudioParameterChoiceAttributes().withAutomatable(false)));
            layout.add(std::make_unique<juce::AudioParameterChoice>(
                juce::ParameterID{ base + "_dst", 1 },   human + "Destination", dstChoices,   d.dst,
                juce::AudioParameterChoiceAttributes().withAutomatable(false)));
            layout.add(std::make_unique<juce::AudioParameterFloat>(
                juce::ParameterID{ base + "_amt", 1 },   human + "Amount",
                juce::NormalisableRange<float>(-1.0f, 1.0f), d.amt));
            layout.add(std::make_unique<juce::AudioParameterChoice>(
                juce::ParameterID{ base + "_curve", 1 }, human + "Curve",       curveChoices, d.curve,
                juce::AudioParameterChoiceAttributes().withAutomatable(false)));
            // Mod-of-mod: amount scaled by another source (0 = Off).  Same choice list.
            layout.add(std::make_unique<juce::AudioParameterChoice>(
                juce::ParameterID{ base + "_scale", 1 }, human + "Scale Source", srcChoices,  0,
                juce::AudioParameterChoiceAttributes().withAutomatable(false)));
            // Per-slot enable (default on).  Disabling gates the route without
            // clearing its settings; old presets without this param load as on.
            layout.add(std::make_unique<juce::AudioParameterBool>(
                juce::ParameterID{ base + "_en", 1 },    human + "Enable", true,
                juce::AudioParameterBoolAttributes().withAutomatable(false)));
        }
    }

    // ── Configurable global aux source bindings (controller profiles) ──────────
    // Each aux source (selectable in the matrix as "Aux N") reads the CC# bound
    // here.  0 = unbound (reads CC0 ≈ 0).  A controller profile sets these; the
    // Controllers UI / MIDI-learn lands in a later phase.
    for (int g = 0; g < ModSlots::NumAux; ++g)
        layout.add(std::make_unique<juce::AudioParameterInt>(
            juce::ParameterID{ "aux" + juce::String(g) + "_cc", 1 },
            "Aux " + juce::String(g + 1) + " CC", 0, 127, 0,
            // CC binding is config, not a performance gesture — keep it off the
            // host automation/addressing list (it's set via the Controllers UI).
            juce::AudioParameterIntAttributes().withAutomatable(false)));

    // ── Pitchbend ranges ──────────────────────────────────────────────────────
    // MPE and non-MPE controllers use very different ranges, so each has its
    // own parameter.  renderNextBlock selects the right one from the note's
    // midiChannel: channel 1 = master/legacy (non-MPE), 2–16 = MPE members.

    // MPE member-channel notes (Exquis, Seaboard, LinnStrument, …).
    // MPE spec standard is ±48 st per note so the full chromatic range can be
    // swept from any starting pitch.
    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{"pitchbendRange", 1}, "MPE Pitchbend Range (st)",
        juce::NormalisableRange<float>(1.0f, 96.0f, 1.0f), 48.0f));

    // Non-MPE / legacy notes on channel 1 (keyboards, Sylphyo in standard mode,
    // breath controllers, …).  MIDI standard default is ±2 st.
    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{"nonMPEPBRange", 1}, "Pitchbend Range (st)",
        juce::NormalisableRange<float>(1.0f, 96.0f, 1.0f), 2.0f));
    // Keep (the take keeper) from a controller: this CC rising to 64 or more keeps the last phrase. 0 = off.
    layout.add(std::make_unique<juce::AudioParameterInt>(juce::ParameterID{"keepCC", 1}, "Keep CC", 0, 127, 0));

    // ── Macro source bindings ─────────────────────────────────────────────────
    // These parameters decouple abstract macro names from concrete MIDI sources.
    // Changing them live re-routes the signal without altering any route table.

    // Breath macro source: which physical MIDI dimension drives the Breath slot.
    // 0 = CC  (use macroBreathCC number below)
    // 1 = Aftertouch (global channel pressure)
    // 2 = MPE Pressure (per-note, polyphonic)
    layout.add(std::make_unique<juce::AudioParameterChoice>(
        juce::ParameterID{"macroBreathSrc", 1}, "Breath Source",
        juce::StringArray{"CC", "Aftertouch", "MPE Pressure"}, 0));

    // Which CC number drives Breath when macroBreathSrc == CC.
    // Default 2 (breath controller, EWI/WX). Change to 11 for Sylphyo
    // expression mode or any other controller's breath CC.
    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{"macroBreathCC", 1}, "Breath CC Number",
        juce::NormalisableRange<float>(0.0f, 127.0f, 1.0f), 2.0f));

    // Expression macro source: secondary breath / expression slot.
    // 0 = CC  (use macroExprCC number below)
    // 1 = Aftertouch
    layout.add(std::make_unique<juce::AudioParameterChoice>(
        juce::ParameterID{"macroExprSrc", 1}, "Expression Source",
        juce::StringArray{"CC", "Aftertouch"}, 0));

    // Which CC number drives Expression when macroExprSrc == CC.
    // Default 11 (expression pedal / Sylphyo).
    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{"macroExprCC", 1}, "Expression CC Number",
        juce::NormalisableRange<float>(0.0f, 127.0f, 1.0f), 11.0f));

    // ── Waveguide (MiniSax) synthesis mode ───────────────────────────────────
    // A reed/bore physical model (MiniSax/ in this repo) that replaces the
    // wavetable oscillator as the voice's sound source when enabled.  Breath
    // (the VCA signal) blows the reed, so brightness and body track air
    // physically; everything downstream (noise blend, fold, SVF, vowel,
    // transients) is unchanged.  Defaults mirror the tenor_sax_009 preset
    // tuned against the Silverwood reference (MiniSax/experiments/).
    // Display names are plain ASCII (see CLAUDE.md).
    layout.add(std::make_unique<juce::AudioParameterBool>(
        juce::ParameterID{"waveguideOn", 1}, "Waveguide Mode", false));
    // Which reed/bore model waveguide mode uses. WindCore: a reed, cone and mouth model with
    // character controls (WindCore/README.md).
    layout.add(std::make_unique<juce::AudioParameterChoice>(
        juce::ParameterID{"waveguideModel", 1}, "Waveguide Model",
        vane::reedmodel::names(), vane::reedmodel::defaultIndex()));   // WindCore unless a pack or preset says otherwise
    // Extra reed models built in (ReedModelPack.h) add their own parameters here.
    for (const auto& r : vane::reedpack::packs())
        if (r.addParameters) r.addParameters(layout);
    // A voice on the audio input articulates WindCore (docs/voice-input.md): Voice Tongue stops the
    // reed while the mouth is closed and re-attacks it at each consonant; Voice Onset Noise adds the
    // consonant's noise at those attacks (0 leaves the Chiff control as set).
    layout.add(std::make_unique<juce::AudioParameterBool>(
        juce::ParameterID{"voiceTongue", 1}, "Voice Tongue", false));
    // The voice's pitch plays the notes (docs/pitch-tracking.md): Notes = a new note at each sung note, the rest as
    // bend; Glide = one note per phrase, the whole melody as bend. Notes go out on channel 1 like incoming MIDI.
    layout.add(std::make_unique<juce::AudioParameterChoice>(
        juce::ParameterID{"voicePitch", 1}, "Voice Pitch", juce::StringArray{"Off", "Notes", "Glide"}, 0));
    // Glide: how smoothly the played pitch follows the sung one, in ms (smaller follows closer, larger is steadier).
    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{"voicePitchSlew", 1}, "Voice Pitch Slew",
        juce::NormalisableRange<float>(1.0f, 300.0f, 0.0f, 0.5f), 40.0f));
    layout.add(std::make_unique<juce::AudioParameterInt>(
        juce::ParameterID{"voiceTranspose", 1}, "Voice Transpose", -36, 36, 0));
    // How much of the sung pitch's wander around each note goes out as bend: 0 = locked to the note (a keyboard),
    // 1 = all of it (every scoop and waver). Glide mode always passes all of it.
    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{"voicePitchBend", 1}, "Voice Pitch Bend",
        juce::NormalisableRange<float>(0.0f, 1.0f), 0.4f));
    layout.add(std::make_unique<juce::AudioParameterBool>(
        juce::ParameterID{"voiceMidiOut", 1}, "Voice MIDI Out", false));
    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{"voiceChiff", 1}, "Voice Onset Noise",
        juce::NormalisableRange<float>(0.0f, 3.0f), 0.0f));
    // The voice's vowel (oo, ah, ee) sets WindCore's mouth shape while the mouth is open; this is the strength
    // of that vowel (1 = 10 dB at its upper resonance, as Mouth strength at its top). 0 = off. It replaces
    // Mouth shape and Mouth strength while a voice is on the input, and adds to whatever the mod matrix does.
    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{"voiceVowel", 1}, "Voice Vowel Strength",
        juce::NormalisableRange<float>(0.0f, 1.0f), 0.0f));
    // The voice's third and fourth formants as well as its first two, on the vowel resonances (0 = the two only).
    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{"voiceUpper", 1}, "Voice Upper Formants",
        juce::NormalisableRange<float>(0.0f, 1.0f), 0.0f));
    // How much the voice's loudness is the breath (WindCore): at 1 a quiet "t" is a quiet note and a loud one a loud
    // note, as with an envelope follower; at 0 the breath is whatever the controller says.
    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{"voiceBreath", 1}, "Voice Breath Follow",
        juce::NormalisableRange<float>(0.0f, 1.0f), 0.0f));
    // WindCore's character controls, each 0..1, defined in WindCore/character.json (labels, ends,
    // what each one does). Plain ASCII names.
    for (int k = 0; k < windcore::Character::kNum; ++k)
        layout.add(std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID{windParamId(k), 1}, juce::String("Wind ") + windcore::data::kControls[k].label,
            juce::NormalisableRange<float>(0.0f, 1.0f), windcore::Character::defaultPosition(k)));

    // ── Synthetic breath ───────────────────────────────────────────────────
    // Stands in for a wind controller when the input is only notes+velocity
    // (a sequencer, a piano roll, most keyboards). Without it the waveguide is
    // SILENT from that input — measured, docs/sequencer-playability.md.
    //
    // Default AUTO, and that is safe rather than bold: Auto engages only when
    // no breath/expression/pressure message has EVER arrived on this instance,
    // so a real controller — even one sitting at zero — keeps the reed's own
    // speaking threshold and its subtone. Nothing an existing player does
    // changes; only the case that currently makes no sound at all.
    layout.add(std::make_unique<juce::AudioParameterChoice>(
        juce::ParameterID{"synthBreathMode", 1}, "Synthetic Breath",
        juce::StringArray{"Off", "Auto", "Always"}, 1));
    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{"synthBreathAttack", 1}, "Synth Breath Attack",
        juce::NormalisableRange<float>(1.0f, 500.0f, 0.0f, 0.4f), 35.0f));
    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{"synthBreathDecay", 1}, "Synth Breath Decay",
        juce::NormalisableRange<float>(1.0f, 1000.0f, 0.0f, 0.4f), 120.0f));
    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{"synthBreathSustain", 1}, "Synth Breath Sustain",
        juce::NormalisableRange<float>(0.0f, 1.0f), 0.80f));
    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{"synthBreathRelease", 1}, "Synth Breath Release",
        juce::NormalisableRange<float>(1.0f, 2000.0f, 0.0f, 0.4f), 180.0f));
    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{"waveguideEmbouchure", 1}, "Waveguide Embouchure",
        juce::NormalisableRange<float>(0.0f, 1.0f), 0.5f));
    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{"waveguideReedStiffness", 1}, "Waveguide Reed Stiffness",
        juce::NormalisableRange<float>(0.0f, 1.0f), 0.5f));
    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{"waveguideReedAperture", 1}, "Waveguide Reed Aperture",
        juce::NormalisableRange<float>(0.0f, 1.0f), 0.5f));
    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{"waveguideBoreDamping", 1}, "Waveguide Bore Damping",
        juce::NormalisableRange<float>(0.0f, 1.0f), 0.2f));
    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{"waveguideBellBrightness", 1}, "Waveguide Bell Brightness",
        juce::NormalisableRange<float>(0.0f, 1.0f), 0.7f));
    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{"waveguideConical", 1}, "Waveguide Conical Amount",
        juce::NormalisableRange<float>(0.0f, 1.0f), 0.62f));
    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{"waveguideBreathNoise", 1}, "Waveguide Breath Noise",
        juce::NormalisableRange<float>(0.0f, 1.0f), 0.05f));
    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{"waveguideGrowl", 1}, "Waveguide Growl",
        juce::NormalisableRange<float>(0.0f, 1.0f), 0.0f));

    return layout;
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new VaneProcessor();
}
