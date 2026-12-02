#include "lyrics/MetadataLyricsProvider.h"

namespace
{
juce::var song (int id = 1, juce::String title = "Signal", juce::String artist = "Artist A",
                juce::String album = "Collection", int duration = 120000)
{
    auto* record = new juce::DynamicObject();
    record->setProperty ("id", id);
    record->setProperty ("name", title);
    record->setProperty ("duration", duration);
    auto* credit = new juce::DynamicObject();
    credit->setProperty ("name", artist);
    record->setProperty ("artists", juce::Array<juce::var> { juce::var (credit) });
    auto* release = new juce::DynamicObject();
    release->setProperty ("name", album);
    record->setProperty ("album", juce::var (release));
    return juce::var (record);
}

juce::String searchResponse (juce::Array<juce::var> songs)
{
    auto* result = new juce::DynamicObject();
    result->setProperty ("songs", songs);
    auto* response = new juce::DynamicObject();
    response->setProperty ("code", 200);
    response->setProperty ("result", juce::var (result));
    return juce::JSON::toString (juce::var (response));
}

juce::String lyricsResponse (juce::String lyric = "[00:01.000]Synthetic words", juce::String yrc = {},
                             juce::String translation = {}, juce::String romanization = {})
{
    auto* response = new juce::DynamicObject();
    response->setProperty ("code", 200);
    const auto add = [&] (const char* key, const juce::String& text)
    {
        auto* stream = new juce::DynamicObject();
        stream->setProperty ("lyric", text);
        response->setProperty (key, juce::var (stream));
    };
    add ("lrc", lyric); add ("yrc", yrc); add ("tlyric", translation); add ("romalrc", romanization);
    return juce::JSON::toString (juce::var (response));
}

struct Fixture
{
    TrackItem track;
    LyricsBundle bundle;
    int calls = 0;
    juce::String search = searchResponse ({ song() });
    juce::String lyrics = lyricsResponse();
    juce::String selectedId, query;
    Fixture()
    {
        track.title = "Signal";
        track.artist = "Artist A";
        track.album = "Collection";
        track.durationSeconds = 120.0;
    }
    juce::Result run()
    {
        return findMetadataLyrics (track, [&] (const juce::URL& url, const LyricsService::Cancelled&)
        {
            ++calls;
            const auto parameter = [&] (const juce::String& name)
            {
                return url.getParameterValues()[url.getParameterNames().indexOf (name)];
            };
            if (url.getSubPath() == "api/search/get")
            {
                query = parameter ("s");
                return LyricsService::HttpResponse { 200, search, {} };
            }
            selectedId = parameter ("id");
            return LyricsService::HttpResponse { 200, lyrics, {} };
        }, [] { return false; }, bundle);
    }
};
}

