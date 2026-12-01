#include "PluginProcessor.h"
#include "PluginEditor.h"

//==============================================================================
VTWarpProcessor::VTWarpProcessor()
    : AudioProcessor (BusesProperties()
                          .withInput ("Input", juce::AudioChannelSet::stereo(), true)
                          .withOutput ("Output", juce::AudioChannelSet::stereo(), true)),
      apvts (*this, nullptr, "Parameters",
             { std::make_unique<juce::AudioParameterFloat> (
                   juce::ParameterID { "strength", 1 }, "Strength",
                   juce::NormalisableRange<float> (0.0f, 100.0f, 0.1f), 50.0f,
                   juce::AudioParameterFloatAttributes().withLabel ("%")),
               std::make_unique<juce::AudioParameterFloat> (
                   juce::ParameterID { "protection", 1 }, "Protection",
                   juce::NormalisableRange<float> (0.0f, 100.0f, 0.1f), 100.0f,
                   juce::AudioParameterFloatAttributes().withLabel ("%")),
               std::make_unique<juce::AudioParameterBool> (
                   juce::ParameterID { "bypass", 1 }, "Bypass", false),
               std::make_unique<juce::AudioParameterBool> (
                   juce::ParameterID { "lowLatency", 1 }, "Low Latency", defaultLowLatency) })
{
    strengthParam = apvts.getRawParameterValue ("strength");
    protectionParam = apvts.getRawParameterValue ("protection");
    bypassParam = apvts.getRawParameterValue ("bypass");
    lowLatencyParam = apvts.getRawParameterValue ("lowLatency");
}

juce::AudioProcessorParameter* VTWarpProcessor::getBypassParameter() const
{
    return apvts.getParameter ("bypass");
}

bool VTWarpProcessor::desiredLowLatency() const
{
    return lowLatencyParam != nullptr && lowLatencyParam->load() > 0.5f;
}

void VTWarpProcessor::prepareToPlay (double sampleRate, int)
{
    currentSampleRate = sampleRate;
    // Start directly at the size the (possibly restored) parameter asks for,
    // so a session saved with Low Latency on needs no switch after load.
    const bool low = desiredLowLatency();
    appliedLowLatency.store (low, std::memory_order_release);
    switchPending.store (false, std::memory_order_release);
    for (auto& e : engines)
        e.prepare (sampleRate, fftSizeFor (low), hopSizeFor (low));
    setLatencySamples (fftSizeFor (low));
}

void VTWarpProcessor::handleAsyncUpdate()
{
    // Message thread: re-preparing allocates (FFT object, buffers), which is
    // exactly why it must not happen on the audio thread. The audio thread
    // is gated to silence by switchPending for the whole duration, so it
    // never touches the engines while they are being rebuilt.
    const bool low = desiredLowLatency();
    if (currentSampleRate > 0.0)
    {
        for (auto& e : engines)
            e.prepare (currentSampleRate, fftSizeFor (low), hopSizeFor (low));
        setLatencySamples (fftSizeFor (low));
    }
    appliedLowLatency.store (low, std::memory_order_release);
    switchPending.store (false, std::memory_order_release);
}

void VTWarpProcessor::releaseResources()
{
    for (auto& e : engines)
        e.reset();
}

bool VTWarpProcessor::isBusesLayoutSupported (const BusesLayout& layouts) const
{
    const auto in = layouts.getMainInputChannelSet();
    const auto out = layouts.getMainOutputChannelSet();
    return (in == juce::AudioChannelSet::mono() || in == juce::AudioChannelSet::stereo())
        && in == out;
}

void VTWarpProcessor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer&)
{
    juce::ScopedNoDenormals noDenormals;

    // --- Runtime latency switch gate -------------------------------------
    // If the Low Latency toggle no longer matches the engines' FFT size,
    // hand the re-prepare over to the message thread (AsyncUpdater) and
    // output silence until it has finished. This keeps allocation and
    // engine teardown strictly off the audio thread.
    if (desiredLowLatency() != appliedLowLatency.load (std::memory_order_acquire))
    {
        if (! switchPending.exchange (true, std::memory_order_acq_rel))
            triggerAsyncUpdate();
    }
    if (switchPending.load (std::memory_order_acquire))
    {
        buffer.clear();
        return;
    }

    const bool bypassed = bypassParam != nullptr && bypassParam->load() > 0.5f;
    // Bypass keeps the signal running through the engine at zero strength so
    // the latency (and therefore host delay compensation) never changes.
    const float strength = bypassed || strengthParam == nullptr ? 0.0f : strengthParam->load() / 100.0f;
    const float protection = protectionParam == nullptr ? 1.0f : protectionParam->load() / 100.0f;

    const int numChannels = juce::jmin (buffer.getNumChannels(), 2);
    for (int ch = 0; ch < numChannels; ++ch)
    {
        auto& engine = engines[(size_t) ch];
        engine.setStrength (strength);
        engine.setProtection (protection);
        float* data = buffer.getWritePointer (ch);
        const int n = buffer.getNumSamples();
        for (int i = 0; i < n; ++i)
            data[i] = engine.processSample (data[i]);
    }
}

bool VTWarpProcessor::grabDisplaySnapshot (WarpEngine::Snapshot& dest)
{
    return engines[0].grabSnapshot (dest);
}

juce::AudioProcessorEditor* VTWarpProcessor::createEditor()
{
    return new VTWarpEditor (*this);
}

void VTWarpProcessor::getStateInformation (juce::MemoryBlock& destData)
{
    auto state = apvts.copyState();
    if (auto xml = state.createXml())
        copyXmlToBinary (*xml, destData);
}

void VTWarpProcessor::setStateInformation (const void* data, int sizeInBytes)
{
    if (auto xml = getXmlFromBinary (data, sizeInBytes))
        if (xml->hasTagName (apvts.state.getType()))
            apvts.replaceState (juce::ValueTree::fromXml (*xml));
}

//==============================================================================
juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new VTWarpProcessor();
}
