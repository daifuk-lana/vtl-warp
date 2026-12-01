#include "SpectrumGraph.h"
#include "FlatLookAndFeel.h"
#include <cmath>

void SpectrumGraph::updateFrom (const WarpEngine::Snapshot& snap)
{
    snapshot = snap;
    hasData = true;
    repaint();
}

void SpectrumGraph::paint (juce::Graphics& g)
{
    const auto bounds = getLocalBounds().toFloat();
    g.fillAll (FlatLookAndFeel::panel);
    g.setColour (FlatLookAndFeel::panelLine);
    g.drawRect (bounds, 1.0f);

    const float envH = bounds.getHeight() * 0.70f;
    const auto envArea = juce::Rectangle<float> (bounds.getX(), bounds.getY(), bounds.getWidth(), envH);
    const auto curveArea = juce::Rectangle<float> (bounds.getX(), bounds.getY() + envH,
                                                   bounds.getWidth(), bounds.getHeight() - envH);

    // Frequency grid (points are log-spaced 100 Hz .. 10 kHz).
    auto xForFreq = [&] (float freq) {
        return bounds.getX() + bounds.getWidth() * (std::log (freq / 100.0f) / std::log (100.0f));
    };
    g.setColour (FlatLookAndFeel::panelLine.withAlpha (0.6f));
    g.setFont (juce::Font (juce::FontOptions (10.0f)));
    for (float f : { 100.0f, 200.0f, 500.0f, 1000.0f, 2000.0f, 5000.0f, 10000.0f })
    {
        const float x = xForFreq (f);
        g.drawVerticalLine ((int) x, bounds.getY(), bounds.getBottom());
        const juce::String label = f >= 1000.0f ? juce::String ((int) (f / 1000.0f)) + "k"
                                                : juce::String ((int) f);
        g.setColour (FlatLookAndFeel::textDim);
        g.drawText (label, juce::Rectangle<float> (x + 3.0f, bounds.getBottom() - 14.0f, 30.0f, 12.0f),
                    juce::Justification::left);
        g.setColour (FlatLookAndFeel::panelLine.withAlpha (0.6f));
    }

    if (! hasData)
    {
        g.setColour (FlatLookAndFeel::textDim);
        g.setFont (juce::Font (juce::FontOptions (13.0f)));
        g.drawText ("waiting for audio...", bounds, juce::Justification::centred);
        return;
    }

    constexpr int N = WarpEngine::Snapshot::numPoints;
    auto xForPoint = [&] (int i) {
        return bounds.getX() + bounds.getWidth() * ((float) i / (float) (N - 1));
    };

    // Normalise envelopes to their peak.
    float maxDb = -1000.0f;
    for (int i = 0; i < N; ++i)
        maxDb = juce::jmax (maxDb, snapshot.inDb[(size_t) i]);

    auto yForDb = [&] (float db) {
        // Headroom above the input peak: the warped envelope can sit up to
        // ~+21 dB over the input (gain clamp +/-18 dB plus the +/-3 dB
        // energy correction), so the top of the range is +24 dB.
        const float rel = juce::jlimit (-60.0f, 24.0f, db - maxDb);
        return envArea.getY() + (24.0f - rel) / 84.0f * envArea.getHeight();
    };

    // Horizontal gridlines every 15 dB.
    g.setColour (FlatLookAndFeel::panelLine.withAlpha (0.45f));
    for (float rel = 0.0f; rel >= -60.0f; rel -= 15.0f)
    {
        const float y = yForDb (maxDb + rel);
        g.drawHorizontalLine ((int) y, envArea.getX(), envArea.getRight());
    }

    juce::Path inPath, outPath;
    for (int i = 0; i < N; ++i)
    {
        const float x = xForPoint (i);
        const float yi = yForDb (snapshot.inDb[(size_t) i]);
        const float yo = yForDb (snapshot.outDb[(size_t) i]);
        if (i == 0) { inPath.startNewSubPath (x, yi); outPath.startNewSubPath (x, yo); }
        else        { inPath.lineTo (x, yi);         outPath.lineTo (x, yo); }
    }

    g.setColour (FlatLookAndFeel::textDim.withAlpha (0.85f));
    g.strokePath (inPath, juce::PathStrokeType (1.2f));

    // Accent fill under the warped envelope.
    juce::Path fill = outPath;
    fill.lineTo (xForPoint (N - 1), envArea.getBottom());
    fill.lineTo (xForPoint (0), envArea.getBottom());
    fill.closeSubPath();
    g.setColour (FlatLookAndFeel::accent.withAlpha (0.13f));
    g.fillPath (fill);
    g.setColour (FlatLookAndFeel::accent);
    g.strokePath (outPath, juce::PathStrokeType (1.8f));

    // --- Gain curve band -----------------------------------------------------
    const float zeroY = curveArea.getCentreY();
    g.setColour (FlatLookAndFeel::panelLine);
    g.drawHorizontalLine ((int) curveArea.getY(), bounds.getX(), bounds.getRight());
    g.setColour (FlatLookAndFeel::panelLine.withAlpha (0.7f));
    g.drawHorizontalLine ((int) zeroY, bounds.getX(), bounds.getRight());

    auto yForGain = [&] (float db) {
        // Display range +/-24 dB: the applied gain is clamped to +/-18 dB
        // before the +/-3 dB energy correction is added.
        const float rel = juce::jlimit (-24.0f, 24.0f, db);
        return zeroY - rel / 24.0f * (curveArea.getHeight() * 0.46f);
    };

    juce::Path curvePath;
    for (int i = 0; i < N; ++i)
    {
        const float x = xForPoint (i);
        const float y = yForGain (snapshot.curveDb[(size_t) i]);
        if (i == 0) curvePath.startNewSubPath (x, y);
        else        curvePath.lineTo (x, y);
    }
    juce::Path curveFill = curvePath;
    curveFill.lineTo (xForPoint (N - 1), zeroY);
    curveFill.lineTo (xForPoint (0), zeroY);
    curveFill.closeSubPath();
    g.setColour (FlatLookAndFeel::accent.withAlpha (0.20f));
    g.fillPath (curveFill);
    g.setColour (FlatLookAndFeel::accent);
    g.strokePath (curvePath, juce::PathStrokeType (1.6f));

    g.setColour (FlatLookAndFeel::textDim);
    g.setFont (juce::Font (juce::FontOptions (10.0f)));
    g.drawText ("gain", juce::Rectangle<float> (bounds.getX() + 6.0f, curveArea.getY() + 3.0f, 40.0f, 12.0f),
                juce::Justification::left);
}