class MetadataLyricsProviderTests final : public juce::UnitTest
{
public:
    MetadataLyricsProviderTests() : UnitTest ("MetadataLyricsProvider", "lyrics") {}
    void runTest() override
    {
        beginTest ("Metadata lookup returns all synchronized streams using encoded song metadata");
        {
            Fixture f;
            f.track.title = "Signal & Echo";
            f.search = searchResponse ({ song (1, f.track.title) });
            f.lyrics = lyricsResponse ("[00:01.000]Synthetic words", {},
                juce::String::fromUTF8 ("[00:01.000]译文"), "[00:01.000]yi wen");
            expect (f.run().wasOk());
            expectEquals (f.query, juce::String ("Signal & Echo Artist A"));
            expectEquals (f.calls, 2);
            LyricsDocument document;
            expect (parseLyricsBundle (f.bundle, document).wasOk());
            expectEquals (static_cast<int> (document.lines.size()), 1);
            if (! document.lines.empty())
            {
                expectEquals (document.lines[0].text, juce::String ("Synthetic words"));
                expectEquals (document.lines[0].translation, juce::String::fromUTF8 ("译文"));
                expectEquals (document.lines[0].romanization, juce::String ("yi wen"));
            }
        }

        beginTest ("Structured credits become readable timed text while the lyric body remains intact");
        {
            Fixture f;
            f.lyrics = lyricsResponse (juce::String::fromUTF8 (
                "{\"t\":0,\"c\":[{\"tx\":\"作词: \"},{\"tx\":\"Writer A\",\"li\":\"ignored link\",\"or\":1},{\"tx\":\" / Writer B\"}]}\n"
                "{\"t\":719,\"c\":[{\"tx\":\"作曲: Composer C\"}]}\n"
                "[00:01.000]Synthetic words"), {}, "[00:01.000]Translated words");
            expect (f.run().wasOk());
            LyricsDocument document;
            expect (parseLyricsBundle (f.bundle, document).wasOk());
            expectEquals (static_cast<int> (document.lines.size()), 3);
            expect (document.untimedOriginal.isEmpty());
            if (document.lines.size() == 3)
            {
                expectEquals (document.lines[0].text, juce::String::fromUTF8 ("作词: Writer A / Writer B"));
                expectWithinAbsoluteError (document.lines[0].timeSeconds, 0.0, 0.00001);
                expectEquals (document.lines[1].text, juce::String::fromUTF8 ("作曲: Composer C"));
                expectWithinAbsoluteError (document.lines[1].timeSeconds, 0.719, 0.00001);
                expectEquals (document.lines[2].text, juce::String ("Synthetic words"));
                expectWithinAbsoluteError (document.lines[2].timeSeconds, 1.0, 0.00001);
                expectEquals (document.lines[2].translation, juce::String ("Translated words"));
            }
        }

        beginTest ("YRC credits stay readable and metadata alone does not replace original lyrics");
        for (const bool wordTimed : { false, true })
        {
            Fixture f;
            juce::String yrc = "{\"t\":0,\"c\":[{\"tx\":\"Composer: Example\"}]}";
            if (wordTimed) yrc += "\n[1000,400](1000,400,0)Synthetic words";
            f.lyrics = lyricsResponse ("[00:01.000]Synthetic words", yrc);
            expect (f.run().wasOk());
            LyricsDocument document;
            expect (parseLyricsBundle (f.bundle, document).wasOk());
            expectEquals (static_cast<int> (document.lines.size()), wordTimed ? 2 : 1);
            expect (document.untimedOriginal.isEmpty());
            if (! document.lines.empty())
            {
                expectEquals (document.lines.back().text, juce::String ("Synthetic words"));
                expectEquals (static_cast<int> (document.lines.back().words.size()), wordTimed ? 1 : 0);
            }
            if (wordTimed && document.lines.size() == 2)
                expectEquals (document.lines.front().text, juce::String ("Composer: Example"));
        }

        beginTest ("Malformed structured credits report failure without discarding errors or returning partial lyrics");
        for (const auto& credit : { juce::String ("{broken JSON"),
             juce::String ("{\"t\":0,\"c\":[{\"tx\":123}]}"),
             juce::String ("{\"t\":-1,\"c\":[{\"tx\":\"Writer\"}]}"),
             juce::String ("{\"t\":0,\"c\":\"Writer\"}") })
        {
            Fixture f; f.lyrics = lyricsResponse (credit + "\n[00:01.000]Synthetic words");
            expect (f.run().failed()); expect (f.bundle.lyric.isEmpty());
        }

        beginTest ("Wrong artist, recording version and duration never fetch lyrics");
        for (const auto& candidate : { song (1, "Signal", "Artist AB"), song (1, "Signal (Live)"),
                                      song (1, "Signal", "Artist A", "Collection", 123001) })
        {
            Fixture f; f.search = searchResponse ({ candidate });
            expect (f.run().wasOk()); expectEquals (f.calls, 1); expect (f.bundle.lyric.isEmpty());
        }
        {
            Fixture f; f.track.title = "Signal (Live)";
            expect (f.run().wasOk()); expectEquals (f.calls, 1); expect (f.bundle.lyric.isEmpty());
        }

        beginTest ("Exact album ranks ahead of another release and closest duration resolves candidates");
        {
            Fixture f;
            f.search = searchResponse ({ song (1, "Signal", "Artist A", "Other", 120000),
                                        song (2, "Signal", "Artist A", "Collection", 121000),
                                        song (3, "Signal", "Artist A", "Collection", 120100) });
            expect (f.run().wasOk()); expectEquals (f.selectedId, juce::String ("3"));
        }

        beginTest ("Equivalent recordings are ambiguous and duplicate IDs are a single candidate");
        {
            Fixture f; f.search = searchResponse ({ song (1), song (2, "Signal", "Artist A", "Collection", 120100) });
            expect (f.run().wasOk()); expectEquals (f.calls, 1); expect (f.bundle.lyric.isEmpty());
        }
        {
            Fixture f; f.search = searchResponse ({ song (1), song (1) });
            expect (f.run().wasOk()); expectEquals (f.calls, 2);
        }

        beginTest ("Unknown duration requires a known matching album");
        for (const auto& album : { juce::String ("Collection"), juce::String ("Other"), juce::String() })
        {
            Fixture f; f.track.durationSeconds = 0.0; f.track.album = album;
            expect (f.run().wasOk());
            expectEquals (f.calls, album == "Collection" ? 2 : 1);
        }

        beginTest ("Artist arrays and partial collaboration credits need album and duration corroboration");
        {
            Fixture f;
            f.track.artists = { "Artist A", "Artist B" };
            f.track.artist = "Display credit";
            expect (f.run().wasOk()); expectEquals (f.query, juce::String ("Signal Artist A"));
            expectEquals (f.calls, 2);
        }
        {
            Fixture f; f.track.artists = { "Artist A", "Artist B" }; f.track.album = "Other";
            expect (f.run().wasOk()); expectEquals (f.calls, 1);
        }

        beginTest ("YRC keeps absolute word timing, explicit duration, multilingual text and spaces");
        {
            Fixture f;
            f.lyrics = lyricsResponse (juce::String::fromUTF8 ("[00:15.579]你 好 world\n[00:20.899]Next line"),
                juce::String::fromUTF8 ("{\"t\":0,\"c\":[]}\n[15560,3960](15560,410,0)你 (15970,320,0)好 (16400,600,0)world\n"
                "[21250,1000](21250,400,0)Next (21700,550,0)line"),
                juce::String::fromUTF8 ("[00:15.579]你好世界\n[00:20.899]下一行"), "[00:15.579]ni hao world");
            expect (f.run().wasOk());
            LyricsDocument document;
            expect (parseLyricsBundle (f.bundle, document).wasOk());
            expectEquals (static_cast<int> (document.lines.size()), 2);
            if (document.lines.size() == 2)
            {
                const auto& line = document.lines[0];
                expectWithinAbsoluteError (line.timeSeconds, 15.56, 0.00001);
                expectEquals (line.text, juce::String::fromUTF8 ("你 好 world"));
                expectEquals (line.translation, juce::String::fromUTF8 ("你好世界"));
                expectEquals (line.romanization, juce::String ("ni hao world"));
                expectEquals (static_cast<int> (line.words.size()), 3);
                if (line.words.size() == 3)
                {
                    expectWithinAbsoluteError (line.words[0].startSeconds, 15.56, 0.00001);
                    expectWithinAbsoluteError (line.words[0].endSeconds, 15.97, 0.00001);
                    expectWithinAbsoluteError (line.words[2].startSeconds, 16.4, 0.00001);
                    expectWithinAbsoluteError (line.words[2].endSeconds, 17.0, 0.00001);
                    expectEquals (line.text.substring (line.words[2].characters.getStart(), line.words[2].characters.getEnd()),
                                  juce::String ("world"));
                }
                expectWithinAbsoluteError (document.lines[1].timeSeconds, 21.25, 0.00001);
                expectEquals (document.lines[1].translation, juce::String::fromUTF8 ("下一行"));
            }
        }

        beginTest ("Ambiguous auxiliary lines retain their original timing");
        {
            Fixture f;
            f.lyrics = lyricsResponse ("[00:01.000]Repeat\n[00:02.000]Repeat",
                "[1100,100](1100,100,0)Repeat\n[2100,100](2100,100,0)Repeat",
                "[00:01.000]First translation\n[00:02.000]Second translation");
            expect (f.run().wasOk());
            LyricsDocument translation;
            expect (parseLyrics (f.bundle.tlyric, translation).wasOk());
            expectEquals (static_cast<int> (translation.lines.size()), 2);
            if (translation.lines.size() == 2)
            {
                expectWithinAbsoluteError (translation.lines[0].timeSeconds, 1.0, 0.00001);
                expectWithinAbsoluteError (translation.lines[1].timeSeconds, 2.0, 0.00001);
            }
        }

        beginTest ("Malformed service responses and invalid YRC fail without partial output");
        for (const auto& body : { juce::String ("not JSON"), juce::String ("{\"code\":200}"),
                                 juce::String ("{\"code\":500}") })
        {
            Fixture f; f.search = body;
            expect (f.run().failed()); expect (f.bundle.lyric.isEmpty());
        }
        for (const auto& yrc : { juce::String ("[1000,100](900,100,0)Earlier"),
                                juce::String ("[1000,100]Missing tokens"),
                                juce::String ("[99999999999999,1](1000,1,0)Overflow") })
        {
            Fixture f; f.lyrics = lyricsResponse ("[00:01]Original", yrc);
            expect (f.run().failed()); expect (f.bundle.lyric.isEmpty());
        }
        {
            Fixture f; f.lyrics = "{\"code\":200,\"lrc\":{\"lyric\":123}}";
            expect (f.run().failed()); expect (f.bundle.lyric.isEmpty());
        }

        beginTest ("Empty results and unavailable lyrics produce an empty successful result");
        for (const auto& body : { searchResponse ({}), juce::String ("{\"code\":200,\"result\":{\"songCount\":0}}") })
        {
            Fixture f; f.search = body;
            expect (f.run().wasOk()); expectEquals (f.calls, 1); expect (f.bundle.lyric.isEmpty());
        }
        {
            Fixture f; f.lyrics = "{\"code\":200,\"nolyric\":true}";
            expect (f.run().wasOk()); expect (f.bundle.lyric.isEmpty());
        }

        beginTest ("Transport failures and cancellation at each request boundary propagate");
        for (int failAt = 1; failAt <= 2; ++failAt)
        {
            Fixture f;
            const auto status = findMetadataLyrics (f.track, [&] (const juce::URL&, const LyricsService::Cancelled&)
            {
                if (++f.calls == failAt) return LyricsService::HttpResponse { 0, {}, "Offline" };
                return LyricsService::HttpResponse { 200, f.search, {} };
            }, [] { return false; }, f.bundle);
            expect (status.failed()); expectEquals (status.getErrorMessage(), juce::String ("Offline"));
            expectEquals (f.calls, failAt); expect (f.bundle.lyric.isEmpty());
        }
        for (int cancelAt = 0; cancelAt <= 2; ++cancelAt)
        {
            Fixture f; bool stop = cancelAt == 0;
            const auto status = findMetadataLyrics (f.track, [&] (const juce::URL&, const LyricsService::Cancelled& cancelled)
            {
                ++f.calls;
                stop = f.calls == cancelAt;
                expect (cancelled() == stop);
                return LyricsService::HttpResponse { 200, f.calls == 1 ? f.search : f.lyrics, {} };
            }, [&] { return stop; }, f.bundle);
            expect (status.failed()); expectEquals (f.calls, cancelAt); expect (f.bundle.lyric.isEmpty());
        }
    }
};
static MetadataLyricsProviderTests metadataLyricsProviderTests;
