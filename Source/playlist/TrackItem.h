#pragma once

#include <juce_core/juce_core.h>
#include "audio/AudioTrackRange.h"
#include "audio/LoudnessNormalization.h"
#include "sources/TrackSource.h"
#include "playlist/TrackFileIdentity.h"

struct TrackItem
{
    TrackItem() = default;

    TrackItem (juce::File fileToUse, juce::String titleToUse, double durationSecondsToUse)
        : file (std::move (fileToUse)),
          title (std::move (titleToUse)),
          durationSeconds (durationSecondsToUse)
    {
    }

    juce::File file;
    TrackSource source;
    juce::String artworkUrl, externalUrl;
    juce::String id { juce::Uuid().toString() };
    juce::String libraryId;
    // Queue occurrences keep their source even when the user browses another collection.
    juce::String sourcePlaylistId;
    bool inLibrary = true;
    int metadataOverrides = 0;
    juce::String title;
    juce::String artist;
    juce::StringArray artists;
    juce::String album;
    juce::String albumArtist;
    juce::String genre;
    int year = 0;
    int trackNumber = 0;
    int discNumber = 0;
    double durationSeconds = 0.0;
    std::optional<AudioTrackRange> cueRange;
    double sampleRate = 0.0;
    int channelCount = 0;
    int bitDepth = 0;
    int bitrateKbps = 0;
    juce::String formatName;
    bool inspectedPresentation = false;
    bool hasVideo = false;
    juce::String artworkCacheKey;
    // A completed lookup found no embedded or sidecar artwork.
    bool artworkAbsent = false;
    // Unix epoch milliseconds; zero means the import time is unknown.
    juce::int64 addedAtMs = 0;
    juce::int64 fileSizeBytes = 0;
    juce::int64 fileModifiedAtMs = 0;
    juce::String fileIdentity;
    TrackLoudness loudness;
    bool available = true;
    juce::String reservedEffectChainState;

    [[nodiscard]] TrackFileStamp fileStamp() const { return { fileIdentity, fileSizeBytes, fileModifiedAtMs }; }

    [[nodiscard]] juce::StringArray artistNames() const
    {
        juce::StringArray names;
        for (const auto& name : artists)
            if (const auto trimmed = name.trim(); trimmed.isNotEmpty())
                names.addIfNotAlreadyThere (trimmed);
        if (names.isEmpty() && artist.trim().isNotEmpty())
            names.add (artist.trim());
        return names;
    }
};
