#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_graphics/juce_graphics.h>

#include "audio/AudioFormatName.h"
#include "library/ArtworkStore.h"
#include "library/LibraryRestore.h"
#include "library/MusicDirectoryScanService.h"
#include "fixtures/TrackMetadataFixtures.h"
#include "fixtures/FlacArtwork.h"
#include "library/LibraryProjection.h"

namespace
{
struct RestoreDirectory
{
    RestoreDirectory()
        : root (juce::File::getCurrentWorkingDirectory().getChildFile ("build")
                    .getNonexistentChildFile ("moonwake-library-restore", {}))
    {
        static_cast<void> (root.createDirectory());
    }
    ~RestoreDirectory() { static_cast<void> (root.deleteRecursively()); }
    juce::File root;
};

bool writeRestoreWave (const juce::File& file)
{
    auto output = std::unique_ptr<juce::OutputStream> (file.createOutputStream());
    juce::WavAudioFormat format;
    auto writer = format.createWriterFor (
        output, juce::AudioFormatWriterOptions{}
                    .withSampleRate (48000.0)
                    .withNumChannels (2)
                    .withBitsPerSample (16)
                    .withMetadata (juce::WavAudioFormat::riffInfoTitle, "Fresh title"));
    if (writer == nullptr) return false;
    juce::AudioBuffer<float> samples (2, 4800);
    samples.clear();
    return writer->writeFromAudioSampleBuffer (samples, 0, samples.getNumSamples());
}

juce::MemoryBlock restoreArtwork()
{
    juce::Image image (juce::Image::ARGB, 8, 8, true);
    juce::Graphics (image).fillAll (juce::Colours::cornflowerblue);
    juce::MemoryOutputStream output;
    juce::PNGImageFormat png;
    static_cast<void> (png.writeImageToStream (image, output));
    return output.getMemoryBlock();
}

bool rewriteRestoreMp3 (const juce::File& file, const juce::MemoryBlock& artwork)
{
    const auto source = trackMetadataFixtures::mp3();
    const auto* bytes = static_cast<const unsigned char*> (source.getData());
    size_t audioOffset = 10;
    for (int index = 6; index < 10; ++index)
        audioOffset += static_cast<size_t> (bytes[index]) << ((9 - index) * 7);
    juce::MemoryOutputStream frames;
    if (! artwork.isEmpty())
    {
        juce::MemoryOutputStream picture;
        picture.writeByte (0);
        picture.write ("image/png", 10);
        picture.writeByte (3);
        picture.writeByte (0);
        picture.write (artwork.getData(), artwork.getSize());
        frames.write ("APIC", 4);
        frames.writeIntBigEndian (static_cast<int> (picture.getDataSize()));
        frames.writeShort (0);
        frames.write (picture.getData(), picture.getDataSize());
    }
    juce::MemoryOutputStream edited;
    edited.write (bytes, 6);
    for (int shift = 21; shift >= 0; shift -= 7)
        edited.writeByte (static_cast<char> ((frames.getDataSize() >> shift) & 0x7f));
    edited.write (frames.getData(), frames.getDataSize());
    edited.write (bytes + audioOffset, source.getSize() - audioOffset);
    juce::FileOutputStream output (file);
    return output.openedOk() && output.setPosition (0)
        && output.write (edited.getData(), edited.getDataSize())
        && output.truncate().wasOk();
}

class LibraryRestoreTests final : public juce::UnitTest
{
public:
    LibraryRestoreTests() : UnitTest ("LibraryRestore", "library") {}

