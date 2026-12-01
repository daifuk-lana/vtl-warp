#include "WarpEngine.h"
#include <cmath>
#include <cstring>

namespace
{
constexpr float kPi = 3.14159265358979323846f;

float lerp (float a, float b, float t) { return a + (b - a) * t; }

/** Piecewise-linear weight: returns `hi` below x0, `lo` above x1, linear between. */
float rampDown (float x, float x0, float x1, float hi, float lo)
{
    if (x <= x0) return hi;
    if (x >= x1) return lo;
    return lerp (hi, lo, (x - x0) / (x1 - x0));
}
} // namespace

//==============================================================================
void WarpEngine::prepare (double newSampleRate, int fftSizeToUse, int hopSizeToUse)
{
    sampleRate = newSampleRate;
    fftSize = fftSizeToUse;
    hopSize = hopSizeToUse;
    fftOrder = 0;
    while ((1 << fftOrder) < fftSize) ++fftOrder;
    numBins = fftSize / 2 + 1;
    // Lifter length, held as seconds of quefrency: 2.125 ms == 102 samples
    // @48 kHz, identical to the historical fftSize/10 at FFT 1024. Being
    // time-based keeps the lifter time width consistent across sample
    // rates and FFT sizes (FFT 512 now also uses 102 samples @48 kHz,
    // where fftSize/10 gave 51; a longer lifter keeps finer envelope
    // detail, so the 512 envelope is less smoothed than it used to be).
    lifterCutoff = juce::jmin (fftSize / 2, (int) std::lround (0.002125 * sampleRate));

    // Lifter window: a Hamming taper over the same support as the old
    // rectangular cutoff. The weight for circular quefrency distance
    // q = min(i, N-i) is 0.54 + 0.46*cos(pi*q/cutoff) for q < cutoff and
    // 0 outside, so it falls from 1.0 at q = 0 to ~0.08 at the edge
    // instead of dropping off a cliff. An offline comparison of lifter
    // windows showed this roughly halves the envelope ripple and
    // greatly reduces the dip of the envelope into the gaps between
    // harmonics at high F0; adopted after listening (update9). The cost
    // is a slightly smaller measured F4/F5 rise.
    lifterWindow.assign ((size_t) fftSize, 0.0f);
    for (int i = 0; i < fftSize; ++i)
    {
        const int q = juce::jmin (i, fftSize - i);
        if (q < lifterCutoff)
            lifterWindow[(size_t) i] = 0.54f + 0.46f * std::cos (kPi * (float) q
                                                                 / (float) juce::jmax (1, lifterCutoff));
    }

    fft = std::make_unique<juce::dsp::FFT> (fftOrder);

    window.assign ((size_t) fftSize, 0.0f);
    for (int i = 0; i < fftSize; ++i)
        window[(size_t) i] = 0.5f - 0.5f * std::cos (2.0f * kPi * (float) i / (float) (fftSize - 1));

    analysisBuffer.assign ((size_t) fftSize, 0.0f);
    hopIn.assign ((size_t) hopSize, 0.0f);
    overlapBuffer.assign ((size_t) fftSize, 0.0f);
    hopOut.assign ((size_t) hopSize, 0.0f);
    corrCurve.assign ((size_t) fftSize, 0.0f);
    fftData.assign ((size_t) fftSize, { 0.0f, 0.0f });
    spectrum.assign ((size_t) fftSize, { 0.0f, 0.0f });
    cepData.assign ((size_t) fftSize, { 0.0f, 0.0f });
    logSpectrum.assign ((size_t) fftSize, 0.0f);
    envelopeDb.assign ((size_t) numBins, -120.0f);
    gainSmoothDb.assign ((size_t) numBins, 0.0f);

    // LPC order for formant tracking: ~14 @ 48 kHz, clamped to 12..16.
    lpcOrder = juce::jlimit (12, 16, (int) std::lround (sampleRate / 3400.0));
    lpcFrame.assign ((size_t) fftSize, 0.0f);

    // F0 hold across brief dropouts: ~40 ms, expressed in hops.
    f0HoldHopsMax = juce::jmax (1, (int) std::lround (0.040 * sampleRate / (double) hopSize));

    // F2 hold across dropouts: ~64 ms, expressed in hops the same way
    // (12 hops at 48 kHz / FFT 1024, identical to the historical fixed
    // count; 24 hops at FFT 512, so the hold time no longer depends on
    // the FFT size).
    f2HoldHopsMax = juce::jmax (1, (int) std::lround (0.064 * sampleRate / (double) hopSize));

    const float hopSeconds = (float) hopSize / (float) sampleRate;
    f0WeightSm.setTimeConstant (0.030f, hopSeconds);
    apWeightSm.setTimeConstant (0.025f, hopSeconds);
    f2WeightSm.setTimeConstant (0.025f, hopSeconds);
    devScaleSm.setTimeConstant (0.020f, hopSeconds);

    reset();
}

