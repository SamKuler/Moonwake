#pragma once

#include "audio/AudioVisualiser.h"
#include <span>

struct VisualiserEnvelope
{
    double beginning;
    std::span<const VisualiserHistoryRow> rows;

    static VisualiserEnvelope visible (const AudioVisualiserSnapshot& data, int seconds)
    {
        if (data.history.empty()) return {};
        // Row timestamps are integer sample positions / rate. Subtract the window in samples
        // before division so an interval ending exactly at the left edge has zero visible width.
        const double lastSample = std::round (data.history.back().seconds * data.sampleRate);
        const double start = (lastSample - seconds * data.sampleRate) / data.sampleRate;
        const auto first = std::upper_bound (data.history.begin(), data.history.end(), start,
            [] (double t, const VisualiserHistoryRow& row) { return t < row.seconds; });
        return { start, { first, data.history.end() } };
    }

    float peak() const
    {
        float max = 0.0f;
        for (const auto& row : rows)
            for (size_t c = 0; c < row.maximum.size(); ++c)
                max = std::max ({ max, std::abs (row.minimum[c]), std::abs (row.maximum[c]) });
        return max;
    }
};
