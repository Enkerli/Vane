#include "CushionProcessor.h"
#include "CushionEditor.h"

namespace
{
bool sameRate (double a, double b) { return std::abs (a - b) < 0.5; }   // (sample rates: whole numbers of Hz)

using Range = juce::NormalisableRange<float>;

// a 0..1 knob (0..hi) shown as a percentage
std::unique_ptr<juce::AudioParameterFloat> percent (const char* id, const char* name, float def, float hi = 1.0f)
{
    return std::make_unique<juce::AudioParameterFloat> (
        juce::ParameterID { id, 1 }, name, Range (0.0f, hi, 0.001f), def,
        juce::AudioParameterFloatAttributes()
            .withLabel ("%")
            .withStringFromValueFunction ([] (float v, int) { return juce::String (juce::roundToInt (v * 100.0f)); })
            .withValueFromStringFunction ([] (const juce::String& s) { return s.getFloatValue() / 100.0f; }));
}

std::unique_ptr<juce::AudioParameterFloat> ranged (const char* id, const char* name, Range r, float def,
                                                   const char* label, int decimals)
{
    return std::make_unique<juce::AudioParameterFloat> (
        juce::ParameterID { id, 1 }, name, r, def,
        juce::AudioParameterFloatAttributes()
            .withLabel (label)
            .withStringFromValueFunction ([decimals] (float v, int) { return juce::String (v, decimals); }));
}

Range skewed (float lo, float hi, float centre)   // a range whose middle is at centre
{
    Range r (lo, hi, 0.0f);
    r.setSkewForCentre (centre);
    return r;
}
} // namespace

juce::AudioProcessorValueTreeState::ParameterLayout CushionProcessor::layout()
{
    const cushion::Params d;   // the core's defaults are the plugin's
    juce::AudioProcessorValueTreeState::ParameterLayout l;
    l.add (percent ("mix", "Mix", d.mix));
    l.add (percent ("size", "Size", d.size));
    l.add (ranged ("decay", "Decay", skewed (0.2f, 4.0f, 1.1f), d.decay, "s", 2));
    l.add (ranged ("low", "Low Decay", Range (0.5f, 1.5f, 0.01f), d.low, "x", 2));
    l.add (percent ("warmth", "Warmth", d.warmth));
    l.add (ranged ("air", "Air Decay", Range (0.5f, 1.5f, 0.01f), d.air, "x", 2));
    l.add (percent ("early", "Early", d.early));
    l.add (percent ("diffusion", "Diffusion", d.diffusion));
    l.add (ranged ("predelay", "Pre-delay", skewed (0.0f, 60.0f, 12.0f), d.predelay, "ms", 1));
    l.add (percent ("motion", "Motion", d.motion));
    l.add (percent ("width", "Width", d.width, 2.0f));   // over 100%: the wet's side widened (mid/side)
    l.add (ranged ("tone", "Tone", Range (-1.0f, 1.0f, 0.01f), d.tone * 2.0f - 1.0f, "", 2));   // -1 dark, +1 bright
    l.add (std::make_unique<juce::AudioParameterInt> (juce::ParameterID { "seed", 1 }, "Room", 1, 64, (int) d.seed));
    juce::StringArray engines { "Cushion (live)" };
    for (int k = 0; k < cushion::refs::kKinds; ++k) engines.add (juce::String ("IR: ") + cushion::refs::displayName (k));
    l.add (std::make_unique<juce::AudioParameterChoice> (juce::ParameterID { "engine", 1 }, "Engine", engines, 0));
    l.add (std::make_unique<juce::AudioParameterFloat> (
        juce::ParameterID { "output", 1 }, "Output", Range (-12.0f, 12.0f, 0.1f), d.output,
        juce::AudioParameterFloatAttributes()
            .withLabel ("dB")
            .withStringFromValueFunction ([] (float v, int) { return (v > 0.04f ? "+" : "") + juce::String (v, 1); })));
    return l;
}