void WarpEngine::reset()
{
    std::fill (analysisBuffer.begin(), analysisBuffer.end(), 0.0f);
    std::fill (overlapBuffer.begin(), overlapBuffer.end(), 0.0f);
    std::fill (hopOut.begin(), hopOut.end(), 0.0f);
    std::fill (gainSmoothDb.begin(), gainSmoothDb.end(), 0.0f);
    hopInCount = 0;
    hopOutRead = 0;
    f0WeightSm.resetTo (1.0f);
    apWeightSm.resetTo (1.0f);
    f2WeightSm.resetTo (1.0f);
    devScaleSm.resetTo (0.0f);
    smoothedF0 = 0.0f;
    f0HoldHopsLeft = 0;
    trackedF2 = 0.0f;
    f2HoldFrames = 0;
    lpcNumPoles = 0;
}

float WarpEngine::processSample (float x)
{
    float out = 0.0f;
    if (hopOutRead < hopSize)
        out = hopOut[(size_t) hopOutRead++];

    hopIn[(size_t) hopInCount++] = x;
    if (hopInCount == hopSize)
    {
        hopInCount = 0;
        processFrame();
        hopOutRead = 0;
    }
    return out;
}

//==============================================================================
void WarpEngine::estimatePitchAndAperiodicity (float& f0Out, float& apOut, bool& voicedOut)
{
    const int N = fftSize;
    const float* x = analysisBuffer.data();

    double mean = 0.0;
    for (int i = 0; i < N; ++i) mean += x[i];
    mean /= N;

    const int minLag = juce::jmax (2, (int) (sampleRate / 650.0));
    const int maxLag = juce::jmin (N - 2, (int) (sampleRate / 75.0));

    float bestR = 0.0f;
    int argmaxLag = 0;
    for (int lag = minLag; lag <= maxLag; ++lag)
    {
        double num = 0.0, e1 = 0.0, e2 = 0.0;
        const int count = N - lag;
        for (int i = 0; i < count; ++i)
        {
            const double a = (double) x[i] - mean;
            const double b = (double) x[i + lag] - mean;
            num += a * b;
            e1 += a * a;
            e2 += b * b;
        }
        const double denom = std::sqrt (e1 * e2);
        const float r = denom > 1.0e-12 ? (float) (num / denom) : 0.0f;
        corrCurve[(size_t) (lag - minLag)] = r;
        if (r > bestR) { bestR = r; argmaxLag = lag; }
    }

    // Peak picking: plain argmax can lock onto a multiple of the true
    // period (the correlation stays near 1 at 2x/3x lags), reading F0 far
    // too low and silently defeating the high-F0 protection. Instead take
    // the shortest lag whose local peak reaches 95% of the global best.
    int bestLag = argmaxLag;
    if (bestR > 0.0f)
    {
        const float thresh = 0.95f * bestR;
        for (int lag = minLag; lag <= maxLag; ++lag)
        {
            const int idx = lag - minLag;
            const float r = corrCurve[(size_t) idx];
            if (r < thresh)
                continue;
            const float rm = idx > 0 ? corrCurve[(size_t) (idx - 1)] : r;
            const float rp = lag < maxLag ? corrCurve[(size_t) (idx + 1)] : r;
            if (r >= rm && r >= rp)
            {
                bestLag = lag;
                break;
            }
        }
    }

    voicedOut = bestR > 0.55f && bestLag > 0;
    apOut = juce::jlimit (0.0f, 1.0f, 1.0f - bestR);

    if (voicedOut)
    {
        // Parabolic refinement around the chosen peak lag.
        float refined = (float) bestLag;
        if (bestLag > minLag && bestLag < maxLag)
        {
            const int idx = bestLag - minLag;
            const float rm = corrCurve[(size_t) (idx - 1)];
            const float r0 = corrCurve[(size_t) idx];
            const float rp = corrCurve[(size_t) (idx + 1)];
            const float denom = rm - 2.0f * r0 + rp;
            if (std::abs (denom) > 1.0e-9f)
                refined += 0.5f * (rm - rp) / denom;
        }
        f0Out = (float) sampleRate / refined;
    }
    else
    {
        f0Out = 0.0f;
    }
}

