#include "CushionProcessor.h"
#include "CushionEditor.h"

namespace
{
using Range = juce::NormalisableRange<float>;

// a 0..1 knob shown as a percentage
std::unique_ptr<juce::AudioParameterFloat> percent (const char* id, const char* name, float def)
{
    return std::make_unique<juce::AudioParameterFloat> (
        juce::ParameterID { id, 1 }, name, Range (0.0f, 1.0f, 0.001f), def,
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
    l.add (percent ("early", "Early", d.early));
    l.add (percent ("diffusion", "Diffusion", d.diffusion));
    l.add (ranged ("predelay", "Pre-delay", skewed (0.0f, 60.0f, 12.0f), d.predelay, "ms", 1));
    l.add (percent ("motion", "Motion", d.motion));
    l.add (percent ("width", "Width", d.width));
    l.add (ranged ("tone", "Tone", Range (-1.0f, 1.0f, 0.01f), d.tone * 2.0f - 1.0f, "", 2));   // -1 dark, +1 bright
    l.add (std::make_unique<juce::AudioParameterInt> (juce::ParameterID { "seed", 1 }, "Room", 1, 64, (int) d.seed));
    return l;
}

CushionProcessor::CushionProcessor()
    : AudioProcessor (BusesProperties()
                          .withInput ("Input", juce::AudioChannelSet::stereo(), true)
                          .withOutput ("Output", juce::AudioChannelSet::stereo(), true)),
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
    return p;
}

void CushionProcessor::prepareToPlay (double sampleRate, int samplesPerBlock)
{
    last = readParams();
    reverb.setParams (last);
    reverb.prepare (sampleRate);   // (allocates; builds the room)
    first = false;
    scratch.setSize (1, juce::jmax (1, samplesPerBlock));
}

double CushionProcessor::getTailLengthSeconds() const
{
    return 1.6 * (double) pDecay->load() + 0.25;   // to -60 dB at the slowest band (LOW up to 1.5x), plus the reflections
}

void CushionProcessor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer&)
{
    juce::ScopedNoDenormals noDenormals;
    const int n = buffer.getNumSamples();
    const int ins = getTotalNumInputChannels(), outs = getTotalNumOutputChannels();
    for (int c = ins; c < outs; ++c) buffer.clear (c, 0, n);

    const auto p = readParams();
    if (first || cushion::Reverb::differs (p, last)) { reverb.setParams (p); last = p; first = false; }

    float* L = buffer.getWritePointer (0);
    if (outs >= 2)
    {
        float* R = buffer.getWritePointer (1);
        const float* inR = ins >= 2 ? R : L;     // mono in, stereo out: both sides hear the one input
        reverb.process (L, inR, L, R, n);
    }
    else
    {
        if (scratch.getNumSamples() < n) return; // (a host broke its promise on block size: pass through)
        reverb.process (L, nullptr, L, scratch.getWritePointer (0), n);
        // mono out: the left side, which carries the whole tail (the two sides differ only in sign patterns)
    }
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
    if (auto xml = getXmlFromBinary (data, size))
        if (xml->hasTagName (state.state.getType())) state.replaceState (juce::ValueTree::fromXml (*xml));
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new CushionProcessor();
}