CushionProcessor::CushionProcessor()
    : AudioProcessor (BusesProperties()
                          .withInput ("Input", juce::AudioChannelSet::stereo(), true)
                          .withOutput ("Output", juce::AudioChannelSet::stereo(), true)),
      juce::Thread ("Cushion IR renderer"),
      state (*this, nullptr, "Cushion", layout())
{
    pMix = state.getRawParameterValue ("mix");
    pSize = state.getRawParameterValue ("size");
    pDecay = state.getRawParameterValue ("decay");
    pLow = state.getRawParameterValue ("low");
    pWarmth = state.getRawParameterValue ("warmth");
    pEarly = state.getRawParameterValue ("early");
    pDiffusion = state.getRawParameterValue ("diffusion");
    pPredelay = state.getRawParameterValue ("predelay");
    pMotion = state.getRawParameterValue ("motion");
    pWidth = state.getRawParameterValue ("width");
    pTone = state.getRawParameterValue ("tone");
    pSeed = state.getRawParameterValue ("seed");
    pAir = state.getRawParameterValue ("air");
    pEngine = state.getRawParameterValue ("engine");
    pOutput = state.getRawParameterValue ("output");

    // until an IR is asked for, the convolution holds silence (its own default is a single impulse: the dry sound)
    juce::AudioBuffer<float> none (2, 64);
    none.clear();
    conv.loadImpulseResponse (std::move (none), 48000.0, juce::dsp::Convolution::Stereo::yes,
                              juce::dsp::Convolution::Trim::no, juce::dsp::Convolution::Normalise::no);
    startThread (juce::Thread::Priority::low);
    keepAnswer = std::make_unique<cushion::KeepAnswer> (takeRing, midiRing, [this] { return soundForTakes(); });
}

CushionProcessor::~CushionProcessor()
{
    keepAnswer.reset();
    stopThread (2000);
}

// what Cushion is set to, for a take it adds its lanes to: the preset, whether the knobs moved since, every parameter
cushion::KeepAnswer::Sound CushionProcessor::soundForTakes()
{
    cushion::KeepAnswer::Sound s;
    const auto user = currentUserPreset();
    if (user.isNotEmpty()) { s.preset = user; s.edited = ! matchesUserPreset(); }
    else { const int i = getCurrentProgram(); s.preset = getProgramName (i); s.edited = ! matchesPreset (i); }
    auto* o = new juce::DynamicObject();
    for (auto* prm : getParameters())
        if (auto* r = dynamic_cast<juce::RangedAudioParameter*> (prm))
            o->setProperty (r->getParameterID(), std::round (r->convertFrom0to1 (r->getValue()) * 1000.0f) / 1000.0f);
    s.settings = juce::var (o);
    s.tailSeconds = getTailLengthSeconds();
    s.group = group();
    s.trackName = trackName;
    s.trackColour = trackColour;
    s.bpm = hostBpm.load();
    if (const int m = hostMeter.load(); m > 0) s.meter = juce::String (m / 100) + "/" + juce::String (m % 100);
    return s;
}

void CushionProcessor::updateTrackProperties (const TrackProperties& p)
{
    trackName = p.name.value_or (juce::String()).trim();
    trackColour = p.colourARGB.has_value() ? "#" + juce::String::toHexString ((int) (*p.colourARGB & 0xffffffu)).paddedLeft ('0', 6)
                                           : juce::String();
}

// ── The factory presets ──────────────────────────────────────────────────────
// The preset last chosen is kept in the state ("preset"), so a session reopens with its name.
namespace
{
// a preset's value for each parameter, in the parameter's own units (TONE is -1..1 here, 0..1 in the core)
std::vector<std::pair<const char*, float>> valuesOf (const cushion::Params& p)
{
    return { { "mix", p.mix }, { "size", p.size }, { "decay", p.decay }, { "low", p.low },
             { "warmth", p.warmth }, { "air", p.air }, { "early", p.early }, { "diffusion", p.diffusion },
             { "predelay", p.predelay }, { "motion", p.motion }, { "width", p.width },
             { "tone", p.tone * 2.0f - 1.0f }, { "seed", (float) p.seed }, { "engine", 0.0f },
             { "output", p.output } };
}
} // namespace

int CushionProcessor::getNumPrograms() { return cushion::presets::kCount; }

int CushionProcessor::getCurrentProgram()
{
    return juce::jlimit (0, cushion::presets::kCount - 1, (int) state.state.getProperty ("preset", 0));
}

const juce::String CushionProcessor::getProgramName (int i)
{
    return juce::isPositiveAndBelow (i, cushion::presets::kCount) ? juce::String (cushion::presets::kAll[i].name)
                                                                 : juce::String();
}

