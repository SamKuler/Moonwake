#include "VisualiserFrequencyScale.h"

namespace
{
double melCoordinate (double hz) { return 2595.0 * std::log10 (1.0 + hz / 700.0); }
constexpr int fftSize = AudioVisualiserSnapshot::fftSize;

// Integrate the two linear sides of a Mel triangle over a bin's frequency interval.
double melBinWeight (double low, double centre, double high, int bin)
{
    const auto area = [bin] (double a, double b, bool rising)
    {
        const auto left = std::max (a, bin - 0.5);
        const auto right = std::min (b, bin + 0.5);
        if (right <= left) return 0.0;
        const auto mid = (left + right) * 0.5;
        return (right - left) * (rising ? mid - a : b - mid) / (b - a);
    };
    return area (low, centre, true) + area (centre, high, false);
}

float historyBinPower (const std::shared_ptr<const VisualiserHistoryRow::Spectrum>& bins, int index)
{
    static const auto power = []
    {
        std::array<float, 256> result {};
        for (size_t i = 1; i < result.size(); ++i)
            result[i] = std::pow (10.0f, (VisualiserHistoryRow::floorDb * (1.f - static_cast<float> (i - 1) / 254.f)) / 10.0f);
        return result;
    }();
    return bins ? power[(*bins)[static_cast<size_t> (index)]] : 0.f;
}
}

double visualiserMaximumFrequency (double sampleRate, double requestedMaximum)
{
    const double nyquist = sampleRate > 0 ? sampleRate / 2 : 20000.0;
    return juce::exactlyEqual (requestedMaximum, 0.0) ? nyquist : std::min (requestedMaximum, nyquist);
}

double visualiserFrequency (double position, double maximum, VisualiserScale scale)
{
    position = std::clamp (position, 0.0, 1.0);
    if (scale == VisualiserScale::mel) return 700.0 * std::expm1 (position * std::log1p (maximum / 700.0));
    if (scale == VisualiserScale::logarithmic && maximum > 20) return 20.0 * std::pow (maximum / 20.0, position);
    return maximum * position;
}

double visualiserPosition (double hz, double maximum, VisualiserScale scale)
{
    if (maximum <= 0) return 0;
    hz = std::clamp (hz, 0.0, maximum);
    if (scale == VisualiserScale::mel) return melCoordinate (hz) / melCoordinate (maximum);
    if (scale == VisualiserScale::logarithmic && maximum > 20) return std::log (std::max (20.0, hz) / 20.0) / std::log (maximum / 20.0);
    return hz / maximum;
}

void VisualiserFilterBank::prepare (double rate, double maximum, VisualiserScale scale, int count)
{
    bands.clear();
    weights.clear();
    mel = scale == VisualiserScale::mel;
    if (rate <= 0 || count <= 0) return;
    maximum = visualiserMaximumFrequency (rate, maximum);
    const auto binAt = [=] (double position) { return visualiserFrequency (position, maximum, scale) * fftSize / rate; };
    const VisualiserBandAxis axis { scale, count };
    const double halfSupport = axis.spacing() * (mel ? 1.0 : 0.5);
    const auto firstBin = std::ceil (binAt (0.0));
    const auto finalBin = std::floor (maximum * fftSize / rate);
    if (firstBin > finalBin) return;
    // A triangle narrower than a bin can fall entirely between bin centres.
    // Use the same integration rule across the bank so adjacent weights add up.
    const bool integrate = mel && binAt (axis.spacing()) < 1.0;
    const double radius = integrate ? 0.5 : 0.0;
    for (int i = 0; i < count; ++i)
    {
        const double position = axis.centre (i);
        const double low = binAt (position - halfSupport), high = binAt (position + halfSupport);
        const double centre = binAt (position);
        const int first = static_cast<int> (std::ceil (low - radius));
        const int last = i == count - 1 ? static_cast<int> (finalBin) + 1
                                        : std::min (static_cast<int> (finalBin) + 1, static_cast<int> (std::ceil (high + radius)));
        bands.push_back ({ first, last, static_cast<float> (std::clamp (centre, firstBin, finalBin)), weights.size() });
        if (mel)
            for (int k = first; k < last; ++k)
            {
                const auto weight = integrate ? melBinWeight (low, centre, high, k)
                    : std::max (0.0, std::min ((k - low) / (centre - low), (high - k) / (high - centre)));
                weights.push_back (static_cast<float> (weight * ((fftSize - 1.0) / (1.5 * fftSize))));
            }
    }
}

template<class Read> void VisualiserFilterBank::projectBins (Read read, std::span<float> output) const
{
    std::fill (output.begin(), output.end(), 0.0f);
    for (size_t i = 0; i < std::min (bands.size(), output.size()); ++i)
    {
        const auto& band = bands[i];
        float power = 0;
        for (int k = band.first; k < band.last; ++k)
            if (mel) power += read (k) * weights[band.weights + static_cast<size_t> (k - band.first)];
            else power = std::max (power, read (k));
        if (! mel && band.last == band.first)
        {
            const int k = static_cast<int> (band.fraction);
            power = std::lerp (read (k), read (std::min (k + 1, fftSize / 2)), band.fraction - static_cast<float> (k));
        }
        output[i] = power;
    }
}

void VisualiserFilterBank::project (std::span<const float> bins, std::span<float> output) const
{
    jassert (bins.size() == fftSize / 2 + 1);
    projectBins ([&] (int k) { return bins[static_cast<size_t> (k)]; }, output);
}

void VisualiserFilterBank::project (const VisualiserHistoryRow& row, std::span<float> output, bool secondary) const
{
    const auto& bins = secondary ? row.spectrumSecondary : row.spectrum;
    projectBins ([&] (int k) { return historyBinPower (bins, k); }, output);
}

void VisualiserFilterBank::projectCombined (std::span<const float> first, std::span<const float> second,
                                           std::span<float> output, VisualiserChannelMode mode) const
{
    if (mode != VisualiserChannelMode::leftRight && mode != VisualiserChannelMode::midSide)
    {
        project (first, output);
        return;
    }
    // Half-sum/half-difference MS power sums to the physical pair's average LR power.
    const float gain = mode == VisualiserChannelMode::leftRight ? 0.5f : 1.f;
    projectBins ([&] (int k) { return gain * (first[static_cast<size_t> (k)] + second[static_cast<size_t> (k)]); }, output);
}

void VisualiserFilterBank::projectCombined (const VisualiserHistoryRow& row, std::span<float> output,
                                           VisualiserChannelMode mode) const
{
    if (mode != VisualiserChannelMode::leftRight && mode != VisualiserChannelMode::midSide)
    {
        project (row, output);
        return;
    }
    const float gain = mode == VisualiserChannelMode::leftRight ? 0.5f : 1.f;
    projectBins ([&] (int k) { return gain * (historyBinPower (row.spectrum, k) + historyBinPower (row.spectrumSecondary, k)); }, output);
}
