#pragma once

#include "AudioVisualiser.h"
#include <span>

enum class VisualiserScale { linear, logarithmic, mel };

double visualiserFrequency (double position, double maximum, VisualiserScale);
double visualiserPosition (double frequency, double maximum, VisualiserScale);

// Linear/log bands retain the strongest FFT bin. Mel bands sum linear power
// with triangular weights and correct for the Hann window's noise bandwidth.
class VisualiserFilterBank
{
public:
    void prepare (double rate, double maximumHz, VisualiserScale, int bandCount);
    void project (std::span<const float>, std::span<float>) const;
    void project (const VisualiserHistoryRow&, std::span<float>) const;
private:
    struct Band { int first, last; float fraction; size_t weights; };
    template<class Read> void projectBins (Read, std::span<float>) const;
    std::vector<Band> bands;
    std::vector<float> weights;
    bool mel = false;
};