    void runTest() override
    {
        beginTest ("excluded recordings retain availability, favourites and playlist entries across restore");
        {
            RestoreDirectory directory;
            MusicLibrary library;
            const auto id = library.upsertTrack ({ directory.root.getChildFile ("Archive/song.wav"), "Saved", 12.0 });
            expect (library.setFavourite (id, true));
            const auto list = library.createPlaylist ("Retained");
            const auto entries = library.addToPlaylist (list, { id });
            PlaylistModel queue;
            juce::StringArray warnings;
            expect (prepareLibraryRestore (library, queue, {}, nullptr, warnings,
                { MusicDirectory { "root", directory.root, true, { "archive" } } }));
            expect (warnings.isEmpty());
            expect (library.getTrack (id) != nullptr && library.getTrack (id)->available);
            expect (library.isFavourite (id));
            expect (library.getPlaylist (list)->entries == entries);
        }

        beginTest ("unchanged files reuse saved metadata and cached artwork");
        {
            RestoreDirectory directory;
            const auto audio = directory.root.getChildFile ("unchanged.wav");
            expect (writeRestoreWave (audio));
            auto metadata = TrackMetadataReader().read (audio);
            expect (metadata.ok, metadata.error);
            metadata.track.title = "Cached title";
            metadata.track.reservedEffectChainState = "saved-effects";
            const auto cache = directory.root.getChildFile ("cache");
            ArtworkStore artwork (cache);
            juce::String error;
            metadata.track.artworkCacheKey = artwork.store ("saved-cover", restoreArtwork(), error);
            expect (error.isEmpty(), error);
            MusicLibrary library;
            const auto id = library.upsertTrack (metadata.track);
            PlaylistModel queue;
            juce::StringArray warnings;
            expect (prepareLibraryRestore (library, queue, cache, nullptr, warnings));
            expectEquals (library.getTrack (id)->title, juce::String ("Cached title"));
            expectEquals (library.getTrack (id)->artworkCacheKey, metadata.track.artworkCacheKey);
            expectEquals (library.getTrack (id)->reservedEffectChainState, juce::String ("saved-effects"));
            expect (library.getTrack (id)->available && warnings.isEmpty());
        }

        beginTest ("generic cached decoder format names trigger a refresh on restore");
        {
            RestoreDirectory directory;
            const auto audio = directory.root.getChildFile ("stale-format.wav");
            expect (writeRestoreWave (audio));
            auto metadata = TrackMetadataReader().read (audio);
            expect (metadata.ok, metadata.error);
            metadata.track.title = "Stale cached title";
            metadata.track.formatName = "CoreAudio supported file";
            MusicLibrary library;
            const auto id = library.upsertTrack (metadata.track);
            PlaylistModel queue;
            juce::StringArray warnings;
            const auto cache = directory.root.getChildFile ("cache");
            expect (prepareLibraryRestore (library, queue, cache, nullptr, warnings));
            expectEquals (library.getTrack (id)->formatName, juce::String ("WAV"));
            expectEquals (library.getTrack (id)->title, juce::String ("Fresh title"));
        }

        beginTest ("restoring unchanged files reuses cached metadata with an unresolved format");
        {
            RestoreDirectory directory;
            const auto audio = directory.root.getChildFile ("cached-format.wav");
            expect (writeRestoreWave (audio));
            auto metadata = TrackMetadataReader().read (audio);
            expect (metadata.ok && metadata.track.artworkAbsent, metadata.error);
            metadata.track.title = "Cached title";
            metadata.track.formatName = resolvePlaybackFormatName ("CoreAudio supported file", {});
            MusicLibrary library;
            const auto id = library.upsertTrack (metadata.track);
            PlaylistModel queue;
            juce::StringArray warnings;
            const auto cache = directory.root.getChildFile ("cache");
            expect (prepareLibraryRestore (library, queue, cache, nullptr, warnings));
            expectEquals (library.getTrack (id)->title, metadata.track.title);
            expectEquals (library.getTrack (id)->formatName, juce::String ("Audio"));
        }

        beginTest ("empty artwork lookups reuse audio metadata and discover newly added sidecar covers");
        {
            RestoreDirectory directory;
            const auto audio = directory.root.getChildFile ("no-cover.wav");
            expect (writeRestoreWave (audio));
            auto metadata = TrackMetadataReader().read (audio);
            expect (metadata.ok && metadata.track.artworkAbsent);
            expect (! TrackMetadataReader().read (audio, false).track.artworkAbsent);
            metadata.track.title = "Cached without artwork";
            MusicLibrary library;
            const auto id = library.upsertTrack (metadata.track);
            PlaylistModel queue;
            juce::StringArray warnings;
            const auto cache = directory.root.getChildFile ("cache");
            expect (prepareLibraryRestore (library, queue, cache, nullptr, warnings));
            expectEquals (library.getTrack (id)->title, metadata.track.title);
            expect (library.getTrack (id)->artworkAbsent);
            const auto image = restoreArtwork();
            expect (directory.root.getChildFile ("cover.png").replaceWithData (image.getData(), image.getSize()));
            expectEquals (audio.getLastModificationTime().toMilliseconds(), metadata.track.fileModifiedAtMs);
            expect (prepareLibraryRestore (library, queue, cache, nullptr, warnings));
            expect (! library.getTrack (id)->artworkAbsent);
            expect (ArtworkStore (cache).isValid (library.getTrack (id)->artworkCacheKey));
            expectEquals (library.getTrack (id)->title, juce::String ("Fresh title"));
        }

        beginTest ("restoring unchanged FLAC tracks backfills missing artwork for artist collections");
        {
            RestoreDirectory directory;
            const auto audio = directory.root.getChildFile ("saved.flac");
            const auto image = restoreArtwork();
            expect (flacArtworkFixture::write (audio, { flacArtworkFixture::picture (image) }));
            auto metadata = TrackMetadataReader().read (audio, false);
            expect (metadata.ok, metadata.error);
            metadata.track.artist = "Saved artist";
            MusicLibrary library;
            const auto id = library.upsertTrack (metadata.track);
            PlaylistModel queue;
            const auto cache = directory.root.getChildFile ("cache");
            juce::StringArray warnings;
            LibraryRestoreProgress progress;
            expect (prepareLibraryRestore (library, queue, cache, nullptr, warnings, {}, nullptr, &progress));
            expectEquals (static_cast<int> (progress.completed.load()), 1);
            expectEquals (static_cast<int> (progress.total.load()), 1);
            expect (warnings.isEmpty(), warnings.joinIntoString (" "));
            expect (ArtworkStore (cache).isValid (library.getTrack (id)->artworkCacheKey));
            const auto summary = libraryCollectionSummary (library, queue, "artist:Saved artist");
            expectEquals (summary.trackCount, 1);
            expectEquals (summary.artworkKeys.size(), 1);
            if (! summary.artworkKeys.isEmpty())
                expect (ArtworkStore (cache).isValid (summary.artworkKeys[0]));
        }

        beginTest ("changed sources replace removed tags and artwork before scans skip current file stamps");
        {
            RestoreDirectory directory;
            const auto audio = directory.root.getChildFile ("edited.mp3");
            const auto initial = trackMetadataFixtures::mp3();
            expect (audio.replaceWithData (initial.getData(), initial.getSize()));
            TrackMetadataReader reader;
            auto original = reader.read (audio);
            expect (original.ok);
            const auto cache = directory.root.getChildFile ("cache");
            ArtworkStore artwork (cache);
            juce::String error;
            original.track.artworkCacheKey = artwork.store ("original-cover", original.artworkData, error);
            original.track.reservedEffectChainState = "saved-effect-state";
            MusicLibrary library;
            const auto id = library.upsertTrack (original.track);
            const auto saved = *library.getTrack (id);
            const auto list = library.createPlaylist ("Saved list");
            const auto entries = library.addToPlaylist (list, { id, id });
            expect (library.setFavourite (id, true));
            PlaylistModel queue;
            auto occurrence = saved;
            occurrence.libraryId = id;
            occurrence.id = "queue-occurrence";
            queue.addTrack (occurrence);
            const MusicDirectory managed { "managed", directory.root, true };
            for (const auto& replacementArtwork : { restoreArtwork(), juce::MemoryBlock {} })
            {
                expect (rewriteRestoreMp3 (audio, replacementArtwork));
                expect (audio.setLastModificationTime (juce::Time (library.getTrack (id)->fileModifiedAtMs + 5000)));
                const auto current = reader.read (audio);
                expect (current.ok);
                expectEquals (current.track.fileIdentity, saved.fileIdentity);
                juce::StringArray warnings;
                expect (prepareLibraryRestore (library, queue, cache, nullptr, warnings, { managed }));
                expect (warnings.isEmpty(), warnings.joinIntoString (" "));
                const auto& restored = *library.getTrack (id);
                expectEquals (restored.title, juce::String ("edited"));
                expect (restored.artist.isEmpty() && restored.artists.isEmpty());
                expect (restored.album.isEmpty() && restored.albumArtist.isEmpty() && restored.genre.isEmpty());
                expectEquals (restored.year, 0);
                expectEquals (restored.trackNumber, 0);
                expectEquals (restored.discNumber, 0);
                expectEquals (restored.addedAtMs, saved.addedAtMs);
                expectEquals (restored.reservedEffectChainState, saved.reservedEffectChainState);
                expectEquals (restored.fileModifiedAtMs, current.track.fileModifiedAtMs);
                expectEquals (restored.fileSizeBytes, current.track.fileSizeBytes);
                expect (library.isFavourite (id));
                expect (library.getPlaylist (list)->entries == entries);
                expectEquals (queue.getTrack (0)->id, occurrence.id);
                expectEquals (queue.getTrack (0)->artworkCacheKey, restored.artworkCacheKey);
                if (replacementArtwork.isEmpty()) expect (restored.artworkCacheKey.isEmpty());
                else
                {
                    expect (restored.artworkCacheKey != saved.artworkCacheKey);
                    expectEquals (juce::ImageFileFormat::loadFrom (artwork.resolve (restored.artworkCacheKey)).getWidth(), 8);
                }

                MusicDirectoryScanService scanner (cache);
                MusicDirectoryScanResult scan;
                bool complete = false;
                expect (scanner.start ({ managed }, library.getTracks(), {}, [&] (auto result)
                {
                    scan = std::move (result);
                    complete = true;
                }));
                const auto deadline = juce::Time::getMillisecondCounterHiRes() + 5000.0;
                while (! complete && juce::Time::getMillisecondCounterHiRes() < deadline)
                    juce::MessageManager::getInstance()->runDispatchLoopUntil (5);
                expect (complete);
                expectEquals (scan.unchangedFiles, 1);
                expectEquals (scan.metadataReads, 0);
                expect (scan.updates.empty());
            }
            expect (library.restore ({ saved }, library.getPlaylists(), { id }));
            const auto beforeFailure = *library.getTrack (id);
            expect (audio.replaceWithText ("unreadable audio"));
            juce::StringArray warnings;
            expect (prepareLibraryRestore (library, queue, cache, nullptr, warnings));
            expect (! library.getTrack (id)->available);
            expectEquals (library.getTrack (id)->title, beforeFailure.title);
            expectEquals (library.getTrack (id)->genre, beforeFailure.genre);
            expectEquals (library.getTrack (id)->artworkCacheKey, beforeFailure.artworkCacheKey);
            expectEquals (library.getTrack (id)->fileModifiedAtMs, beforeFailure.fileModifiedAtMs);
            expectEquals (library.getTrack (id)->fileSizeBytes, beforeFailure.fileSizeBytes);
        }

        beginTest ("startup refresh preserves moved file identity when a different recording occupies its old path");
        {
            RestoreDirectory directory;
            const auto original = directory.root.getChildFile ("original.wav");
            const auto moved = directory.root.getChildFile ("moved.wav");
            expect (writeRestoreWave (original));
            MusicLibrary library;
            TrackItem saved { original, "Original recording", 1.0 };
            saved.fileSizeBytes = original.getSize();
            saved.fileModifiedAtMs = original.getLastModificationTime().toMilliseconds();
            const auto id = library.upsertTrack (saved);
            const auto identity = library.getTrack (id)->fileIdentity;
            const auto savedTracks = library.getTracks();
            expect (original.moveFileTo (moved));
            expect (writeRestoreWave (original));
            expect (original.setLastModificationTime (juce::Time (saved.fileModifiedAtMs + 5000)));
            expect (library.restore (savedTracks, {}, {}));
            PlaylistModel queue;
            juce::StringArray warnings;
            expect (prepareLibraryRestore (library, queue, directory.root.getChildFile ("cache"), nullptr, warnings,
                                            { { "managed", directory.root, true } }));
            expectEquals (library.getTrack (id)->fileIdentity, identity);
            expect (library.findTrackByFile (moved) == library.getTrack (id));
            expectEquals (library.getTrack (id)->title, saved.title);
            expectEquals (library.getTrack (id)->fileSizeBytes, saved.fileSizeBytes);
            expectEquals (library.getTrack (id)->fileModifiedAtMs, saved.fileModifiedAtMs);
            expectWithinAbsoluteError (library.getTrack (id)->durationSeconds, saved.durationSeconds, 0.0001);
            expect (! library.getTrack (id)->available);
            expect (warnings.joinIntoString (" ").contains ("moved or replaced"));
            expectEquals (library.upsertTrack ({ moved, "Original recovered", 1.0 }), id);
            expect (library.getTrack (id)->available);
            expect (library.restore (savedTracks, {}, {}));
            expect (prepareLibraryRestore (library, queue, directory.root.getChildFile ("cache"), nullptr, warnings,
                                            { { "paused", directory.root, false } }));
            expect (library.getTrack (id)->available);
            expectEquals (library.getTrack (id)->title, juce::String ("Fresh title"));
            expect (library.restore (savedTracks, {}, {}));
            expect (prepareLibraryRestore (library, queue, directory.root.getChildFile ("cache"), nullptr, warnings));
            expect (library.getTrack (id)->available);
        }

        beginTest ("unique library refresh synchronizes repeated queue occurrences without changing identities");
        {
            RestoreDirectory directory;
            const auto audio = directory.root.getChildFile ("fresh.wav");
            expect (writeRestoreWave (audio));
            MusicLibrary library;
            const auto readable = library.upsertTrack ({ audio, "Saved", 99.0 });
            const auto missing = library.upsertTrack ({ directory.root.getChildFile ("missing.wav"), "Missing", 40.0 });
            const auto list = library.createPlaylist ("Saved list");
            const auto entries = library.addToPlaylist (list, { readable, missing, readable });
            library.setFavourite (readable, true);
            PlaylistModel queue;
            int occurrence = 0;
            for (const auto& id : { readable, missing, readable, missing })
            {
                auto track = *library.getTrack (id);
                track.libraryId = id;
                track.id = "occurrence-" + juce::String (occurrence++);
                queue.addTrack (std::move (track));
            }
            queue.selectTrack (2);
            queue.setRepeatMode (RepeatMode::all);
            queue.setShuffleEnabled (true);
            juce::StringArray warnings;
            expect (prepareLibraryRestore (library, queue, directory.root.getChildFile ("cache"), nullptr, warnings));
            expectEquals (queue.size(), 4);
            expectEquals (queue.getSelectedTrack()->id, juce::String ("occurrence-2"));
            expectEquals (queue.getTrack (0)->libraryId, readable);
            expectEquals (queue.getTrack (2)->libraryId, readable);
            expectEquals (queue.getTrack (0)->title, juce::String ("Fresh title"));
            expectEquals (queue.getTrack (2)->title, library.getTrack (readable)->title);
            expectWithinAbsoluteError (queue.getTrack (2)->durationSeconds, 0.1, 0.0001);
            expect (! queue.getTrack (1)->available && ! queue.getTrack (3)->available);
            expect (warnings.joinIntoString (" ").startsWith ("1 saved track is unavailable."));
            expect (queue.isShuffleEnabled() && queue.getRepeatMode() == RepeatMode::all);
            expect (library.getPlaylist (list)->entries == entries);
            expect (library.isFavourite (readable));
            std::atomic_bool cancelled { true };
            expect (! prepareLibraryRestore (library, queue, directory.root.getChildFile ("cache"), &cancelled, warnings));
            expectEquals (queue.getSelectedTrack()->id, juce::String ("occurrence-2"));
            expect (library.getPlaylist (list)->entries == entries);
        }

        beginTest ("refreshes readable tracks and preserves missing track identity and metadata");
        {
            RestoreDirectory directory;
            const auto audio = directory.root.getChildFile ("work.wav");
            expect (writeRestoreWave (audio));
            TrackItem readable { audio, "Old title", 99.0 };
            readable.id = "readable-id";
            readable.artist = "Saved artist";
            readable.album = "Saved album";
            readable.fileSizeBytes = audio.getSize();
            readable.fileModifiedAtMs = audio.getLastModificationTime().toMilliseconds();
            readable.addedAtMs = 1700000000123LL;
            TrackItem missing { directory.root.getChildFile ("missing.wav"),
                                "Missing title", 123.0 };
            missing.id = "missing-id";
            missing.artist = "Missing artist";
            missing.album = "Missing album";
            missing.channelCount = 6;
            missing.sampleRate = 96000.0;
            missing.fileIdentity = "posix:abc:def";
            missing.fileSizeBytes = 999;
            missing.fileModifiedAtMs = 1700000000999LL;
            PlaylistModel playlist;
            MusicLibrary library;
            readable.libraryId = library.upsertTrack (readable);
            missing.libraryId = library.upsertTrack (missing);
            playlist.addTrack (readable);
            playlist.addTrack (missing);
            expect (playlist.selectTrack (1));
            playlist.setRepeatMode (RepeatMode::all);
            playlist.setShuffleEnabled (true);
            juce::StringArray warnings;
            expect (prepareLibraryRestore (
                library, playlist, directory.root.getChildFile ("artwork"), nullptr, warnings));
            expectEquals (playlist.size(), 2);
            const auto* refreshed = playlist.getTrack (0);
            expectEquals (refreshed->id, readable.id);
            expectEquals (refreshed->title, juce::String ("Fresh title"));
            expectEquals (refreshed->artist, readable.artist);
            expectEquals (refreshed->album, readable.album);
            expectEquals (refreshed->addedAtMs, readable.addedAtMs);
            expectEquals (refreshed->fileSizeBytes, audio.getSize());
            expectEquals (refreshed->fileModifiedAtMs, audio.getLastModificationTime().toMilliseconds());
            expect (refreshed->fileIdentity.isNotEmpty());
            expectEquals (playlist.getTrack (1)->fileIdentity, missing.fileIdentity);
            expectEquals (playlist.getTrack (1)->fileSizeBytes, missing.fileSizeBytes);
            expectEquals (playlist.getTrack (1)->fileModifiedAtMs, missing.fileModifiedAtMs);
            expectWithinAbsoluteError (refreshed->durationSeconds, 0.1, 0.0001);
            expectWithinAbsoluteError (refreshed->sampleRate, 48000.0, 0.001);
            expectEquals (refreshed->channelCount, 2);
            expect (refreshed->available);
            const auto* unavailable = playlist.getSelectedTrack();
            expectEquals (unavailable->id, missing.id);
            expectEquals (unavailable->title, missing.title);
            expectEquals (unavailable->artist, missing.artist);
            expectEquals (unavailable->album, missing.album);
            expectWithinAbsoluteError (unavailable->durationSeconds, 123.0, 0.0001);
            expectEquals (unavailable->channelCount, 6);
            expect (! unavailable->available);
            expect (playlist.isShuffleEnabled());
            expect (playlist.getRepeatMode() == RepeatMode::all);
            expect (warnings.joinIntoString (" ").containsIgnoreCase ("unavailable"));
        }

        beginTest ("rebuilds corrupt artwork and reports cache write failures");
        {
            RestoreDirectory directory;
            const auto audio = directory.root.getChildFile ("work.wav");
            expect (writeRestoreWave (audio));
            const auto image = restoreArtwork();
            expect (directory.root.getChildFile ("cover.png").replaceWithData (
                image.getData(), image.getSize()));
            const auto cache = directory.root.getChildFile ("cache");
            expect (cache.createDirectory());
            ArtworkStore store (cache);
            expect (store.resolve ("track-id").replaceWithText ("corrupt"));
            TrackItem track { audio, "Saved", 0.0 };
            track.id = "track-id";
            track.artworkCacheKey = "track-id";
            PlaylistModel playlist;
            MusicLibrary library;
            track.libraryId = library.upsertTrack (track);
            playlist.addTrack (track);
            juce::StringArray warnings;
            expect (prepareLibraryRestore (library, playlist, cache, nullptr, warnings));
            expect (warnings.isEmpty(), warnings.joinIntoString (" "));
            expect (store.isValid (playlist.getTrack (0)->artworkCacheKey));

            const auto blockedCache = directory.root.getChildFile ("cache-file");
            expect (blockedCache.replaceWithText ("not a directory"));
            PlaylistModel blockedPlaylist;
            track.artworkCacheKey.clear();
            MusicLibrary blockedLibrary;
            track.libraryId = blockedLibrary.upsertTrack (track);
            blockedPlaylist.addTrack (track);
            warnings.clear();
            expect (prepareLibraryRestore (
                blockedLibrary, blockedPlaylist, blockedCache, nullptr, warnings));
            expect (blockedPlaylist.getTrack (0)->available);
            expect (blockedPlaylist.getTrack (0)->artworkCacheKey.isEmpty());
            expect (warnings.joinIntoString (" ").containsIgnoreCase ("artwork"));
        }

        beginTest ("display decode failures invalidate cached artwork for the next restoration");
        {
            RestoreDirectory directory;
            const auto audio = directory.root.getChildFile ("work.wav");
            expect (writeRestoreWave (audio));
            const auto image = restoreArtwork();
            expect (directory.root.getChildFile ("cover.png").replaceWithData (image.getData(), image.getSize()));
            auto metadata = TrackMetadataReader().read (audio);
            expect (metadata.ok);
            const auto cache = directory.root.getChildFile ("cache");
            ArtworkStore store (cache);
            juce::String error;
            metadata.track.artworkCacheKey = store.store ("truncated", image, error);
            const auto broken = store.resolve (metadata.track.artworkCacheKey);
            // Keep the complete PNG header while removing the pixel payload.
            expect (broken.replaceWithData (image.getData(), 33));
            expect (store.hasReadableHeader (metadata.track.artworkCacheKey));
            expect (! store.loadImage (broken).isValid());
            expect (! broken.existsAsFile());
            MusicLibrary library;
            const auto id = library.upsertTrack (metadata.track);
            PlaylistModel queue;
            juce::StringArray warnings;
            expect (prepareLibraryRestore (library, queue, cache, nullptr, warnings));
            expect (store.isValid (library.getTrack (id)->artworkCacheKey));
            expect (library.getTrack (id)->available);
        }

        beginTest ("cancelled preparation leaves the original playlist intact");
        {
            RestoreDirectory directory;
            PlaylistModel playlist;
            TrackItem track { directory.root.getChildFile ("missing.wav"), "Saved", 20.0 };
            track.id = "saved-id";
            MusicLibrary library;
            track.libraryId = library.upsertTrack (track);
            playlist.addTrack (track);
            std::atomic_bool cancelled { true };
            juce::StringArray warnings;
            expect (! prepareLibraryRestore (
                library, playlist, directory.root.getChildFile ("cache"), &cancelled, warnings));
            expectEquals (playlist.getTrack (0)->id, track.id);
            expect (playlist.getTrack (0)->available);
            expect (warnings.isEmpty());
        }
    }
};

LibraryRestoreTests libraryRestoreTests;
} // namespace
