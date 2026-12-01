#include "PluginEditor.h"

//==============================================================================
VTWarpEditor::VTWarpEditor (VTWarpProcessor& p)
    : AudioProcessorEditor (p), proc (p)
{
    setLookAndFeel (&lookAndFeel);

    titleLabel.setText ("VTL WARP", juce::dontSendNotification);
    titleLabel.setFont (juce::Font (juce::FontOptions (17.0f, juce::Font::bold)));
    titleLabel.setColour (juce::Label::textColourId, FlatLookAndFeel::textMain);
    addAndMakeVisible (titleLabel);

    // Monospaced font for the readout: every character (digits included)
    // has the same width, so together with the fixed-length fields built in
    // timerCallback the line's total width never changes and the layout
    // around it never shifts.
    readoutLabel.setFont (juce::Font (juce::FontOptions (
        juce::Font::getDefaultMonospacedFontName(), 12.0f, juce::Font::plain)));
    readoutLabel.setColour (juce::Label::textColourId, FlatLookAndFeel::textDim);
    readoutLabel.setJustificationType (juce::Justification::right);
    addAndMakeVisible (readoutLabel);

    // Second readout line: the protection weights breakdown (same
    // monospaced, fixed-length style as the main readout).
    weightsLabel.setFont (juce::Font (juce::FontOptions (
        juce::Font::getDefaultMonospacedFontName(), 12.0f, juce::Font::plain)));
    weightsLabel.setColour (juce::Label::textColourId, FlatLookAndFeel::textDim);
    weightsLabel.setJustificationType (juce::Justification::right);
    addAndMakeVisible (weightsLabel);

    auto setupKnob = [&] (juce::Slider& s, juce::Label& l, const juce::String& name) {
        s.setSliderStyle (juce::Slider::RotaryHorizontalVerticalDrag);
        s.setTextBoxStyle (juce::Slider::TextBoxBelow, false, 64, 18);
        s.setColour (juce::Slider::textBoxTextColourId, FlatLookAndFeel::textMain);
        addAndMakeVisible (s);
        l.setText (name, juce::dontSendNotification);
        l.setFont (juce::Font (juce::FontOptions (12.0f)));
        l.setColour (juce::Label::textColourId, FlatLookAndFeel::textDim);
        l.setJustificationType (juce::Justification::centred);
        addAndMakeVisible (l);
    };
    setupKnob (strengthSlider, strengthLabel, "STRENGTH");
    setupKnob (protectionSlider, protectionLabel, "PROTECTION");

    bypassButton.setClickingTogglesState (true);
    addAndMakeVisible (bypassButton);

    lowLatencyButton.setClickingTogglesState (true);
    addAndMakeVisible (lowLatencyButton);

    latencyLabel.setFont (juce::Font (juce::FontOptions (11.0f)));
    latencyLabel.setColour (juce::Label::textColourId, FlatLookAndFeel::textDim);
    latencyLabel.setJustificationType (juce::Justification::centred);
    addAndMakeVisible (latencyLabel);

    addAndMakeVisible (graph);

    strengthAttachment = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (
        proc.apvts, "strength", strengthSlider);
    protectionAttachment = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (
        proc.apvts, "protection", protectionSlider);
    bypassAttachment = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (
        proc.apvts, "bypass", bypassButton);
    lowLatencyAttachment = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (
        proc.apvts, "lowLatency", lowLatencyButton);

    setSize (780, 520);
    startTimerHz (30);
}

VTWarpEditor::~VTWarpEditor()
{
    setLookAndFeel (nullptr);
}

void VTWarpEditor::paint (juce::Graphics& g)
{
    g.fillAll (FlatLookAndFeel::background);
}

void VTWarpEditor::resized()
{
    auto area = getLocalBounds().reduced (14);

    auto header = area.removeFromTop (40);
    titleLabel.setBounds (header.removeFromLeft (200));
    readoutLabel.setBounds (header.removeFromTop (20));
    weightsLabel.setBounds (header.removeFromTop (20));

    area.removeFromTop (8);
    auto bottom = area.removeFromBottom (128);
    graph.setBounds (area);

    // Bottom control strip.
    auto strip = bottom.reduced (0, 6);
    auto strengthArea = strip.removeFromLeft (170);
    strengthLabel.setBounds (strengthArea.removeFromTop (16));
    strengthSlider.setBounds (strengthArea);

    auto protectionArea = strip.removeFromLeft (150);
    protectionLabel.setBounds (protectionArea.removeFromTop (16));
    protectionSlider.setBounds (protectionArea);

    // Right-hand column: Low Latency toggle, current latency readout, Bypass.
    auto rightCol = strip.removeFromRight (170);
    rightCol.removeFromTop (10);
    lowLatencyButton.setBounds (rightCol.removeFromTop (30));
    rightCol.removeFromTop (3);
    latencyLabel.setBounds (rightCol.removeFromTop (15));
    rightCol.removeFromTop (7);
    bypassButton.setBounds (rightCol.removeFromTop (30));
}

