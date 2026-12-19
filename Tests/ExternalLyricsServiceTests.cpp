#include "lyrics/LyricsService.h"
#include <juce_events/juce_events.h>
#include <optional>

class ExternalLyricsServiceTests final : public juce::UnitTest
{
public:
    ExternalLyricsServiceTests() : UnitTest ("ExternalLyricsService", "lyrics") {}
    void runTest() override
    {
        beginTest ("An enabled extension supplies timed lyrics offline until its configuration changes");
        const auto root = juce::File::getSpecialLocation (juce::File::tempDirectory)
            .getNonexistentChildFile ("moonwake-external-lyrics", "");
        expect (root.createDirectory().wasOk());
        juce::ScopeGuard cleanup ([&] { root.deleteRecursively(); });
        TrackItem track;
        track.id = track.fileIdentity = "system:example.player|track";
        track.title = "Song"; track.artist = "Artist"; track.album = "Album"; track.durationSeconds = 120;
        std::optional<LyricsLoadResult> result;
        const auto receive = [&] (LyricsLoadResult value) { result = std::move (value); };
        const auto wait = [&]
        {
            const auto end = juce::Time::getMillisecondCounterHiRes() + 3000;
            while (! result && juce::Time::getMillisecondCounterHiRes() < end)
                juce::MessageManager::getInstance()->runDispatchLoopUntil (5);
            expect (result.has_value());
            return result.has_value();
        };
        std::atomic<int> requests { 0 }, sourceCalls { 0 };
        auto flag = std::make_shared<std::atomic_bool> (false);
        const auto offline = [&] (const juce::URL&, const LyricsService::Cancelled&)
        {
            ++requests;
            return LyricsService::HttpResponse { 0, {}, "Unexpected network lookup" };
        };
        const LyricsService::SourceLookup extension = [&] (const std::atomic_bool&, LyricsBundle& bundle)
        {
            ++sourceCalls;
            bundle.lyric = "[00:01]<00:01>Source <00:02>words<00:03>";
            return juce::Result::ok();
        };
        const LyricsService::SourceLookup noSource = [&] (const std::atomic_bool&, LyricsBundle&)
            { ++sourceCalls; return juce::Result::ok(); };
        using Source = LyricsService::SystemSource;
        using Lookup = LyricsService::SourceLookup;
        std::atomic<int> systemCalls { 0 };
        const Lookup player = [&] (const std::atomic_bool&, LyricsBundle& bundle)
        {
            ++systemCalls;
            bundle.lyric = "[00:01]Player text";
            bundle.tlyric = "[00:01]Translation";
            return juce::Result::ok();
        };
        const auto load = [&] (LyricsService& service, const Lookup& source, const Lookup& system, bool refresh = false)
        {
            result.reset();
            service.loadSource (track, "extension", std::make_shared<std::atomic_bool> (false), source, receive,
                                refresh, LyricsService::Lookup::externalMedia, system);
            return wait();
        };

        const auto cache = root.getChildFile ("offline");
        {
            LyricsService service (cache, offline);
            if (load (service, extension, player))
            {
                expect (result->state == LyricsLoadResult::State::ready, result->error);
                expect (! result->document.lines.empty());
                if (! result->document.lines.empty()) expectEquals (static_cast<int> (result->document.lines[0].words.size()), 2);
            }
            expect (service.setOnlineLookupEnabled (false).wasOk());
        }
        {
            LyricsService service (cache, offline);
            if (load (service, extension, player)) expect (result->state == LyricsLoadResult::State::ready);
            expectEquals (systemCalls.load(), 0);
            result.reset();
            service.loadSource (track, "disabled-extension", flag, noSource, receive, false, LyricsService::Lookup::externalMedia, player);
            if (wait()) expect (result->document.plainText == "Player text");
            expectEquals (systemCalls.load(), 1);
            expectEquals (requests.load(), 0);
            expectEquals (sourceCalls.load(), 1);
        }

        beginTest ("Selected extensions and imported lyrics precede LRCLIB");
        requests = sourceCalls = systemCalls = 0;
        {
            LyricsService service (root.getChildFile ("extension"), offline);
            if (load (service, extension, player)) expect (result->document.sourceLabel == "Music source");
            expectEquals (requests.load(), 0);
            const auto file = root.getChildFile ("override.lrc");
            expect (file.replaceWithText ("[00:02]My lyric"));
            result.reset(); service.importFile (track, file, receive); wait();
            result.reset(); flag = std::make_shared<std::atomic_bool> (false);
            service.loadSource (track, "changed-extension", flag, noSource, receive, true, LyricsService::Lookup::externalMedia);
            if (wait()) expectEquals (result->document.plainText, juce::String ("My lyric"));
            expectEquals (requests.load(), 0);
            result.reset(); service.reset (track, receive, LyricsService::Lookup::externalMedia);
            if (wait()) expect (result->error.isEmpty());
            expectEquals (requests.load(), 0, "External reset leaves lookup to the external source chain");
            result.reset(); flag = std::make_shared<std::atomic_bool> (false);
            service.loadSource (track, "extension", flag, extension, receive, false, LyricsService::Lookup::externalMedia);
            if (wait()) expectEquals (result->document.sourceLabel, juce::String ("Music source"));
            expectEquals (requests.load(), 0);
        }

        beginTest ("An extension miss goes directly to LRCLIB without contacting another service");
        result.reset(); requests = 0; flag = std::make_shared<std::atomic_bool> (false);
        {
            LyricsService service (root.getChildFile ("fallback"), [&] (const juce::URL& url, const LyricsService::Cancelled&)
            {
                ++requests;
                if (url.getDomain() != "lrclib.net" || url.getSubPath() != "api/get")
                    return LyricsService::HttpResponse { 0, {}, "Unexpected lyrics service" };
                return LyricsService::HttpResponse { 200,
                    R"({"id":42,"trackName":"Song","artistName":"Artist","albumName":"Album","duration":120,"syncedLyrics":"[00:01]Fallback"})", {} };
            });
            service.loadSource (track, "empty", flag, noSource, receive, false, LyricsService::Lookup::externalMedia, player);
            if (wait())
            {
                expect (result->state == LyricsLoadResult::State::ready, result->error);
                expectEquals (result->document.sourceLabel, juce::String ("LRCLIB"));
            }
            expectEquals (requests.load(), 1);
            expectEquals (systemCalls.load(), 0);
        }

        beginTest ("Automatic uses fresh player lyrics after misses, network errors and disabled online lookup");
        {
            const auto storage = root.getChildFile ("system-fallback");
            requests = sourceCalls = 0;
            bool unavailable = false;
            LyricsService service (storage, [&] (const juce::URL& url, const LyricsService::Cancelled&)
            {
                ++requests;
                if (unavailable) return LyricsService::HttpResponse { 0, {}, "Offline" };
                if (url.getSubPath() == "api/search") return LyricsService::HttpResponse { 200, "[]", {} };
                return LyricsService::HttpResponse { 404, {}, {} };
            });
            expect (service.getSystemSource() == Source::automatic);
            service.setTimingOffset (track, 0.75);
            if (load (service, noSource, player))
            {
                expect (result->state == LyricsLoadResult::State::ready && result->error.isEmpty());
                expect (result->document.sourceLabel == "System player" && result->document.isSynced()
                        && result->document.lines.front().translation == "Translation");
                expectWithinAbsoluteError (result->offsetSeconds, 0.75, 0.0001);
            }
            expect (requests.load() >= 3);
            unavailable = true;
            if (load (service, noSource, player))
                expect (result->state == LyricsLoadResult::State::ready && result->error.isEmpty());
            const auto before = requests.load();
            expect (service.setOnlineLookupEnabled (false).wasOk());
            if (load (service, noSource, player)) expect (result->document.plainText == "Player text");
            expectEquals (systemCalls.load(), 3);
            expectEquals (sourceCalls.load(), 2);
            expectEquals (requests.load(), before);
            if (load (service, noSource, {})) expect (result->state == LyricsLoadResult::State::notFound);
            const auto files = storage.findChildFiles (juce::File::findFiles, false);
            expect (files.size() == 2 && files.contains (storage.getChildFile ("settings.json"))
                    && files.contains (storage.getChildFile (LyricsService::trackKey (track) + ".offset.json")));
        }

        beginTest ("Explicit providers isolate the cache, extension and network and keep song overrides recoverable");
        const auto selectedCache = root.getChildFile ("selected-source");
        requests = sourceCalls = systemCalls = 0;
        std::atomic<int> lrclibCalls { 0 };
        const auto providers = [&] (const juce::URL& url, const LyricsService::Cancelled& stop)
        {
            if (url.getDomain() == "lrclib.net")
            {
                ++lrclibCalls;
                return LyricsService::HttpResponse { 200,
                    R"({"trackName":"Song","artistName":"Artist","albumName":"Album","duration":120,"plainLyrics":"Library text"})", {} };
            }
            return offline (url, stop);
        };
        {
            LyricsService service (selectedCache, providers);
            const auto imported = root.getChildFile ("selection.lrc");
            expect (imported.replaceWithText ("[00:02]Imported text"));
            result.reset();
            service.importFile (track, imported, receive);
            if (wait()) expect (result->state == LyricsLoadResult::State::ready);
            expect (service.setSystemSource (Source::external).wasOk());
            if (load (service, extension, player)) expect (result->document.sourceLabel == "Music source");
            expect (service.setSystemSource (Source::lrclib).wasOk());
            if (load (service, noSource, player)) expect (result->document.plainText == "Library text");
            expect (service.setSystemSource (Source::system).wasOk());
            if (load (service, noSource, player, true)) expect (result->document.plainText == "Player text");
            expect (service.setTranslationVisible (false).wasOk());
        }
        {
            LyricsService service (selectedCache, providers);
            expect (service.getSystemSource() == Source::system && ! service.isTranslationVisible());
            if (load (service, noSource, player)) expect (result->document.plainText == "Player text");
            const Lookup missing = [] (const std::atomic_bool&, LyricsBundle&) { return juce::Result::ok(); };
            if (load (service, noSource, missing))
                expect (result->state == LyricsLoadResult::State::notFound && result->error.isNotEmpty());
            const Lookup permission = [] (const std::atomic_bool&, LyricsBundle&) { return juce::Result::fail ("Permission required"); };
            if (load (service, noSource, permission))
                expect (result->state == LyricsLoadResult::State::invalid && result->error == "Permission required");
            std::optional<LyricsSearchResponse> search;
            service.search (track, {}, [&] (auto response) { search = std::move (response); });
            const auto end = juce::Time::getMillisecondCounterHiRes() + 3000;
            while (! search && juce::Time::getMillisecondCounterHiRes() < end)
                juce::MessageManager::getInstance()->runDispatchLoopUntil (5);
            expect (search && search->results.empty() && search->error.isNotEmpty());
            expect (service.setSystemSource (Source::automatic).wasOk());
            if (load (service, noSource, player)) expect (result->document.plainText == "Imported text");
            expect (service.setOnlineLookupEnabled (false).wasOk());
            expect (service.setSystemSource (Source::lrclib).wasOk());
            if (load (service, noSource, player)) expect (result->document.plainText == "Library text");
            expectEquals (sourceCalls.load(), 1);
            expectEquals (requests.load(), 0);
            expectEquals (lrclibCalls.load(), 1);
            expectEquals (systemCalls.load(), 2);
        }

        beginTest ("LRCLIB keeps the selected recording ahead of its cached automatic match after restart");
        {
            LyricsService service (selectedCache, providers);
            expect (service.getSystemSource() == Source::lrclib);
            LyricsSearchResult choice;
            choice.rawText = "[00:02]Chosen text";
            result.reset();
            service.chooseResult (track, choice, receive);
            if (wait()) expect (result->state == LyricsLoadResult::State::ready);
        }
        {
            LyricsService service (selectedCache, providers);
            expect (service.getSystemSource() == Source::lrclib);
            if (load (service, noSource, player, true)) expect (result->document.plainText == "Chosen text");
            expectEquals (lrclibCalls.load(), 1);
        }

        beginTest ("Extensions alone never fall back to the network or player on a miss or failure");
        {
            requests = sourceCalls = systemCalls = 0;
            LyricsService service (root.getChildFile ("external-only"), [&] (const auto&, const auto&)
            {
                ++requests;
                return LyricsService::HttpResponse { 404, {}, {} };
            });
            expect (service.setSystemSource (Source::external).wasOk());
            if (load (service, noSource, player)) expect (result->state == LyricsLoadResult::State::notFound);
            expectEquals (sourceCalls.load(), 1);
            const Lookup failed = [] (const auto&, LyricsBundle&) { return juce::Result::fail ("Extension offline"); };
            if (load (service, failed, player))
                expect (result->state != LyricsLoadResult::State::ready && result->error.isNotEmpty());
            expectEquals (requests.load(), 0);
            expectEquals (systemCalls.load(), 0);
            expect (service.setSystemSource (Source::system).wasOk());
            service.setTimingOffset (track, -0.25);
            result.reset();
            service.reset (track, receive);
            if (wait())
            {
                expect (result->error.isEmpty());
                expectWithinAbsoluteError (result->offsetSeconds, -0.25, 0.0001);
            }
            if (load (service, noSource, player)) expectWithinAbsoluteError (result->offsetSeconds, -0.25, 0.0001);
            expectEquals (requests.load(), 0);
            const TrackItem local { root.getChildFile ("song.wav"), "Local", 120 };
            expect (local.file.withFileExtension ("lrc").replaceWithText ("[00:01]Local text"));
            result.reset();
            service.load (local, receive);
            if (wait()) expect (result->document.plainText == "Local text");
        }

        beginTest ("Changing source or song cancels an in-flight player read and drops its late result");
        for (const bool changeSong : { false, true })
        {
            LyricsService service (root.getChildFile ("cancel"), providers);
            expect (service.setSystemSource (Source::system).wasOk());
            juce::WaitableEvent entered, release;
            bool delivered = false;
            flag = std::make_shared<std::atomic_bool> (false);
            service.loadSource (track, "extension", flag, noSource, [&] (auto) { delivered = true; },
                false, LyricsService::Lookup::externalMedia, [&] (const auto&, LyricsBundle& output)
                {
                    entered.signal();
                    release.wait (3000);
                    output.lyric = "Stale result";
                    return juce::Result::ok();
                });
            expect (entered.wait (3000));
            if (changeSong) track.id = track.fileIdentity = "system:example.player|next";
            else expect (service.setSystemSource (Source::lrclib).wasOk() && flag->load());
            result.reset();
            service.loadSource (track, "extension", std::make_shared<std::atomic_bool> (false),
                                noSource, receive, false, LyricsService::Lookup::externalMedia, player);
            expect (flag->load());
            release.signal();
            if (wait()) expect (result->document.plainText == (changeSong ? "Player text" : "Library text"));
            expect (! delivered);
        }

        beginTest ("Corrected metadata invalidates extension lyrics under a stable external media identity");
        result.reset(); flag = std::make_shared<std::atomic_bool> (false);
        {
            LyricsService service (root.getChildFile ("correction"), offline);
            int calls = 0;
            const auto lookup = [&] (const std::atomic_bool&, LyricsBundle& bundle)
            {
                ++calls;
                bundle.lyric = "[00:01]" + track.title;
                return juce::Result::ok();
            };
            service.loadSource (track, "source", flag, lookup, receive, false, LyricsService::Lookup::externalMedia);
            wait();
            track.title = "Corrected title";
            result.reset(); flag = std::make_shared<std::atomic_bool> (false);
            service.loadSource (track, "source", flag, lookup, receive, false, LyricsService::Lookup::externalMedia);
            if (wait()) expectEquals (result->document.plainText, track.title);
            expectEquals (calls, 2);
        }
    }
};
static ExternalLyricsServiceTests externalLyricsServiceTests;
