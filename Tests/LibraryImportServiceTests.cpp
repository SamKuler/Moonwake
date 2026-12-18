#include "fixtures/FileAlias.h"
#include <filesystem>
#include <juce_core/juce_core.h>
#include <juce_events/juce_events.h>

#include "library/LibraryImportService.h"
#include "library/MusicLibrary.h"
#include "fixtures/FlacArtwork.h"

namespace
{
bool dispatchImportUntil (const std::function<bool()>& complete)
{
    const auto deadline = juce::Time::getMillisecondCounterHiRes() + 5000.0;
    while (! complete() && juce::Time::getMillisecondCounterHiRes() < deadline)
        juce::MessageManager::getInstance()->runDispatchLoopUntil (5);
    return complete();
}

bool writeImportWav (const juce::File& file, const juce::String& title)
{
    auto output = std::unique_ptr<juce::OutputStream> (file.createOutputStream());
    juce::WavAudioFormat format;
    auto writer = format.createWriterFor (
        output, juce::AudioFormatWriterOptions{}
            .withSampleRate (48000.0).withNumChannels (2).withBitsPerSample (16)
            .withMetadata (juce::WavAudioFormat::riffInfoTitle, title));
    if (writer == nullptr)
        return false;
    juce::AudioBuffer<float> samples (2, 480);
    samples.clear();
    return writer->writeFromAudioSampleBuffer (samples, 0, samples.getNumSamples());
}

bool writeImportArtwork (const juce::File& file)
{
    juce::Image image (juce::Image::RGB, 2, 2, true);
    juce::FileOutputStream output (file);
    juce::PNGImageFormat format;
    return output.openedOk() && format.writeImageToStream (image, output);
}

juce::File importFixtureDirectory()
{
    return juce::File (MOONWAKE_SOURCE_DIR).getChildFile ("build-library-import-tests")
        .getChildFile (juce::Uuid().toString());
}

class LibraryImportServiceTests final : public juce::UnitTest
{
public:
    LibraryImportServiceTests()
        : UnitTest ("LibraryImportService", "library") {}