//==============================================================================
//==============================================================================
// LPC formant tracking.
//
// The analysis frame is pre-emphasised and windowed, its autocorrelation is
// solved with Levinson-Durbin (double precision, fixed-size scratch), and the
// poles of the LPC polynomial are found with Durand-Kerner iteration. Poles
// close to the unit circle are formant candidates; F2 is chosen among them
// with a continuity preference against the previous frame's track, mirroring
// the Praat-style tracking used in the offline validation.
// No allocation happens here: all buffers are prepare()-time members.

bool WarpEngine::computeLpcPoles()
{
    lpcNumPoles = 0;
    const int N = fftSize;
    const int p = lpcOrder;
    const float* x = analysisBuffer.data();

    // Pre-emphasis (0.97) + Hann window into the scratch frame.
    for (int i = 0; i < N; ++i)
    {
        const float prev = i > 0 ? x[i - 1] : 0.0f;
        lpcFrame[(size_t) i] = (x[i] - 0.97f * prev) * window[(size_t) i];
    }

    // Autocorrelation r[0..p].
    double r[kMaxLpcOrder + 1] = {};
    for (int k = 0; k <= p; ++k)
    {
        double acc = 0.0;
        for (int i = 0; i + k < N; ++i)
            acc += (double) lpcFrame[(size_t) i] * (double) lpcFrame[(size_t) (i + k)];
        r[k] = acc;
    }
    if (r[0] < 1.0e-10)
        return false; // silence / near-silence

    // Levinson-Durbin.
    double a[kMaxLpcOrder + 1] = {};   // a[1..i] for the current order i
    double e = r[0];
    for (int i = 1; i <= p; ++i)
    {
        double acc = r[i];
        for (int j = 1; j < i; ++j)
            acc += a[j] * r[i - j];
        const double k = -acc / e;
        if (std::abs (k) >= 1.0 || e <= 0.0)
            return false; // unstable / degenerate
        double aNew[kMaxLpcOrder + 1] = {};
        aNew[i] = k;
        for (int j = 1; j < i; ++j)
            aNew[j] = a[j] + k * a[i - j];
        for (int j = 1; j <= i; ++j)
            a[j] = aNew[j];
        e *= (1.0 - k * k);
    }
    if (e <= 0.0)
        return false;

    lpcCoeffs[0] = 1.0;
    for (int j = 1; j <= p; ++j)
        lpcCoeffs[(size_t) j] = a[j];

    // Durand-Kerner root finding for z^p + a1 z^(p-1) + ... + ap.
    std::complex<double> roots[kMaxLpcOrder];
    for (int i = 0; i < p; ++i)
    {
        const double ang = 2.0 * juce::MathConstants<double>::pi * ((double) i + 0.5) / (double) p + 0.4;
        roots[i] = std::polar (0.9, ang);
    }
    auto evalPoly = [&] (std::complex<double> z) {
        std::complex<double> v = lpcCoeffs[0];
        for (int j = 1; j <= p; ++j)
            v = v * z + lpcCoeffs[(size_t) j];
        return v;
    };
    for (int iter = 0; iter < 80; ++iter)
    {
        double maxCorr = 0.0;
        for (int i = 0; i < p; ++i)
        {
            std::complex<double> denom = 1.0;
            for (int j = 0; j < p; ++j)
                if (j != i)
                    denom *= (roots[i] - roots[j]);
            if (std::abs (denom) < 1.0e-14)
                continue;
            const auto corr = evalPoly (roots[i]) / denom;
            roots[i] -= corr;
            maxCorr = juce::jmax (maxCorr, std::abs (corr));
        }
        if (maxCorr < 1.0e-10)
            break;
    }
    for (int i = 0; i < p; ++i)
    {
        if (! std::isfinite (roots[i].real()) || ! std::isfinite (roots[i].imag()))
            return false;
        lpcPoles[(size_t) i] = roots[i];
    }
    lpcNumPoles = p;
    return true;
}

