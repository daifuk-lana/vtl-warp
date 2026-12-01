#pragma once

#include <JuceHeader.h>
#include "DSP/WarpEngine.h"

//==============================================================================
class VTWarpProcessor : public juce::AudioProcessor,
                        private juce::AsyncUpdater
{
public:
    VTWarpProcessor();
    ~VTWarpProcessor() override { cancelPendingUpdate(); }

    void prepareToPlay (double sampleRate, int samplesPerBlock) override;
    void releaseResources() override;

    bool isBusesLayoutSupported (const BusesLayout& layouts) const override;

    void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }

    const juce::String getName() const override { return JucePlugin_Name; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    bool isMidiEffect() const override { return false; }
    double getTailLengthSeconds() const override
    {
        // The overlap-add buffer holds one FFT frame of tail; report it so
        // offline renders do not truncate the end of the audio.
        const double sr = getSampleRate();
        return sr > 0.0 ? (double) getLatencySamples() / sr : 0.0;
    }

    // Host bypass is wired to the internal "bypass" parameter: processBlock
    // keeps running the engine at zero strength, so the reported latency
    // (and the host's delay compensation) never changes when bypassed.
    juce::AudioProcessorParameter* getBypassParameter() const override;

    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const juce::String getProgramName (int) override { return {}; }
    void changeProgramName (int, const juce::String&) override {}

    void getStateInformation (juce::MemoryBlock& destData) override;
    void setStateInformation (const void* data, int sizeInBytes) override;

    //==========================================================================
    juce::AudioProcessorValueTreeState apvts;
    bool grabDisplaySnapshot (WarpEngine::Snapshot& dest);

    //==========================================================================
    // Latency (FFT size) can be switched at runtime via the "lowLatency"
    // parameter: OFF = FFT 1024 / hop 256, ON = FFT 512 / hop 128.
    // The CMake cache variable VTWARP_FFT_SIZE (512 or 1024, default 1024)
    // now only decides the power-on state of that toggle.
   #ifndef VTWARP_FFT_SIZE
   #define VTWARP_FFT_SIZE 1024
   #endif
    static constexpr int fftSizeNormal = 1024;
    static constexpr int fftSizeLowLatency = 512;
    static constexpr bool defaultLowLatency = (VTWARP_FFT_SIZE == 512);
    static constexpr int fftSizeFor (bool lowLatency) { return lowLatency ? fftSizeLowLatency : fftSizeNormal; }
    static constexpr int hopSizeFor (bool lowLatency) { return fftSizeFor (lowLatency) / 4; } // always fftSize/4 (75% overlap)

private:
    void handleAsyncUpdate() override;
    bool desiredLowLatency() const;

    std::array<WarpEngine, 2> engines;
    std::atomic<float>* strengthParam = nullptr;
    std::atomic<float>* protectionParam = nullptr;
    std::atomic<float>* bypassParam = nullptr;
    std::atomic<float>* lowLatencyParam = nullptr;

    // Runtime latency switching: the audio thread only sets switchPending
    // and gates its output to silence; the actual re-prepare (which
    // allocates) happens on the message thread in handleAsyncUpdate().
    std::atomic<bool> appliedLowLatency { defaultLowLatency };
    std::atomic<bool> switchPending { false };
    double currentSampleRate = 0.0;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (VTWarpProcessor)
};
