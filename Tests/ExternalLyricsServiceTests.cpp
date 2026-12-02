#include "lyrics/LyricsService.h"
#include <juce_events/juce_events.h>
#include <optional>

class ExternalLyricsServiceTests final : public juce::UnitTest
{
public:
    ExternalLyricsServiceTests() : UnitTest ("ExternalLyricsService", "lyrics") {}
    void runTest() override
    {
        beginTest ("Every external player can obtain timed lyrics from the metadata provider and reuse them offline");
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
        const auto native = [&] (const juce::URL& url, const LyricsService::Cancelled&)
        {
            ++requests;
            if (url.getSubPath().contains ("search/get"))
                return LyricsService::HttpResponse { 200,
                    R"({"code":200,"result":{"songs":[{"id":123,"name":"Song","artists":[{"name":"Artist"}],"album":{"name":"Album"},"duration":120000}]}})", {} };
            return LyricsService::HttpResponse { 200,
                R"({"code":200,"lrc":{"lyric":"[00:01]Hello world"},"yrc":{"lyric":"[1000,900](1000,500,0)Hello (1500,400,0)world"}})", {} };
        };
        const LyricsService::SourceLookup noSource = [&] (const std::atomic_bool&, LyricsBundle&)
            { ++sourceCalls; return juce::Result::ok(); };

        const auto cache = root.getChildFile ("native");
        {
            LyricsService service (cache, native);
            service.loadSource (track, "sources-v1", flag, noSource, receive, false, LyricsService::Lookup::externalMedia);
            if (wait())
            {
                expect (result->state == LyricsLoadResult::State::ready, result->error);
                expectEquals (result->document.sourceLabel, juce::String ("NetEase Music"));
                expect (! result->document.lines.empty());
                if (! result->document.lines.empty()) expectEquals (static_cast<int> (result->document.lines[0].words.size()), 2);
            }
            expectEquals (requests.load(), 2);
            expect (service.setOnlineLookupEnabled (false).wasOk());
        }
        result.reset(); flag = std::make_shared<std::atomic_bool> (false);
        {
            LyricsService service (cache, native);
            service.loadSource (track, "sources-v1", flag, noSource, receive, false, LyricsService::Lookup::externalMedia);
            if (wait()) expect (result->state == LyricsLoadResult::State::ready);
            expectEquals (requests.load(), 2);
            expectEquals (sourceCalls.load(), 1);
        }

        beginTest ("Selected extension lyrics and imported overrides precede metadata lookup");
        result.reset(); requests = 0; flag = std::make_shared<std::atomic_bool> (false);
        {
            LyricsService service (root.getChildFile ("extension"), native);
            const auto source = [] (const std::atomic_bool&, LyricsBundle& bundle)
            {
                bundle.lyric = "[00:01]<00:01>Source <00:02>words<00:03>";
                return juce::Result::ok();
            };
            service.loadSource (track, "chosen-extension", flag, source, receive, false, LyricsService::Lookup::externalMedia);
            if (wait()) expectEquals (result->document.sourceLabel, juce::String ("Music source"));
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
            service.loadSource (track, "chosen-extension", flag, source, receive, false, LyricsService::Lookup::externalMedia);
            if (wait()) expectEquals (result->document.sourceLabel, juce::String ("Music source"));
            expectEquals (requests.load(), 0);
        }

        beginTest ("A metadata provider miss falls back to LRCLIB without presenting an empty-source error");
        result.reset(); requests = 0; flag = std::make_shared<std::atomic_bool> (false);
        {
            LyricsService service (root.getChildFile ("fallback"), [&] (const juce::URL& url, const LyricsService::Cancelled&)
            {
                ++requests;
                if (url.getDomain() == "music.163.com")
                    return LyricsService::HttpResponse { 200, R"({"code":200,"result":{"songs":[]}})", {} };
                return LyricsService::HttpResponse { 200,
                    R"({"id":42,"trackName":"Song","artistName":"Artist","albumName":"Album","duration":120,"syncedLyrics":"[00:01]Fallback"})", {} };
            });
            service.loadSource (track, "empty", flag, noSource, receive, false, LyricsService::Lookup::externalMedia);
            if (wait())
            {
                expect (result->state == LyricsLoadResult::State::ready, result->error);
                expectEquals (result->document.sourceLabel, juce::String ("LRCLIB"));
            }
            expect (requests.load() >= 2);
        }

        beginTest ("Corrected metadata invalidates extension lyrics under a stable external media identity");
        result.reset(); flag = std::make_shared<std::atomic_bool> (false);
        {
            LyricsService service (root.getChildFile ("correction"), native);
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
