#pragma once

#include "LyricsDocument.h"
#include "library/OnlineMusicCatalog.h"

// Uses the selected searchable catalogues and their selected lyric sources.
juce::String externalLyricsCacheIdentity (const MusicSourceConfiguration&);
juce::Result findExternalSourceLyrics (const MusicSourceConfiguration&, const OnlineMusicCatalog&,
                                      const TrackItem&, const std::atomic_bool&, LyricsBundle&);