void CushionProcessor::setCurrentProgram (int i)
{
    if (! juce::isPositiveAndBelow (i, cushion::presets::kCount))
        return;
    state.state.setProperty ("preset", i, nullptr);
    state.state.setProperty ("userPreset", juce::String(), nullptr);
    for (const auto& [id, v] : valuesOf (cushion::presets::kAll[i].p))
        if (auto* prm = state.getParameter (id))
        {
            prm->beginChangeGesture();
            prm->setValueNotifyingHost (prm->convertTo0to1 (v));
            prm->endChangeGesture();
        }
}

bool CushionProcessor::matchesPreset (int i) const
{
    if (! juce::isPositiveAndBelow (i, cushion::presets::kCount))
        return false;
    for (const auto& [id, v] : valuesOf (cushion::presets::kAll[i].p))
        if (auto* prm = state.getParameter (id))
            if (std::abs (prm->getValue() - prm->convertTo0to1 (v)) > 0.002f)
                return false;
    return true;
}

// ── The user's presets ───────────────────────────────────────────────────────
// One file a preset, <name>.cushionpreset, in a folder of the user's (userPresetFolder()): XML, each parameter's
// value in its own units, so a preset written by this version still loads when parameters are added (those
// missing from a file take their defaults). The preset last chosen is kept in the state ("userPreset"), so a
// session reopens showing it; the host's programs stay the ten factory presets.
juce::File CushionProcessor::userPresetFolder()
{
    if (auto env = juce::SystemStats::getEnvironmentVariable ("CUSHION_PRESET_DIR", {}); env.isNotEmpty())
        return juce::File (env);   // (the checks: a folder of their own)
   #if JUCE_MAC || JUCE_IOS
    // ~/Library/Application Support/Cushion/Presets (on iPadOS, inside the app's or the AUv3's own container)
    return juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory)
        .getChildFile ("Application Support").getChildFile ("Cushion").getChildFile ("Presets");
   #elif JUCE_LINUX || JUCE_BSD
    // $XDG_DATA_HOME/Cushion/Presets, else ~/.local/share/Cushion/Presets
    auto xdg = juce::SystemStats::getEnvironmentVariable ("XDG_DATA_HOME", {});
    const auto base = xdg.startsWith ("/") ? juce::File (xdg)
                                           : juce::File::getSpecialLocation (juce::File::userHomeDirectory).getChildFile (".local/share");
    return base.getChildFile ("Cushion").getChildFile ("Presets");
   #else
    // %APPDATA%\Cushion\Presets
    return juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory)
        .getChildFile ("Cushion").getChildFile ("Presets");
   #endif
}

juce::String CushionProcessor::legalPresetName (const juce::String& name)
{
    return juce::File::createLegalFileName (name.trim()).trim().substring (0, 64).trim();
}

juce::File CushionProcessor::userPresetFile (const juce::String& name)
{
    return userPresetFolder().getChildFile (legalPresetName (name) + kUserPresetExtension);
}

juce::StringArray CushionProcessor::userPresetNames()
{
    juce::StringArray names;
    for (const auto& f : userPresetFolder().findChildFiles (juce::File::findFiles, false,
                                                            juce::String ("*") + kUserPresetExtension))
        names.add (f.getFileNameWithoutExtension());
    names.sort (true);
    return names;
}

bool CushionProcessor::userPresetExists (const juce::String& name)
{
    return legalPresetName (name).isNotEmpty() && userPresetFile (name).existsAsFile();
}

std::map<juce::String, float> CushionProcessor::currentValues() const
{
    std::map<juce::String, float> v;
    for (auto* p : getParameters())
        if (auto* rp = dynamic_cast<juce::RangedAudioParameter*> (p))
            v[rp->getParameterID()] = rp->convertFrom0to1 (rp->getValue());
    return v;
}

bool CushionProcessor::saveUserPreset (const juce::String& name)
{
    const auto legal = legalPresetName (name);
    if (legal.isEmpty()) return false;
    const auto folder = userPresetFolder();
    if (! folder.isDirectory() && ! folder.createDirectory()) return false;
    juce::XmlElement xml ("CushionPreset");
    xml.setAttribute ("name", legal);
   #ifdef JucePlugin_VersionString
    xml.setAttribute ("version", JucePlugin_VersionString);
   #endif
    const auto values = currentValues();
    for (const auto& [id, v] : values)
    {
        auto* e = xml.createNewChildElement ("PARAM");
        e->setAttribute ("id", id);
        e->setAttribute ("value", (double) v);
    }
    if (! xml.writeTo (userPresetFile (legal))) return false;
    state.state.setProperty ("userPreset", legal, nullptr);
    userValues = values;
    userValuesFor = legal;
    return true;
}

