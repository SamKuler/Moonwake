#pragma once

#include "AudioVisualiser.h"
#include <span>

enum class VisualiserScale { linear, logarithmic, mel };

// A zero limit follows the Nyquist frequency of the analysed frame.
double visualiserMaximumFrequency (double sampleRate, double requestedMaximum);
double visualiserFrequency (double position, double maximum, VisualiserScale);
double visualiserPosition (double frequency, double maximum, VisualiserScale);

// Band centres and spacing on the normalised display axis, before conversion to Hz.
struct VisualiserBandAxis
{
    VisualiserScale scale;
    int count;
    double spacing() const { return 1.0 / (count + (scale == VisualiserScale::mel ? 1 : 0)); }
    double centre (int i) const { return (i + (scale == VisualiserScale::mel ? 1.0 : 0.5)) * spacing(); }
};

// Linear/log bands retain the strongest FFT bin. Mel bands sum linear power
// with triangular weights and correct for the Hann window's noise bandwidth.
class VisualiserFilterBank
{
public:
    void prepare (double rate, double maximumHz, VisualiserScale, int bandCount);
    void project (std::span<const float>, std::span<float>) const;
    void project (const VisualiserHistoryRow&, std::span<float>, bool secondary = false) const;
    void projectCombined (std::span<const float> first, std::span<const float> second,
                          std::span<float> output, VisualiserChannelMode) const;
    void projectCombined (const VisualiserHistoryRow&, std::span<float>, VisualiserChannelMode) const;
private:
    struct Band { int first, last; float fraction; size_t weights; };
    template<class Read> void projectBins (Read, std::span<float>) const;
    std::vector<Band> bands;
    std::vector<float> weights;
    bool mel = false;
};