    void runTest() override
    {
        beginTest ("imports audio through Unicode directory and file names");
        {
            const auto root = importFixtureDirectory();
            const auto music = root.getChildFile (juce::String::fromUTF8 (u8"中文音乐"));
            const auto album = music.getChildFile (juce::String::fromUTF8 (u8"专辑 🎵"));
            const auto audio = album.getChildFile (juce::String::fromUTF8 (u8"月光 夜曲.wav"));
            expect (album.createDirectory());
            expect (writeImportWav (audio, "Unicode path"));
            const auto discovered = LibraryImportService::collectAudioFiles ({ music });
            expectEquals (discovered.size(), 1);
            if (! discovered.isEmpty()) expect (discovered[0] == audio);
            LibraryImportService service;
            bool completed = false;
            expect (service.start ({ music }, {}, [&] (LibraryImportResult result)
            {
                expect (! result.cancelled);
                expect (result.skippedPaths.isEmpty());
                expectEquals (static_cast<int> (result.tracks.size()), 1);
                if (! result.tracks.empty())
                {
                    expect (result.tracks.front().track.file == audio);
                    expectEquals (result.tracks.front().track.title, juce::String ("Unicode path"));
                }
                completed = true;
            }));
            expect (dispatchImportUntil ([&] { return completed; }));
            expect (root.deleteRecursively());
        }

        beginTest ("discovers supported files recursively and deduplicates inputs");
        {
            const auto root = importFixtureDirectory();
            const auto nested = root.getChildFile ("Album");
            expect (nested.createDirectory());
            const auto first = root.getChildFile ("b.WAV");
            const auto second = nested.getChildFile ("a.flac");
            expect (first.replaceWithText ("fixture"));
            expect (second.replaceWithText ("fixture"));
            expect (nested.getChildFile ("notes.txt").replaceWithText ("ignore"));

            juce::Array<juce::File> inputs { root, first, nested };
            const auto files = LibraryImportService::collectAudioFiles (inputs);
            expectEquals (files.size(), 2);
            expectEquals (files[0].getFileName(), juce::String ("a.flac"));
            expectEquals (files[1].getFileName(), juce::String ("b.WAV"));
            expect (root.deleteRecursively());
        }

        beginTest ("player drops keep file order, sort folder tracks and expand local playlists in place");
        {
            const auto root = importFixtureDirectory();
            const auto folder = root.getChildFile ("Album");
            expect (folder.createDirectory());
            const auto first = root.getChildFile ("Z.wav"), last = root.getChildFile ("A.wav");
            const auto second = folder.getChildFile ("2.wav"), tenth = folder.getChildFile ("10.wav");
            for (const auto& file : { first, last, second, tenth })
                expect (writeImportWav (file, file.getFileNameWithoutExtension()));
            const auto list = root.getChildFile ("Mix.m3u8");
            expect (list.replaceWithText ("missing.wav\nA.wav\nZ.wav\nA.wav\n"));
            LibraryImportService service;
            bool completed = false;
            expect (service.start ({ first, folder, list, last }, {}, [&] (LibraryImportResult result)
            {
                expect (! result.playlistImport && ! result.cancelled && result.error.isEmpty());
                expect (! result.skippedPaths.isEmpty());
                juce::Array<juce::File> actual;
                for (const auto& item : result.tracks) actual.add (item.track.file);
                expect (actual == juce::Array<juce::File> { first, second, tenth, last, first, last, last });
                completed = true;
            }, LibraryImportService::InputPurpose::playback));
            expect (dispatchImportUntil ([&] { return completed; }));
            expect (root.deleteRecursively());
        }

        beginTest ("deduplicates direct file aliases by file identity");
        {
            const auto root = importFixtureDirectory();
            expect (root.createDirectory());
            const auto target = root.getChildFile ("target.wav");
            const auto alias = root.getChildFile ("alias.wav");
            expect (target.replaceWithText ("fixture"));
            expect (createTestFileAlias (target, alias));
            const auto files = LibraryImportService::collectAudioFiles (
                { target, alias });
            expectEquals (files.size(), 1);
            expect (root.deleteRecursively());
        }

        beginTest ("stops discovery at configured safety limits");
        {
            const auto root = importFixtureDirectory();
            expect (root.createDirectory());
            expect (root.getChildFile ("one.wav").replaceWithText ("fixture"));
            expect (root.getChildFile ("two.wav").replaceWithText ("fixture"));
            juce::StringArray skipped;
            const auto files = LibraryImportService::collectAudioFiles (
                { root }, nullptr, &skipped, { 1, 100, 10 });
            expectEquals (files.size(), 1);
            expect (skipped.joinIntoString (" ").containsIgnoreCase ("limit"));
            expect (root.deleteRecursively());
        }

        beginTest ("parallel folder imports preserve natural order and cancel only their own staged covers");
        {
            const auto root = importFixtureDirectory();
            const auto music = root.getChildFile ("Music");
            const auto cache = root.getChildFile ("Artwork");
            expect (music.createDirectory());
            expect (writeImportArtwork (music.getChildFile ("cover.png")));
            constexpr int count = 24;
            for (int index = count; index > 0; --index)
                expect (writeImportWav (music.getChildFile ("track-" + juce::String (index) + ".wav"), "Title " + juce::String (index)));
            LibraryImportService service (cache);
            bool completed = false;
            LibraryImportResult result;
            expect (service.start ({ music }, {}, [&] (LibraryImportResult prepared)
            {
                result = std::move (prepared);
                completed = true;
            }));
            expect (dispatchImportUntil ([&] { return completed; }));
            expect (! result.cancelled && result.skippedPaths.isEmpty() && result.artworkWarnings.isEmpty());
            expectEquals (static_cast<int> (result.tracks.size()), count);
            juce::StringArray acceptedKeys;
            for (size_t index = 0; index < result.tracks.size(); ++index)
            {
                const auto& track = result.tracks[index].track;
                expectEquals (track.title, "Title " + juce::String (static_cast<int> (index) + 1));
                expect (ArtworkStore (cache).isValid (track.artworkCacheKey));
                acceptedKeys.addIfNotAlreadyThere (track.artworkCacheKey);
            }
            expectEquals (acceptedKeys.size(), count);
            completed = false;
            bool cancellationRequested = false;
            expect (service.start ({ music }, [&] (const LibraryImportProgress& progress)
            {
                expect (juce::MessageManager::getInstance()->isThisTheMessageThread());
                if (progress.stage == LibraryImportProgress::Stage::reading && progress.processed == progress.total)
                {
                    cancellationRequested = true;
                    expectEquals (cache.findChildFiles (juce::File::findFiles, false, "*.png").size(), count * 2);
                    service.cancel();
                }
            }, [&] (LibraryImportResult prepared)
            {
                expect (prepared.cancelled);
                expect (prepared.tracks.empty());
                completed = true;
            }));
            expect (dispatchImportUntil ([&] { return completed; }));
            expect (cancellationRequested);
            expectEquals (cache.findChildFiles (juce::File::findFiles, false, "*.png").size(), count);
            for (const auto& key : acceptedKeys) expect (ArtworkStore (cache).isValid (key));
            expect (root.deleteRecursively());
        }

        beginTest ("reports missing roots and honours cancellation");
        {
            const auto missing = importFixtureDirectory();
            juce::StringArray skipped;
            juce::Array<juce::File> inputs { missing };
            const auto files = LibraryImportService::collectAudioFiles (
                inputs, nullptr, &skipped);
            expect (files.isEmpty());
            expectEquals (skipped.size(), 1);

            std::atomic_bool cancelled { true };
            skipped.clear();
            expect (LibraryImportService::collectAudioFiles (
                inputs, &cancelled, &skipped).isEmpty());
            expect (skipped.isEmpty());
        }

        beginTest ("stays busy until its queued completion has been consumed");
        {
            const auto missing = importFixtureDirectory().getChildFile ("missing.wav");
            const juce::Array<juce::File> inputs { missing };
            LibraryImportService service;
            bool firstCompleted = false;
            bool busyDuringCompletion = false;
            bool overlapRejected = false;
            bool secondStarted = false;
            bool secondCompleted = false;

            expect (service.start (
                inputs, {},
                [&] (LibraryImportResult)
                {
                    firstCompleted = true;
                    busyDuringCompletion = service.isRunning();
                    overlapRejected = ! service.start (
                        inputs, {}, [] (LibraryImportResult) {});
                    juce::MessageManager::callAsync ([&]
                    {
                        secondStarted = service.start (
                            inputs, {},
                            [&] (LibraryImportResult)
                            {
                                secondCompleted = true;
                            });
                    });
                }));

            const auto deadline = juce::Time::getMillisecondCounterHiRes()
                                + 2000.0;
            while (! secondCompleted
                   && juce::Time::getMillisecondCounterHiRes() < deadline)
                juce::MessageManager::getInstance()->runDispatchLoopUntil (5);

            expect (firstCompleted);
            expect (busyDuringCompletion);
            expect (overlapRejected);
            expect (secondStarted);
            expect (secondCompleted);
        }

        beginTest ("playlist import preserves BOM Unicode order duplicates and unavailable local entries");
        {
            const auto root = importFixtureDirectory();
            expect (root.createDirectory());
            const auto first = root.getChildFile (juce::String::fromUTF8 ("夜曲.wav"));
            const auto second = root.getChildFile ("a.wav");
            const auto alias = root.getChildFile ("alias.wav");
            const auto missing = root.getChildFile (juce::String::fromUTF8 ("缺失.wav"));
            const auto unreadable = root.getChildFile ("broken.wav");
            expect (writeImportWav (first, "Embedded first"));
            expect (writeImportWav (second, "Embedded second"));
            expect (createTestFileAlias (first, alias));
            expect (unreadable.replaceWithText ("not audio"));
            expect (writeImportArtwork (root.getChildFile ("cover.png")));
            const auto cache = root.getChildFile ("artwork");
            expect (cache.createDirectory());
            const auto existingCache = cache.getChildFile ("existing-library-track.png");
            expect (existingCache.replaceWithText ("existing cache"));
            const auto playlist = root.getChildFile (juce::String::fromUTF8 ("晚间歌单.m3u8"));
            const auto text = juce::String::fromUTF8 ("\xef\xbb\xbf")
                + "#EXTM3U\r\n" + first.getFileName() + "\r\n"
                + juce::String::fromUTF8 ("#EXTINF:12.5,缺失曲目\r\n") + missing.getFileName() + "\r\n"
                + second.getFileName() + "\r\n" + alias.getFileName() + "\r\n"
                + "#EXTINF:-1,Second missing occurrence\r\n" + missing.getFileName() + "\r\n"
                + first.getFileName() + "\r\nhttps://example.invalid/audio\r\n"
                + "#EXTINF:42,Unreadable recording\r\n" + unreadable.getFileName() + "\r\n";
            expect (playlist.replaceWithData (text.toRawUTF8(), text.getNumBytesAsUTF8()));

            LibraryImportService service (cache);
            LibraryImportResult result;
            bool completed = false;
            bool progressOnMessageThread = true;
            int total = 0;
            expect (service.startPlaylist (playlist, [&] (const LibraryImportProgress& progress)
            {
                progressOnMessageThread = progressOnMessageThread
                    && juce::MessageManager::getInstance()->isThisTheMessageThread();
                total = juce::jmax (total, progress.total);
            }, [&] (LibraryImportResult prepared)
            {
                expect (juce::MessageManager::getInstance()->isThisTheMessageThread());
                result = std::move (prepared);
                completed = true;
            }));
            expect (dispatchImportUntil ([&] { return completed; }));
            expect (progressOnMessageThread);
            expectEquals (total, 4, "Progress counts unique source files; duplicate playlist entries remain intact.");
            expect (result.playlistImport);
            expect (! result.cancelled);
            expect (result.error.isEmpty(), result.error);
            expectEquals (result.playlistName, juce::String::fromUTF8 ("晚间歌单"));
            expectEquals (static_cast<int> (result.tracks.size()), 7);
            expectEquals (result.skippedPaths.size(), 2);
            expect (result.playlistWarnings.joinIntoString (" ").contains ("Unsupported URL"));
            expect (result.artworkWarnings.isEmpty());
            if (result.tracks.size() == 7)
            {
                const juce::Array<juce::File> expected { first, missing, second, alias, missing, first, unreadable };
                for (int index = 0; index < expected.size(); ++index)
                    expect (result.tracks[static_cast<size_t> (index)].track.file == expected[index]);
                for (const auto index : { 0, 2, 3, 5 })
                {
                    const auto& prepared = result.tracks[static_cast<size_t> (index)];
                    expect (prepared.ok);
                    expect (prepared.track.available);
                    expect (prepared.artworkData.isEmpty());
                    expect (ArtworkStore (cache).isValid (prepared.track.artworkCacheKey));
                }
                for (const auto index : { 1, 4, 6 })
                {
                    const auto& prepared = result.tracks[static_cast<size_t> (index)];
                    expect (! prepared.ok);
                    expect (! prepared.track.available);
                    expect (prepared.error.isNotEmpty());
                    expect (prepared.track.id.isNotEmpty());
                }
                expectEquals (result.tracks[0].track.id, result.tracks[3].track.id);
                expectEquals (result.tracks[0].track.id, result.tracks[5].track.id);
                expectEquals (result.tracks[1].track.id, result.tracks[4].track.id);
                expectEquals (result.tracks[0].track.title, juce::String ("Embedded first"));
                expectEquals (result.tracks[1].track.title, juce::String::fromUTF8 ("缺失曲目"));
                expectEquals (result.tracks[4].track.title, juce::String ("Second missing occurrence"));
                expectEquals (result.tracks[6].track.title, juce::String ("Unreadable recording"));
                expectWithinAbsoluteError (result.tracks[1].track.durationSeconds, 12.5, 0.000001);
                expectWithinAbsoluteError (result.tracks[4].track.durationSeconds, -1.0, 0.000001);
                expectWithinAbsoluteError (result.tracks[6].track.durationSeconds, 42.0, 0.000001);
            }
            expectEquals (cache.findChildFiles (juce::File::findFiles, false, "*.png").size(), 3);
            expectEquals (existingCache.loadFileAsString(), juce::String ("existing cache"));

            completed = false;
            expect (service.start ({ first, first, second, missing, unreadable }, {},
                [&] (LibraryImportResult prepared)
                {
                    result = std::move (prepared);
                    completed = true;
                }));
            expect (dispatchImportUntil ([&] { return completed; }));
            expect (! result.playlistImport);
            expect (result.playlistName.isEmpty());
            expect (result.playlistWarnings.isEmpty());
            expect (result.error.isEmpty());
            expectEquals (static_cast<int> (result.tracks.size()), 2);
            if (result.tracks.size() == 2)
            {
                expect (result.tracks[0].track.file != result.tracks[1].track.file);
                for (const auto& prepared : result.tracks)
                    expect (prepared.track.file == first || prepared.track.file == second);
            }
            expect (root.deleteRecursively());
        }

        beginTest ("playlist alias replacement after planning cannot merge distinct recordings");
        {
            const auto root = importFixtureDirectory();
            expect (root.createDirectory());
            const auto cache = root.getChildFile ("Artwork");
            expect (cache.createDirectory());
            juce::Image image (juce::Image::RGB, 2000, 1000, true);
            { juce::Graphics g (image); g.fillAll (juce::Colours::darkorange); }
            juce::MemoryOutputStream encoded;
            expect (juce::PNGImageFormat().writeImageToStream (image, encoded));
            const auto picture = flacArtworkFixture::picture (encoded.getMemoryBlock());
            juce::String playlistText;
            for (int index = 0; index < 8; ++index)
            {
                const auto file = root.getChildFile ("slow-" + juce::String (index) + ".flac");
                expect (flacArtworkFixture::write (file, { picture }));
                playlistText += file.getFileName() + "\n";
            }
            const auto source = root.getChildFile ("source.wav");
            const auto alias = root.getChildFile ("alias.wav");
            expect (writeImportWav (source, "Original recording"));
            std::error_code linkError;
            std::filesystem::create_hard_link (nativeFilesystem::toNativePath (source), nativeFilesystem::toNativePath (alias), linkError);
            expect (! linkError, juce::String (linkError.message()));
            const auto playlist = root.getChildFile ("changing.m3u8");
            expect (playlist.replaceWithText (playlistText + "source.wav\nalias.wav\n"));
            LibraryImportService service (cache);
            bool completed = false, replaced = false;
            LibraryImportResult result;
            expect (service.startPlaylist (playlist, [&] (const LibraryImportProgress& progress)
            {
                if (! replaced && progress.stage == LibraryImportProgress::Stage::reading && progress.processed == 0)
                {
                    expect (alias.deleteFile());
                    expect (writeImportWav (alias, "Replacement recording"));
                    replaced = true;
                }
            }, [&] (LibraryImportResult prepared) { result = std::move (prepared); completed = true; }));
            expect (dispatchImportUntil ([&] { return completed; }));
            expect (replaced);
            expectEquals (static_cast<int> (result.tracks.size()), 10);
            if (result.tracks.size() == 10)
            {
                expect (result.tracks[8].ok && result.tracks[8].track.available);
                expect (! result.tracks[9].ok && ! result.tracks[9].track.available);
                expect (result.tracks[9].error.contains ("changed"));
                MusicLibrary library;
                const auto first = library.upsertTrack (result.tracks[8].track);
                const auto second = library.upsertTrack (result.tracks[9].track);
                expect (first != second, "Separated physical files retain separate canonical records.");
                expectEquals (static_cast<int> (library.getTracks().size()), 2);
            }
            expect (root.deleteRecursively());
        }

        beginTest ("playlist parse failure reports an error without any partially prepared tracks");
        {
            const auto root = importFixtureDirectory();
            expect (root.createDirectory());
            const auto audio = root.getChildFile ("valid.wav");
            expect (writeImportWav (audio, "Valid"));
            const auto playlist = root.getChildFile ("streaming.m3u8");
            expect (playlist.replaceWithText ("valid.wav\n#EXT-X-TARGETDURATION:10\nsegment.ts\n"));
            LibraryImportService service (root.getChildFile ("artwork"));
            const auto import = [&] (const juce::File& source)
            {
                LibraryImportResult result;
                bool completed = false;
                expect (service.startPlaylist (source, {}, [&] (LibraryImportResult prepared)
                {
                    result = std::move (prepared);
                    completed = true;
                }));
                expect (dispatchImportUntil ([&] { return completed; }));
                expect (result.playlistImport);
                expect (! result.cancelled);
                expect (result.tracks.empty());
                return result;
            };
            expect (import (playlist).error.contains ("streaming"));
            const unsigned char invalid[] { 0xff, 0xfe, 0x41, 0x00 };
            expect (playlist.replaceWithData (invalid, sizeof (invalid)));
            expect (import (playlist).error.contains ("UTF-8"));
            expect (import (root.getChildFile ("missing.m3u8")).error.isNotEmpty());
            expect (playlist.replaceWithText ("#EXTM3U\n"));
            expect (import (playlist).error.isEmpty());
            expect (! service.startPlaylist ({}, {}, [] (LibraryImportResult) {}));
            expect (! service.startPlaylist (playlist, {}, {}));
            expect (root.deleteRecursively());
        }

        beginTest ("playlist cancellation discards all entries and only its newly prepared artwork");
        {
            const auto root = importFixtureDirectory();
            expect (root.createDirectory());
            const auto audio = root.getChildFile ("valid.wav");
            expect (writeImportWav (audio, "Valid"));
            expect (writeImportArtwork (root.getChildFile ("cover.png")));
            const auto cache = root.getChildFile ("artwork");
            expect (cache.createDirectory());
            const auto existingCache = cache.getChildFile ("active-library-track.png");
            expect (existingCache.replaceWithText ("active artwork"));
            const auto playlist = root.getChildFile ("cancel.m3u8");
            expect (playlist.replaceWithText (juce::String::repeatedString ("valid.wav\n", 5000)));
            LibraryImportService service (cache);
            bool completed = false;
            bool requestedCancellation = false;
            expect (service.startPlaylist (playlist, [&] (const LibraryImportProgress& progress)
            {
                if (progress.stage == LibraryImportProgress::Stage::reading
                    && progress.processed == progress.total)
                {
                    expectEquals (cache.findChildFiles (juce::File::findFiles, false, "*.png").size(), 2);
                    requestedCancellation = true;
                    service.cancel();
                }
            }, [&] (LibraryImportResult prepared)
            {
                expect (prepared.cancelled);
                expect (prepared.playlistImport);
                expect (prepared.tracks.empty());
                completed = true;
            }));
            expect (dispatchImportUntil ([&] { return completed; }));
            expect (requestedCancellation);
            expectEquals (cache.findChildFiles (juce::File::findFiles, false, "*.png").size(), 1);
            expectEquals (existingCache.loadFileAsString(), juce::String ("active artwork"));

            completed = false;
            expect (service.startPlaylist (playlist, {}, [&] (LibraryImportResult prepared)
            {
                expect (prepared.cancelled);
                expect (prepared.tracks.empty());
                completed = true;
            }));
            service.cancel();
            expect (dispatchImportUntil ([&] { return completed; }));
            expectEquals (cache.findChildFiles (juce::File::findFiles, false, "*.png").size(), 1);
            expect (root.deleteRecursively());
        }

        for (const auto folderImport : { false, true })
        {
            beginTest (juce::String (folderImport ? "folder" : "audio file")
                + " cancellation before queued delivery discards tracks and newly prepared artwork");
            const auto root = importFixtureDirectory();
            expect (root.createDirectory());
            const auto audio = root.getChildFile ("valid.wav");
            expect (writeImportWav (audio, "Valid"));
            expect (writeImportArtwork (root.getChildFile ("cover.png")));
            const auto cache = root.getChildFile ("artwork");
            expect (cache.createDirectory());
            const auto existingCache = cache.getChildFile ("active-library-track.png");
            expect (existingCache.replaceWithText ("active artwork"));

            LibraryImportService service (cache);
            bool completed = false;
            bool requestedCancellation = false;
            LibraryImportResult result;
            expect (service.start ({ folderImport ? root : audio },
                [&] (const LibraryImportProgress& progress)
                {
                    if (progress.stage == LibraryImportProgress::Stage::reading
                        && progress.processed == progress.total)
                    {
                        expect (! completed);
                        expect (service.isRunning());
                        expectEquals (cache.findChildFiles (juce::File::findFiles, false, "*.png").size(), 2);
                        requestedCancellation = true;
                        service.cancel();
                    }
                }, [&] (LibraryImportResult prepared)
                {
                    result = std::move (prepared);
                    completed = true;
                }));

            // TemporaryFile also uses .png. Wait for a decodable cover under
            // the track's final key before dispatching the queued callbacks.
            const ArtworkStore store (cache);
            const auto hasImportedCover = [&]
            {
                for (const auto& file : cache.findChildFiles (juce::File::findFiles, false, "*.png"))
                {
                    const auto key = file.getFileNameWithoutExtension();
                    if (juce::Uuid (key).toString() == key && store.isValid (key)) return true;
                }
                return false;
            };
            const auto preparationDeadline = juce::Time::getMillisecondCounterHiRes() + 5000.0;
            while (! hasImportedCover() && juce::Time::getMillisecondCounterHiRes() < preparationDeadline)
                juce::Thread::sleep (1);
            expect (hasImportedCover());
            expect (! completed);
            expect (service.isRunning());
            expect (dispatchImportUntil ([&] { return completed; }));
            expect (requestedCancellation);
            expect (result.cancelled);
            expect (! result.playlistImport);
            expect (result.tracks.empty());
            expect (! service.isRunning());
            expectEquals (cache.findChildFiles (juce::File::findFiles, false, "*.png").size(), 1);
            expectEquals (existingCache.loadFileAsString(), juce::String ("active artwork"));

            completed = false;
            expect (service.start ({ audio }, {}, [&] (LibraryImportResult prepared)
            {
                result = std::move (prepared);
                completed = true;
            }));
            expect (dispatchImportUntil ([&] { return completed; }));
            expect (! result.cancelled);
            expectEquals (static_cast<int> (result.tracks.size()), 1);
            if (! result.tracks.empty())
                expect (ArtworkStore (cache).isValid (result.tracks.front().track.artworkCacheKey));
            expectEquals (existingCache.loadFileAsString(), juce::String ("active artwork"));
            expect (root.deleteRecursively());
        }

        beginTest ("CSV playlist import and TXT playback drop retain source order and repeated audio");
        {
            const auto root = importFixtureDirectory();
            expect (root.createDirectory());
            const auto first = root.getChildFile ("First, mix.wav");
            const auto second = root.getChildFile ("Second.wav");
            const auto missing = root.getChildFile ("Missing.wav");
            expect (writeImportWav (first, "First track"));
            expect (writeImportWav (second, "Second track"));
            const auto csv = root.getChildFile ("Imported.csv");
            expect (csv.replaceWithText ("Track Name,Path\nSecond,Second.wav\nFirst,\"First, mix.wav\"\n"
                                         "Missing title,Missing.wav\nSecond,Second.wav\n"));
            LibraryImportService service;
            bool completed = false;
            expect (service.startPlaylist (csv, {}, [&] (LibraryImportResult result)
            {
                expect (result.playlistImport);
                expect (result.error.isEmpty(), result.error);
                expectEquals (result.playlistName, juce::String ("Imported"));
                expectEquals (result.tracks.size(), size_t { 4 });
                if (result.tracks.size() == 4)
                {
                    expect (result.tracks[0].ok && result.tracks[0].track.file == second);
                    expect (result.tracks[1].ok && result.tracks[1].track.file == first);
                    expect (! result.tracks[2].ok && result.tracks[2].track.file == missing);
                    expectEquals (result.tracks[2].track.title, juce::String ("Missing title"));
                    expect (result.tracks[3].ok && result.tracks[3].track.file == second);
                }
                completed = true;
            }));
            expect (dispatchImportUntil ([&] { return completed; }));

            const auto txt = root.getChildFile ("Dropped.txt");
            expect (txt.replaceWithText ("First, mix.wav\nSecond.wav\nFirst, mix.wav\n"));
            completed = false;
            expect (service.start ({ txt }, {}, [&] (LibraryImportResult result)
            {
                expect (! result.playlistImport);
                expect (result.skippedPaths.isEmpty());
                expectEquals (result.tracks.size(), size_t { 3 });
                if (result.tracks.size() == 3)
                {
                    expect (result.tracks[0].track.file == first);
                    expect (result.tracks[1].track.file == second);
                    expect (result.tracks[2].track.file == first);
                }
                completed = true;
            }, LibraryImportService::InputPurpose::playback));
            expect (dispatchImportUntil ([&] { return completed; }));
            expect (root.deleteRecursively());
        }

        beginTest ("Spotify review preserves source order, repeated choices, skipped rows and empty playlists");
        {
            const auto root = importFixtureDirectory();
            expect (root.createDirectory());
            const auto json = root.getChildFile ("Playlists.json");
            expect (json.replaceWithText (R"json({"playlists":[
                {"name":"First","items":[
                    {"track":{"trackName":"Mix","artistName":"Band"}},
                    {"track":{"trackName":"Single","artistName":"Band"}},
                    {"track":{"trackName":"Mix","artistName":"Band"}},
                    {"track":{"trackName":"Skip","artistName":"Unknown"}}]},
                {"name":"Empty","items":[]},
                {"name":"Last","items":[
                    {"track":{"trackName":"Misspelt","artistName":"Band"}},
                    {"track":{"trackName":"Single","artistName":"Band"}}]}]})json"));
            TrackItem web;
            web.title = "Mix";
            web.artist = "Band";
            web.source.kind = TrackSource::Kind::webdav;
            web.source.connectionId = "web";
            web.source.path = "music/song.flac";
            TrackItem catalog;
            catalog.title = "Mix";
            catalog.artist = "Band";
            catalog.source.kind = TrackSource::Kind::catalog;
            catalog.source.provider = "provider";
            catalog.source.itemId = "item";
            auto single = web;
            single.id = juce::Uuid().toString();
            single.title = "Single";
            single.source.path = "music/single.flac";
            const std::vector library { web, catalog, single };
            LibraryImportService service;
            bool completed = false;
            expect (service.startPlaylist (json, {}, [&] (LibraryImportResult result)
            {
                expect (result.error.isEmpty(), result.error);
                expect (result.skippedPaths.isEmpty() && result.playlistWarnings.isEmpty());
                expectEquals (result.reviewRows.size(), size_t { 4 });
                expectEquals (result.tracks.size(), size_t { 2 });
                if (result.reviewRows.size() == 4)
                {
                    auto& rows = result.reviewRows;
                    expect (rows[0].ambiguous && rows[0].candidates && *rows[0].candidates == std::vector<size_t> { 0, 1 });
                    expect (! rows[3].ambiguous && ! rows[3].candidates);
                    result.choosePlaylistTrack (0, 1, true);
                    expect (rows[1].choice == 1 && ! rows[2].choice && ! rows[3].choice);
                    result.choosePlaylistTrack (2, 0, false);
                    result.choosePlaylistTrack (2, std::nullopt, false);
                    result.choosePlaylistTrack (3, 0, false);
                    expectEquals (result.assignedReviewRows, size_t { 3 });
                    result.applyPlaylistChoices();
                    expect (result.reviewRows.empty());
                    expectEquals (result.playlistGroups.size(), size_t { 3 });
                    if (result.playlistGroups.size() == 3)
                    {
                        const auto& groups = result.playlistGroups;
                        expect (groups[0].firstEntry == 0 && groups[0].count == 3);
                        expect (groups[1].firstEntry == 3 && groups[1].count == 0);
                        expect (groups[2].firstEntry == 3 && groups[2].count == 2);
                    }
                    std::vector<juce::String> ids;
                    MusicLibrary imported;
                    for (const auto& entry : result.tracks)
                    {
                        expect (entry.ok && entry.track.source.isRemote());
                        ids.push_back (imported.upsertTrack (entry.track));
                    }
                    expect (ids == std::vector<juce::String> { catalog.id, single.id, catalog.id, web.id, single.id });
                    expectEquals (imported.getTracks().size(), size_t { 3 });
                }
                completed = true;
            }, library));
            expect (dispatchImportUntil ([&] { return completed; }));

            const auto audio = root.getChildFile ("Local.wav");
            const auto outro = root.getChildFile ("Outro.wav");
            expect (writeImportWav (audio, "Local"));
            expect (writeImportWav (outro, "Outro"));
            completed = false;
            expect (service.start ({ audio, json, audio, outro }, {}, [&] (LibraryImportResult result)
            {
                expect (result.reviewRows.empty());
                expectEquals (result.tracks.size(), size_t { 4 }, "Direct drops deduplicate while playlist occurrences retain their positions.");
                if (result.tracks.size() == 4)
                {
                    expect (result.tracks[0].track.file == audio && result.tracks[3].track.file == outro);
                    expect (result.tracks[1].track.id == single.id && result.tracks[2].track.id == single.id);
                }
                completed = true;
            }, LibraryImportService::InputPurpose::playback, library));
            expect (dispatchImportUntil ([&] { return completed; }));
            expect (root.deleteRecursively());
        }