bool CushionProcessor::readUserPreset (const juce::String& name, std::map<juce::String, float>& values)
{
    const auto xml = juce::XmlDocument::parse (userPresetFile (name));
    if (xml == nullptr || ! xml->hasTagName ("CushionPreset")) return false;
    values.clear();
    for (auto* p : getParameters())   // what a file lacks (an older version's): the default
        if (auto* rp = dynamic_cast<juce::RangedAudioParameter*> (p))
            values[rp->getParameterID()] = rp->convertFrom0to1 (rp->getDefaultValue());
    for (auto* e : xml->getChildWithTagNameIterator ("PARAM"))
    {
        const auto id = e->getStringAttribute ("id");
        if (values.count (id) != 0) values[id] = (float) e->getDoubleAttribute ("value", values[id]);
    }
    return true;
}

bool CushionProcessor::loadUserPreset (const juce::String& name)
{
    std::map<juce::String, float> values;
    if (! readUserPreset (name, values)) return false;
    for (const auto& [id, v] : values)
        if (auto* prm = state.getParameter (id))
        {
            prm->beginChangeGesture();
            prm->setValueNotifyingHost (prm->convertTo0to1 (v));
            prm->endChangeGesture();
        }
    const auto legal = legalPresetName (name);
    state.state.setProperty ("userPreset", legal, nullptr);
    // what the knobs now hold (the file's values, as the parameters round them): "(edited)" compares to these
    userValues = currentValues();
    userValuesFor = legal;
    return true;
}

bool CushionProcessor::deleteUserPreset (const juce::String& name)
{
    const auto legal = legalPresetName (name);
    if (legal.isEmpty() || ! userPresetFile (legal).existsAsFile() || ! userPresetFile (legal).deleteFile()) return false;
    if (currentUserPreset() == legal)
    {
        state.state.setProperty ("userPreset", juce::String(), nullptr);
        userValuesFor = {};
    }
    return true;
}

juce::String CushionProcessor::currentUserPreset() const
{
    return state.state.getProperty ("userPreset", juce::String()).toString();
}

bool CushionProcessor::matchesUserPreset()
{
    const auto name = currentUserPreset();
    if (name.isEmpty()) return false;
    if (userValuesFor != name)
    {
        // (a session reopened: its preset's values, from its file; if the file has gone, compared with nothing)
        if (! readUserPreset (name, userValues)) userValues.clear();
        userValuesFor = name;
    }
    if (userValues.empty()) return false;
    for (const auto& [id, v] : userValues)
        if (auto* prm = state.getParameter (id))
            if (std::abs (prm->getValue() - prm->convertTo0to1 (v)) > 0.002f)
                return false;
    return true;
}

int CushionProcessor::engineIr() const
{
    return juce::jlimit (0, (int) cushion::refs::kKinds, juce::roundToInt (pEngine->load())) - 1;
}

// The IR renderer: renders what the audio thread asked for (at the session's rate), keeps it, and hands it to the
// convolution (whose loading is wait-free for the audio thread)
void CushionProcessor::run()
{
    int done = -1;
    double doneRate = 0;
    while (! threadShouldExit())
    {
        wait (20);
        const int k = requestedIr.load();
        const double rate = renderRate.load();
        if (k < 0 || rate <= 0 || (k == done && sameRate (rate, doneRate))) continue;

        std::vector<float> L, R;
        {
            const juce::ScopedLock sl (cacheLock);
            if (sameRate (cache[k].rate, rate)) { L = cache[k].L; R = cache[k].R; }
        }
        if (L.empty())
        {
            const auto n = (size_t) irLength (rate, k);
            const auto stop = [this] { return threadShouldExit(); };
            if (! cushion::refs::render (k, rate, n, L, R, cushion::refs::forIrMode(), stop)) break;
            // each at the energy of Cushion's own (the reference: a switch compares rooms, not levels)
            auto energy = [] (const std::vector<float>& a, const std::vector<float>& b) {
                double e = 0;
                for (size_t i = 0; i < a.size(); ++i) e += (double) a[i] * a[i] + (double) b[i] * b[i];
                return e;
            };
            if (! sameRate (refEnergyRate, rate))
            {
                std::vector<float> rl, rr;
                if (! cushion::refs::render (cushion::refs::cushionNow, rate, n, rl, rr, cushion::refs::forIrMode(), stop)) break;
                refEnergy = energy (rl, rr);
                refEnergyRate = rate;
            }
            const double e = energy (L, R);
            const float g = e > 0 ? (float) std::sqrt (refEnergy / e) : 1.0f;
            for (size_t i = 0; i < L.size(); ++i) { L[i] *= g; R[i] *= g; }
            const juce::ScopedLock sl (cacheLock);
            cache[k] = { L, R, rate };
        }
        if (threadShouldExit()) break;
        juce::AudioBuffer<float> b (2, (int) L.size());
        std::copy (L.begin(), L.end(), b.getWritePointer (0));
        std::copy (R.begin(), R.end(), b.getWritePointer (1));
        expectedSize.store (b.getNumSamples());
        conv.loadImpulseResponse (std::move (b), rate, juce::dsp::Convolution::Stereo::yes,
                                  juce::dsp::Convolution::Trim::no, juce::dsp::Convolution::Normalise::no);
        loadedIr.store (k);
        done = k; doneRate = rate;
    }
}