float WarpEngine::trackF2 (bool voiced)
{
    // Hold the last track briefly across dropouts (~64 ms, held as a
    // hop count converted from time in prepare()), then give up.
    auto holdOrInvalidate = [&]() -> float {
        if (trackedF2 > 0.0f && ++f2HoldFrames <= f2HoldHopsMax)
            return trackedF2;
        trackedF2 = 0.0f;
        return -1.0f;
    };

    if (! voiced || ! computeLpcPoles())
        return holdOrInvalidate();

    // Formant candidates from the poles (positive frequencies only).
    struct Candidate { float freq; float bw; };
    Candidate cands[kMaxLpcOrder / 2];
    int numCands = 0;
    for (int i = 0; i < lpcNumPoles; ++i)
    {
        const auto z = lpcPoles[(size_t) i];
        if (z.imag() <= 0.0)
            continue;
        const double mag = std::abs (z);
        if (mag <= 1.0e-6 || mag > 1.0)
            continue;
        const float freq = (float) (std::arg (z) / (2.0 * juce::MathConstants<double>::pi) * sampleRate);
        const float bw = (float) (-std::log (mag) * sampleRate / juce::MathConstants<double>::pi);
        if (freq < 60.0f || freq > 4500.0f || bw > 500.0f)
            continue;
        if (numCands < (int) (sizeof (cands) / sizeof (cands[0])))
            cands[numCands++] = { freq, bw };
    }
    if (numCands == 0)
        return holdOrInvalidate();

    // Sort by frequency (insertion sort, tiny n).
    for (int i = 1; i < numCands; ++i)
    {
        const auto key = cands[i];
        int j = i - 1;
        while (j >= 0 && cands[j].freq > key.freq) { cands[j + 1] = cands[j]; --j; }
        cands[j + 1] = key;
    }

    // F1 = lowest plausible candidate; F2 must sit clearly above it.
    float f1Hz = 0.0f;
    for (int i = 0; i < numCands; ++i)
        if (cands[i].freq >= 150.0f && cands[i].freq <= 1000.0f) { f1Hz = cands[i].freq; break; }
    const float f2Lo = juce::jmax (800.0f, f1Hz > 0.0f ? f1Hz + 250.0f : 800.0f);

    // Choose F2 in [max(800, F1+250), 3500]: prefer continuity with the
    // existing track, otherwise the sharpest (narrowest-bandwidth) pole.
    float chosen = -1.0f;
    if (trackedF2 > 0.0f)
    {
        float bestCost = 1.0e9f;
        for (int i = 0; i < numCands; ++i)
        {
            const float f = cands[i].freq;
            if (f < f2Lo || f > 3500.0f)
                continue;
            const float cost = std::abs (std::log (f / trackedF2)) + 0.10f * (cands[i].bw / 500.0f);
            if (cost < bestCost) { bestCost = cost; chosen = f; }
        }
    }
    if (chosen < 0.0f)
    {
        float bestBw = 1.0e9f;
        for (int i = 0; i < numCands; ++i)
        {
            const float f = cands[i].freq;
            if (f < f2Lo || f > 3500.0f)
                continue;
            if (cands[i].bw < bestBw) { bestBw = cands[i].bw; chosen = f; }
        }
    }
    if (chosen < 0.0f)
        return holdOrInvalidate();

    // Accept: smooth in the log domain when continuing a track, snap on a
    // fresh acquisition.
    if (trackedF2 > 0.0f && f2HoldFrames <= 2)
        trackedF2 = std::exp (lerp (std::log (trackedF2), std::log (chosen), 0.5f));
    else
        trackedF2 = chosen;
    f2HoldFrames = 0;
    return trackedF2;
}

