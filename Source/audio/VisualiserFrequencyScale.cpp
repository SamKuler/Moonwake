#include "VisualiserFrequencyScale.h"

namespace
{
double melCoordinate (double hz) { return 2595.0 * std::log10 (1.0 + hz / 700.0); }
constexpr int fftSize = AudioVisualiserSnapshot::fftSize;

// Integrate the two linear sides of a Mel triangle over a bin's frequency interval.
double melBinWeight (double low, double centre, double high, double cellLow, double cellHigh)
{
    const auto area = [cellLow, cellHigh] (double a, double b, bool rising)
    {
        const auto left = std::max (a, cellLow);
        const auto right = std::min (b, cellHigh);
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

void VisualiserFilterBank::prepare (double rate, double maximum, VisualiserScale scale, int count, BandMeasure measure)
{
    normal.bands.clear();
    bass.bands.clear();
    weights.clear();
    if (rate <= 0 || count <= 0) return;
    const bool mel = scale == VisualiserScale::mel;
    if (measure == BandMeasure::scaleDefault) measure = mel ? BandMeasure::energy : BandMeasure::peak;
    peak = measure == BandMeasure::peak;
    const bool triangles = mel && ! peak;
    maximum = visualiserMaximumFrequency (rate, maximum);
    const VisualiserBandAxis axis { scale, count };
    const double halfSupport = axis.spacing() * (triangles ? 1.0 : 0.5);
    const auto prepareBands = [&] (Projection& projection, int size, double crossover)
    {
        const auto binAt = [=] (double position) { return visualiserFrequency (position, maximum, scale) * size / rate; };
        projection.low = static_cast<int> (std::ceil (binAt (0.0)));
        projection.high = static_cast<int> (std::floor (maximum * size / rate));
        if (crossover > 0) projection.high = std::min (projection.high, AudioVisualiserSnapshot::bassBins - 1);
        if (projection.low > projection.high) return;
        const bool integrate = ! peak && (! triangles || binAt (axis.spacing()) < 1.0);
        for (int i = 0; i < count; ++i)
        {
            const double position = axis.centre (i);
            const double hz = visualiserFrequency (position, maximum, scale);
            if (crossover > 0 && hz >= crossover) break;
            const double low = binAt (i == 0 ? 0.0 : position - halfSupport);
            const double high = binAt (i == count - 1 ? 1.0 : position + halfSupport);
            const double centre = hz * size / rate;
            int first = static_cast<int> (std::ceil (low));
            int last = i == count - 1 ? projection.high + 1 : std::min (projection.high + 1, static_cast<int> (std::ceil (high)));
            if (integrate)
            {
                // The first and last in-range bins also cover the fractions up to the axis limits.
                first = std::clamp (static_cast<int> (std::ceil (low - 0.5)), projection.low, projection.high);
                last = std::clamp (static_cast<int> (std::ceil (high + 0.5)), projection.low + 1, projection.high + 1);
            }
            const auto bin = std::clamp (centre, double (projection.low), double (projection.high));
            // Crossfade powers over the upper half of the bass range.
            const auto mix = crossover > 0 ? static_cast<float> (std::min (1., 2. * (1. - hz / crossover))) : 1.f;
            projection.bands.push_back ({ first, last, static_cast<float> (bin), weights.size(), mix });
            if (peak) continue;
            double total = 0;
            for (int k = first; k < last; ++k)
            {
                double weight;
                if (integrate)
                {
                    const auto left = k == projection.low ? low : std::max (low, k - 0.5);
                    const auto right = k == projection.high ? high : std::min (high, k + 0.5);
                    weight = triangles ? melBinWeight (low, centre, high, left, right) : right - left;
                }
                else
                    weight = std::max (0.0, std::min ((k - low) / (centre - low), (high - k) / (high - centre)));
                total += weight;
                weights.push_back (static_cast<float> (weight));
            }
            // Energy compensates for the Hann window's equivalent noise bandwidth.
            const auto gain = measure == BandMeasure::rms ? 1.0 / total : (size - 1.0) / (1.5 * size);
            for (auto index = projection.bands.back().weights; index < weights.size(); ++index)
                weights[index] *= static_cast<float> (gain);
        }
    };
    prepareBands (normal, fftSize, 0);
    if (count == AudioVisualiserSnapshot::curveBands && (scale == VisualiserScale::logarithmic || mel))
    {
        constexpr int size = AudioVisualiserSnapshot::bassFftSize;
        prepareBands (bass, size, std::min (300., (AudioVisualiserSnapshot::bassBins - 1) * rate / size * .8));
    }
}

template<class Read> void VisualiserFilterBank::projectBins (Read read, std::span<float> output, bool useBass) const
{
    const auto& projection = useBass ? bass : normal;
    if (! useBass) std::fill (output.begin(), output.end(), 0.0f);
    for (size_t i = 0; i < std::min (projection.bands.size(), output.size()); ++i)
    {
        const auto& band = projection.bands[i];
        float power = 0;
        for (int k = band.first; k < band.last; ++k)
            if (peak) power = std::max (power, read (k));
            else power += read (k) * weights[band.weights + static_cast<size_t> (k - band.first)];
        if (peak && band.last == band.first)
        {
            // Shape-preserving Hermite interpolation of magnitude between measured peaks.
            const int k = static_cast<int> (band.fraction);
            const auto t = band.fraction - static_cast<float> (k);
            const auto amplitude = [&] (int bin) { return std::sqrt (read (std::clamp (bin, projection.low, projection.high))); };
            const float a = amplitude (k), b = amplitude (k + 1);
            const auto slope = [] (float u, float v)
            {
                return u * v > 0 ? 2.f * u / (u + v) * v : 0.f;
            };
            const float start = slope (a - amplitude (k - 1), b - a);
            const float end = slope (b - a, amplitude (k + 2) - b);
            const float value = a + t * t * (3 - 2 * t) * (b - a) + t * (1 - t) * ((1 - t) * start - t * end);
            power = value * value;
        }
        output[i] = useBass ? std::lerp (output[i], power, band.mix) : power;
    }
}

void VisualiserFilterBank::project (std::span<const float> bins, std::span<float> output, std::span<const float> lowBins) const
{
    jassert (bins.size() == fftSize / 2 + 1);
    projectBins ([&] (int k) { return bins[static_cast<size_t> (k)]; }, output);
    if (lowBins.size() == AudioVisualiserSnapshot::bassBins)
        projectBins ([&] (int k) { return lowBins[static_cast<size_t> (k)]; }, output, true);
}

void VisualiserFilterBank::project (const VisualiserHistoryRow& row, std::span<float> output, bool secondary) const
{
    const auto& bins = secondary ? row.spectrumSecondary : row.spectrum;
    projectBins ([&] (int k) { return historyBinPower (bins, k); }, output);
}

void VisualiserFilterBank::projectCombined (std::span<const float> first, std::span<const float> second,
                                           std::span<float> output, VisualiserChannelMode mode,
                                           std::span<const float> bassFirst, std::span<const float> bassSecond) const
{
    if (mode != VisualiserChannelMode::leftRight && mode != VisualiserChannelMode::midSide)
    {
        project (first, output, bassFirst);
        return;
    }
    // Half-sum/half-difference MS power sums to the physical pair's average LR power.
    const float gain = mode == VisualiserChannelMode::leftRight ? 0.5f : 1.f;
    const auto combine = [gain] (float a, float b) { return gain * (a + b); };
    projectBins ([&] (int k) { return combine (first[static_cast<size_t> (k)], second[static_cast<size_t> (k)]); }, output);
    if (bassFirst.size() == AudioVisualiserSnapshot::bassBins && bassSecond.size() == AudioVisualiserSnapshot::bassBins)
        projectBins ([&] (int k) { return combine (bassFirst[static_cast<size_t> (k)], bassSecond[static_cast<size_t> (k)]); },
                     output, true);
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
