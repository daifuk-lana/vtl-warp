#pragma once

#include <JuceHeader.h>
#include "PluginProcessor.h"
#include "GUI/FlatLookAndFeel.h"
#include "GUI/SpectrumGraph.h"

//==============================================================================
class VTWarpEditor : public juce::AudioProcessorEditor,
                     private juce::Timer
{
public:
    explicit VTWarpEditor (VTWarpProcessor& processor);
    ~VTWarpEditor() override;

    void paint (juce::Graphics& g) override;
    void resized() override;

private:
    void timerCallback() override;

    VTWarpProcessor& proc;
    FlatLookAndFeel lookAndFeel;

    SpectrumGraph graph;

    juce::Label titleLabel;
    juce::Label readoutLabel;
    juce::Label weightsLabel;
    juce::Label strengthLabel;
    juce::Label protectionLabel;

    juce::Slider strengthSlider;
    juce::Slider protectionSlider;
    juce::TextButton bypassButton { "Bypass" };
    juce::TextButton lowLatencyButton { "Low Latency" };
    juce::Label latencyLabel;

    std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> strengthAttachment;
    std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> protectionAttachment;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> bypassAttachment;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> lowLatencyAttachment;

    //==========================================================================
    // Display-only smoothing. The raw snapshot changes every hop and makes
    // the graph and the numeric readouts jitter, so the editor keeps a
    // smoothed copy and eases it toward the newest snapshot on each timer
    // tick. These values are never fed back into the processor: the audio
    // path is completely unaffected.
    //
    // The easing uses meter-style ballistics (fast attack, slow release)
    // like a level meter: when a value rises (a peak stands up, a readout
    // climbs) the display follows quickly so onsets stay visibly live;
    // when it falls it drifts back slowly, which is what makes the display
    // calm to read. At the 30 Hz timer rate:
    //   attack  0.50 -> time constant ~0.05 s (a step settles to ~95%
    //                   in ~0.14 s)
    //   release 0.10 -> time constant ~0.32 s (a step settles to ~95%
    //                   in ~0.95 s)
    static constexpr float displayAttackCoeff  = 0.50f;
    static constexpr float displayReleaseCoeff = 0.10f;

    WarpEngine::Snapshot displaySnap;   // smoothed snapshot shown on screen
    bool displayInitialised = false;    // first snapshot is taken as-is

    // F0 / F2 readout state. The fields are always shown: while the engine
    // reports a value the field eases toward it; when detection drops out
    // the last value is held for ~0.4 s (12 timer ticks at 30 Hz), and only
    // then does the field fall back to a placeholder. This stops the fields
    // flickering in and out on brief dropouts. On re-detection after the
    // placeholder, the new value is shown immediately (no ramp from the
    // stale held value).
    struct ReadoutChannel
    {
        bool hasValue = false;   // a number (live or held) is on screen
        int missingTicks = 0;    // consecutive ticks without detection
    };
    ReadoutChannel f0Channel, f2Channel;
    static constexpr int readoutHoldTicks = 12;   // ~0.4 s at 30 Hz

    juce::String lastReadoutText;       // label is only rewritten on change
    juce::String lastWeightsText;
    juce::String lastLatencyText;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (VTWarpEditor)
};
