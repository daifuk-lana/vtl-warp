#pragma once

#include <JuceHeader.h>

//==============================================================================
/**
    Flat, modern look-and-feel in the spirit of contemporary plug-ins
    (dark surfaces, thin accent arc, no skeuomorphic detail).
*/
class FlatLookAndFeel : public juce::LookAndFeel_V4
{
public:
    static const juce::Colour background;
    static const juce::Colour panel;
    static const juce::Colour panelLine;
    static const juce::Colour textMain;
    static const juce::Colour textDim;
    static const juce::Colour accent;
    static const juce::Colour accentDim;

    FlatLookAndFeel()
    {
        setColour (juce::Slider::textBoxTextColourId, textMain);
        setColour (juce::Slider::textBoxBackgroundColourId, juce::Colours::transparentBlack);
        setColour (juce::Slider::textBoxOutlineColourId, juce::Colours::transparentBlack);
        setColour (juce::Label::textColourId, textMain);
        setColour (juce::TextButton::buttonColourId, panel);
        setColour (juce::TextButton::buttonOnColourId, accentDim);
        setColour (juce::TextButton::textColourOffId, textMain);
        setColour (juce::TextButton::textColourOnId, textMain);
    }

    void drawRotarySlider (juce::Graphics& g, int x, int y, int width, int height,
                           float sliderPos, float rotaryStartAngle, float rotaryEndAngle,
                           juce::Slider&) override
    {
        const auto bounds = juce::Rectangle<float> ((float) x, (float) y, (float) width, (float) height)
                                .reduced (4.0f);
        const float radius = juce::jmin (bounds.getWidth(), bounds.getHeight()) * 0.5f;
        const auto centre = bounds.getCentre();
        const float angle = rotaryStartAngle + sliderPos * (rotaryEndAngle - rotaryStartAngle);

        // Track arc.
        juce::Path track;
        track.addCentredArc (centre.x, centre.y, radius, radius, 0.0f,
                             rotaryStartAngle, rotaryEndAngle, true);
        g.setColour (panelLine);
        g.strokePath (track, juce::PathStrokeType (3.0f, juce::PathStrokeType::curved,
                                                   juce::PathStrokeType::rounded));

        // Value arc.
        if (sliderPos > 0.001f)
        {
            juce::Path value;
            value.addCentredArc (centre.x, centre.y, radius, radius, 0.0f,
                                 rotaryStartAngle, angle, true);
            g.setColour (accent);
            g.strokePath (value, juce::PathStrokeType (3.0f, juce::PathStrokeType::curved,
                                                       juce::PathStrokeType::rounded));
        }

        // Knob body.
        const float bodyR = radius - 7.0f;
        g.setColour (juce::Colour (0xff26262c));
        g.fillEllipse (centre.x - bodyR, centre.y - bodyR, bodyR * 2.0f, bodyR * 2.0f);
        g.setColour (panelLine);
        g.drawEllipse (centre.x - bodyR, centre.y - bodyR, bodyR * 2.0f, bodyR * 2.0f, 1.0f);

        // Pointer.
        const float px = centre.x + (bodyR - 4.0f) * std::sin (angle);
        const float py = centre.y - (bodyR - 4.0f) * std::cos (angle);
        g.setColour (textMain);
        g.fillEllipse (px - 2.0f, py - 2.0f, 4.0f, 4.0f);
    }
};

inline const juce::Colour FlatLookAndFeel::background { 0xff131316 };
inline const juce::Colour FlatLookAndFeel::panel      { 0xff1b1b1f };
inline const juce::Colour FlatLookAndFeel::panelLine  { 0xff2c2c33 };
inline const juce::Colour FlatLookAndFeel::textMain   { 0xffd7d7dd };
inline const juce::Colour FlatLookAndFeel::textDim    { 0xff8a8a93 };
inline const juce::Colour FlatLookAndFeel::accent     { 0xff3fd9c0 };
inline const juce::Colour FlatLookAndFeel::accentDim  { 0xff1f5f55 };
