#pragma once
#include <juce_core/juce_core.h>
#include <map>
#include <optional>

struct VideoAssociation
{
    juce::File file;
    double offsetSeconds = 0.0; // Video time minus original-song time.
    bool embedded = false; // Derived from the playing file, never persisted.
};

class VideoAssociations
{
public:
    explicit VideoAssociations (juce::File location) : file (std::move (location)) {}
    juce::Result load();
    std::optional<VideoAssociation> find (const juce::String& key) const;
    std::optional<VideoAssociation> resolve (const juce::String& key, const juce::File& movie) const;
    juce::Result set (const juce::String& key, const juce::File& video, double offsetSeconds);
    juce::Result clear (const juce::String& key);

private:
    using Entries = std::map<juce::String, VideoAssociation>;
    static bool read (const juce::File&, Entries&);
    juce::Result save (Entries);
    juce::File backup() const { return file.getSiblingFile (file.getFileName() + ".bak"); }
    juce::File file;
    Entries entries;
    bool validPrimary = false, loaded = false;
};

struct VideoSyncTarget
{
    double position;
    bool playing, seek;
};

VideoSyncTarget videoSyncTarget (double songSeconds, bool playing, double songDuration,
                                 double offset, double videoDuration, double videoSeconds);
