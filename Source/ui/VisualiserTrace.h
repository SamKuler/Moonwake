#pragma once

#include "audio/AudioVisualiser.h"
#include <algorithm>
#include <cstddef>

namespace VisualiserTrace
{
// A continuous suffix supersedes the reduced history wherever both exist.
template<class Emit>
void timeTrail (std::span<const AudioVisualiserSnapshot::StereoSample> raw,
                std::span<const AudioVisualiserSnapshot::TrailSample> trail,
                uint64_t end, uint64_t span, Emit emit)
{
    const auto rawStart = end - raw.size();
    const auto start = end - std::min (span, end);
    if (start < rawStart)
        for (const auto& point : trail)
        {
            if (point.position >= rawStart) break;
            if (point.position >= start) emit (point.position, point.value);
        }
    for (auto i = std::max (start, rawStart); i < end; ++i)
        emit (i, raw[static_cast<size_t> (i - rawStart)]);
}

// Preserve each screen column's extrema at their original coordinates and in sample order.
// This bounds path complexity while retaining narrow peaks and single-sample transients.
template<class Read, class Emit>
void forEachExtremum (size_t count, size_t columns, Read read, Emit emit)
{
    if (count == 0) return;
    emit (0);
    const auto step = std::max<size_t> (1, (count + columns - 1) / columns);
    for (size_t i = 1; i < count; i += step)
    {
        const auto end = std::min (count, i + step);
        size_t lo = i, hi = i;
        for (size_t j = i + 1; j < end; ++j)
        {
            if (read (j) < read (lo)) lo = j;
            if (read (j) > read (hi)) hi = j;
        }
        emit (std::min (lo, hi));
        if (hi != lo) emit (std::max (lo, hi));
    }
    if (count > 1) emit (count - 1);
}
}
