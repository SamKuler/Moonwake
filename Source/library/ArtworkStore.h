#pragma once

#include <juce_graphics/juce_graphics.h>
#include <chrono>
#include <memory>
#include <unordered_set>

class ArtworkStore
{
public:
    enum class Action { measure, cleanUnused, clearCache, trim };
    struct Usage
    {
        juce::int64 bytes = 0, onlineBytes = 0, freed = 0;
        int count = 0, unused = 0, clearable = 0;
        juce::String error;
    };
    struct References
    {
        std::unordered_set<std::string> retained, refetchable, pinned;
        juce::int64 budget = 0;
        std::chrono::steady_clock::time_point captured = std::chrono::steady_clock::now();
    };
    [[nodiscard]] Usage inspect (Action, const References&) const;

    // Optional, worker-owned single-image cache for consecutive tracks sharing a cover.
    // Each owner has an independent key. Identical PNGs can share immutable data.
    class EncodingCache
    {
        friend class ArtworkStore;
        juce::MemoryBlock source, png;
    };

    explicit ArtworkStore (juce::File rootDirectory);
    [[nodiscard]] static juce::String playlistCoverKey (const juce::String& profile, const juce::String& playlist);

    // Validates the encoded size and pixel budget before decoding on a worker.
    [[nodiscard]] static juce::Image decodeImage (const juce::MemoryBlock& encodedImage,
                                                  int maximumDimension, juce::String& errorMessage);
    [[nodiscard]] juce::String store (const juce::String& trackId,
                                      const juce::MemoryBlock& encodedImage,
                                      juce::String& errorMessage,
                                      EncodingCache* encodingCache = nullptr) const;
    [[nodiscard]] juce::String storeThumbnail (const juce::String& key, const juce::Image&,
                                               juce::String& errorMessage) const;
    [[nodiscard]] juce::File resolve (const juce::String& cacheKey) const;
    // Startup checks cached PNG bounds without loading or decoding the pixel payload.
    [[nodiscard]] bool hasReadableHeader (const juce::String& cacheKey) const;
    [[nodiscard]] bool isValid (const juce::String& cacheKey) const;
    // Reports missing or corrupt cache entries separately from transient read failures.
    [[nodiscard]] juce::Image loadImage (const juce::File&, bool* invalid = nullptr) const;
    [[nodiscard]] static juce::Image loadThumbnail (const juce::File&, int maximumDimension);
    [[nodiscard]] bool remove (const juce::String& cacheKey) const;
    [[nodiscard]] const juce::File& root() const noexcept;

private:
    struct Index;
    std::shared_ptr<Index> index;
    [[nodiscard]] static juce::String safeKey (const juce::String&);
    juce::String publishPng (const juce::String&, const juce::MemoryBlock&, juce::String&) const;

    juce::File rootDirectory;
};
