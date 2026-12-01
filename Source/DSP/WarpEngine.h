#pragma once

#include <juce_dsp/juce_dsp.h>
#include <array>
#include <complex>
#include <mutex>
#include <vector>

//==============================================================================
/**
    WarpEngine — spectral-envelope formant warper (one channel).

    Signal flow (per hop):
      time frame -> autocorrelation (F0 + periodicity)
                 -> FFT -> log spectrum -> cepstral lifter -> smooth envelope
                 -> LPC formant tracking (F2, Levinson-Durbin + pole picking)
                 -> protection weights (F0 / AP / F2) x user Strength
                 -> per-bin gain = warped envelope / original envelope
                 -> per-frame energy renormalisation (no local loudness swell)
                 -> gain smoothing -> apply to complex spectrum (phase untouched)
                 -> IFFT -> WOLA overlap-add

    The warp bends the *envelope*, never the raw spectrum directly, and the
    applied gain is the ratio of two envelopes, so the operation behaves like
    a slowly-varying filter rather than a resynthesis.

    Latency = FFT size (1024 samples @ 48 kHz ~= 21.3 ms; see DESIGN.md).
*/
class WarpEngine
{
public:
    struct Snapshot
    {
        static constexpr int numPoints = 128;
        std::array<float, numPoints> inDb {};     // input envelope, dB (unnormalised)
        std::array<float, numPoints> outDb {};    // envelope after applied gain
        std::array<float, numPoints> curveDb {};  // applied gain curve, dB
        float effectiveStrength = 0.0f;           // 0..1, after protections
        float weightF0 = 1.0f;                    // protection weights (Protection depth applied, smoothed)
        float weightAP = 1.0f;
        float weightF2 = 1.0f;
        float f0Hz = 0.0f;
        float f2Hz = 0.0f;
    };

    WarpEngine() = default;

    void prepare (double sampleRate, int fftSizeToUse = 1024, int hopSizeToUse = 256);
    void reset();

    /** User strength, 0..1. 0.5 == the offline "half strength" pivot warp. */
    void setStrength (float s01)   { strengthTarget = juce::jlimit (0.0f, 1.0f, s01); }
    /** Protection depth, 0..1. 1 = protections fully active, 0 = bypassed. */
    void setProtection (float p01) { protectionDepth = juce::jlimit (0.0f, 1.0f, p01); }

    float processSample (float x);
    int getLatencySamples() const { return fftSize; }

    bool grabSnapshot (Snapshot& dest);

private:
    void processFrame();
    void estimatePitchAndAperiodicity (float& f0HzOut, float& apOut, bool& voicedOut);
    /** LPC-based F2 tracker: updates internal track state, returns the
        smoothed F2 in Hz, or -1 when no reliable estimate is available. */
    float trackF2 (bool voiced);
    bool computeLpcPoles();   // fills lpcPoles/lpcNumPoles from analysisBuffer
    float pivotScale (float freqHz) const;
    float fadeOut (float freqHz) const;
    static float weightF0 (float f0Hz, bool voiced);
    static float weightAP (float ap);
    static float weightF2 (float f2Hz, bool valid);

    struct Smoother
    {
        float value = 1.0f;
        float coeff = 0.2f;
        void setTimeConstant (float seconds, float hopSeconds)
        {
            coeff = 1.0f - std::exp (-hopSeconds / juce::jmax (0.001f, seconds));
        }
        float process (float target) { value += coeff * (target - value); return value; }
        void resetTo (float v) { value = v; }
    };

    double sampleRate = 48000.0;
    int fftSize = 1024;
    int hopSize = 256;
    int fftOrder = 10;
    int numBins = 513;
    int lifterCutoff = 102;         // cepstral lifter length (quefrency samples, set in prepare())

    std::unique_ptr<juce::dsp::FFT> fft;
    std::vector<float> window;      // Hann
    std::vector<float> lifterWindow;   // Hamming taper over the lifter support (set in prepare())

    std::vector<float> analysisBuffer;   // last fftSize input samples
    std::vector<float> hopIn;            // hopSize collector
    int hopInCount = 0;
    std::vector<float> overlapBuffer;    // fftSize OLA accumulator
    std::vector<float> hopOut;           // hopSize ready output
    int hopOutRead = 0;

    std::vector<float> corrCurve;                  // pitch estimation scratch (per-lag correlation)
    std::vector<std::complex<float>> fftData;      // fftSize, scratch (time / cepstrum)
    std::vector<std::complex<float>> spectrum;     // fftSize, preserved spectrum
    std::vector<std::complex<float>> cepData;      // fftSize, cepstrum workspace
    std::vector<float> logSpectrum;                // fftSize, symmetric log spectrum
    std::vector<float> envelopeDb;                 // numBins
    std::vector<float> gainSmoothDb;               // numBins

    float strengthTarget = 0.5f;
    float protectionDepth = 1.0f;

    Smoother f0WeightSm, apWeightSm, f2WeightSm, devScaleSm;
    float smoothedF0 = 0.0f;
    int f0HoldHopsLeft = 0;   // hops the last voiced F0 is still held across a dropout
    int f0HoldHopsMax = 8;    // set in prepare(): ~40 ms worth of hops

    // --- LPC formant tracker (F2) -------------------------------------------
    // Fixed-size scratch only: nothing is allocated on the audio thread.
    static constexpr int kMaxLpcOrder = 18;
    int lpcOrder = 14;                                   // set in prepare()
    std::vector<float> lpcFrame;                         // windowed, pre-emphasised copy (prepare-time alloc)
    std::array<double, kMaxLpcOrder + 1> lpcCoeffs {};   // a[0]=1, a[1..p]
    std::array<std::complex<double>, kMaxLpcOrder> lpcPoles {};
    int lpcNumPoles = 0;
    float trackedF2 = 0.0f;      // smoothed F2 track, 0 = no track
    int f2HoldFrames = 0;        // hops since the last accepted candidate
    int f2HoldHopsMax = 12;      // set in prepare(): ~64 ms worth of hops

    Snapshot snapshot;
    std::mutex snapshotMutex;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (WarpEngine)
};
