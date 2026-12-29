#include "playlist/PlaylistFile.h"
#include "i18n/LibraryDiagnostics.h"
#include "fixtures/FileAlias.h"

#include <limits>

#if JUCE_MAC || JUCE_LINUX
 #include <sys/stat.h>
#endif

namespace
{
class PlaylistFileTests final : public juce::UnitTest
{
public:
    PlaylistFileTests() : UnitTest ("PlaylistFile", "playlist") {}

    void runTest() override
    {
        beginTest ("relative UTF-8 round trip preserves titles, order, duplicates and missing entries");
        const auto root = juce::File (MOONWAKE_SOURCE_DIR).getChildFile ("build-playlist-file-tests")
            .getChildFile (juce::Uuid().toString());
        expect (root.createDirectory().wasOk());
        const auto existing = root.getChildFile (juce::String::fromUTF8 ("自然 #1 + mix.flac"));
        expect (existing.replaceWithText ("audio placeholder"));
        const auto missing = root.getChildFile (juce::String::fromUTF8 ("缺失 song.wav"));
        const auto playlist = root.getChildFile ("exchange.m3u8");

        const auto writeText = [this, &playlist] (const juce::String& text)
        {
            expect (playlist.replaceWithText (text, false, false, nullptr));
        };

        {
            const std::vector<TrackItem> tracks {
                { existing, juce::String::fromUTF8 ("晨光, 第一首"), 12.75 },
                { missing, "Missing", -1.0 },
                { existing, "Second occurrence", 0.0 }
            };
            juce::String error = "old error";
            expect (PlaylistFile::writeM3u8 (playlist, tracks, true, error), error);
            expect (error.isEmpty(), error);
            const auto text = playlist.loadFileAsString();
            expect (text.startsWith ("#EXTM3U\n"));
            expect (text.contains ("./" + existing.getFileName() + "\n"));
            expect (! text.contains (root.getFullPathName()));
            const auto result = PlaylistFile::read (playlist);
            expect (result.ok(), result.error);
            expectEquals (static_cast<int> (result.entries.size()), 3);
            expectEquals (result.warnings.size(), 1);
            if (result.entries.size() == 3)
            {
                expect (result.entries[0].file == existing);
                expectEquals (result.entries[0].title, tracks[0].title);
                expectWithinAbsoluteError (result.entries[0].durationSeconds, 12.75, 0.000001);
                expect (result.entries[1].file == missing);
                expectWithinAbsoluteError (result.entries[1].durationSeconds, -1.0, 0.000001);
                expect (result.entries[2].file == existing);
                expectEquals (result.entries[2].title, juce::String ("Second occurrence"));
                expectWithinAbsoluteError (result.entries[2].durationSeconds, 0.0, 0.000001);
            }
        }

       #if JUCE_WINDOWS
        beginTest ("relative export keeps cross-drive references absolute and round-trips missing files");
        {
            const juce::String otherDrive = root.getFullPathName().startsWithIgnoreCase ("D:") ? "C:\\" : "D:\\";
            const juce::File external (otherDrive + "moonwake-missing-" + juce::Uuid().toString() + "\\recording.flac");
            expect (! external.existsAsFile());
            const auto fallbackPath = external.getRelativePathFrom (playlist.getParentDirectory());
            expect (juce::File::isAbsolutePath (fallbackPath));
            expectEquals (fallbackPath, external.getFullPathName());
            const std::vector<TrackItem> tracks {
                { existing, "Same drive", 5.0 }, { external, "Cross-drive missing", 18.75 }
            };
            juce::String error;
            expect (PlaylistFile::writeM3u8 (playlist, tracks, true, error), error);
            const auto text = playlist.loadFileAsString();
            expect (text.contains ("\n./" + existing.getFileName() + "\n"));
            expect (text.contains ("\n" + external.getFullPathName() + "\n"));
            expect (! text.contains ("\n./" + external.getFullPathName() + "\n"));
            const auto result = PlaylistFile::read (playlist);
            expect (result.ok(), result.error);
            expectEquals (result.warnings.size(), 1);
            expectEquals (static_cast<int> (result.entries.size()), 2);
            if (result.entries.size() == 2)
            {
                expect (result.entries[0].file == existing);
                expect (result.entries[1].file == external);
                expectEquals (result.entries[1].title, tracks[1].title);
                expectWithinAbsoluteError (result.entries[1].durationSeconds, 18.75, 0.000001);
            }
        }
       #endif

        beginTest ("BOM, CRLF, comments and parent-relative paths preserve optional metadata");
        {
            const auto nested = root.getChildFile ("lists");
            expect (nested.createDirectory().wasOk());
            const auto input = nested.getChildFile ("bom.m3u");
            const auto text = juce::String::fromUTF8 ("\xef\xbb\xbf")
                + "#EXTM3U\r\n \t\r\n# comment\r\n#EXTINF:12.5,Title, with comma\r\n"
                  "# between metadata and path\r\n../" + existing.getFileName()
                + "\r\n" + existing.getFullPathName() + "\r\n";
            expect (input.replaceWithData (text.toRawUTF8(), text.getNumBytesAsUTF8()));
            const auto result = PlaylistFile::read (input);
            expect (result.ok(), result.error);
            expectEquals (result.warnings.size(), 0);
            expectEquals (static_cast<int> (result.entries.size()), 2);
            if (result.entries.size() == 2)
            {
                expect (result.entries[0].file == existing);
                expectEquals (result.entries[0].title, juce::String ("Title, with comma"));
                expectWithinAbsoluteError (result.entries[0].durationSeconds, 12.5, 0.000001);
                expect (result.entries[1].file == existing);
                expect (result.entries[1].title.isEmpty());
                expectWithinAbsoluteError (result.entries[1].durationSeconds, -1.0, 0.000001);
            }
        }

        beginTest ("relative and absolute export represent directive-like names and literal spaces");
        {
            juce::StringArray names { "#directive.wav", "~literal.wav", "inner spaces.wav" };
           #if ! JUCE_WINDOWS
            names.addArray ({ "#EXTINF:4,filename.wav", "https:literal.wav", " leading and trailing .wav " });
           #endif
            std::vector<TrackItem> tracks;
            for (const auto& name : names)
            {
                const auto file = root.getChildFile ("./" + name);
                expect (file.replaceWithText ("audio placeholder"));
                tracks.emplace_back (file, "Title\r\n#EXTINF:4,Injected\nhttp://example.invalid", 3.5);
            }
            for (const auto relative : { true, false })
            {
                juce::String error;
                expect (PlaylistFile::writeM3u8 (playlist, tracks, relative, error), error);
                const auto result = PlaylistFile::read (playlist);
                expect (result.ok(), result.error);
                expectEquals (result.warnings.size(), 0);
                expectEquals (static_cast<int> (result.entries.size()), names.size());
                if (result.entries.size() == tracks.size())
                    for (size_t i = 0; i < tracks.size(); ++i)
                    {
                        expect (result.entries[i].file == tracks[i].file);
                        expect (! result.entries[i].title.containsAnyOf ("\r\n"));
                        expectEquals (result.entries[i].title,
                                      juce::String ("Title  #EXTINF:4,Injected http://example.invalid"));
                    }
                expect (playlist.loadFileAsString().contains (root.getFullPathName()) == ! relative);
            }
        }

        beginTest ("local file URLs decode Unicode, spaces, plus and escaped hash for local authorities");
        {
            const auto localUrl = juce::URL (existing).toString (true);
            const auto localhostUrl = "file://localhost" + localUrl.substring (7);
            writeText ("#EXTM3U\n#EXTINF:5,URL title\n" + localUrl + "\n" + localhostUrl + "\n");
            const auto result = PlaylistFile::read (playlist);
            expect (result.ok(), result.error);
            expectEquals (result.warnings.size(), 0);
            expectEquals (static_cast<int> (result.entries.size()), 2);
            if (result.entries.size() == 2)
            {
                expect (result.entries[0].file == existing);
                expect (result.entries[1].file == existing);
                expectEquals (result.entries[0].title, juce::String ("URL title"));
            }
        }

        beginTest ("unsupported network references are skipped without leaking metadata to local entries");
        {
            writeText ("#EXTM3U\n#EXTINF:99,Remote metadata\nhttps://example.invalid/stream\n"
                       "rtsp://example.invalid/stream\n//example.invalid/share/song.flac\n"
                       "\\\\example.invalid\\share\\song.flac\nfile://example.invalid/song.flac\n"
                       "file:////example.invalid/song.flac\n" + existing.getFileName() + "\n");
            const auto result = PlaylistFile::read (playlist);
            expect (result.ok(), result.error);
            expectEquals (result.warnings.size(), 6);
            expectEquals (static_cast<int> (result.entries.size()), 1);
            if (result.entries.size() == 1)
            {
                expect (result.entries[0].file == existing);
                expect (result.entries[0].title.isEmpty());
                expectWithinAbsoluteError (result.entries[0].durationSeconds, -1.0, 0.000001);
            }
        }

        beginTest ("malformed local URLs are diagnosed before decoding");
        {
            writeText ("file:///tmp/%ZZ.flac\nfile:///tmp/%00.flac\nfile:///tmp/%E2%28%A1.flac\n"
                       "file:///tmp/raw#hash.flac\nfile://localhost\n");
            const auto result = PlaylistFile::read (playlist);
            expect (result.ok(), result.error);
            expect (result.entries.empty());
            expectEquals (result.warnings.size(), 5);
        }

        beginTest ("malformed duration is diagnosed while local file and title remain usable");
        {
            writeText ("#EXTINF:12oops,Title\n" + existing.getFileName()
                       + "\n#EXTINF:nan,Not finite\n" + existing.getFileName()
                       + "\n#EXTINF:4\n" + existing.getFileName() + "\n#EXTINF:10,Dangling\n");
            const auto result = PlaylistFile::read (playlist);
            expect (result.ok(), result.error);
            expectEquals (static_cast<int> (result.entries.size()), 3);
            expectEquals (result.warnings.size(), 4);
            for (const auto& entry : result.entries)
                expectWithinAbsoluteError (entry.durationSeconds, -1.0, 0.000001);
            if (! result.entries.empty())
                expectEquals (result.entries[0].title, juce::String ("Title"));
        }

        beginTest ("invalid encoding, binary text and HLS fail without partially parsed entries");
        {
            const unsigned char invalid[][4] {
                { 0xe2, 0x28, 0xa1, 0x0a }, { 0xc0, 0xaf, 0x0a, 0x0a },
                { 0xed, 0xa0, 0x80, 0x0a }, { 0xf4, 0x90, 0x80, 0x80 },
                { 0xff, 0xfe, 0x41, 0x00 }, { 'a', 0x00, 'b', 0x0a }
            };
            for (const auto& bytes : invalid)
            {
                expect (playlist.replaceWithData (bytes, sizeof (bytes)));
                const auto result = PlaylistFile::read (playlist);
                expect (! result.ok());
                expect (result.error.contains ("UTF-8"));
                expect (result.entries.empty());
            }
            writeText (existing.getFileName() + "\n#EXT-X-TARGETDURATION:10\nsegment.ts\n");
            const auto hls = PlaylistFile::read (playlist);
            expect (! hls.ok());
            expect (hls.error.contains ("streaming"));
            expect (hls.entries.empty());
            expect (! PlaylistFile::read (root.getChildFile ("absent.m3u")).ok());
            expect (! PlaylistFile::read (root).ok());
        }

        beginTest ("empty playlists round trip and unknown durations remain unknown");
        {
            writeText ({});
            expect (PlaylistFile::read (playlist).ok());
            juce::String error;
            expect (PlaylistFile::writeM3u8 (playlist, {}, true, error), error);
            expect (PlaylistFile::read (playlist).entries.empty());
            expectEquals (playlist.loadFileAsString(), juce::String ("#EXTM3U\n"));
            const std::vector<TrackItem> tracks { { existing, "Unknown", std::numeric_limits<double>::infinity() } };
            expect (PlaylistFile::writeM3u8 (playlist, tracks, false, error), error);
            const auto result = PlaylistFile::read (playlist);
            expect (result.ok(), result.error);
            if (result.entries.size() == 1)
                expectWithinAbsoluteError (result.entries[0].durationSeconds, -1.0, 0.000001);
            else
                expect (false, "Expected the exported entry");
        }

        beginTest ("failed exports preserve existing target and clean temporary files");
        {
            writeText ("original playlist\n");
            const auto original = playlist.loadFileAsString();
            std::vector<TrackItem> tracks { { existing, "Valid", 1.0 }, { {}, "No path", 1.0 } };
            juce::String error;
            expect (! PlaylistFile::writeM3u8 (playlist, tracks, true, error));
            expect (error.isNotEmpty());
            expectEquals (playlist.loadFileAsString(), original);
            tracks[1].file = root.getChildFile ("line\nbreak.wav");
            expect (! PlaylistFile::writeM3u8 (playlist, tracks, true, error));
            expectEquals (playlist.loadFileAsString(), original);
            expect (! PlaylistFile::writeM3u8 (root, {}, true, error));
            expect (! PlaylistFile::writeM3u8 ({}, {}, true, error));
            expect (! PlaylistFile::writeM3u8 (root.getChildFile ("absent/export.m3u8"), {}, true, error));
            expect (error.isNotEmpty());
            expectEquals (root.findChildFiles (juce::File::findFiles, true, "*_temp*").size(), 0);
        }

        beginTest ("file and entry limits reject unbounded input and export without partial results");
        {
            const auto large = root.getChildFile ("large.m3u8");
            {
                juce::FileOutputStream output (large);
                expect (output.openedOk());
                expect (output.setPosition (static_cast<juce::int64> (PlaylistFile::maximumFileBytes)));
                expect (output.writeByte ('\n'));
            }
            const auto tooLarge = PlaylistFile::read (large);
            expect (! tooLarge.ok());
            expect (tooLarge.error.contains ("16 MiB"));
            expect (tooLarge.entries.empty());

            const auto line = juce::String ("https://example.invalid/stream\n");
            writeText (juce::String::repeatedString (line, static_cast<int> (PlaylistFile::maximumEntries + 1)));
            const auto tooMany = PlaylistFile::read (playlist);
            expect (! tooMany.ok());
            expect (tooMany.error.contains ("100,000"));
            expect (tooMany.entries.empty());
            expect (tooMany.warnings.size() <= 101);

            writeText ("original playlist\n");
            const std::vector<TrackItem> hugeTitle {
                { existing, juce::String::repeatedString ("x", static_cast<int> (PlaylistFile::maximumFileBytes)), 1.0 }
            };
            juce::String error;
            expect (! PlaylistFile::writeM3u8 (playlist, hugeTitle, true, error));
            expect (error.contains ("16 MiB"));
            expectEquals (playlist.loadFileAsString(), juce::String ("original playlist\n"));
        }

        beginTest ("CSV path columns decode quoted records and preserve order and duplicates");
        {
            const auto csv = root.getChildFile ("paths.CSV");
           #if JUCE_WINDOWS
            const auto special = root.getChildFile ("Evening, mix.wav");
           #else
            const auto special = root.getChildFile ("Evening, \"mix\"\nPt 2.wav");
           #endif
            expect (special.replaceWithText ("audio"));
            const auto quotedPath = "\"" + special.getFileName().replace ("\"", "\"\"") + "\"";
            const auto contents = juce::String::fromUTF8 ("\xef\xbb\xbf")
                + "\" Track Name \",File_Path,Unused\r\n\"Evening, pt. 2\"," + quotedPath + ",,\r\n"
                + "Missing," + missing.getFileName() + ",\r\n\r\n"
                + "Missing path,,\r\nRepeat," + quotedPath + ",\r\n";
            expect (csv.replaceWithData (contents.toRawUTF8(), contents.getNumBytesAsUTF8()));
            const auto result = PlaylistFile::read (csv);
            expect (result.ok(), result.error);
            expectEquals (result.warnings.size(), 2);
            expectEquals (result.entries.size(), size_t { 3 });
            if (result.entries.size() == 3)
            {
                expect (result.entries[0].file == special);
                expectEquals (result.entries[0].title, juce::String ("Evening, pt. 2"));
                expect (result.entries[1].file == missing);
                expect (result.entries[2].file == special);
            }
            expect (csv.replaceWithText (quotedPath + "\n" + quotedPath, false, false, nullptr));
            const auto headerless = PlaylistFile::read (csv);
            expect (headerless.ok(), headerless.error);
            expectEquals (headerless.entries.size(), size_t { 2 });
            if (headerless.entries.size() == 2)
                for (const auto& entry : headerless.entries) expect (entry.file == special);

            expect (csv.replaceWithText ("Path\n" + quotedPath + "\n\"unfinished\n"));
            const auto malformed = PlaylistFile::read (csv);
            expect (! malformed.ok());
            expect (malformed.entries.empty());
            expect (csv.replaceWithText ("Path\r\n\r\n"));
            const auto empty = PlaylistFile::read (csv);
            expect (empty.ok(), empty.error);
            expect (empty.entries.empty());
        }

        beginTest ("TXT treats one line as one path and keeps repeated spaces and leading hash characters");
        {
            const auto hash = root.getChildFile ("#note  part  2.wav");
            expect (hash.replaceWithText ("audio"));
            const auto txt = root.getChildFile ("paths.txt");
            const auto contents = juce::String::fromUTF8 ("\xef\xbb\xbf") + "\r\n"
                + hash.getFileName() + "\r\n"
                + juce::URL (existing).toString (true) + "\r\n"
                + hash.getFileName();
            expect (txt.replaceWithData (contents.toRawUTF8(), contents.getNumBytesAsUTF8()));
            const auto result = PlaylistFile::read (txt);
            expect (result.ok(), result.error);
            expect (result.warnings.isEmpty());
            expectEquals (result.entries.size(), size_t { 3 });
            if (result.entries.size() == 3)
            {
                expect (result.entries[0].file == hash);
                expect (result.entries[1].file == existing);
                expect (result.entries[2].file == hash);
            }
        }

        beginTest ("Spotify-style CSV and Apple Music UTF-16 TXT metadata resolve uniquely with album disambiguation");
        {
            TrackItem original { existing, juce::String::fromUTF8 (u8"月光 🎵"), 22.0 };
            original.artist = "Artist, Jr. / Guest";
            original.artists = { "Artist, Jr.", "Guest" };
            original.album = "Original";
            auto remaster = original;
            remaster.file = root.getChildFile ("remaster.wav");
            remaster.album = "Remaster";
            expect (remaster.file.replaceWithText ("audio"));
            const std::vector library { original, remaster };

            const auto csv = root.getChildFile ("export.csv");
            expect (csv.replaceWithText (juce::String::fromUTF8 (
                u8"Track URI,Track Name,Artist Name(s),Album Name,ISRC\r\n"
                u8"spotify:track:example,月光 🎵,\"Artist\\, Jr., Guest\",Remaster,EXAMPLE\r\n"
                u8"spotify:track:example,月光 🎵,\"Artist\\, Jr., Guest\",,EXAMPLE\r\n"
                u8"spotify:track:absent,Missing,Artist,Original,EXAMPLE\r\n"
                u8"spotify:track:example,月光 🎵,\"Artist\\, Jr., Guest\",Remaster,EXAMPLE")));
            const auto csvResult = PlaylistFile::read (csv, library);
            expect (csvResult.ok(), csvResult.error);
            expectEquals (csvResult.warnings.size(), 2);
            expectEquals (csvResult.entries.size(), size_t { 2 });
            for (const auto& entry : csvResult.entries) expect (entry.file == remaster.file);

            const auto txt = root.getChildFile ("Exported from Music.txt");
            expect (txt.replaceWithText (juce::String::fromUTF8 (
                u8"Name\tArtist\tComposer\tAlbum\tGrouping\tLocation\r"
                u8"月光 🎵\tARTIST, JR. / GUEST\t\tOriginal\t\t\r"
                u8"月光 🎵\tArtist, Jr. / Guest\t\tRemaster\t\t\r"
                u8"Missing\tArtist\t\tOriginal\t\t\r"), true, true, nullptr));
            const auto txtResult = PlaylistFile::read (txt, library);
            expect (txtResult.ok(), txtResult.error);
            expectEquals (txtResult.warnings.size(), 1);
            expectEquals (txtResult.entries.size(), size_t { 2 });
            if (txtResult.entries.size() == 2)
            {
                expect (txtResult.entries[0].file == original.file);
                expect (txtResult.entries[1].file == remaster.file);
            }
        }

        beginTest ("CSV and TXT exchange only music metadata, preserving quoted titles, duplicate sources and order");
        {
            TrackItem web;
            web.source.kind = TrackSource::Kind::webdav;
            web.source.connectionId = "privateConnection";
            web.source.path = "privateFolder/secret.flac";
            web.source.etag = "opaqueVersion";
            web.title = juce::String::fromUTF8 (u8"月光, \"Live\"");
            web.artist = "Band, Jr.";
            web.album = "First\tNight";
            web.artworkUrl = "https://private.example/art?token=secret";
            web.externalUrl = "https://account:password@private.example/item";
            TrackItem local { existing, "Local song", 3.0 };
            local.artist = "Artist";
            const std::vector library { local, web };
            const std::vector ordered { web, local, web };
            for (const auto format : { PlaylistFile::TableFormat::csv, PlaylistFile::TableFormat::txt })
            {
                const auto output = root.getChildFile (format == PlaylistFile::TableFormat::csv ? "songs.csv" : "songs.txt");
                juce::String error;
                expect (PlaylistFile::writeTable (output, ordered, format, error), error);
                const auto text = output.loadFileAsString();
                for (const auto& privateValue : { web.source.connectionId, web.source.path, web.source.etag, web.externalUrl,
                                                web.artworkUrl, existing.getFullPathName() })
                    expect (! text.contains (privateValue));
                const auto parsed = PlaylistFile::read (output, library);
                expect (parsed.ok(), parsed.error);
                expect (parsed.warnings.isEmpty(), parsed.warnings.joinIntoString (" "));
                expectEquals (parsed.entries.size(), size_t { 3 });
                if (parsed.entries.size() == 3)
                {
                    expect (parsed.entries[0].libraryIndex == 1 && parsed.entries[0].file == juce::File());
                    expect (parsed.entries[1].file == existing);
                    expect (parsed.entries[2].libraryIndex == 1);
                }
                const auto previous = output.loadFileAsString();
                expect (! PlaylistFile::writeM3u8 (output, ordered, true, error));
                expectEquals (output.loadFileAsString(), previous);
            }
        }

        beginTest ("Apple Music XML retains unresolved metadata at its original position across empty groups");
        {
            TrackItem local { existing, "One", 22.0 };
            local.artist = "Artist";
            local.album = "Recording";
            const auto xml = root.getChildFile ("Review.xml");
            expect (xml.replaceWithText (R"xml(<plist><dict><key>Tracks</key><dict>
                <key>1</key><dict><key>Name</key><string>One</string><key>Artist</key><string>Artist</string>
                    <key>Location</key><string>missing.flac</string><key>Album</key><string>Different</string></dict>
                </dict><key>Playlists</key><array>
                <dict><key>Name</key><string>Empty</string></dict>
                <dict><key>Name</key><string>Live</string><key>Playlist Items</key><array>
                    <dict><key>Track ID</key><integer>1</integer></dict>
                </array></dict></array></dict></plist>)xml"));
            const auto result = PlaylistFile::read (xml, std::span (&local, 1), PlaylistFile::Unmatched::review);
            expect (result.ok(), result.error);
            expect (result.entries.empty());
            expectEquals (result.reviewRows.size(), size_t { 1 });
            if (result.reviewRows.size() == 1)
            {
                const auto& item = result.reviewRows.front();
                expect (item.groupIndex == 1 && item.beforeEntry == 0 && ! item.ambiguous);
                expect (item.candidates && *item.candidates == std::vector<size_t> { 0 });
            }
        }

        beginTest ("Translated import and recovery diagnostics preserve data including punctuation");
        {
            const auto previous = I18n::currentLanguage();
            const auto name = juce::String::fromUTF8 (u8"Rock: 2026, row 2 (live) 東京");
            const auto path = "/A. Smith/" + name;
            for (const auto language : { I18n::Language::simplifiedChinese, I18n::Language::japanese,
                                         I18n::Language::korean, I18n::Language::spanish, I18n::Language::french })
            {
                I18n::setLanguage (language);
                const auto row = I18n::playlistLocation (name + ", row 47");
                expect (row.contains (name) && row.contains ("47") && ! row.endsWith (", row 47"));
                const auto warning = I18n::libraryDiagnostic (path + " (CUE line 5: Duplicate INDEX 01.)");
                expect (warning.contains (path) && warning.contains ("5") && ! warning.contains ("Duplicate"));
                const auto recovery = I18n::sessionDiagnostic ("Recovered the previous session from " + path
                    + ".\nPlayer state file was created by a newer version of Moonwake.");
                expect (recovery.contains (path) && ! recovery.contains ("newer version"));
                expectEquals (I18n::libraryDiagnostic (path + " (unknown external error)"), path + " (unknown external error)");
            }
            I18n::setLanguage (previous);
        }

        beginTest ("Localized text exports are parsed as tables or rejected before creating file references");
        {
            TrackItem track { existing, "Evening Song", 22.0 };
            track.artist = "Local Artist";
            track.album = "Live Album";
            const auto text = root.getChildFile ("Localized.txt");
            expect (text.replaceWithText ("Nom\tArtiste\tAlbum\nEvening Song\tLocal Artist\tLive Album\n"));
            const auto french = PlaylistFile::read (text, std::span (&track, 1));
            expect (french.ok(), french.error);
            expect (french.warnings.isEmpty());
            expectEquals (french.entries.size(), size_t { 1 });
            if (french.entries.size() == 1) expect (french.entries.front().file == existing);

            for (const auto* header : { u8"曲名\tアーティスト\tアルバム\tファイルパス",
                                        u8"곡명\t아티스트\t앨범\t파일 경로", u8"Título\tArtista\tÁlbum\tUbicación",
                                        u8"Titre\tArtiste\tAlbum\tChemin" })
            {
                const auto table = juce::String::fromUTF8 (header)
                    + "\nEvening Song\tLocal Artist\tLive Album\t\nLocal\t\t\t" + existing.getFileName() + "\n";
                expect (text.replaceWithText (table));
                const auto parsed = PlaylistFile::read (text, std::span (&track, 1));
                expect (parsed.ok(), parsed.error);
                expect (parsed.warnings.isEmpty());
                expectEquals (parsed.entries.size(), size_t { 2 });
                for (const auto& entry : parsed.entries) expect (entry.file == existing);
            }

            const auto chineseContent = juce::String::fromUTF8 (u8"名称\t艺人\t专辑\t位置\n")
                + "Evening Song\tLocal Artist\tLive Album\t\nLocation row\t\t\t" + existing.getFileName() + "\n";
            expect (text.replaceWithText (chineseContent, true, true, nullptr));
            const auto chinese = PlaylistFile::read (text, std::span (&track, 1));
            expect (chinese.ok(), chinese.error);
            expect (chinese.warnings.isEmpty());
            expectEquals (chinese.entries.size(), size_t { 2 });
            for (const auto& entry : chinese.entries) expect (entry.file == existing);

            expect (text.replaceWithText ("Name column\tCreator column\tSchema 1.0\n"
                                          "Evening Song\tLocal Artist\tLive Album\n"));
            const auto unknown = PlaylistFile::read (text, std::span (&track, 1));
            expect (! unknown.ok());
            expect (unknown.entries.empty());
        }

       #if ! JUCE_WINDOWS
        beginTest ("A path containing a tab stays a single literal reference");
        {
            const auto path = root.getChildFile ("Side\tA.wav");
            expect (path.replaceWithText ("audio"));
            const auto text = root.getChildFile ("Literal path.txt");
            expect (text.replaceWithText (path.getFileName() + "\nSide\tB.wav\n"));
            const auto result = PlaylistFile::read (text);
            expect (result.ok(), result.error);
            expectEquals (result.entries.size(), size_t { 2 });
            if (result.entries.size() == 2)
            {
                expect (result.entries[0].file == path);
                expect (result.entries[1].file == root.getChildFile ("Side\tB.wav"));
            }

            expect (text.replaceWithText ("./Side\tB.wav\n" + path.getFileName() + "\n"));
            const auto explicitPath = PlaylistFile::read (text);
            expect (explicitPath.ok(), explicitPath.error);
            expectEquals (explicitPath.entries.size(), size_t { 2 });
            if (explicitPath.entries.size() == 2)
            {
                expect (explicitPath.entries[0].file == root.getChildFile ("Side\tB.wav"));
                expect (explicitPath.entries[1].file == path);
            }
        }
       #endif

       #if JUCE_MAC || JUCE_LINUX
        beginTest ("Playlists skip named pipes while retaining links to regular files and missing references");
        {
            const auto fifo = root.getChildFile ("pipe.wav");
            expectEquals (::mkfifo (fifo.getFullPathName().toRawUTF8(), 0600), 0);
            const auto alias = root.getChildFile ("alias.wav");
            expect (createTestFileAlias (existing, alias));
            const auto csv = root.getChildFile ("Special files.csv");
            expect (csv.replaceWithText ("Path\npipe.wav\nalias.wav\n" + missing.getFileName() + "\n"));
            const auto result = PlaylistFile::read (csv);
            expect (result.ok(), result.error);
            expectEquals (result.warnings.size(), 2);
            expectEquals (result.entries.size(), size_t { 2 });
            if (result.entries.size() == 2)
            {
                expect (result.entries[0].file == alias);
                expect (result.entries[1].file == missing);
            }
        }
       #endif

        beginTest ("Metadata matching uses the same whitespace rules as the local track reader");
        {
            TrackItem track { existing, juce::String::fromUTF8 (u8"Été Live"), 22.0 };
            track.artist = "Local Artist";
            track.album = "Live Album";
            const auto csv = root.getChildFile ("Normalise.csv");
           #if JUCE_MAC
            const auto title = juce::String::fromUTF8 (u8"E\u0301te\u0301  Live");
           #else
            const auto title = juce::String::fromUTF8 (u8"Été  Live");
           #endif
            expect (csv.replaceWithText ("Title,Artist,Album\n\"" + title + "\",\"Local   Artist\",\"Live\tAlbum\"\n"));
            const auto result = PlaylistFile::read (csv, std::span (&track, 1));
            expect (result.ok(), result.error);
            expect (result.warnings.isEmpty());
            expectEquals (result.entries.size(), size_t { 1 });
            if (result.entries.size() == 1) expect (result.entries.front().file == existing);
        }

        beginTest ("Apple Music XML preserves named groups, referenced order and nonlocal metadata matches");
        {
            TrackItem libraryTrack { existing, "Cloud track", 22.0 };
            libraryTrack.artist = "Artist";
            libraryTrack.album = "Album";
            const auto localMusic = root.getChildFile ("Local song.flac");
            expect (localMusic.replaceWithText ("audio"));
            const auto xml = root.getChildFile ("Export.xml");
            const auto contents = juce::String (R"xml(<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0"><dict>
    <key>Tracks</key><dict>
        <key>10</key><dict><key>Name</key><string>Local song</string>
            <key>Location</key><string>LOCAL_URL</string></dict>
        <key>20</key><dict><key>Name</key><string>Cloud track</string>
            <key>Artist</key><string>Artist</string><key>Album</key><string>Album</string></dict>
    </dict>
    <key>Playlists</key><array>
        <dict><key>Name</key><string>Library</string><key>Master</key><true/></dict>
        <dict><key>Name</key><string>Folder</string><key>Folder</key><true/></dict>
        <dict><key>Name</key><string>First &amp; second</string><key>Playlist Items</key><array>
            <dict><key>Track ID</key><integer>20</integer></dict>
            <dict><key>Track ID</key><integer>10</integer></dict>
            <dict><key>Track ID</key><integer>20</integer></dict>
            <dict><key>Track ID</key><integer>42</integer></dict>
        </array></dict>
        <dict><key>Name</key><string>Empty</string></dict>
        <dict><key>Name</key><string>Last</string><key>Playlist Items</key><array>
            <dict><key>Track ID</key><integer>10</integer></dict>
        </array></dict>
    </array>
</dict></plist>)xml").replace ("LOCAL_URL", juce::URL (localMusic).toString (true));
            expect (xml.replaceWithText (contents));
            const auto result = PlaylistFile::read (xml, std::span (&libraryTrack, 1));
            expect (result.ok(), result.error);
            expectEquals (result.warnings.size(), 1);
            expectEquals (result.groups.size(), size_t { 3 });
            expectEquals (result.entries.size(), size_t { 4 });
            if (result.groups.size() == 3 && result.entries.size() == 4)
            {
                expectEquals (result.groups[0].name, juce::String ("First & second"));
                expectEquals (result.groups[0].count, size_t { 3 });
                expectEquals (result.groups[1].firstEntry, size_t { 3 });
                expectEquals (result.groups[1].count, size_t { 0 });
                expectEquals (result.groups[2].firstEntry, size_t { 3 });
                expectEquals (result.groups[2].count, size_t { 1 });
                expect (result.entries[0].file == existing);
                expect (result.entries[1].file == localMusic);
                expect (result.entries[2].file == existing);
                expect (result.entries[3].file == localMusic);
            }
        }

        beginTest ("An empty structured document does not create a playlist while a named empty Spotify playlist does");
        {
            for (const auto* filename : { "empty.xml", "empty.json" })
            {
                const auto file = root.getChildFile (filename);
                expect (file.create().wasOk());
                const auto result = PlaylistFile::read (file);
                expect (! result.ok());
                expect (result.groups.empty());
            }

            const auto spotify = root.getChildFile ("Playlist1.json");
            expect (spotify.replaceWithText (R"({"playlists":[]})"));
            expect (! PlaylistFile::read (spotify).ok());
            expect (spotify.replaceWithText (R"({"playlists":[{"name":"Empty","items":[]}]})"));
            const auto result = PlaylistFile::read (spotify);
            expect (result.ok(), result.error);
            expect (result.entries.empty());
            expectEquals (result.groups.size(), size_t { 1 });
            if (result.groups.size() == 1) expectEquals (result.groups.front().name, juce::String ("Empty"));
        }

        expect (root.deleteRecursively());
    }
};

PlaylistFileTests playlistFileTests;
} // namespace