//==============================================================================
float WarpEngine::pivotScale (float freqHz) const
{
    // Determined pivot anchors (user-approved design, full-strength values).
    static constexpr float anchorFreq[]  = { 550.0f, 1700.0f, 2450.0f, 3600.0f, 4650.0f };
    static constexpr float anchorScale[] = { 0.96f,  1.02f,   1.08f,   1.15f,   1.15f };
    constexpr int n = 5;

    if (freqHz <= anchorFreq[0])     return anchorScale[0];
    if (freqHz >= anchorFreq[n - 1]) return anchorScale[n - 1];

    for (int i = 0; i < n - 1; ++i)
    {
        if (freqHz < anchorFreq[i + 1])
        {
            const float t = (std::log (freqHz) - std::log (anchorFreq[i]))
                          / (std::log (anchorFreq[i + 1]) - std::log (anchorFreq[i]));
            return lerp (anchorScale[i], anchorScale[i + 1], t);
        }
    }
    return anchorScale[n - 1];
}

float WarpEngine::fadeOut (float freqHz) const
{
    // Deviation fades out 5 kHz -> 8 kHz so consonants / air pass untouched.
    if (freqHz <= 5000.0f) return 1.0f;
    if (freqHz >= 8000.0f) return 0.0f;
    const float t = (freqHz - 5000.0f) / 3000.0f;
    return 0.5f * (1.0f + std::cos (kPi * t));
}

//==============================================================================
float WarpEngine::weightF0 (float f0Hz, bool voiced)
{
    if (! voiced) return 1.0f;
    if (f0Hz <= 330.0f) return 1.0f;
    if (f0Hz < 450.0f)  return rampDown (f0Hz, 330.0f, 450.0f, 1.0f, 0.10f);
    if (f0Hz < 480.0f)  return rampDown (f0Hz, 450.0f, 480.0f, 0.10f, 0.0f);
    return 0.0f;
}

float WarpEngine::weightAP (float ap)
{
    // Thresholds calibrated to this estimator's own AP scale (update8).
    // Measured on real material, ordinary vowels stay at AP <= ~0.2
    // (p99 0.17-0.19) while fricatives centre around ~0.57, so the old
    // 0.55/0.85 ramp (inherited from offline D4C values) never engaged
    // for voiced frames and left roughly half of fricative frames
    // unprotected. 0.25/0.55 was adopted after A/B listening.
    return rampDown (ap, 0.25f, 0.55f, 1.0f, 0.10f);
}

float WarpEngine::weightF2 (float f2Hz, bool valid)
{
    if (! valid) return 1.0f;
    return rampDown (f2Hz, 2000.0f, 2400.0f, 1.0f, 0.30f);
}

