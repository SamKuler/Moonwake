#pragma once

#include "app/SystemNowPlayingService.h"
#include "audio/LiveAudioInput.h"
#include "playlist/TrackItem.h"

struct PlayerViewState;

struct NowPlayingTechnicalPresentation
{
    juce::String text;
    juce::String tooltip;
};

/** Builds the source-audio technical summary and explanatory tooltip for a track. */
NowPlayingTechnicalPresentation buildTrackTechnicalPresentation (const TrackItem& track, const PlayerViewState* playback = nullptr);

/** Builds the technical summary and tooltip for live input or system-audio capture. */
NowPlayingTechnicalPresentation buildLiveInputTechnicalPresentation (const LiveInputStatus& input,
                                                                     const SystemNowPlayingSnapshot* systemMedia);

/** Returns empty format label text and tooltip when no source is active. */
NowPlayingTechnicalPresentation buildEmptyFormatPresentation();

juce::String playbackSpeedText (double ratio, int decimals = 4);

/** Combines an optional primary line and secondary technical tooltip without extra newlines. */
juce::String combineNowPlayingTooltip (const juce::String& primary, const juce::String& secondary);
