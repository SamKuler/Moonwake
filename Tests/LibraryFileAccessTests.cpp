#include "app/LibraryFileAccess.h"
#include "state/StateRestoreService.h"
#include "library/LibraryImportService.h"

namespace
{
class LibraryFileAccessTests final : public juce::UnitTest
{
public:
    LibraryFileAccessTests() : UnitTest ("LibraryFileAccess", "state") {}

    void runTest() override
    {
        const auto root = juce::File::getSpecialLocation (juce::File::tempDirectory)
            .getChildFile ("moonwake-access-" + juce::Uuid().toString());
        const juce::ScopeGuard cleanup ([&] { root.deleteRecursively(); });
        const auto store = root.getChildFile ("LibraryAccess.plist");
        const auto folder = root.getChildFile ("Selected");
        const auto song = folder.getChildFile ("One.wav");
        const auto other = root.getChildFile ("Single.wav");
        const auto plugins = root.getChildFile ("Effects");
        beginTest ("Folder import registers only the selected root and restores access before library validation");
        expect (folder.createDirectory().wasOk() && plugins.createDirectory().wasOk());
        {
            std::unique_ptr<juce::OutputStream> output = song.createOutputStream();
            juce::WavAudioFormat wav;
            auto writer = wav.createWriterFor (output, juce::AudioFormatWriterOptions()
                .withSampleRate (48000).withNumChannels (2).withBitsPerSample (16));
            expect (writer != nullptr);
            if (! writer) return;
            juce::AudioBuffer<float> silence (2, 480);
            silence.clear();
            expect (writer->writeFromAudioSampleBuffer (silence, 0, silence.getNumSamples()));
        }
        expect (song.copyFileTo (other));
        const auto stateFile = root.getChildFile ("state.xml");
        const auto cache = root.getChildFile ("artwork");
        juce::String songId;
        {
            LibraryFileAccess access (store);
            LibraryImportService service (cache, &access);
            std::optional<LibraryImportResult> imported;
            expect (service.start ({ folder }, {}, [&] (auto result) { imported = std::move (result); }));
            const auto deadline = juce::Time::getMillisecondCounterHiRes() + 5000;
            while (! imported && juce::Time::getMillisecondCounterHiRes() < deadline)
                juce::MessageManager::getInstance()->runDispatchLoopUntil (5);
            expect (imported && imported->tracks.size() == 1 && imported->tracks.front().ok);
            if (! imported || imported->tracks.size() != 1) return;
            expect (imported->playlistWarnings.isEmpty(), imported->playlistWarnings.joinIntoString (" "));
            expectEquals (static_cast<int> (access.activeScopeCount()), 1);
            const auto status = access.remember ({ song, folder, other, plugins });
            expect (status.wasOk(), status.getErrorMessage());
            expectEquals (static_cast<int> (access.activeScopeCount()), 3);
            PlayerAppState snapshot;
            snapshot.musicDirectories.push_back ({ "music", folder, true });
            snapshot.customVst3Directories.add (plugins.getFullPathName());
            songId = snapshot.library.upsertTrack (imported->tracks.front().track);
            expect (snapshot.library.setFavourite (songId, true));
            juce::String error;
            expect (AppStateStore::writeAtomically (snapshot, stateFile, error), error);
        }
        {
            LibraryFileAccess access (store);
            auto restored = StateRestoreService::prepare (stateFile, {}, cache, nullptr, nullptr, &access);
            expect (restored.state.has_value(), restored.errorMessage);
            expect (restored.warnings.isEmpty(), restored.warnings.joinIntoString (" "));
            expectEquals (static_cast<int> (access.activeScopeCount()), 3);
            if (! restored.state) return;
            const auto* entry = restored.state->library.getTrack (songId);
            expect (entry && entry->available && entry->file.hasIdenticalContentTo (other));
            expect (restored.state->library.isFavourite (songId));
            expect (restored.state->customVst3Directories.contains (access.resolvedPath (plugins).getFullPathName()));
        }

        beginTest ("Corruption recovers the previous selection and a missing item leaves other scopes available");
        expect (store.replaceWithText ("invalid"));
        {
            LibraryFileAccess access (store);
            const auto recovered = access.restore();
            expect (recovered.wasOk(), recovered.getErrorMessage());
            expectEquals (static_cast<int> (access.activeScopeCount()), 1);
            const auto result = access.remember ({ other });
            expect (result.wasOk(), result.getErrorMessage());
        }
        expect (other.deleteFile());
        {
            LibraryFileAccess access (store);
            expect (access.restore().failed());
            expectEquals (static_cast<int> (access.activeScopeCount()), 1);
            expect (song.copyFileTo (other));
            const auto renewed = access.remember ({ other });
            expect (renewed.wasOk(), renewed.getErrorMessage());
        }
        LibraryFileAccess next (store);
        expect (next.restore().wasOk() && next.activeScopeCount() == 2);
    }
};

LibraryFileAccessTests libraryFileAccessTests;
}