bool CushionProcessor::irForDisplay (int kind, std::vector<float>& left, double& sampleRate)
{
    if (kind < 0 || kind >= cushion::refs::kKinds) return false;
    const juce::ScopedLock sl (cacheLock);
    if (cache[kind].rate <= 0) return false;
    left = cache[kind].L;
    sampleRate = cache[kind].rate;
    return true;
}

bool CushionProcessor::isBusesLayoutSupported (const BusesLayout& layouts) const
{
    const auto in = layouts.getMainInputChannelSet(), out = layouts.getMainOutputChannelSet();
    if (out != juce::AudioChannelSet::stereo() && out != juce::AudioChannelSet::mono()) return false;
    if (in != juce::AudioChannelSet::stereo() && in != juce::AudioChannelSet::mono()) return false;
    return ! (in == juce::AudioChannelSet::stereo() && out == juce::AudioChannelSet::mono());
}

cushion::Params CushionProcessor::readParams() const
{
    cushion::Params p;
    p.mix = pMix->load();
    p.size = pSize->load();
    p.decay = pDecay->load();
    p.low = pLow->load();
    p.warmth = pWarmth->load();
    p.early = pEarly->load();
    p.diffusion = pDiffusion->load();
    p.predelay = pPredelay->load();
    p.motion = pMotion->load();
    p.width = pWidth->load();
    p.tone = 0.5f + 0.5f * pTone->load();
    p.seed = (uint32_t) juce::roundToInt (pSeed->load());
    p.air = pAir->load();
    p.output = pOutput->load();
    return p;
}

void CushionProcessor::prepareToPlay (double sampleRate, int samplesPerBlock)
{
    last = readParams();
    reverb.setParams (last);
    reverb.prepare (sampleRate);   // (allocates; builds the room)
    first = false;
    maxBlock = juce::jmax (1, samplesPerBlock);
    if (! takeRing.ready() || takeRing.rate() != sampleRate) { takeRing.prepare (sampleRate); midiRing.prepare(); }   // (~46 MB at 48 kHz, ~3 MB)
    scratch.setSize (1, maxBlock);
    liveWet.setSize (2, maxBlock);
    irWet.setSize (2, maxBlock);
    liveIn.setSize (2, maxBlock);
    irPre.prepare ((float) sampleRate, 61.0f);
    irPre.set (last.predelay); irPre.snap();
    irColour.prepare ((float) sampleRate);
    irColour.set (last.width, last.tone); irColour.snap();
    conv.prepare ({ sampleRate, (juce::uint32) maxBlock, 2 });
    conv.reset();
    fadeStep = 1.0f / (0.06f * (float) sampleRate);
    mixNow = last.mix;
    outNow = juce::Decibels::decibelsToGain (juce::jlimit (-12.0f, 12.0f, pOutput->load()));
    outGlide = cushion::detail::glide (0.015f, (float) sampleRate);
    const int ir = engineIr();
    liveGain = 1;                       // (an IR not yet rendered at this rate: the crossfade waits for it)
    irGain = 0;
    playingIr = ir;
    if (ir >= 0) requestedIr.store (ir);
    if (! sameRate (renderRate.load(), sampleRate)) loadedIr.store (-1);
    renderRate.store (sampleRate);
}

