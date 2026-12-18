#pragma once

#include "TrackMetadataReader.h"
#include <map>

namespace CueSheet
{
struct Track
{
    juce::File file;
    int number = 0;
    int startFrame = -1, endFrame = -1;
    juce::StringPairArray tags;

    [[nodiscard]] juce::Result apply (TrackItem& audio) const;
};

// Replace sheets in the ordered input with their source paths before the metadata batch.
// Entries resolved directly from a playlist library keep their original bindings.
using Rows = std::map<int, Track>;
[[nodiscard]] Rows expand (juce::Array<juce::File>& files, std::map<int, size_t>& libraryRows,
                           juce::StringArray& errors, const std::function<bool()>& cancelled = {});

// Refresh file properties and artwork while retaining an imported track's bounds and tags.
void restore (TrackMetadataResult& wholeFile, const TrackItem& saved);
}
