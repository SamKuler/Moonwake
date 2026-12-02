#pragma once

#include "LyricsService.h"

// Searches public recording metadata and returns lyrics for an unambiguous match.
juce::Result findMetadataLyrics (const TrackItem&, const LyricsService::HttpGet&,
                                 const LyricsService::Cancelled&, LyricsBundle&);
