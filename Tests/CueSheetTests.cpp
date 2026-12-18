#include "audio/GaplessAudioSource.h"
#include "audio/SystemPlaybackTransport.h"
#include "library/LibraryImportService.h"
#include "library/LibraryRestore.h"
#include "library/MusicDirectoryScanService.h"
#include "state/AppStateStore.h"

namespace
{
constexpr double rate = 44100.0;
constexpr int frameLength = 588;
constexpr int sampleCount = 6 * frameLength + 17;

float signal (int channel, int index)
{
    return static_cast<float> (index + 1) / 8192.0f * (channel % 2 == 0 ? 1.0f : -1.0f);
}

bool writeSource (const juce::File& file, int channels, int length)
{
    auto stream = std::unique_ptr<juce::OutputStream> (file.createOutputStream());
    const auto options = juce::AudioFormatWriterOptions{}
        .withSampleRate (rate).withNumChannels (channels).withBitsPerSample (24);
    auto writer = file.hasFileExtension ("flac") ? juce::FlacAudioFormat().createWriterFor (stream, options)
                                                : juce::WavAudioFormat().createWriterFor (stream, options);
    if (! writer) return false;
    juce::AudioBuffer<float> samples (channels, length);
    for (int channel = 0; channel < channels; ++channel)
        for (int index = 0; index < length; ++index)
            samples.setSample (channel, index, signal (channel, index));
    return writer->writeFromAudioSampleBuffer (samples, 0, length);
}

bool dispatchUntil (const std::function<bool()>& finished)
{
    const auto deadline = juce::Time::getMillisecondCounterHiRes() + 5000;
    while (! finished() && juce::Time::getMillisecondCounterHiRes() < deadline)
        juce::MessageManager::getInstance()->runDispatchLoopUntil (5);
    return finished();
}

class CueSheetTests final : public juce::UnitTest
{
public:
    CueSheetTests() : UnitTest ("CueSheet", "library") {}

