#include "app/PlayerController.h"
#include "fixtures/LibraryAudioBackend.h"
#include "fixtures/TemporaryDirectoryCleanup.h"
#include "fixtures/TrackMetadataFixtures.h"
#include "library/LibraryProjection.h"
#include "library/LibraryRestore.h"

namespace
{
class LibraryMaintenanceTests final : public juce::UnitTest
{
public:
    LibraryMaintenanceTests() : UnitTest ("Library maintenance", "library") {}

    void runTest() override
    {
        using Field = LibraryMetadataField;
        const auto folder = juce::File::getSpecialLocation (juce::File::tempDirectory)
                                .getNonexistentChildFile ("moonwake-library-maintenance", {});
        const auto destination = folder.getChildFile ("moved");
        const auto original = folder.getChildFile ("first.mp3");
        const auto second = folder.getChildFile ("second.mp3");
        const auto renamed = destination.getChildFile ("renamed.mp3");
        const auto copied = destination.getChildFile (second.getFileName());
        const auto source = trackMetadataFixtures::mp3();
        beginTest ("Read two independent tagged files");
        expect (destination.createDirectory());
        expect (original.replaceWithData (source.getData(), source.getSize()));
        expect (second.replaceWithData (source.getData(), source.getSize()));
        TrackMetadataReader reader;
        const auto a = reader.read (original, false), b = reader.read (second, false);
        expect (a.ok, a.error);
        expect (b.ok, b.error);
        if (! a.ok || ! b.ok) { expect (deleteTestDirectory (folder)); return; }

        beginTest ("Only matching recordings are projected and each row points to its own canonical song");
        {
            auto variation = b.track;
            variation.title = "  " + a.track.title.toUpperCase().replace (" ", "   ");
            variation.artist = a.track.artist.toLowerCase();
            variation.durationSeconds += 1.5;
            auto other = a.track;
            other.id = "longer";
            other.durationSeconds += 30.0;
            auto hidden = a.track;
            hidden.id = "queue-only";
            hidden.inLibrary = false;
            auto cover = a.track;
            cover.id = "cover";
            cover.artist = "Another artist";
            MusicLibrary library;
            expect (library.restore ({ a.track, other, variation, hidden, cover }, {}, {}));
            const auto matches = libraryTracks (library, PlaylistModel {}, "duplicates");
            expectEquals (static_cast<int> (matches.size()), 2);
            if (matches.size() == 2)
            {
                expectEquals (matches[0].libraryId, a.track.id);
                expectEquals (matches[1].libraryId, b.track.id);
                expect (matches[0].file != matches[1].file);
            }
            expectEquals (library.getSavedTrackCount(), 4);
            expect (original.existsAsFile() && second.existsAsFile());
        }

        {
            PlayerController controller (std::make_unique<LibraryAudioBackend>(), {}, folder.getChildFile ("artwork"));
            controller.importPreparedTracks ({ a, b }, "all");
            const auto& library = controller.getLibrary();
            const auto firstId = a.track.id, secondId = b.track.id;
            const auto saved = controller.createSavedPlaylist ("Both");
            const std::vector<juce::String> ids { firstId, secondId, firstId };
            expect (controller.addTracksToSavedPlaylist (saved, ids));
            expect (controller.setTrackFavourites ({ firstId }, true));
            expect (controller.enqueueLibraryTracks (ids, false));
            const auto entries = library.getPlaylist (saved)->entries;
            const auto queue = controller.getPlaylist().getTracks();
            expectEquals (static_cast<int> (queue.size()), 3);

            beginTest ("Validation rejects the entire edit, including stale selections");
            const auto revision = controller.getStateRevision();
            expect (! controller.editLibraryMetadata (ids, { { Field::title, "Changed" }, { Field::year, "20x6" } }));
            expect (! controller.editLibraryMetadata ({ firstId, "gone" }, { { Field::artist, "Other" } }));
            expectEquals (library.getTrack (firstId)->title, a.track.title);
            expectEquals (library.getTrack (firstId)->artist, a.track.artist);
            expect (controller.getStateRevision() == revision);

            beginTest ("Edits update repeated queue occurrences and artist projections while preserving the media");
            expect (controller.editLibraryMetadata (ids,
                { { Field::artist, "Robin;  River; Robin" }, { Field::album, "  New  album " },
                  { Field::year, "2025" }, { Field::genre, "" } }));
            expect (controller.getStateRevision() > revision);
            expectEquals (static_cast<int> (libraryTracks (library, controller.getPlaylist(), "artist:River").size()), 2);
            expectEquals (library.getTrack (firstId)->artistNames().size(), 2);
            expectEquals (library.getTrack (secondId)->year, 2025);
            expectEquals (library.getTrack (secondId)->album, juce::String ("New album"));
            expect (library.getTrack (secondId)->genre.isEmpty());
            expectEquals (library.getTrack (firstId)->title, a.track.title);
            for (const auto& occurrence : controller.getPlaylist().getTracks())
                expectEquals (occurrence.album, juce::String ("New album"));
            juce::MemoryBlock bytes;
            expect (original.loadFileAsData (bytes) && bytes == source);

            beginTest ("A fresh scan, reimport and a saved state retain only the edited fields");
            MusicDirectoryScanResult scan;
            scan.updates.push_back (a);
            scan.updates.front().track.title = "New file title";
            expect (controller.applyMusicDirectoryScan (std::move (scan)));
            expectEquals (library.getTrack (firstId)->title, juce::String ("New file title"));
            expectEquals (library.getTrack (firstId)->album, juce::String ("New album"));
            controller.importPreparedTracks ({ a }, "all");
            expectEquals (library.getTrack (firstId)->year, 2025);
            PlayerAppState snapshot;
            juce::String error;
            expect (controller.captureStateSnapshot (snapshot, error), error);
            auto restored = AppStateStore::fromValueTree (AppStateStore::toValueTree (snapshot));
            juce::StringArray warnings;
            expect (prepareLibraryRestore (restored.library, restored.playlist, folder.getChildFile ("restore"), nullptr, warnings));
            if (const auto* track = restored.library.getTrack (firstId))
            {
                expectEquals (track->album, juce::String ("New album"));
                expect (track->genre.isEmpty());
                expectEquals (track->artistNames().size(), 2);
                expect (track->file == original);
            }
            else expect (false, "Saved library song missing");

            beginTest ("Same-volume rename and unique copied file preserve IDs, edits, playlists and favourites");
            expect (original.moveFileTo (renamed));
            expect (second.copyFileTo (copied));
            expect (copied.setLastModificationTime (second.getLastModificationTime()));
            expect (second.deleteFile());
            std::atomic_bool cancel { false };
            const auto relocation = findMissingLibraryFiles (library.getTracks(), destination, cancel);
            expectEquals (relocation.missing, 2);
            expectEquals (static_cast<int> (relocation.matches.size()), 2);
            expect (controller.applyLibraryRelocations (relocation), controller.getLastStatusMessage());
            expect (library.getTrack (firstId)->file == renamed);
            expect (library.getTrack (secondId)->file == copied);
            expect (library.findTrackByFile (renamed) == library.getTrack (firstId));
            expect (library.findTrackByFile (copied) == library.getTrack (secondId));
            expectEquals (library.getTrack (firstId)->album, juce::String ("New album"));
            expect (library.getPlaylist (saved)->entries == entries && library.isFavourite (firstId));
            for (const auto& old : queue)
            {
                const auto* item = controller.getPlaylist().getTrack (controller.getPlaylist().indexOfId (old.id));
                expect (item != nullptr && item->libraryId == old.libraryId
                    && item->file == (old.libraryId == firstId ? renamed : copied));
            }
            expect (! controller.applyLibraryRelocations (relocation));

            beginTest ("A moved CUE source preserves each recording range and the shared source file");
            MusicLibrary sections;
            for (int index = 0; index < 2; ++index)
            {
                auto excerpt = a.track;
                excerpt.id = "excerpt-" + juce::String (index);
                excerpt.cueRange = AudioTrackRange { index * 32, (index + 1) * 32, excerpt.sampleRate };
                excerpt.durationSeconds = excerpt.cueRange->durationSeconds();
                sections.upsertTrack (excerpt);
            }
            const auto movedSections = findMissingLibraryFiles (sections.getTracks(), destination, cancel);
            expectEquals (static_cast<int> (movedSections.matches.size()), 2);
            for (const auto& match : movedSections.matches)
            {
                expect (sections.applyRelocation (match));
                const auto* excerpt = sections.findTrackByFile (renamed, match.range);
                expect (excerpt && excerpt->id == match.id && excerpt->cueRange == match.range && excerpt->file == renamed);
            }

            beginTest ("Conflicting, ambiguous, stale and cancelled searches leave the library intact");
            MusicLibrary occupied;
            auto alias = reader.read (copied, false).track;
            expect (occupied.restore ({ b.track, alias }, {}, {}));
            const auto conflict = findMissingLibraryFiles (occupied.getTracks(), destination, cancel);
            expectEquals (static_cast<int> (conflict.matches.size()), 1);
            if (! conflict.matches.empty()) expect (! occupied.applyRelocation (conflict.matches.front()));
            expect (occupied.getTrack (secondId)->file == second);
            const auto nested = destination.getChildFile ("copies");
            expect (nested.createDirectory());
            expect (copied.copyFileTo (nested.getChildFile (copied.getFileName())));
            const auto ambiguous = findMissingLibraryFiles (occupied.getTracks(), destination, cancel);
            expectEquals (ambiguous.ambiguous, 1);
            expect (ambiguous.matches.empty());
            auto wrongLength = a.track;
            wrongLength.durationSeconds += 2.0;
            const auto mismatch = findMissingLibraryFiles (std::span (&wrongLength, 1), destination, cancel);
            expect (mismatch.matches.empty() && mismatch.failed == 1);
            cancel.store (true);
            const auto aborted = findMissingLibraryFiles (occupied.getTracks(), destination, cancel);
            expect (aborted.cancelled && aborted.matches.empty());
            expect (copied.existsAsFile() && renamed.existsAsFile());
        }
        expect (deleteTestDirectory (folder));
    }
};
static LibraryMaintenanceTests libraryMaintenanceTests;
}
