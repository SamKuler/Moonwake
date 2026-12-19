#pragma once

#include "sources/MusicSourceStore.h"
#include "sources/TrackSource.h"

class WebDavOfflineStore
{
public:
    struct Entry
    {
        juce::String key, account, libraryId, title, extension, etag;
        juce::int64 bytes = 0, modifiedAtMs = 0;

        bool matches (const TrackSource&) const;
    };
    struct Audio
    {
        std::unique_ptr<juce::InputStream> stream;
        juce::String location;
        juce::int64 bytes = 0;
    };
    struct Partial
    {
        Entry entry;
        juce::int64 received = 0;
        juce::String representation, checksum;
    };

    explicit WebDavOfflineStore (MusicSourceStore store)
        : configuration (std::move (store)), root (configuration.offlineAudioDirectory()) {}

    static juce::String accountKey (const WebDavConnection&);
    static juce::String trackKey (const WebDavConnection&, const TrackSource&);
    [[nodiscard]] Audio open (const TrackSource&) const;
    [[nodiscard]] std::vector<Entry> entries() const;
    [[nodiscard]] std::optional<Entry> entry (const juce::String& key) const;
    [[nodiscard]] std::optional<Partial> partial (const juce::String& key) const;
    [[nodiscard]] std::vector<Partial> interrupted() const;
    juce::Result discardPartial (const juce::String& key) const;
    juce::Result recoverInterruptedWrites() const;
    juce::Result save (const WebDavConnection&, const TrackSource&, const juce::String& libraryId,
                       const juce::String& title, const SourceCredentials&, const std::atomic_bool&,
                       const RemoteAudioCache::Progress& = {}) const;
    juce::Result remove (const juce::String& key) const;

private:
    [[nodiscard]] std::optional<Entry> readEntry (const juce::File& directory) const;
    [[nodiscard]] bool recoverReplacement (const juce::File& target, const juce::File& backup) const;
    static juce::File audioFile (const juce::File& directory, const juce::String& extension);

    MusicSourceStore configuration;
    juce::File root;
};