    void runTest() override
    {
        const auto folder = juce::File::getSpecialLocation (juce::File::tempDirectory)
            .getNonexistentChildFile ("moonwake-cue", "");
        struct Cleanup { juce::File root; ~Cleanup() { root.deleteRecursively(); } } cleanup { folder };
        const auto sheet = folder.getChildFile ("album.cue");
        const auto music = folder.getChildFile ("pcm");
        const auto first = music.getChildFile ("Disc A.flac"), second = music.getChildFile ("Disc B.wav");
        beginTest ("Folder import expands local FILE entries once and uses the 75 Hz INDEX 01 clock");
        expect (music.createDirectory());
        expect (writeSource (first, 2, sampleCount));
        expect (writeSource (second, 2, 901));
        expect (sheet.replaceWithText (juce::String::fromUTF8 (u8R"cue(REM GENRE Jazz
REM DATE 2020
PERFORMER "Artist A"
TITLE "深夜"
FILE "pcm\Disc A.flac" WAVE
  TRACK 01 AUDIO
    TITLE "First"
    INDEX 01 00:00:01
  TRACK 02 AUDIO
    TITLE "Second"
    PERFORMER "Artist B"
    REM REPLAYGAIN_TRACK_GAIN -3.25 dB
    INDEX 00 00:00:02
    INDEX 01 00:00:03
FILE "pcm/Disc B.wav" WAVE
  TRACK 03 AUDIO
    TITLE "Finale"
    INDEX 01 00:00:00
)cue"), false, true));
        const auto result = importFile (folder, 2);
        expect (result.skippedPaths.isEmpty(), result.skippedPaths.joinIntoString ("\n"));
        expectEquals (static_cast<int> (result.tracks.size()), 3);
        if (result.tracks.size() != 3) return;
        const auto& a = result.tracks[0].track;
        const auto& b = result.tracks[1].track;
        const auto& c = result.tracks[2].track;
        expect (a.file == first && b.file == first && c.file == second);
        expect (a.id != b.id && a.fileStamp() == b.fileStamp());
        expect (a.cueRange == AudioTrackRange { frameLength, 3 * frameLength, rate });
        expect (b.cueRange == AudioTrackRange { 3 * frameLength, sampleCount, rate });
        expect (c.cueRange == AudioTrackRange { 0, 901, rate });
        expectWithinAbsoluteError (a.durationSeconds, 2.0 / 75.0, 1e-10);
        expectWithinAbsoluteError (b.durationSeconds, (sampleCount - 3 * frameLength) / rate, 1e-10);
        expect (a.album == juce::String::fromUTF8 (u8"深夜") && a.genre == "Jazz" && a.year == 2020);
        expect (b.artist == "Artist B" && b.albumArtist == "Artist A" && b.artistNames().size() == 1);
        expect (c.artist == "Artist A" && c.title == "Finale" && c.trackNumber == 3);
        expectWithinAbsoluteError (b.loudness.trackGainDb.value_or (0), -3.25, 1e-10);

        beginTest ("Library and queue retain distinct sections through XML save and metadata refresh");
        PlayerAppState state;
        const auto firstId = state.library.upsertTrack (a), secondId = state.library.upsertTrack (b);
        expect (firstId != secondId && state.library.upsertTrack (b) == secondId);
        expect (state.library.findTrackByFile (first) == nullptr);
        expect (state.library.findTrackByFile (first, b.cueRange) == state.library.getTrack (secondId));
        state.playlist.addTrack (a);
        expect (state.playlist.containsFile (first, a.cueRange) && ! state.playlist.containsFile (first, b.cueRange));
        state.playlist.addTrack (b);
        state.playlist.addTrack (c);
        state.playlist.selectTrack (1);
        state.playbackPositionSeconds = 0.01;
        juce::String failure;
        const auto session = folder.getChildFile ("session.xml");
        expect (AppStateStore::writeAtomically (state, session, failure), failure);
        PlayerAppState restored;
        expect (AppStateStore::readFromFile (session, restored, failure), failure);
        expectEquals (restored.playlist.size(), 3);
        expectEquals (restored.library.getSavedTrackCount(), 3);
        juce::StringArray warnings;
        expect (prepareLibraryRestore (restored.library, restored.playlist, {}, nullptr, warnings));
        expect (warnings.isEmpty(), warnings.joinIntoString ("\n"));
        const auto* selected = restored.playlist.getSelectedTrack();
        expect (selected && selected->libraryId == secondId && selected->cueRange == b.cueRange);
        expectWithinAbsoluteError (restored.playbackPositionSeconds, 0.01, 1.0e-8);
        auto broken = AppStateStore::toValueTree (state);
        broken.getChildWithName ("MusicLibrary").getChildWithName ("Tracks").getChild (0)
            .removeProperty ("cueEndSample", nullptr);
        expect (session.replaceWithText (broken.toXmlString()));
        expect (! AppStateStore::readFromFile (session, restored, failure));
        const auto refreshed = TrackMetadataReader().read (first, false, {}, &b);
        expect (refreshed.ok && refreshed.track.cueRange == b.cueRange && refreshed.track.title == b.title);
        if (restored.playlist.size() != 3) return;

        beginTest ("Gapless playback crosses sections without lost samples and seeks relative to each track");
        AudioPlaybackPlan plan;
        for (const auto& track : restored.playlist.getTracks())
        {
            auto& item = plan.items.emplace_back (track.file, static_cast<uint64_t> (track.trackNumber));
            item.cueRange = track.cueRange;
        }
        juce::AudioFormatManager formats;
        formats.registerBasicFormats();
        juce::TimeSliceThread reader ("CUE test");
        expect (reader.startThread());
        {
            GaplessAudioSource source (formats, reader);
            source.prepareToPlay (256, rate);
            expect (source.loadPlan (plan));
            juce::AudioBuffer<float> output (2, 2 * frameLength + 17);
            source.getNextAudioBlock ({ &output, 0, output.getNumSamples() });
            expectEquals (source.progress().token, uint64_t { 2 });
            expectWithinAbsoluteError (source.progress().positionSeconds, 17.0 / rate, 1.0e-8);
            float error = 0;
            for (int i = 0; i < output.getNumSamples(); ++i)
                error = juce::jmax (error, std::abs (output.getSample (0, i) - signal (0, frameLength + i)));
            expectWithinAbsoluteError (error, 0.0f, 1.0e-6f);
            expect (source.seekToSeconds (frameLength / rate));
            source.getNextAudioBlock ({ &output, 0, 1 });
            expectWithinAbsoluteError (output.getSample (1, 0), signal (1, frameLength * 4), 1.0e-6f);
            expect (source.seekToSeconds (b.durationSeconds - 5.0 / rate));
            source.getNextAudioBlock ({ &output, 0, 6 });
            expectWithinAbsoluteError (output.getSample (0, 4), signal (0, sampleCount - 1), 1.0e-6f);
            expectWithinAbsoluteError (output.getSample (0, 5), signal (0, 0), 1.0e-6f);
            expectEquals (source.progress().token, uint64_t { 3 });
            source.clear();
        }
        expect (reader.stopThread (2000));

        beginTest ("Native system playback rejects CUE sections before opening a whole album");
        bool opened = false;
        SystemPlaybackTransport system ([&] { opened = true; return std::unique_ptr<SystemPlaybackBackend> {}; });
        expect (system.loadPlan (plan, {}, 1.0));
        system.poll();
        expect (! opened && system.progress().readError && system.error().isNotEmpty());

        beginTest ("A monitored directory refresh reads a shared file once and retains every track");
        auto known = restored.library.getTracks();
        for (auto& record : known) record.available = false;
        MusicDirectory root;
        root.folder = folder;
        MusicDirectoryScanService scan;
        auto scanResult = std::make_shared<std::optional<MusicDirectoryScanResult>>();
        expect (scan.start ({ root }, std::move (known), {},
                            [scanResult] (auto value) { *scanResult = std::move (value); }));
        expect (dispatchUntil ([&] { return scanResult->has_value(); }));
        if (scanResult->has_value())
        {
            const auto& refresh = **scanResult;
            expectEquals (refresh.metadataReads, 2);
            expectEquals (static_cast<int> (refresh.updates.size()), 3);
            expect (refresh.missingTrackIds.isEmpty() && refresh.errors.isEmpty());
            for (const auto& update : refresh.updates)
            {
                const auto* saved = restored.library.getTrack (update.track.id);
                expect (update.ok && saved && saved->cueRange == update.track.cueRange && saved->title == update.track.title);
            }
        }

        beginTest ("CUE subsections preserve channel layouts and zero-fill beyond the indexed end");
        for (const auto channels : { 2, 6, 8, 10 })
        {
            const auto file = folder.getChildFile ("layout-" + juce::String (channels) + ".wav");
            expect (writeSource (file, channels, sampleCount));
            std::unique_ptr<juce::AudioFormatReader> input (formats.createReaderFor (file));
            if (! input || ! a.cueRange) { expect (false); continue; }
            const auto layout = input->getChannelLayout();
            expect (a.cueRange->restrictReader (input));
            expect (layout == input->getChannelLayout());
            juce::AudioBuffer<float> block (channels, 2);
            expect (input->read (&block, 0, 2, input->lengthInSamples - 1, true, true));
            for (int ch = 0; ch < channels; ++ch)
            {
                expectWithinAbsoluteError (block.getSample (ch, 0), signal (ch, 3 * frameLength - 1), 1.0e-6f);
                expectWithinAbsoluteError (block.getSample (ch, 1), 0.0f, 1.0e-6f);
            }
        }

        beginTest ("Unsupported, inconsistent or out-of-bounds CUE entries never fall back to the whole file");
        for (const auto* content : { "TRACK 01 MODE1/2352\n INDEX 01 00:00:00", "TRACK 01 AUDIO\n",
               "TRACK 01 AUDIO\n INDEX 01 00:00:75", "TRACK 01 AUDIO\n INDEX 01 00:01:00",
               "TRACK 01 AUDIO\n INDEX 01 00:00:01\n TRACK 02 AUDIO\n INDEX 01 00:00:01" })
        {
            expect (sheet.replaceWithText (juce::String ("FILE \"pcm/Disc A.flac\" WAVE\n") + content));
            const auto failed = importFile (sheet);
            expect (failed.tracks.empty() && ! failed.skippedPaths.isEmpty());
        }
    }

private:
    LibraryImportResult importFile (const juce::File& file, int expectedReads = -1)
    {
        LibraryImportService service;
        auto result = std::make_shared<std::optional<LibraryImportResult>>();
        auto reads = std::make_shared<int> (0);
        expect (service.start ({ file }, [reads] (const LibraryImportProgress& progress)
            { *reads = progress.processed; }, [result] (LibraryImportResult value) { *result = std::move (value); }));
        expect (dispatchUntil ([&] { return result->has_value(); }));
        if (expectedReads >= 0) expectEquals (*reads, expectedReads);
        return std::move (*result).value_or (LibraryImportResult {});
    }
} cueSheetTests;
}
