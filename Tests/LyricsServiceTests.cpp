#include "lyrics/LyricsService.h"
#include "lyrics/LyricsRecordingMatch.h"
#include "ui/ResetMenu.h"
#include <juce_events/juce_events.h>
#include <optional>

namespace
{
bool pumpUntil (const std::function<bool()>& condition)
{
    const auto deadline = juce::Time::getMillisecondCounterHiRes() + 3000.0;
    while (! condition() && juce::Time::getMillisecondCounterHiRes() < deadline)
        juce::MessageManager::getInstance()->runDispatchLoopUntil (5);
    return condition();
}

juce::String record (const juce::String& title = "Song", const juce::String& artist = "Artist", double duration = 120.0)
{
    auto* value = new juce::DynamicObject();
    value->setProperty ("id", 42);
    value->setProperty ("trackName", title);
    value->setProperty ("artistName", artist);
    value->setProperty ("albumName", "Album");
    value->setProperty ("duration", duration);
    value->setProperty ("instrumental", false);
    value->setProperty ("plainLyrics", "Network lyric");
    value->setProperty ("syncedLyrics", "[00:01]Network lyric");
    return juce::JSON::toString (juce::var (value));
}
}

class LyricsServiceTests final : public juce::UnitTest
{
public:
    LyricsServiceTests() : UnitTest ("LyricsService", "lyrics") {}
    void runTest() override
    {
        beginTest ("Clearing saved lyrics requires confirmation for both local tracks and system audio");
        for (const bool systemAudio : { false, true })
        {
            juce::PopupMenu menu;
            ResetMenu::addLyricsClear (menu, systemAudio, 4);
            juce::PopupMenu::MenuItemIterator entry (menu);
            if (! entry.next()) { expect (false); continue; }
            const auto& item = entry.getItem();
            expectEquals (item.text, systemAudio ? I18n::tr ("player.clearSavedLyricsForThisSong")
                                                 : I18n::tr ("player.useAutomaticLyrics"));
            expect (item.itemID == 0 && ! item.action && item.subMenu && item.subMenu->getNumItems() == 1);
            if (! item.subMenu) continue;
            juce::PopupMenu::MenuItemIterator confirm (*item.subMenu);
            expect (confirm.next() && confirm.getItem().itemID == 4
                    && confirm.getItem().text == I18n::tr ("player.confirmClearLyricsCopies"));
        }
        beginTest ("Featured credits move between title and artist without changing recording identity");
        {
            const auto expectedTitle = juce::String ("Here With Me (feat. CHVRCHES)");
            for (const auto* candidateTitle : { "Here With Me", "Here With Me (feat. CHVRCHES)" })
                expect (LyricsRecordingMatch::matches (candidateTitle, "Marshmello, CHVRCHES",
                    "Here With Me (feat. CHVRCHES)", 156.346, expectedTitle, "Marshmello",
                    "Here With Me (feat. CHVRCHES) - Single", 156.377));
            for (const auto* marker : { "feat.", "ft.", "featuring", "FEAT." })
            {
                const auto title = "Song (" + juce::String (marker) + " Guest)";
                expect (LyricsRecordingMatch::matches ("Song", "Artist, Guest", "Other album", 120,
                                                       title, "Artist", "Album", 120));
                expectEquals (LyricsRecordingMatch::coreTitle (title), juce::String ("Song"));
            }
            expect (LyricsRecordingMatch::matches ("Song [ft. Guest]", "Artist", "Other album", 120,
                                                   "Song", "Artist feat. Guest", "Album", 120));
            expect (LyricsRecordingMatch::matches ("Song featuring Guest", "Artist", "Other album", 120,
                                                   "Song", "Artist, Guest", "Album", 120));
            expect (LyricsRecordingMatch::matches ("Song feat. Guest (Live)", "Artist", "Album", 120,
                                                   "Song (Live)", "Artist, Guest", "Album", 120));
            expect (LyricsRecordingMatch::matches ("Song (feat. Guest - Radio Edit)", "Artist", "Album", 120,
                                                   "Song (Radio Edit)", "Artist, Guest", "Album", 120));
        }
        beginTest ("Featured-credit folding retains version qualifiers and guest identity");
        {
            for (const auto* qualifier : { "Live", "Remix", "Radio Edit", "Acoustic", "Instrumental" })
            {
                const auto version = "Song (feat. Guest) (" + juce::String (qualifier) + ")";
                expect (! LyricsRecordingMatch::matches (version, "Artist", "Album", 120,
                                                        "Song", "Artist, Guest", "Album", 120));
                expect (LyricsRecordingMatch::matches (version, "Artist", "Album", 120,
                    "Song (" + juce::String (qualifier) + ")", "Artist, Guest", "Album", 120));
            }
            expect (! LyricsRecordingMatch::matches ("Song (feat. Other Guest)", "Artist", "Album", 120,
                                                     "Song", "Artist, Guest", "Album", 120));
            expect (! LyricsRecordingMatch::matches ("Song (feat. Guest Remix)", "Artist", "Album", 120,
                                                     "Song", "Artist", "Album", 120));
            expect (! LyricsRecordingMatch::matches ("Song (feat. Guest)", "Artist", "Album", 124,
                                                     "Song", "Artist, Guest", "Album", 120));
        }
        beginTest ("Automatic exact match caches lyrics for an offline restart");
        const auto directory = juce::File::getSpecialLocation (juce::File::tempDirectory)
            .getChildFile ("moonwake-lyrics-services-" + juce::Uuid().toString());
        const auto created = directory.createDirectory();
        expect (created.wasOk(), created.getErrorMessage());
        if (created.failed()) return;
        juce::ScopeGuard cleanup ([&] { expect (directory.deleteRecursively()); });
        TrackItem track { directory.getChildFile ("song.wav"), "Song", 120.0 };
        track.artist = "Artist";
        track.album = "Album";
        track.libraryId = "stable-song";
        expect (track.file.replaceWithText ("audio placeholder"));
        const auto import = directory.getChildFile ("import.lrc");
        expect (import.replaceWithText ("[00:02]Imported lyric"));
        std::optional<LyricsLoadResult> loaded;
        const auto receive = [&] (LyricsLoadResult result) { loaded = std::move (result); };
        const auto waitLoaded = [&]
        {
            const auto completed = pumpUntil ([&] { return loaded.has_value(); });
            expect (completed, "Lyrics callback did not arrive on the message thread");
            return completed;
        };
        std::atomic<int> requests { 0 };
        auto http = [&] (const juce::URL&, const LyricsService::Cancelled&)
        {
            ++requests;
            return LyricsService::HttpResponse { 200, record(), {} };
        };
        const auto cache = directory.getChildFile ("cache");

        {
            LyricsService service (cache, http);
            service.load (track, receive);
            if (waitLoaded())
            {
                expect (loaded->state == LyricsLoadResult::State::ready);
                expectEquals (loaded->document.plainText, juce::String ("Network lyric"));
            }
            expectEquals (requests.load(), 1);
        }
        beginTest ("Downloaded lyrics are not reused after metadata changes under the same track ID");
        {
            const auto metadataCache = directory.getChildFile ("metadata-cache");
            {
                LyricsService service (metadataCache, [] (const juce::URL&, const LyricsService::Cancelled&)
                    { return LyricsService::HttpResponse { 200, record(), {} }; });
                loaded.reset(); service.load (track, receive);
                if (waitLoaded()) expectEquals (loaded->document.plainText, juce::String ("Network lyric"));
            }
            std::atomic<int> offlineRequests { 0 };
            LyricsService service (metadataCache, [&] (const juce::URL&, const LyricsService::Cancelled&)
                { ++offlineRequests; return LyricsService::HttpResponse { 0, {}, "Offline" }; });
            for (int field = 0; field < 5; ++field)
            {
                auto updated = track;
                if (field == 0) updated.title = "Different recording";
                if (field == 1) updated.artist = "Different artist";
                if (field == 2) updated.album = "Different album";
                if (field == 3) updated.durationSeconds = 180.0;
                if (field == 4) updated.fileModifiedAtMs = 123456;
                expectEquals (LyricsService::trackKey (updated), LyricsService::trackKey (track));
                loaded.reset(); service.load (updated, receive);
                if (waitLoaded())
                {
                    expect (loaded->state == LyricsLoadResult::State::networkError);
                    expect (loaded->document.plainText.isEmpty(), "An old recording must not supply lyrics to changed metadata");
                }
            }
            expectEquals (offlineRequests.load(), 5);
            auto updated = track;
            updated.title = "Different recording";
            updated.durationSeconds = 180.0;
            expect (service.setOnlineLookupEnabled (false).wasOk());
            loaded.reset(); service.load (updated, receive);
            if (waitLoaded()) expect (loaded->state == LyricsLoadResult::State::notFound);

            LyricsSearchResult selected; selected.rawText = "[00:02]Explicitly selected lyric";
            loaded.reset(); service.chooseResult (track, selected, receive); waitLoaded();
            loaded.reset(); service.load (updated, receive);
            if (waitLoaded()) expectEquals (loaded->document.plainText, juce::String ("Explicitly selected lyric"));
            loaded.reset(); service.importFile (track, import, receive); waitLoaded();
            loaded.reset(); service.load (updated, receive);
            if (waitLoaded()) expectEquals (loaded->document.plainText, juce::String ("Imported lyric"));
        }

        loaded.reset();
        {
            LyricsService service (cache, [&] (const juce::URL&, const LyricsService::Cancelled&)
                { ++requests; return LyricsService::HttpResponse { 0, {}, "Offline" }; });
            expect (service.setOnlineLookupEnabled (false).wasOk());
            service.load (track, receive);
            if (waitLoaded()) expectEquals (loaded->document.plainText, juce::String ("Network lyric"));
            expectEquals (requests.load(), 1);

            beginTest ("Sidecar and confirmed imports override cached content without rewriting audio");
            expect (track.file.withFileExtension ("lrc").replaceWithText ("[00:03]Sidecar lyric"));
            loaded.reset(); service.load (track, receive);
            if (waitLoaded()) expectEquals (loaded->document.plainText, juce::String ("Sidecar lyric"));
            loaded.reset(); service.importFile (track, import, receive);
            if (waitLoaded()) expectEquals (loaded->document.plainText, juce::String ("Imported lyric"));
            expectEquals (track.file.loadFileAsString(), juce::String ("audio placeholder"));

            beginTest ("Failed import preserves the last confirmed lyrics and reports its failure");
            expect (import.replaceWithText ("[00:99]Invalid"));
            loaded.reset(); service.importFile (track, import, receive);
            if (waitLoaded()) expect (loaded->error.isNotEmpty());
            loaded.reset(); service.load (track, receive, true);
            if (waitLoaded()) expectEquals (loaded->document.plainText, juce::String ("Imported lyric"));

            beginTest ("Timing offsets persist independently of queue occurrence and lyric resets");
            std::optional<juce::Result> saved;
            service.setTimingOffset (track, 1.25, [&] (auto result) { saved = result; });
            expect (pumpUntil ([&] { return saved.has_value(); }));
            if (saved) expect (saved->wasOk());
        }
        loaded.reset();
        {
            LyricsService service (cache, http);
            expect (! service.isOnlineLookupEnabled());
            auto occurrence = track; occurrence.id = "another-occurrence";
            expectEquals (LyricsService::trackKey (occurrence), LyricsService::trackKey (track));
            service.load (occurrence, receive);
            if (waitLoaded())
            {
                expectEquals (loaded->document.plainText, juce::String ("Imported lyric"));
                expectWithinAbsoluteError (loaded->offsetSeconds, 1.25, 0.00001);
            }
            loaded.reset(); service.reset (track, receive);
            if (waitLoaded())
            {
                expectEquals (loaded->document.plainText, juce::String ("Sidecar lyric"));
                expectWithinAbsoluteError (loaded->offsetSeconds, 1.25, 0.00001);
            }
        }

        beginTest ("Automatic lookup rejects mismatched title artist album and duration");
        expect (track.file.withFileExtension ("lrc").deleteFile());
        for (int mismatch = 0; mismatch < 4; ++mismatch)
        {
            LyricsService service (directory.getChildFile ("mismatch-" + juce::String (mismatch)),
                [mismatch] (const juce::URL& url, const LyricsService::Cancelled&)
                {
                    auto body = record (mismatch == 0 ? "Other" : "Song", mismatch == 1 ? "Other" : "Artist", mismatch == 2 ? 123.0 : 120.0);
                    if (mismatch == 3) body = body.replace ("Album", "Other album");
                    if (! url.toString (true).contains ("track_name=Song")) return LyricsService::HttpResponse { 400, {}, "Missing title" };
                    if (url.getSubPath() == "api/search") return LyricsService::HttpResponse { 200, "[]", {} };
                    return LyricsService::HttpResponse { 200, body, {} };
                });
            loaded.reset(); service.load (track, receive);
            if (waitLoaded()) expect (loaded->state == LyricsLoadResult::State::notFound);
        }

        beginTest ("Automatic signature matching accepts punctuation boundaries without dropping recording qualifiers");
        {
            auto formatted = track;
            formatted.title = juce::String::fromUTF8 ("연애의 조건 (LOVE OPTIONS)");
            LyricsService service (directory.getChildFile ("formatting"),
                [&] (const juce::URL& url, const LyricsService::Cancelled&)
                {
                    expectEquals (url.getSubPath(), juce::String ("api/get"));
                    return LyricsService::HttpResponse { 200,
                        record (juce::String::fromUTF8 ("연애의 조건(LOVE OPTIONS)")), {} };
                });
            loaded.reset(); service.load (formatted, receive);
            if (waitLoaded()) expect (loaded->state == LyricsLoadResult::State::ready);
        }
        beginTest ("Automatic search recovers an unavailable signature and caches the matching recording");
        {
            int lookups = 0;
            const auto searchCache = directory.getChildFile ("search-fallback");
            {
                LyricsService service (searchCache, [&] (const juce::URL& url, const LyricsService::Cancelled&)
                {
                    ++lookups;
                    if (url.getSubPath() == "api/get") return LyricsService::HttpResponse { 404, "{}", {} };
                    expectEquals (url.getSubPath(), juce::String ("api/search"));
                    expectEquals (url.getParameterValues()[url.getParameterNames().indexOf ("track_name")], track.title);
                    expectEquals (url.getParameterValues()[url.getParameterNames().indexOf ("artist_name")], track.artist);
                    expect (! url.getParameterNames().contains ("q"));
                    return LyricsService::HttpResponse { 200, "[" + record ("Song (Live)")
                        + "," + record ("Song", "Other Artist") + "," + record() + "]", {} };
                });
                loaded.reset(); service.load (track, receive);
                if (waitLoaded()) expect (loaded->state == LyricsLoadResult::State::ready);
                loaded.reset(); service.load (track, receive);
                if (waitLoaded()) expect (loaded->document.isSynced());
                expectEquals (lookups, 2);
            }
            LyricsService reopened (searchCache, [&] (const auto&, const auto&)
                { ++lookups; return LyricsService::HttpResponse { 0, {}, "Offline" }; });
            loaded.reset(); reopened.load (track, receive);
            if (waitLoaded()) expect (loaded->state == LyricsLoadResult::State::ready);
            expectEquals (lookups, 2);
        }
        beginTest ("Collaborative credits recover a primary-artist LRCLIB recording and manual choices");
        {
            auto collaboration = track;
            collaboration.title = "Someone Said";
            collaboration.artist = juce::String::fromUTF8 ("Skrillex, Varg2™, Eurohead, Whitearmor & swedm®");
            collaboration.album = "Kora - Single";
            collaboration.durationSeconds = 168.4;
            const auto hit = record (collaboration.title, "Skrillex", 168).replace ("Album", collaboration.album);
            LyricsService service (directory.getChildFile ("collaborative-credit"),
                [&] (const juce::URL& url, const LyricsService::Cancelled&)
                {
                    if (url.getSubPath() == "api/get") return LyricsService::HttpResponse { 404, "{}", {} };
                    const auto artistIndex = url.getParameterNames().indexOf ("artist_name");
                    const auto artist = artistIndex >= 0 ? url.getParameterValues()[artistIndex] : juce::String {};
                    return LyricsService::HttpResponse { 200, artist == "Skrillex" ? "[" + hit + "]" : "[]", {} };
                });
            loaded.reset(); service.load (collaboration, receive);
            if (waitLoaded()) expect (loaded->state == LyricsLoadResult::State::ready);
            std::optional<LyricsSearchResponse> choices;
            service.search (collaboration, collaboration.title + " " + collaboration.artist,
                            [&] (auto response) { choices = std::move (response); });
            expect (pumpUntil ([&] { return choices.has_value(); }));
            if (choices) expectEquals (static_cast<int> (choices->results.size()), 1);
        }
        beginTest ("Broader artist queries preserve credit boundaries version duration and ambiguity");
        {
            auto collaboration = track;
            collaboration.artist = "Artist feat. Guest";
            const std::vector<std::pair<juce::String, bool>> cases {
                { "[" + record() + "]", true },
                { "[" + record ("Song", "Art") + "]", false },
                { "[" + record ("Song", "Artist Two") + "]", false },
                { "[" + record ("Song (Live)") + "]", false },
                { "[" + record ("Song", "Artist", 124) + "]", false },
                { "[" + record().replace ("Album", "Other album") + "]", false },
                { "[" + record() + "," + record().replace ("Network lyric", "Alternate lyric") + "]", false }
            };
            for (size_t index = 0; index < cases.size(); ++index)
            {
                LyricsService service (directory.getChildFile ("credit-boundaries-" + juce::String (static_cast<int> (index))),
                    [&] (const juce::URL& url, const LyricsService::Cancelled&)
                    {
                        if (url.getSubPath() == "api/get") return LyricsService::HttpResponse { 404, "{}", {} };
                        const auto artistIndex = url.getParameterNames().indexOf ("artist_name");
                        const auto fullCredit = artistIndex >= 0 && url.getParameterValues()[artistIndex] == collaboration.artist;
                        return LyricsService::HttpResponse { 200, fullCredit ? "[]" : cases[index].first, {} };
                    });
                loaded.reset(); service.load (collaboration, receive);
                if (waitLoaded()) expect (loaded->state == (cases[index].second ? LyricsLoadResult::State::ready
                                                                             : LyricsLoadResult::State::notFound));
            }
        }
        beginTest ("Title-only fallback recovers exact metadata while conflicts stop broader lookup");
        for (const bool conflict : { false, true })
        {
            int titleQueries = 0;
            LyricsService service (directory.getChildFile (conflict ? "broader-conflict" : "broader-title"),
                [&] (const juce::URL& url, const LyricsService::Cancelled&)
                {
                    if (url.getSubPath() == "api/get") return LyricsService::HttpResponse { 404, "{}", {} };
                    if (url.getParameterNames().contains ("artist_name"))
                        return LyricsService::HttpResponse { 200, conflict
                            ? "[" + record() + "," + record().replace ("Network lyric", "Conflicting lyric") + "]" : "[]", {} };
                    ++titleQueries;
                    return LyricsService::HttpResponse { 200, "[" + record() + "]", {} };
                });
            loaded.reset(); service.load (track, receive);
            if (waitLoaded()) expect (loaded->state == (conflict ? LyricsLoadResult::State::notFound
                                                               : LyricsLoadResult::State::ready));
            expectEquals (titleQueries, conflict ? 0 : 1);
        }
        beginTest ("Automatic matching checks conflicts beyond the manual display limit");
        {
            juce::StringArray candidates;
            for (int index = 0; index < 20; ++index) candidates.add (record());
            candidates.add (record().replace ("Network lyric", "Conflicting lyric"));
            LyricsService service (directory.getChildFile ("late-conflict"),
                [&] (const juce::URL& url, const LyricsService::Cancelled&)
                {
                    return url.getSubPath() == "api/get" ? LyricsService::HttpResponse { 404, "{}", {} }
                        : LyricsService::HttpResponse { 200, "[" + candidates.joinIntoString (",") + "]", {} };
                });
            loaded.reset(); service.load (track, receive);
            if (waitLoaded()) expect (loaded->state == LyricsLoadResult::State::notFound);
        }
        beginTest ("Partial credits require known duration and album and preserve artist-name boundaries");
        for (int missing = 0; missing < 3; ++missing)
        {
            auto collaboration = track;
            collaboration.artist = "Artist & Guest";
            if (missing == 0) collaboration.durationSeconds = 0;
            if (missing == 1) collaboration.album.clear();
            LyricsService service (directory.getChildFile ("credit-evidence-" + juce::String (missing)),
                [&] (const juce::URL& url, const LyricsService::Cancelled&)
                {
                    const auto hit = record ("Song", missing == 2 ? "Artist Guest" : "Artist");
                    return LyricsService::HttpResponse { 200, url.getSubPath() == "api/get" ? hit : "[" + hit + "]", {} };
                });
            loaded.reset(); service.load (collaboration, receive);
            if (waitLoaded()) expect (loaded->state == LyricsLoadResult::State::notFound);
        }
        beginTest ("Explicit manual queries retain their search scope after an empty result");
        {
            int lookups = 0;
            LyricsService service (directory.getChildFile ("custom-query"),
                [&] (const juce::URL&, const LyricsService::Cancelled&)
                { ++lookups; return LyricsService::HttpResponse { 200, "[]", {} }; });
            std::optional<LyricsSearchResponse> choices;
            service.search (track, "Song live", [&] (auto response) { choices = std::move (response); });
            expect (pumpUntil ([&] { return choices.has_value(); }));
            if (choices) expect (choices->results.empty() && choices->error.isEmpty());
            expectEquals (lookups, 1);
        }
        beginTest ("Automatic search uses album identity and leaves conflicting recordings for manual selection");
        {
            const auto alternate = record().replace ("Network lyric", "Alternate lyric");
            const std::vector<std::pair<juce::String, bool>> cases {
                { "[" + alternate.replace ("Album", "Compilation") + "," + record() + "]", true },
                { "[" + alternate + "," + record() + "]", false },
                { "[" + record().replace ("Album", "Compilation") + "]", true },
                { "[" + alternate.replace ("Album", "Compilation") + "," + record().replace ("Album", "Single") + "]", false },
                { "[" + record() + "," + record() + "]", true },
                { "[" + record ("Song (Live)") + "," + record ("Song", "Other artist") + "," + record ("Song", "Artist", 130) + "]", false }
            };
            for (size_t i = 0; i < cases.size(); ++i)
            {
                LyricsService service (directory.getChildFile ("search-candidates-" + juce::String (static_cast<int> (i))),
                    [&] (const juce::URL& url, const LyricsService::Cancelled&)
                    { return url.getSubPath() == "api/get" ? LyricsService::HttpResponse { 404, "{}", {} }
                                                         : LyricsService::HttpResponse { 200, cases[i].first, {} }; });
                loaded.reset(); service.load (track, receive);
                if (waitLoaded()) expect (loaded->state == (cases[i].second ? LyricsLoadResult::State::ready : LyricsLoadResult::State::notFound));
            }
        }
        beginTest ("Unknown duration requires a matching album and a unique recording before decoded duration arrives");
        {
            auto missingDuration = track;
            missingDuration.durationSeconds = 0;
            int lookups = 0;
            LyricsService service (directory.getChildFile ("duration-late"),
                [&] (const juce::URL& url, const LyricsService::Cancelled&)
                {
                    ++lookups;
                    if (url.getSubPath() == "api/get") return LyricsService::HttpResponse { 200, record(), {} };
                    return LyricsService::HttpResponse { 200, "[" + record() + "," + record ("Song", "Artist", 150) + "]", {} };
                });
            loaded.reset(); service.load (missingDuration, receive);
            if (waitLoaded()) expect (loaded->state == LyricsLoadResult::State::notFound);
            missingDuration.durationSeconds = track.durationSeconds;
            loaded.reset(); service.load (missingDuration, receive);
            if (waitLoaded()) expect (loaded->state == LyricsLoadResult::State::ready);
            expectEquals (lookups, 2);
            missingDuration.durationSeconds = 0;
            LyricsService unique (directory.getChildFile ("duration-unique"),
                [&] (const juce::URL& url, const LyricsService::Cancelled&)
                {
                    expectEquals (url.getSubPath(), juce::String ("api/search"));
                    return LyricsService::HttpResponse { 200, "[" + record() + "]", {} };
                });
            loaded.reset(); unique.load (missingDuration, receive);
            if (waitLoaded()) expect (loaded->state == LyricsLoadResult::State::ready);
        }
        beginTest ("Rate limits and server errors do not trigger automatic search retries");
        {
            for (int code : { 429, 500, 503 })
            {
                int lookups = 0;
                LyricsService service (directory.getChildFile ("http-failure-" + juce::String (code)),
                    [&] (const juce::URL&, const LyricsService::Cancelled&)
                    { ++lookups; return LyricsService::HttpResponse { code, "{}", {} }; });
                loaded.reset(); service.load (track, receive);
                if (waitLoaded()) expect (loaded->state == LyricsLoadResult::State::networkError);
                expectEquals (lookups, 1);
            }
        }
        beginTest ("Malformed automatic provider responses stay visible and a valid fallback clears the failure");
        {
            for (const auto& response : { juce::String ("{}"), juce::String ("[{}]"), juce::String ("[]") })
            {
                LyricsService service (directory.getChildFile (juce::Uuid().toString()),
                    [&] (const juce::URL& url, const LyricsService::Cancelled&)
                    { return LyricsService::HttpResponse { 200, url.getSubPath() == "api/get" ? "{}" : response, {} }; });
                loaded.reset(); service.load (track, receive);
                if (waitLoaded()) expect (loaded->state == LyricsLoadResult::State::invalid && loaded->error.isNotEmpty());
            }
            LyricsService recovered (directory.getChildFile ("malformed-recovered"),
                [] (const juce::URL& url, const LyricsService::Cancelled&)
                { return LyricsService::HttpResponse { 200, url.getSubPath() == "api/get" ? "{}" : "[" + record() + "]", {} }; });
            loaded.reset(); recovered.load (track, receive);
            if (waitLoaded()) expect (loaded->state == LyricsLoadResult::State::ready && loaded->error.isEmpty());
        }
        beginTest ("Valid metadata with no lyric text remains a quiet miss and is absent from manual choices");
        {
            auto json = juce::JSON::parse (record());
            json.getDynamicObject()->setProperty ("plainLyrics", juce::var {});
            json.getDynamicObject()->setProperty ("syncedLyrics", juce::var {});
            const auto missing = juce::JSON::toString (json);
            LyricsService service (directory.getChildFile ("valid-empty"),
                [&] (const juce::URL& url, const LyricsService::Cancelled&)
                { return LyricsService::HttpResponse { 200, url.getSubPath() == "api/get" ? missing : "[" + missing + "]", {} }; });
            loaded.reset(); service.load (track, receive);
            if (waitLoaded()) expect (loaded->state == LyricsLoadResult::State::notFound && loaded->error.isEmpty());
            std::optional<LyricsSearchResponse> search;
            service.search (track, {}, [&] (auto response) { search = std::move (response); });
            expect (pumpUntil ([&] { return search.has_value(); }));
            if (search) expect (search->results.empty() && search->error.isEmpty());
        }

        beginTest ("Manual selection persists a chosen search result as a local override");
        {
            auto missingMetadata = track;
            missingMetadata.source.kind = TrackSource::Kind::catalog;
            missingMetadata.source.provider = "archive";
            missingMetadata.source.itemId = "untimed";
            missingMetadata.album.clear();
            missingMetadata.durationSeconds = 0;
            LyricsService service (cache, [] (const juce::URL& url, const LyricsService::Cancelled&)
            {
                if (url.getParameterValues()[url.getParameterNames().indexOf ("q")] != "Song Artist")
                    return LyricsService::HttpResponse { 400, {}, {} };
                return LyricsService::HttpResponse { 200, "[" + record ("Alternate") + "]", {} };
            });
            std::optional<LyricsSearchResponse> search;
            service.search (missingMetadata, {}, [&] (auto result) { search = std::move (result); });
            expect (pumpUntil ([&] { return search.has_value(); }));
            if (search && ! search->results.empty())
            {
                expectEquals (search->results.front().title, juce::String ("Alternate"));
                loaded.reset(); service.chooseResult (missingMetadata, search->results.front(), receive);
                if (waitLoaded()) expectEquals (loaded->document.plainText, juce::String ("Network lyric"));
                loaded.reset(); service.load (missingMetadata, receive);
                if (waitLoaded()) expectEquals (loaded->document.sourceLabel, juce::String ("LRCLIB (selected)"));
            }
            else expect (false, "Search returned no selectable lyric");
        }

        beginTest ("Navigation cancels stale network publication and retains confirmed writes");
        {
            std::atomic<bool> entered { false };
            LyricsService service (directory.getChildFile ("cancellation"),
                [&] (const juce::URL&, const LyricsService::Cancelled& cancelled)
                {
                    entered = true;
                    while (! cancelled()) juce::Thread::sleep (2);
                    return LyricsService::HttpResponse { 200, record(), {} };
                });
            bool staleDelivered = false;
            service.load (track, [&] (auto) { staleDelivered = true; });
            expect (pumpUntil ([&] { return entered.load(); }));
            expect (import.replaceWithText ("[00:04]Confirmed import"));
            loaded.reset(); service.importFile (track, import, receive);
            auto other = track; other.libraryId = "other-song";
            other.file = directory.getChildFile ("other.wav");
            expect (other.file.withFileExtension ("lrc").replaceWithText ("Other song lyric"));
            std::optional<LyricsLoadResult> otherLoaded;
            service.load (other, [&] (auto result) { otherLoaded = std::move (result); });
            if (waitLoaded()) expectEquals (loaded->document.plainText, juce::String ("Confirmed import"));
            expect (pumpUntil ([&] { return otherLoaded.has_value(); }));
            expect (! staleDelivered);
            loaded.reset(); service.load (track, receive);
            if (waitLoaded()) expectEquals (loaded->document.plainText, juce::String ("Confirmed import"));
        }

        beginTest ("Confirmed writes for another track leave the current delayed read deliverable");
        for (int action = 0; action < 3; ++action)
        {
            std::atomic<bool> entered { false }, release { false }, interrupted { false };
            auto current = track;
            current.libraryId = "current-read";
            auto original = track;
            original.libraryId = "confirmed-write";
            original.file = directory.getChildFile ("original-" + juce::String (action) + ".wav");
            expect (original.file.withFileExtension ("lrc").replaceWithText ("Original sidecar"));
            LyricsService service (directory.getChildFile ("cross-track-write-" + juce::String (action)),
                [&] (const juce::URL&, const LyricsService::Cancelled& cancelled)
                {
                    entered = true;
                    while (! release.load() && ! cancelled()) juce::Thread::sleep (1);
                    interrupted = cancelled();
                    return LyricsService::HttpResponse { 200, record(), {} };
                });
            std::optional<LyricsLoadResult> prepared;
            LyricsSearchResult selected;
            selected.rawText = "[00:02]Previously selected lyric";
            service.chooseResult (original, selected, [&] (auto result) { prepared = std::move (result); });
            expect (pumpUntil ([&] { return prepared.has_value(); }));
            std::optional<LyricsLoadResult> currentResult, writeResult;
            service.load (current, [&] (auto result) { currentResult = std::move (result); });
            expect (pumpUntil ([&] { return entered.load(); }));
            const auto receiveWrite = [&] (auto result) { writeResult = std::move (result); };
            const auto imported = directory.getChildFile ("late-import-" + juce::String (action) + ".lrc");
            expect (imported.replaceWithText ("[00:03]Late imported lyric"));
            if (action == 0) service.importFile (original, imported, receiveWrite);
            else if (action == 1)
            {
                selected.rawText = "[00:04]Late selected lyric";
                service.chooseResult (original, selected, receiveWrite);
            }
            else service.reset (original, receiveWrite);
            release = true;
            expect (pumpUntil ([&] { return writeResult.has_value(); }));
            expect (pumpUntil ([&] { return currentResult.has_value(); }), "The current song must leave its loading state");
            expect (! interrupted.load(), "A confirmed action on another song must not cancel this read");
            if (currentResult)
                expectEquals (currentResult->document.plainText, juce::String ("Network lyric"));
            loaded.reset(); service.load (original, receive);
            if (waitLoaded()) expectEquals (loaded->document.plainText,
                juce::String (action == 0 ? "Late imported lyric" : action == 1 ? "Late selected lyric" : "Original sidecar"));
        }

        beginTest ("Same-track confirmed writes invalidate a delayed network read");
        for (int action = 0; action < 3; ++action)
        {
            std::atomic<bool> entered { false }, interrupted { false };
            const auto localFile = directory.getChildFile ("same-track-" + juce::String (action) + ".wav");
            auto current = track; current.file = localFile;
            LyricsService service (directory.getChildFile ("same-track-write-" + juce::String (action)),
                [&] (const juce::URL&, const LyricsService::Cancelled& cancelled)
                {
                    entered = true;
                    while (! cancelled()) juce::Thread::sleep (1);
                    interrupted = true;
                    return LyricsService::HttpResponse { 200, record(), {} };
                });
            bool staleDelivered = false;
            service.load (current, [&] (auto) { staleDelivered = true; });
            expect (pumpUntil ([&] { return entered.load(); }));
            const auto imported = directory.getChildFile ("same-import-" + juce::String (action) + ".lrc");
            expect (imported.replaceWithText ("[00:05]New imported lyric"));
            expect (localFile.withFileExtension ("lrc").replaceWithText ("Reset sidecar"));
            loaded.reset();
            if (action == 0) service.importFile (current, imported, receive);
            else if (action == 1)
            {
                LyricsSearchResult selected; selected.rawText = "[00:06]New selected lyric";
                service.chooseResult (current, selected, receive);
            }
            else service.reset (current, receive);
            if (waitLoaded()) expectEquals (loaded->document.plainText,
                juce::String (action == 0 ? "New imported lyric" : action == 1 ? "New selected lyric" : "Reset sidecar"));
            expect (interrupted.load());
            expect (! staleDelivered);
        }

        beginTest ("Network errors malformed responses and oversized bodies are visible");
        for (int failure = 0; failure < 3; ++failure)
        {
            LyricsService service (directory.getChildFile ("failure-" + juce::String (failure)),
                [failure] (const juce::URL&, const LyricsService::Cancelled&)
                {
                    if (failure == 0) return LyricsService::HttpResponse { 0, {}, "Offline" };
                    return LyricsService::HttpResponse { 200, failure == 1 ? "{broken" : juce::String::repeatedString ("x", 2 * 1024 * 1024 + 1), {} };
                });
            loaded.reset(); service.load (track, receive);
            if (waitLoaded()) expect (loaded->error.isNotEmpty());
        }
        beginTest ("Embedded text takes precedence over a downloaded cache");
        {
            juce::MemoryOutputStream comments;
            comments.writeInt (0); comments.writeInt (1);
            const juce::String value ("LYRICS=[00:05]Embedded lyric");
            comments.writeInt (static_cast<int> (value.getNumBytesAsUTF8()));
            comments.write (value.toRawUTF8(), value.getNumBytesAsUTF8());
            juce::MemoryOutputStream data;
            data.write ("fLaC", 4); data.writeByte (static_cast<char> (0x84));
            for (int shift = 2; shift >= 0; --shift)
                data.writeByte (static_cast<char> ((comments.getDataSize() >> (shift * 8)) & 0xff));
            data.write (comments.getData(), comments.getDataSize());
            auto embeddedTrack = track;
            embeddedTrack.libraryId = "embedded";
            const auto embeddedCache = directory.getChildFile ("embedded-cache");
            LyricsService service (embeddedCache, http);
            loaded.reset(); service.load (embeddedTrack, receive);
            if (waitLoaded()) expectEquals (loaded->document.plainText, juce::String ("Network lyric"));
            expect (embeddedTrack.file.replaceWithData (data.getData(), data.getDataSize()));
            loaded.reset(); service.load (embeddedTrack, receive);
            if (waitLoaded()) expectEquals (loaded->document.plainText, juce::String ("Embedded lyric"));
            expect (embeddedTrack.file.replaceWithText ("audio placeholder"));
        }

        beginTest ("Source translations and readings survive a cache restart and retain word-timed payload");
        {
            auto remote = track;
            remote.source.kind = TrackSource::Kind::catalog;
            remote.source.provider = "archive";
            remote.source.itemId = "multilingual";
            const auto sourceCache = directory.getChildFile ("multilingual-cache");
            std::atomic<int> sourceRequests { 0 };
            const LyricsBundle bundle {
                juce::String::fromUTF8 ("[00:01]空を見る"),
                juce::String::fromUTF8 ("[00:01.000]仰望天空"),
                "[00:01.00]sora o miru",
                juce::String::fromUTF8 ("[00:01.000]<0,200>空<200,100>を<300,400>見る")
            };
            const auto lookup = [&] (const std::atomic_bool&, LyricsBundle& output)
            { ++sourceRequests; output = bundle; return juce::Result::ok(); };
            const auto verify = [&]
            {
                if (! waitLoaded()) return;
                expect (loaded->state == LyricsLoadResult::State::ready);
                expectEquals (static_cast<int> (loaded->document.lines.size()), 1);
                if (! loaded->document.lines.empty())
                {
                    expectEquals (loaded->document.lines[0].romanization, juce::String ("sora o miru"));
                    expectEquals (loaded->document.lines[0].translation, juce::String::fromUTF8 ("仰望天空"));
                    expectWithinAbsoluteError (loaded->document.lines[0].timeSeconds, 1.0, 0.000001);
                }
            };
            {
                LyricsService service (sourceCache, http);
                loaded.reset();
                service.loadSource (remote, "source-revision-1", std::make_shared<std::atomic_bool> (false), lookup, receive);
                verify();
            }
            const auto saved = juce::JSON::parse (sourceCache.getChildFile (LyricsService::trackKey (remote) + ".cache.json"));
            expectEquals (saved["lxlyric"].toString(), bundle.lxlyric);
            {
                LyricsService service (sourceCache, http);
                expect (service.setOnlineLookupEnabled (false).wasOk());
                loaded.reset();
                service.loadSource (remote, "source-revision-1", std::make_shared<std::atomic_bool> (false), lookup, receive);
                verify();
                expectEquals (sourceRequests.load(), 1);
            }
            auto legacy = saved.clone();
            auto* legacyObject = legacy.getDynamicObject();
            expect (legacyObject != nullptr, "The persisted lyrics cache must contain an object");
            if (legacyObject == nullptr) return;
            legacyObject->setProperty ("version", 1);
            for (auto field : { "tlyric", "rlyric", "lxlyric" }) legacyObject->removeProperty (field);
            const auto cacheFile = sourceCache.getChildFile (LyricsService::trackKey (remote) + ".cache.json");
            expect (cacheFile.replaceWithText (juce::JSON::toString (legacy)));
            {
                LyricsService service (sourceCache, http);
                loaded.reset();
                service.loadSource (remote, "source-revision-1", std::make_shared<std::atomic_bool> (false), lookup, receive);
                if (waitLoaded())
                {
                    expect (! loaded->document.lines.empty());
                    if (! loaded->document.lines.empty())
                        expectEquals (loaded->document.lines.front().text, juce::String::fromUTF8 ("空を見る"));
                }
                expectEquals (sourceRequests.load(), 1);
                expect (service.setOnlineLookupEnabled (true).wasOk());
                beginTest ("Failed online source upgrades retain valid identity-matched cached lyrics");
                const auto oldCache = cacheFile.loadFileAsString();
                std::atomic<int> failedRequests { 0 };
                const auto unavailable = [&] (const std::atomic_bool&, LyricsBundle&)
                { ++failedRequests; return juce::Result::fail ("Source unavailable"); };
                loaded.reset();
                service.loadSource (remote, "source-revision-1", std::make_shared<std::atomic_bool> (false), unavailable, receive);
                if (waitLoaded())
                {
                    expect (loaded->state == LyricsLoadResult::State::ready);
                    expectEquals (loaded->document.plainText, juce::String::fromUTF8 ("空を見る"));
                    expectEquals (loaded->error, juce::String ("Source unavailable"));
                }
                expectEquals (failedRequests.load(), 1);
                expectEquals (cacheFile.loadFileAsString(), oldCache);
                loaded.reset();
                service.loadSource (remote, "source-revision-1", std::make_shared<std::atomic_bool> (false),
                    [] (const std::atomic_bool&, LyricsBundle& output)
                    { output = {}; return juce::Result::ok(); }, receive);
                if (waitLoaded())
                {
                    expect (loaded->state == LyricsLoadResult::State::ready);
                    expectEquals (loaded->document.plainText, juce::String::fromUTF8 ("空を見る"));
                    expect (loaded->error.isNotEmpty());
                }
                expectEquals (cacheFile.loadFileAsString(), oldCache);
                loaded.reset();
                service.loadSource (remote, "source-revision-2", std::make_shared<std::atomic_bool> (false), unavailable, receive);
                if (waitLoaded())
                {
                    expect (loaded->state == LyricsLoadResult::State::ready);
                    expectEquals (loaded->document.sourceLabel, juce::String ("LRCLIB"));
                    expectEquals (loaded->document.plainText, juce::String ("Network lyric"));
                }
                expectEquals (cacheFile.loadFileAsString(), oldCache);
                beginTest ("A recovered source replaces its legacy cache with complete streams");
                loaded.reset();
                service.loadSource (remote, "source-revision-1", std::make_shared<std::atomic_bool> (false), lookup, receive);
                verify();
                expectEquals (sourceRequests.load(), 2);
                const auto upgraded = juce::JSON::parse (cacheFile);
                expectEquals (static_cast<int> (upgraded["version"]), 2);
                expectEquals (upgraded["rlyric"].toString(), bundle.rlyric);
                beginTest ("Explicit source refresh failures retain complete cached translations and the error");
                loaded.reset();
                service.loadSource (remote, "source-revision-1", std::make_shared<std::atomic_bool> (false), unavailable, receive, true);
                verify();
                if (loaded) expectEquals (loaded->error, juce::String ("Source unavailable"));
                expectEquals (failedRequests.load(), 3);
            }
        }
        beginTest ("Catalogue tracks fall back to LRCLIB for missing or empty source lyrics and reuse the result offline");
        {
            auto remote = track;
            remote.file = juce::File {};
            remote.source.kind = TrackSource::Kind::catalog;
            remote.source.provider = "archive";
            remote.source.itemId = "fallback";
            std::atomic<int> metadataCalls { 0 };
            LyricsService service (directory.getChildFile ("catalog-fallback"),
                [&] (const juce::URL& url, const LyricsService::Cancelled&)
                {
                    ++metadataCalls;
                    if (url.getParameterValues()[url.getParameterNames().indexOf ("track_name")] != remote.title)
                        return LyricsService::HttpResponse { 404, {}, {} };
                    return LyricsService::HttpResponse { 200, record(), {} };
                });
            const auto load = [&] (LyricsService::SourceLookup source, bool refresh)
            {
                loaded.reset();
                service.loadSource (remote, "source", std::make_shared<std::atomic_bool> (false),
                                    std::move (source), receive, refresh);
                if (waitLoaded())
                {
                    expect (loaded->state == LyricsLoadResult::State::ready, loaded->error);
                    expect (loaded->error.isEmpty());
                    expectEquals (loaded->document.sourceLabel, juce::String ("LRCLIB"));
                }
            };
            load ({}, false);
            load ([] (const auto&, LyricsBundle&) { return juce::Result::ok(); }, true);
            expect (service.setOnlineLookupEnabled (false).wasOk());
            load ([] (const auto&, LyricsBundle&) { return juce::Result::fail ("Offline"); }, false);
            expectEquals (metadataCalls.load(), 2);
            remote.durationSeconds += 20;
            loaded.reset(); service.load (remote, receive);
            if (waitLoaded()) expect (loaded->state == LyricsLoadResult::State::notFound);
        }
        beginTest ("Translation and reading visibility persist without overwriting online lookup");
        {
            const auto settingsCache = directory.getChildFile ("annotation-settings");
            {
                LyricsService service (settingsCache, http);
                expect (service.isTranslationVisible() && service.isRomanizationVisible());
                expect (service.getFontFamily().isEmpty());
                expect (service.setFontFamily ("Georgia").wasOk());
                expect (service.setTranslationVisible (false).wasOk());
                expect (service.setOnlineLookupEnabled (false).wasOk());
                expect (service.setRomanizationVisible (false).wasOk());
            }
            {
                LyricsService service (settingsCache, http);
                expect (! service.isOnlineLookupEnabled());
                expect (! service.isTranslationVisible() && ! service.isRomanizationVisible());
                expectEquals (service.getFontFamily(), juce::String ("Georgia"));
                expect (service.setTranslationVisible (true).wasOk());
                expect (! service.isOnlineLookupEnabled() && ! service.isRomanizationVisible());
                expectEquals (service.getFontFamily(), juce::String ("Georgia"));
                expect (service.setFontFamily ({}).wasOk());
            }
            {
                LyricsService reopened (settingsCache, http);
                expect (reopened.getFontFamily().isEmpty());
                expect (reopened.isTranslationVisible() && ! reopened.isRomanizationVisible());
                expect (! reopened.isOnlineLookupEnabled());
            }
            const auto legacySettings = settingsCache.getChildFile ("settings.json");
            expect (legacySettings.replaceWithText ("{\"online\":false}"));
            LyricsService legacy (settingsCache, http);
            expect (! legacy.isOnlineLookupEnabled());
            expect (legacy.isTranslationVisible() && legacy.isRomanizationVisible());
            expect (legacy.getFontFamily().isEmpty());
        }
        beginTest ("A failed font preference save retains the applied preference");
        {
            const auto blockedRoot = directory.getChildFile ("font-settings-file");
            expect (blockedRoot.replaceWithText ("A file occupies the cache directory"));
            LyricsService service (blockedRoot, http);
            expect (service.setFontFamily ("Georgia").failed());
            expect (service.getFontFamily().isEmpty());
        }

        beginTest ("Legacy relative appearance preferences remain relative until edited");
        {
            const auto legacyCache = directory.getChildFile ("legacy-appearance");
            expect (legacyCache.createDirectory().wasOk());
            expect (legacyCache.getChildFile ("settings.json").replaceWithText (
                R"({"fontFamily":"Georgia","textScale":1.25,"lineSpacingScale":1.5})"));
            LyricsService legacy (legacyCache, http);
            const auto appearance = legacy.getAppearance();
            expectWithinAbsoluteError (appearance.textScale, 1.25f, 0.001f);
            expectWithinAbsoluteError (appearance.lineSpacingScale, 1.5f, 0.001f);
            expect (! appearance.textSizePoints && ! appearance.lineGapPoints);
        }

        beginTest ("Appearance preferences save atomically, survive visibility updates and reset together");
        {
            const auto appearanceCache = directory.getChildFile ("appearance-settings");
            const LyricsAppearance selected { "Georgia", 1.35f, 1.7f, 31.5f, 12.0f, LyricsAppearance::Blur::subtle };
            {
                LyricsService service (appearanceCache, http);
                expect (service.setAppearance (selected).wasOk());
                expect (service.setTranslationVisible (false).wasOk());
                expect (service.setRomanizationVisible (false).wasOk());
                expect (service.getAppearance() == selected);
            }
            {
                LyricsService service (appearanceCache, http);
                expect (service.getAppearance() == selected);
                const auto savedFile = appearanceCache.getChildFile ("settings.json");
                expect (savedFile.deleteFile());
                expect (savedFile.createDirectory().wasOk());
                expect (savedFile.getChildFile ("occupied").replaceWithText ("retain"));
                expect (service.setAppearance ({}).failed());
                expect (service.getAppearance() == selected, "A failed reset must retain the whole previous appearance");
                expect (savedFile.deleteRecursively());
                expect (service.setAppearance ({}).wasOk());
            }
            LyricsService reopened (appearanceCache, http);
            expect (reopened.getAppearance() == LyricsAppearance {});
            expect (! reopened.isTranslationVisible() && ! reopened.isRomanizationVisible());
        }

        beginTest ("An offline refresh keeps the previously downloaded document");
        {
            auto refreshTrack = track; refreshTrack.libraryId = "refresh";
            const auto refreshCache = directory.getChildFile ("refresh-cache");
            {
                LyricsService service (refreshCache, http);
                loaded.reset(); service.load (refreshTrack, receive);
                waitLoaded();
            }
            LyricsService service (refreshCache, [] (const juce::URL&, const LyricsService::Cancelled&)
                { return LyricsService::HttpResponse { 0, {}, "Offline" }; });
            loaded.reset(); service.load (refreshTrack, receive, true);
            if (waitLoaded())
            {
                expectEquals (loaded->document.plainText, juce::String ("Network lyric"));
                expect (loaded->error.isNotEmpty());
            }
        }

        beginTest ("Instrumental and unsynchronized provider records remain distinct");
        for (const auto instrumental : { false, true })
        {
            LyricsService service (directory.getChildFile (instrumental ? "instrumental" : "plain"),
                [instrumental] (const juce::URL&, const LyricsService::Cancelled&)
                {
                    auto json = juce::JSON::parse (record());
                    auto* object = json.getDynamicObject();
                    object->setProperty ("instrumental", instrumental);
                    object->setProperty ("syncedLyrics", juce::var());
                    if (instrumental) object->setProperty ("plainLyrics", juce::var());
                    return LyricsService::HttpResponse { 200, juce::JSON::toString (json), {} };
                });
            loaded.reset(); service.load (track, receive);
            if (waitLoaded())
            {
                expect (loaded->state == LyricsLoadResult::State::ready);
                expect (loaded->document.instrumental == instrumental);
                expect (! loaded->document.isSynced());
                if (! instrumental) expectEquals (loaded->document.plainText, juce::String ("Network lyric"));
            }
        }

        beginTest ("Invalid identity metadata does not trigger an unconstrained lookup");
        {
            int invalidRequests = 0;
            LyricsService service (directory.getChildFile ("invalid-metadata"),
                [&] (const juce::URL&, const LyricsService::Cancelled&)
                { ++invalidRequests; return LyricsService::HttpResponse { 200, record(), {} }; });
            auto invalid = track; invalid.durationSeconds = 0.0; invalid.album.clear();
            loaded.reset(); service.load (invalid, receive); waitLoaded();
            invalid.durationSeconds = -1.0;
            loaded.reset(); service.load (invalid, receive); waitLoaded();
            invalid.durationSeconds = 120.0; invalid.artist = {};
            loaded.reset(); service.load (invalid, receive); waitLoaded();
            expectEquals (invalidRequests, 0);
        }

        beginTest ("Invalid saved offsets report an error without hiding valid lyrics");
        {
            const auto brokenCache = directory.getChildFile ("broken-offset");
            LyricsService service (brokenCache, http);
            expect (brokenCache.createDirectory().wasOk());
            expect (brokenCache.getChildFile (LyricsService::trackKey (track) + ".offset.json")
                .replaceWithText ("{\"seconds\":\"invalid\"}"));
            loaded.reset(); service.load (track, receive);
            if (waitLoaded())
            {
                expect (loaded->state == LyricsLoadResult::State::ready);
                expect (loaded->error.isNotEmpty());
                expectWithinAbsoluteError (loaded->offsetSeconds, 0.0, 0.00001);
            }
        }

        beginTest ("Confirmed selection survives navigation and reloads after restart");
        {
            const auto chosenCache = directory.getChildFile ("chosen-cache");
            {
                LyricsService service (chosenCache, http);
                LyricsSearchResult selected;
                selected.rawText = "[00:07]Chosen lyric";
                loaded.reset(); service.chooseResult (track, selected, receive);
                service.cancel();
                if (waitLoaded()) expectEquals (loaded->document.plainText, juce::String ("Chosen lyric"));
            }
            LyricsService service (chosenCache, http);
            loaded.reset(); service.load (track, receive, true);
            if (waitLoaded()) expectEquals (loaded->document.plainText, juce::String ("Chosen lyric"));
        }

        beginTest ("Shutdown drains confirmed imports and stable file identity ignores queue IDs");
        {
            auto savedTrack = track; savedTrack.libraryId = {}; savedTrack.fileIdentity = "posix:disk:file";
            auto moved = savedTrack; moved.file = directory.getChildFile ("moved.wav"); moved.id = "new-id";
            expectEquals (LyricsService::trackKey (savedTrack), LyricsService::trackKey (moved));
            expect (import.replaceWithText ("[00:06]Saved before shutdown"));
            const auto shutdownCache = directory.getChildFile ("shutdown-cache");
            {
                LyricsService service (shutdownCache, http);
                service.importFile (savedTrack, import, {});
                service.setTimingOffset (savedTrack, -0.75);
            }
            LyricsService service (shutdownCache, http);
            loaded.reset(); service.load (moved, receive);
            if (waitLoaded())
            {
                expectEquals (loaded->document.plainText, juce::String ("Saved before shutdown"));
                expectWithinAbsoluteError (loaded->offsetSeconds, -0.75, 0.00001);
            }
        }
    }
};
static LyricsServiceTests lyricsServiceTests;
