#pragma once

#include "LyricsDocument.h"
#include "LyricsAppearance.h"
#include "playlist/TrackItem.h"
#include <atomic>
#include <functional>
#include <memory>

struct LyricsSearchResult
{
    juce::int64 id = 0;
    juce::String title, artist, album;
    double durationSeconds = 0.0;
    LyricsDocument document;
    juce::String rawText;
};

struct LyricsLoadResult
{
    enum class State { ready, notFound, networkError, invalid };
    State state = State::notFound;
    LyricsDocument document;
    double offsetSeconds = 0.0;
    juce::String error;
};

struct LyricsSearchResponse
{
    std::vector<LyricsSearchResult> results;
    juce::String error;
};

class LyricsService
{
public:
    struct HttpResponse
    {
        int statusCode = 0;
        juce::String body, error;
    };
    // The injected boundary is for deterministic offline tests. Implementations must
    // respect cancellation and the same response/time bounds as the native client.
    using Cancelled = std::function<bool()>;
    using HttpGet = std::function<HttpResponse (const juce::URL&, const Cancelled&)>;
    using LoadCallback = std::function<void (LyricsLoadResult)>;
    using SearchCallback = std::function<void (LyricsSearchResponse)>;
    using SaveCallback = std::function<void (juce::Result)>;

    explicit LyricsService (juce::File cacheRoot, HttpGet = {});
    ~LyricsService();

    // All callbacks run on the message thread. New reads suppress older load/search
    // completions. Confirmed imports, choices and resets invalidate reads only for
    // their captured track. All confirmed writes finish and report success/failure
    // even after navigation; writes for an older song leave the current read intact.
    void load (TrackItem, LoadCallback, bool refreshOnline = false);
    using SourceLookup = std::function<juce::Result (const std::atomic_bool&, LyricsBundle&)>;
    enum class Lookup { catalogue, externalMedia };
    enum class SystemSource { automatic, external, lrclib, system };
    // Automatic accepts all saved choices. LRCLIB also accepts its own selected recording.
    // The optional system reader runs on the lyrics worker and returns uncached text.
    void loadSource (TrackItem, juce::String cacheIdentity, std::shared_ptr<std::atomic_bool>,
                     SourceLookup, LoadCallback, bool refresh = false, Lookup = Lookup::catalogue,
                     SourceLookup systemLookup = {});
    void importFile (TrackItem, juce::File lyricsFile, LoadCallback);
    void search (TrackItem, juce::String query, SearchCallback);
    void chooseResult (TrackItem, LyricsSearchResult, LoadCallback);
    // Removes the selected/imported override and downloaded cache. Offset remains.
    void reset (TrackItem, LoadCallback, Lookup = Lookup::catalogue);
    void cancel();

    // Offset writes are serialized with source work and do not cancel a load.
    void setTimingOffset (TrackItem, double seconds, SaveCallback = {});
    [[nodiscard]] bool isOnlineLookupEnabled() const noexcept;
    juce::Result setOnlineLookupEnabled (bool);
    [[nodiscard]] SystemSource getSystemSource() const noexcept;
    juce::Result setSystemSource (SystemSource);
    [[nodiscard]] bool isTranslationVisible() const noexcept;
    [[nodiscard]] bool isRomanizationVisible() const noexcept;
    juce::Result setTranslationVisible (bool);
    juce::Result setRomanizationVisible (bool);
    [[nodiscard]] juce::String getFontFamily() const;
    juce::Result setFontFamily (juce::String);
    [[nodiscard]] LyricsAppearance getAppearance() const;
    juce::Result setAppearance (LyricsAppearance);
    [[nodiscard]] static juce::String trackKey (const TrackItem&);

private:
    struct Impl;
    std::unique_ptr<Impl> impl;
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (LyricsService)
};