double CushionProcessor::getTailLengthSeconds() const
{
    if (engineIr() >= 0) return 3.6;   // (the impulse responses' length, after the pre-delay)
    return 1.6 * (double) pDecay->load() + 0.25;   // to -60 dB at the slowest band (LOW up to 1.5x), plus the reflections
}

void CushionProcessor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi)
{
    juce::ScopedNoDenormals noDenormals;
    const int n = buffer.getNumSamples();
    const int ins = getTotalNumInputChannels(), outs = getTotalNumOutputChannels();
    for (int c = ins; c < outs; ++c) buffer.clear (c, 0, n);

    // for Keep (CushionKeep.h): the input, the MIDI that came with it, the host's tempo, and whether anything played
    const int64_t at = takeRing.written();
    takeRing.addDry (buffer.getReadPointer (0), ins >= 2 ? buffer.getReadPointer (1) : nullptr, n, enkerli::steadyNanos());
    {
        float peak = 0;
        for (int c = 0; c < juce::jmin (ins, 2); ++c) peak = juce::jmax (peak, buffer.getMagnitude (c, 0, n));
        int64_t firstNote = -1;
        for (const auto meta : midi)
        {
            midiRing.add (at + meta.samplePosition, meta.data, (size_t) meta.numBytes);
            if (firstNote < 0 && meta.numBytes == 3 && (meta.data[0] & 0xF0) == 0x90 && meta.data[2] > 0) firstNote = at + meta.samplePosition;
        }
        if (peak > 0.003f) takeRing.active (at, at + n);   // (-50 dB)
        else if (firstNote >= 0) takeRing.active (firstNote, at + n);
        if (auto* ph = getPlayHead())
            if (const auto pos = ph->getPosition())
            {
                hostBpm.store (pos->getBpm().orFallback (0.0), std::memory_order_relaxed);
                const auto ts = pos->getTimeSignature();
                hostMeter.store (ts.hasValue() ? ts->numerator * 100 + ts->denominator : 0, std::memory_order_relaxed);
            }
    }

    const auto p = readParams();
    if (first || cushion::Reverb::differs (p, last)) { reverb.setParams (p); last = p; first = false; }
    irPre.set (p.predelay);
    irColour.set (p.width, p.tone);
    const int ir = engineIr();
    if (ir >= 0) requestedIr.store (ir);

    float* L = buffer.getWritePointer (0);
    for (int s = 0; s < n; s += maxBlock)
    {
        const int k = juce::jmin (maxBlock, n - s);
        if (outs >= 2)
        {
            float* R = buffer.getWritePointer (1) + s;
            processChunk (L + s, R, ins >= 2 ? R : L + s, k);   // mono in, stereo out: both sides hear the one input
        }
        else
        {
            // mono out: the left side, which carries the whole tail (the two sides differ only in sign patterns)
            processChunk (L + s, scratch.getWritePointer (0), L + s, k);
        }
    }
    takeRing.addWet (buffer.getReadPointer (0), outs >= 2 ? buffer.getReadPointer (1) : nullptr, n);   // for Keep
}

