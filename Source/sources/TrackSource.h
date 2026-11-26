#pragma once

#include <juce_core/juce_core.h>

struct TrackSource
{
    enum class Kind { local, webdav, catalog };

    Kind kind = Kind::local;
    juce::String connectionId;
    juce::String provider;
    juce::String itemId;
    juce::String path;
    juce::String etag;
    juce::int64 sizeBytes = 0;
    juce::int64 modifiedAtMs = 0;

    [[nodiscard]] static bool isValidIdentifier (const juce::String&);

    [[nodiscard]] bool isRemote() const noexcept { return kind != Kind::local; }
    [[nodiscard]] juce::String identity() const;
};