//==============================================================================
void WarpEngine::processFrame()
{
    const int N = fftSize;

    // Shift analysis buffer, append new hop.
    std::memmove (analysisBuffer.data(), analysisBuffer.data() + hopSize,
                  (size_t) (N - hopSize) * sizeof (float));
    std::memcpy (analysisBuffer.data() + (N - hopSize), hopIn.data(),
                 (size_t) hopSize * sizeof (float));

    // --- Analysis-side estimates (from the time frame) ----------------------
    float f0Raw = 0.0f, apRaw = 1.0f;
    bool voiced = false;
    estimatePitchAndAperiodicity (f0Raw, apRaw, voiced);
    bool f0Held = false;
    if (voiced)
    {
        smoothedF0 = smoothedF0 <= 0.0f ? f0Raw : smoothedF0 + 0.35f * (f0Raw - smoothedF0);
        f0HoldHopsLeft = f0HoldHopsMax;
    }
    else if (smoothedF0 > 0.0f && f0HoldHopsLeft > 0)
    {
        // Brief dropout: hold the last voiced F0 (and with it the F0
        // protection weight) for ~40 ms before invalidating the track,
        // mirroring the F2 tracker's hold. A momentary loss of voicing
        // at a high note must not release the protection.
        --f0HoldHopsLeft;
        f0Held = true;
    }
    else
    {
        smoothedF0 = 0.0f;
        f0HoldHopsLeft = 0;
    }

    // --- Forward FFT ---------------------------------------------------------
    for (int i = 0; i < N; ++i)
        fftData[(size_t) i] = { analysisBuffer[(size_t) i] * window[(size_t) i], 0.0f };
    fft->perform (fftData.data(), spectrum.data(), false);

    // --- Cepstral envelope ---------------------------------------------------
    for (int k = 0; k < numBins; ++k)
    {
        const float mag = std::abs (spectrum[(size_t) k]);
        logSpectrum[(size_t) k] = 20.0f * std::log10 (mag + 1.0e-9f);
    }
    for (int k = numBins; k < N; ++k)
        logSpectrum[(size_t) k] = logSpectrum[(size_t) (N - k)];

    for (int i = 0; i < N; ++i)
        cepData[(size_t) i] = { logSpectrum[(size_t) i], 0.0f };
    fft->perform (cepData.data(), fftData.data(), true);            // -> cepstrum
    for (int i = 0; i < N; ++i)
        fftData[(size_t) i] *= lifterWindow[(size_t) i];            // lifter (Hamming taper)
    fft->perform (fftData.data(), cepData.data(), false);           // -> smooth log envelope
    for (int k = 0; k < numBins; ++k)
        envelopeDb[(size_t) k] = cepData[(size_t) k].real();

    // --- Protections ----------------------------------------------------------
    const float f2Raw = trackF2 (voiced);
    const bool f2Valid = f2Raw > 0.0f;

    auto applyDepth = [&] (float w) { return 1.0f - protectionDepth * (1.0f - w); };
    const float wF0 = f0WeightSm.process (applyDepth (weightF0 (smoothedF0, voiced || f0Held)));
    const float wAP = apWeightSm.process (applyDepth (weightAP (apRaw)));
    const float wF2 = f2WeightSm.process (applyDepth (weightF2 (f2Raw, f2Valid)));

    const float devScale = devScaleSm.process (strengthTarget * wF0 * wAP * wF2);

    // --- Warp gains ------------------------------------------------------------
    const float binHz = (float) sampleRate / (float) N;
    float* gainTarget = logSpectrum.data(); // reuse as scratch (numBins entries)

    double energyIn = 0.0, energyOut = 0.0;
    for (int k = 0; k < numBins; ++k)
    {
        const float freq = (float) k * binHz;
        const float dev = (pivotScale (freq) - 1.0f) * fadeOut (freq);
        const float sEff = 1.0f + devScale * dev;
        float srcBin = sEff > 1.0e-4f ? (float) k / sEff : (float) k;
        srcBin = juce::jlimit (0.0f, (float) (numBins - 1), srcBin);
        const int b0 = (int) srcBin;
        const int b1 = juce::jmin (numBins - 1, b0 + 1);
        const float frac = srcBin - (float) b0;
        const float envTarget = lerp (envelopeDb[(size_t) b0], envelopeDb[(size_t) b1], frac);
        float gDb = juce::jlimit (-18.0f, 18.0f, envTarget - envelopeDb[(size_t) k]);
        gainTarget[k] = gDb;

        const double mag = std::abs (spectrum[(size_t) k]);
        const double gLin = std::pow (10.0, gDb / 20.0);
        energyIn += mag * mag;
        energyOut += (mag * gLin) * (mag * gLin);
    }

    // Per-frame energy renormalisation: the warp must not inflate loudness.
    float energyCorrDb = 0.0f;
    if (energyIn > 1.0e-12 && energyOut > 1.0e-12)
    {
        const float corr = (float) std::sqrt (energyIn / energyOut);
        energyCorrDb = juce::jlimit (-3.0f, 3.0f, 20.0f * std::log10 (corr));
    }

    constexpr float gainSmoothAlpha = 0.45f;
    for (int k = 0; k < numBins; ++k)
    {
        const float target = gainTarget[k] + energyCorrDb;
        gainSmoothDb[(size_t) k] += gainSmoothAlpha * (target - gainSmoothDb[(size_t) k]);
        const float g = (float) std::pow (10.0, gainSmoothDb[(size_t) k] / 20.0);
        spectrum[(size_t) k] *= g;
        if (k > 0 && k < numBins - 1)
            spectrum[(size_t) (N - k)] *= g; // mirror bin, same real gain (phase untouched)
    }

    // --- Inverse FFT + WOLA -----------------------------------------------------
    fft->perform (spectrum.data(), fftData.data(), true);
    for (int i = 0; i < N; ++i)
        overlapBuffer[(size_t) i] += fftData[(size_t) i].real() * window[(size_t) i];

    constexpr float wolaNorm = 2.0f / 3.0f; // Hann x Hann, hop = N/4 -> sum of squares = 1.5
    for (int i = 0; i < hopSize; ++i)
        hopOut[(size_t) i] = overlapBuffer[(size_t) i] * wolaNorm;
    std::memmove (overlapBuffer.data(), overlapBuffer.data() + hopSize,
                  (size_t) (N - hopSize) * sizeof (float));
    std::fill (overlapBuffer.begin() + (N - hopSize), overlapBuffer.end(), 0.0f);

    // --- Snapshot for the editor --------------------------------------------------
    {
        // try_lock: the audio thread must never wait on the GUI. If the
        // editor is mid-copy, skip this hop's snapshot; the display just
        // keeps the previous frame.
        std::unique_lock<std::mutex> lock (snapshotMutex, std::try_to_lock);
        if (lock.owns_lock())
        {
            snapshot.effectiveStrength = devScale;
            snapshot.weightF0 = wF0;
            snapshot.weightAP = wAP;
            snapshot.weightF2 = wF2;
            snapshot.f0Hz = smoothedF0;
            snapshot.f2Hz = f2Valid ? f2Raw : 0.0f;
            for (int p = 0; p < Snapshot::numPoints; ++p)
            {
                const float freq = 100.0f * std::pow (100.0f, (float) p / (float) (Snapshot::numPoints - 1)); // 100 Hz .. 10 kHz
                const float binF = juce::jlimit (0.0f, (float) (numBins - 1), freq / binHz);
                const int b0 = (int) binF;
                const int b1 = juce::jmin (numBins - 1, b0 + 1);
                const float frac = binF - (float) b0;
                snapshot.inDb[(size_t) p]    = lerp (envelopeDb[(size_t) b0], envelopeDb[(size_t) b1], frac);
                snapshot.curveDb[(size_t) p] = lerp (gainSmoothDb[(size_t) b0], gainSmoothDb[(size_t) b1], frac);
                snapshot.outDb[(size_t) p]   = snapshot.inDb[(size_t) p] + snapshot.curveDb[(size_t) p];
            }
        }
    }
}

bool WarpEngine::grabSnapshot (Snapshot& dest)
{
    std::lock_guard<std::mutex> lock (snapshotMutex);
    dest = snapshot;
    return true;
}
