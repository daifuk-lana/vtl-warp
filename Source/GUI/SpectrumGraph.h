#pragma once

#include <JuceHeader.h>
#include "../DSP/WarpEngine.h"

//==============================================================================
/**
    Live graph: input envelope (dim), warped envelope (accent) and, in a lower
    band, the applied gain curve. Because the curve shown is the *smoothed,
    protection-weighted* gain actually in use, the user can watch the
    protections breathe (e.g. the curve collapsing to 0 dB at very high F0).
*/
class SpectrumGraph : public juce::Component
{
public:
    SpectrumGraph() = default;
    void updateFrom (const WarpEngine::Snapshot& snap);
    void paint (juce::Graphics& g) override;

private:
    WarpEngine::Snapshot snapshot;
    bool hasData = false;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (SpectrumGraph)
};
