#pragma once

#include "TranslationManager.h"

namespace I18n
{
inline juce::String libraryTrackCount (juce::int64 count)
{
    return format (count == 1 ? "library.trackSuffix" : "library.tracksSuffix", {{ "count", juce::String (count) }});
}

inline juce::String libraryAlbumCount (juce::int64 count)
{
    return format (count == 1 ? "library.albumSuffix" : "library.albumsSuffix", {{ "count", juce::String (count) }});
}

inline juce::String libraryArtistCount (juce::int64 count)
{
    return format (count == 1 ? "library.artistSuffix" : "library.artistsSuffix", {{ "count", juce::String (count) }});
}
}
