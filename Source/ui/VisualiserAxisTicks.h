#pragma once

#include "audio/VisualiserFrequencyScale.h"

struct VisualiserAxisTick
{
    double value, position;
    float labelStart, labelSize;
};

inline constexpr int visualiserMaximumLinearIntervals = 4;

inline juce::String visualiserFrequencyText (double hz)
{
    const auto wholeHz = juce::roundToInt (hz);
    if (wholeHz < 1000) return juce::String (wholeHz) + " Hz";
    const auto khz = wholeHz / 1000.0;
    return juce::String (khz, std::abs (khz - std::round (khz)) < 0.0001 ? 0 : 2) + " kHz";
}

inline juce::String visualiserNumberText (double value)
{
    return juce::String (std::abs (value) < 0.0000005 ? 0.0 : value, 6).trimCharactersAtEnd ("0").trimCharactersAtEnd (".");
}

// Layout uses the resolved skin font, with endpoints taking precedence over interior labels.
template <class Position, class Format, class Measure>
std::vector<VisualiserAxisTick> visualiserPlaceTicks (const std::vector<double>& values, float length, float gap,
                                                     bool vertical, Position positionFor, Format format, Measure measure)
{
    std::vector<VisualiserAxisTick> ticks;
    for (size_t i = 0; i < values.size(); ++i)
    {
        const auto value = values[i];
        const auto position = positionFor (value);
        const float size = measure (format (value));
        const float centre = static_cast<float> (vertical ? 1.0 - position : position) * length;
        const float start = vertical ? centre - size * 0.5f : std::clamp (centre - size * 0.5f, 0.f, std::max (0.f, length - size));
        const bool overlaps = std::any_of (ticks.begin(), ticks.end(), [&] (const auto& tick)
            { return start < tick.labelStart + tick.labelSize + gap && start + size + gap > tick.labelStart; });
        if (i < 2 || ! overlaps) ticks.push_back ({ value, position, start, size });
    }
    std::sort (ticks.begin(), ticks.end(), [] (const auto& a, const auto& b) { return a.position < b.position; });
    return ticks;
}

inline std::vector<double> visualiserLinearTickValues (double minimum, double maximum, double count)
{
    std::vector<double> values { minimum, maximum };
    const double rawStep = (maximum - minimum) / std::max (1.0, count);
    const double decade = std::pow (10.0, std::floor (std::log10 (rawStep)));
    const double fraction = rawStep / decade;
    const double step = decade * (fraction <= 1 ? 1 : fraction <= 2 ? 2 : fraction <= 3 ? 3 : fraction <= 5 ? 5 : 10);
    for (double value = std::ceil (minimum / step) * step; value < maximum; value += step)
        if (value > minimum) values.push_back (value);
    return values;
}

inline std::vector<double> visualiserLinearTickCandidates (double minimum, double maximum)
{
    std::vector<double> values;
    for (int intervals = 1; intervals <= visualiserMaximumLinearIntervals; ++intervals)
    {
        const auto ticks = visualiserLinearTickValues (minimum, maximum, intervals);
        values.insert (values.end(), ticks.begin(), ticks.end());
    }
    return values;
}

template <class Format, class Measure>
std::vector<VisualiserAxisTick> visualiserLinearTicks (double minimum, double maximum, float length, float gap,
                                                      bool vertical, Format format, Measure measure)
{
    const float labelSize = std::max ({ measure (format (minimum)), measure (format (maximum)), measure (format ((minimum + maximum) * 0.5)) });
    // Major labels are landmarks, not a packing problem. Keep a small, stable
    // budget as plots grow, and leave breathing room between adjacent labels.
    const auto intervals = std::min (static_cast<double> (visualiserMaximumLinearIntervals),
                                     std::floor (static_cast<double> (length / (2 * labelSize + gap))));
    const auto values = visualiserLinearTickValues (minimum, maximum, intervals);
    return visualiserPlaceTicks (values, length, gap, vertical,
        [=] (double value) { return (value - minimum) / (maximum - minimum); }, format, measure);
}

inline std::vector<double> visualiserFrequencyTickValues (double maximum, VisualiserScale scale)
{
    if (scale == VisualiserScale::linear)
        return visualiserLinearTickCandidates (0, maximum);
    const double minimum = visualiserFrequency (0, maximum, scale);
    std::vector<double> values { minimum, maximum };
    // Use conventional major frequencies; retain whitespace between landmarks.
    for (const double multiple : { 1.0, 2.0, 5.0 })
        for (double decade = 10; decade < maximum; decade *= 10)
        {
            const double hz = multiple * decade;
            if (hz > minimum && hz < maximum) values.push_back (hz);
        }
    return values;
}

template <class Measure>
std::vector<VisualiserAxisTick> visualiserFrequencyTicks (double maximum, VisualiserScale scale,
                                                         float length, float gap, bool vertical, Measure measure)
{
    if (scale == VisualiserScale::linear)
        return visualiserLinearTicks (0, maximum, length, gap, vertical, visualiserFrequencyText, measure);
    const auto values = visualiserFrequencyTickValues (maximum, scale);
    return visualiserPlaceTicks (values, length, gap, vertical,
        [=] (double value) { return visualiserPosition (value, maximum, scale); }, visualiserFrequencyText, measure);
}
