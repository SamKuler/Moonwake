#include "playlist/SpotifyPlaylistFile.h"
#include "playlist/PlaylistFile.h"

#include <string>
#include <vector>

namespace
{
class SpotifyPlaylistFileTests final : public juce::UnitTest
{
public:
    SpotifyPlaylistFileTests() : UnitTest ("SpotifyPlaylistFile", "playlist") {}

    void runTest() override
    {
        struct Row
        {
            size_t number;
            juce::String title, artist, album;
        };
        struct Playlist
        {
            juce::String name;
            std::vector<Row> rows;
        };
        std::vector<Playlist> playlists;
        const auto read = [&] (std::string_view json)
        {
            return readSpotifyPlaylistRows (json,
                [&] (const juce::String& name) { playlists.push_back ({ name, {} }); },
                [&] (size_t row, const juce::String& title, const juce::String& artist, const juce::String& album)
                {
                    playlists.back().rows.push_back ({ row, title, artist, album });
                });
        };

        beginTest ("Spotify Account data retains playlist groups, row order and duplicate tracks");
        const auto error = read (R"json({"playlists":[
            {"name":"夜间播放列表","lastModifiedDate":"2026-01-23","items":[
                {"track":{"trackName":"A, Night","artistName":"测试乐队","albumName":"Time","trackUri":"spotify:track:example"},"episode":null,"localTrack":null},
                {"track":null,"episode":{"episodeName":"A Podcast"},"localTrack":null},
                {"track":{"trackName":"A, Night","artistName":"测试乐队","albumName":"Time","trackUri":"spotify:track:example"},"episode":null,"localTrack":null},
                {"track":null,"episode":null,"localTrack":{"trackName":"Local Audio"}},
                {"track":{"trackName":"Invalid Artist","artistName":false}}
            ]},
            {"name":"Empty","items":[]},
            {"name":"Morning","items":[{"track":{"trackName":"Sunrise","artistName":"Second Artist","albumName":null}}]}
        ]})json");
        expect (error.isEmpty(), error);
        expectEquals (static_cast<int> (playlists.size()), 3);
        if (playlists.size() == 3)
        {
            const auto& night = playlists[0];
            expectEquals (night.name, juce::String::fromUTF8 (u8"夜间播放列表"));
            expectEquals (static_cast<int> (night.rows.size()), 5);
            if (night.rows.size() == 5)
            {
                for (size_t index = 0; index < night.rows.size(); ++index)
                {
                    const auto& row = night.rows[index];
                    expect (row.number == index + 1);
                    if (index == 0 || index == 2)
                    {
                        expectEquals (row.title, juce::String ("A, Night"));
                        expectEquals (row.artist, juce::String::fromUTF8 (u8"测试乐队"));
                        expectEquals (row.album, juce::String ("Time"));
                    }
                    else
                    {
                        expect (row.title.isEmpty() && row.artist.isEmpty());
                    }
                }
            }

            expectEquals (playlists[1].name, juce::String ("Empty"));
            expect (playlists[1].rows.empty());

            const auto& morning = playlists[2];
            expectEquals (morning.name, juce::String ("Morning"));
            expectEquals (static_cast<int> (morning.rows.size()), 1);
            if (morning.rows.size() == 1)
            {
                expect (morning.rows[0].number == 1);
                expectEquals (morning.rows[0].title, juce::String ("Sunrise"));
                expectEquals (morning.rows[0].artist, juce::String ("Second Artist"));
                expect (morning.rows[0].album.isEmpty());
            }
        }

        beginTest ("Invalid input emits no playlist groups");
        playlists.clear();
        expect (read (R"({"playlists":[)").isNotEmpty());
        expect (read (R"([{"trackName":"Played Earlier","artistName":"Artist"}])").isNotEmpty());
        expect (read (R"({"playlists":[{"name":"Valid","items":[]},{"name":"Invalid","items":null}]})").isNotEmpty());
        expect (playlists.empty());

        beginTest ("A complete Spotify document may contain braces in names but cannot contain another root");
        const std::string quoted = R"json({"playlists":[{"name":"Night \"{early}\"","items":[]}]})json";
        expect (read (quoted + " \t\r\n").isEmpty());
        expectEquals (playlists.size(), static_cast<size_t> (1));
        playlists.clear();
        expect (read (quoted + " " + quoted).isNotEmpty());
        expect (read (quoted + " junk").isNotEmpty());
        expect (playlists.empty());

        beginTest ("The item limit applies across all playlists before any group is emitted");
        std::string largeExport = R"({"playlists":[{"name":"First","items":[null]},{"name":"Second","items":[null)";
        for (size_t i = 1; i < PlaylistFile::maximumEntries; ++i)
            largeExport += ",null";
        largeExport += "]}]}";
        expect (read (largeExport).isNotEmpty());
        expect (playlists.empty());
    }
};

SpotifyPlaylistFileTests spotifyPlaylistFileTests;
}
