#pragma once

#include "audio/AudioVisualiser.h"
#include <span>

struct VisualiserEnvelope
{
    double beginning;
    std::span<const VisualiserHistoryRow> rows;
    const VisualiserHistoryRow* trimmedFirst = nullptr;

    const VisualiserHistoryRow& operator[] (size_t i) const
    {
        return i == 0 && trimmedFirst ? *trimmedFirst : rows[i];
    }

    static VisualiserEnvelope visible (const AudioVisualiserSnapshot& data, int seconds)
    {
        return visible (data.history, data.sampleRate, seconds);
    }

    static VisualiserEnvelope visible (std::span<const VisualiserHistoryRow> rows, double sampleRate, int seconds)
    {
        if (rows.empty()) return {};
        // Row timestamps are integer sample positions / rate. Subtract the window in samples
        // before division so an interval ending exactly at the left edge has zero visible width.
        const double lastSample = std::round (rows.back().seconds * sampleRate);
        const double start = (lastSample - seconds * sampleRate) / sampleRate;
        const auto first = std::upper_bound (rows.begin(), rows.end(), start,
            [] (double t, const VisualiserHistoryRow& row) { return t < row.seconds; });
        return { start, { first, rows.end() } };
    }

    float peak (bool rms = false) const
    {
        float max = 0.0f;
        for (size_t i = 0; i < rows.size(); ++i)
        {
            const auto& row = (*this)[i];
            for (size_t c = 0; c < row.maximum.size(); ++c)
                max = rms ? std::max (max, row.rms[c]) : std::max ({ max, std::abs (row.minimum[c]), std::abs (row.maximum[c]) });
        }
        return max;
    }
};