void VTWarpEditor::timerCallback()
{
    WarpEngine::Snapshot snap;
    if (proc.grabDisplaySnapshot (snap))
    {
        if (! displayInitialised)
        {
            // First snapshot: take it as-is so the display starts exactly on
            // the real values instead of ramping in from zero.
            displaySnap = snap;
            f0Channel = { snap.f0Hz > 0.0f, 0 };
            f2Channel = { snap.f2Hz > 0.0f, 0 };
            displayInitialised = true;
        }
        else
        {
            // Ease the display copy toward the newest snapshot with
            // meter-style ballistics (display only; the engine's own values
            // are never touched): fast attack while a value rises — for the
            // dB curves, a rise means a peak standing up — slow release
            // while it falls, like a level meter's needle.
            auto ease = [] (float current, float target)
            {
                const float a = target > current ? displayAttackCoeff
                                                 : displayReleaseCoeff;
                return current + a * (target - current);
            };
            for (int i = 0; i < WarpEngine::Snapshot::numPoints; ++i)
            {
                const auto idx = (size_t) i;
                displaySnap.inDb[idx]    = ease (displaySnap.inDb[idx],    snap.inDb[idx]);
                displaySnap.outDb[idx]   = ease (displaySnap.outDb[idx],   snap.outDb[idx]);
                displaySnap.curveDb[idx] = ease (displaySnap.curveDb[idx], snap.curveDb[idx]);
            }
            displaySnap.effectiveStrength = ease (displaySnap.effectiveStrength, snap.effectiveStrength);
            displaySnap.weightF0 = ease (displaySnap.weightF0, snap.weightF0);
            displaySnap.weightAP = ease (displaySnap.weightAP, snap.weightAP);
            displaySnap.weightF2 = ease (displaySnap.weightF2, snap.weightF2);

            // F0 / F2: ease while the engine reports a value. When detection
            // drops out, the last value is held for ~0.4 s before the field
            // falls back to its placeholder; on re-detection after that, the
            // new value snaps straight in instead of ramping from the stale
            // held value. Brief dropouts inside the hold window just resume
            // easing, so the field never flickers.
            auto updateChannel = [&ease] (float target, float& display, ReadoutChannel& ch)
            {
                if (target > 0.0f)
                {
                    ch.missingTicks = 0;
                    if (ch.hasValue) display = ease (display, target);
                    else { display = target; ch.hasValue = true; }
                }
                else if (ch.hasValue && ++ch.missingTicks > readoutHoldTicks)
                {
                    ch.hasValue = false;
                }
            };
            updateChannel (snap.f0Hz, displaySnap.f0Hz, f0Channel);
            updateChannel (snap.f2Hz, displaySnap.f2Hz, f2Channel);
        }

        graph.updateFrom (displaySnap);

        // The readout always shows all three fields at a fixed character
        // length, with numbers right-aligned (padded on the left): a field
        // showing its placeholder takes exactly as many characters as one
        // showing a number, so with the monospaced font the rendered width
        // is constant and nothing in the line ever shifts.
        const auto dash = juce::String::fromUTF8 ("\xe2\x80\x94");
        auto padLeft = [] (juce::String s, int width)
        {
            while (s.length() < width)
                s = " " + s;
            return s;
        };
        auto makeField = [&padLeft, &dash] (const char* name, bool hasValue, float value, int digits)
        {
            juce::String s (name);
            s += " ";
            if (hasValue)
                s += padLeft (juce::String (juce::roundToInt (value)), digits) + " Hz";
            else
                s += padLeft (dash, digits) + "   ";   // same length as "<number> Hz"
            return s;
        };

        const int effPct = juce::roundToInt (displaySnap.effectiveStrength * 100.0f);
        const juce::String text = makeField ("F0", f0Channel.hasValue, displaySnap.f0Hz, 3)
                                + "   "
                                + makeField ("F2", f2Channel.hasValue, displaySnap.f2Hz, 4)
                                + "   "
                                + "effective " + padLeft (juce::String (effPct), 3) + " %";
        if (text != lastReadoutText)
        {
            readoutLabel.setText (text, juce::dontSendNotification);
            lastReadoutText = text;
        }

        // Protection weights breakdown (second line, same fixed-length
        // style): shows which protection is currently holding the warp
        // back. Percentages are right-aligned in 3 characters, so the
        // line's width is constant.
        auto makeWeight = [&padLeft] (const char* name, float w)
        {
            return juce::String (name) + " "
                 + padLeft (juce::String (juce::roundToInt (w * 100.0f)), 3) + " %";
        };
        const juce::String weightsText = "protection weights   "
                                       + makeWeight ("F0", displaySnap.weightF0)
                                       + " / "
                                       + makeWeight ("AP", displaySnap.weightAP)
                                       + " / "
                                       + makeWeight ("F2", displaySnap.weightF2);
        if (weightsText != lastWeightsText)
        {
            weightsLabel.setText (weightsText, juce::dontSendNotification);
            lastWeightsText = weightsText;
        }
    }

    // Latency readout under the Low Latency toggle (host-reported value,
    // converted with the actual sample rate).
    const double sr = proc.getSampleRate();
    juce::String latencyText;
    if (sr > 0.0)
    {
        const double ms = 1000.0 * (double) proc.getLatencySamples() / sr;
        latencyText = juce::String (ms, 1) + " ms";
    }
    if (latencyText != lastLatencyText)
    {
        latencyLabel.setText (latencyText, juce::dontSendNotification);
        lastLatencyText = latencyText;
    }
}