// one chunk (at most the prepared block size): the live reverb's wet, the IR's, crossfaded, against the dry
void CushionProcessor::processChunk (float* L, float* R, const float* inR, int n)
{
    const float mixTarget = last.mix;
    if (mixTarget <= 0.0005f && mixNow <= 0.0005f)
    {
        // MIX 0: the input, nothing computed (at OUTPUT's level)
        if (R != inR) std::copy (inR, inR + n, R);
        applyOutput (L, R, n);
        return;
    }

    // which engine: the IR as soon as it is installed (until then, whatever played goes on); back to live at once
    const int want = engineIr();
    const bool installed = want >= 0 && loadedIr.load() == want && conv.getCurrentIRSize() == expectedSize.load();
    const bool toIr = want >= 0 && (installed || irGain > 0.0f);
    const bool runIr = want >= 0 || irGain > 0.0f;
    const bool runLive = want < 0 || liveGain > 0.0f || ! toIr;
    // an engine that starts begins from silence (no stale history) and hears its input fade in
    if (runIr && playingIr < 0) { conv.reset(); irPre.clear(); irColour.clear(); irFeed = 0; }
    if (runLive && liveGain <= 0.0f && ! (want >= 0 && toIr)) { reverb.reset(); liveFeed = 0; }
    playingIr = runIr ? juce::jmax (0, want) : -1;
    const float feedStep = fadeStep * 2.0f;                                           // (30 ms)

    float* wl = liveWet.getWritePointer (0);
    float* wr = liveWet.getWritePointer (1);
    if (runLive)
    {
        if (liveFeed < 1.0f)
        {
            float* a = liveIn.getWritePointer (0);
            float* b = liveIn.getWritePointer (1);
            for (int i = 0; i < n; ++i)
            {
                liveFeed = juce::jmin (1.0f, liveFeed + feedStep);
                const float g = cushion::detail::rise (liveFeed);
                a[i] = g * L[i]; b[i] = g * inR[i];
            }
            reverb.processWet (a, b, wl, wr, n);
        }
        else
            reverb.processWet (L, inR, wl, wr, n);
    }
    float* il = irWet.getWritePointer (0);
    float* irr = irWet.getWritePointer (1);
    if (runIr)
    {
        for (int i = 0; i < n; ++i)
        {
            irFeed = juce::jmin (1.0f, irFeed + feedStep);
            il[i] = irr[i] = irPre.process (0.5f * (L[i] + inR[i]) * cushion::detail::rise (irFeed));
        }
        juce::dsp::AudioBlock<float> block (irWet.getArrayOfWritePointers(), 2, (size_t) n);
        conv.process (juce::dsp::ProcessContextReplacing<float> (block));
        for (int i = 0; i < n; ++i) irColour.process (il[i], irr[i]);
    }

    // the crossfade position: 0 live, 1 IR (equal power: two different sounds)
    float x = irGain;
    for (int i = 0; i < n; ++i)
    {
        x = toIr ? juce::jmin (1.0f, x + fadeStep) : juce::jmax (0.0f, x - fadeStep);
        const float gl = runLive ? std::cos (x * juce::MathConstants<float>::halfPi) : 0.0f;
        const float gi = runIr ? std::sin (x * juce::MathConstants<float>::halfPi) : 0.0f;
        const float wetL = gl * (runLive ? wl[i] : 0.0f) + gi * (runIr ? il[i] : 0.0f);
        const float wetR = gl * (runLive ? wr[i] : 0.0f) + gi * (runIr ? irr[i] : 0.0f);
        mixNow += 0.0015f * (mixTarget - mixNow);
        const float dry = std::sqrt (1.0f - mixNow), wet = std::sqrt (mixNow);
        const float xL = L[i], xR = inR[i];
        L[i] = dry * xL + wet * wetL;
        R[i] = dry * xR + wet * wetR;
    }
    irGain = x;
    liveGain = 1.0f - x;
    applyOutput (L, R, n);
}

// OUTPUT: the whole output's level, smoothed (15 ms), as the core does it
void CushionProcessor::applyOutput (float* L, float* R, int n)
{
    const float db = juce::jlimit (-12.0f, 12.0f, pOutput->load());
    const float target = std::abs (db) < 0.005f ? 1.0f : juce::Decibels::decibelsToGain (db);   // (0 dB: exactly 1)
    if (! cushion::Reverb::differs (outNow, target) && ! cushion::Reverb::differs (target, 1.0f)) return;
    for (int i = 0; i < n; ++i)
    {
        outNow += outGlide * (target - outNow);
        L[i] *= outNow;
        R[i] *= outNow;
    }
    // (a one-pole glide in floats stalls short of its target, here about 4e-5 short: at 1e-4, a thousandth of a
    // dB, it lands, so 0 dB is exactly 1 again)
    if (std::abs (outNow - target) < 1e-4f) outNow = target;
}

juce::AudioProcessorEditor* CushionProcessor::createEditor()
{
    return new CushionEditor (*this);
}

void CushionProcessor::getStateInformation (juce::MemoryBlock& dest)
{
    if (auto xml = state.copyState().createXml()) copyXmlToBinary (*xml, dest);
}

void CushionProcessor::setStateInformation (const void* data, int size)
{
    stateNotifier.restored();   // a load is the new starting point, not an edit
    if (auto xml = getXmlFromBinary (data, size))
        if (xml->hasTagName (state.state.getType()))
        {
            state.replaceState (juce::ValueTree::fromXml (*xml));
            // (a session from before OUTPUT existed: it opens at 0 dB, as loud as it was saved)
            if (xml->getChildByAttribute ("id", "output") == nullptr)
                if (auto* prm = state.getParameter ("output")) prm->setValueNotifyingHost (prm->convertTo0to1 (0.0f));
        }
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new CushionProcessor();
}