        beginTest ("Cancelling CSV review removes only artwork newly prepared by that import");
        {
            const auto root = importFixtureDirectory();
            expect (root.createDirectory());
            const auto local = root.getChildFile ("Local.wav");
            expect (writeImportWav (local, "Local"));
            expect (writeImportArtwork (root.getChildFile ("cover.png")));
            const auto cache = root.getChildFile ("cache");
            expect (cache.createDirectory());
            const auto existing = cache.getChildFile ("retained.png");
            expect (writeImportArtwork (existing));
            const auto csv = root.getChildFile ("Review.csv");
            expect (csv.replaceWithText ("Title,Artist,Path\nLocal,Artist,Local.wav\nUnknown,Artist,\n"));
            LibraryImportService service (cache);
            bool completed = false;
            expect (service.startPlaylist (csv, {}, [&] (LibraryImportResult result)
            {
                expectEquals (result.reviewRows.size(), size_t { 1 });
                expectEquals (result.preparedArtwork.size(), 1);
                const auto keys = result.preparedArtwork;
                service.discardPlaylistReview (result);
                expect (result.cancelled && result.tracks.empty() && result.reviewRows.empty());
                for (const auto& key : keys) expect (! ArtworkStore (cache).isValid (key));
                expect (existing.existsAsFile());
                completed = true;
            }));
            expect (dispatchImportUntil ([&] { return completed; }));
            expect (root.deleteRecursively());
        }

        beginTest ("destroyed playlist importer cannot publish prepared tracks after joining its worker");
        {
            const auto root = importFixtureDirectory();
            expect (root.createDirectory());
            const auto playlist = root.getChildFile ("cancel.m3u8");
            expect (playlist.replaceWithText ("missing.wav\n"));
            bool completed = false;
            {
                LibraryImportService service;
                expect (service.startPlaylist (playlist, {}, [&] (LibraryImportResult prepared)
                {
                    expect (prepared.cancelled);
                    expect (prepared.tracks.empty());
                    completed = true;
                }));
            }
            expect (dispatchImportUntil ([&] { return completed; }));
            expect (root.deleteRecursively());
        }
    }
};

LibraryImportServiceTests libraryImportServiceTests;
} // namespace
