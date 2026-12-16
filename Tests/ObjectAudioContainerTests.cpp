#include "audio/ObjectAudioReader.h"
#include <algorithm>
#include <map>

#if MOONWAKE_OBJECT_AUDIO
#include "audio/HeadphoneFrame.h"
#include <ooa/ooa.h>
extern "C" {
#include <libavcodec/avcodec.h>
}

namespace
{
class ObjectAudioContainerTests final : public juce::UnitTest
{
public:
    ObjectAudioContainerTests() : UnitTest ("Object audio container timing", "object-audio") {}

    void runTest() override
    {
        beginTest ("Authored container cases and decoded reference signals");
        const auto root = juce::File (MOONWAKE_SOURCE_DIR).getChildFile ("Tests/fixtures/ContainerTiming");
        const auto document = juce::JSON::parse (root.getChildFile ("cases.json"));
        const auto* cases = document.getArray();
        expect (cases != nullptr && ! cases->isEmpty());
        if (cases == nullptr || cases->isEmpty()) return;
        juce::AudioFormatManager formats;
        formats.registerBasicFormats();

        testMovie (formats, root.getChildFile ("movie.mkv"));
        testTrueHD (formats, root.getChildFile ("truehd.mkv"));
        const auto movie = root.getChildFile ("multitrack.mkv");
        testTrackSelection (formats, movie);
        testTrackPriority (formats, root.getChildFile ("priority.mkv"));
        testDecodeModes (formats, movie, 2, juce::AudioChannelSet::stereo(), 128 * 1536);
        testDecodeModes (formats, root.getChildFile ("delay-tail.mka"), 0,
                         juce::AudioChannelSet::create7point1point4(), 4 * 1536 - 240 - 480);

        for (const auto& layout : { juce::AudioChannelSet::stereo(), juce::AudioChannelSet::create5point1(),
                                    juce::AudioChannelSet::create5point1point2(), juce::AudioChannelSet::create7point1point2(),
                                    juce::AudioChannelSet::create7point1point4() })
        {
            beginTest ("Raw reference for " + layout.getDescription());
            std::map<juce::String, juce::AudioBuffer<float>> references;
            for (const auto& row : *cases)
            {
                const auto rawName = row["raw"].toString();
                if (references.contains (rawName)) continue;
                juce::String referenceError;
                auto opened = ObjectAudio::open (formats, root.getChildFile (rawName), layout, {},
                                                [&] (juce::String message) { referenceError = std::move (message); });
                expect (opened.reader != nullptr, opened.error);
                if (! opened.reader) return;
                expect (opened.objectScene);
                expectEquals (opened.sourceChannels, 5);
                auto& pcm = references[rawName];
                pcm.setSize (layout.size(), static_cast<int> (opened.reader->lengthInSamples));
                const auto read = opened.reader->read (&pcm, 0, pcm.getNumSamples(), 0, true, true);
                expect (read, referenceError);
                if (! read) return;
                expect (pcm.getMagnitude (0, pcm.getNumSamples()) > 0.0001f);
                if (layout == juce::AudioChannelSet::create7point1point4())
                {
                    if (! opened.timeline) { expect (false, "Missing bed timeline."); continue; }
                    const auto frame = opened.timeline->headphonesAt (1024);
                    const auto scene = opened.timeline->at (1024.0 / opened.reader->sampleRate);
                    expect (frame && frame->fallback == ObjectAudio::NativeFallback::noDynamicObjects
                            && frame->native.getNumChannels() == 0 && scene.points.empty() && ! scene.editable);
                    if (! scene.bed || scene.bed->size() != 2)
                    { expect (false, "Expected two metered bed speakers."); continue; }
                    for (int channel = 0; channel < layout.size(); ++channel)
                    {
                        const auto role = layout.getTypeOfChannel (channel);
                        const auto peak = pcm.getMagnitude (channel, 0, pcm.getNumSamples());
                        // The authored bed contains only the two named top-rear speakers.
                        if (role == juce::AudioChannelSet::topRearLeft || role == juce::AudioChannelSet::topRearRight)
                        {
                            expect (peak > 0.0001f, "The authored bed did not reach its top-rear speaker.");
                            const auto level = std::ranges::find (*scene.bed, role, &ObjectAudio::BedSignal::speaker);
                            expect (level != scene.bed->end() && level->peak > 0.0001f);
                        }
                        else
                            expectWithinAbsoluteError (peak, 0.0f, 0.00000001f,
                                                       "The top-rear bed reached a different speaker role.");
                    }
                }
            }

            for (const auto& row : *cases)
            {
                const auto filename = row["file"].toString();
                beginTest (filename + " / " + layout.getDescription());
                const auto& reference = references.at (row["raw"].toString());
                juce::String readError;
                auto opened = ObjectAudio::open (formats, root.getChildFile (filename), layout, {},
                                                [&] (juce::String error) { readError = std::move (error); });
                if (static_cast<bool> (row["error"]))
                {
                    expect (opened.reader == nullptr && opened.error.isNotEmpty());
                    continue;
                }
                expect (opened.reader != nullptr, opened.error);
                if (! opened.reader) continue;
                expect (opened.objectScene);
                expectEquals (opened.sourceChannels, 5);
                expectEquals (static_cast<int> (opened.reader->numChannels), layout.size());
                expectWithinAbsoluteError (opened.reader->sampleRate, 48000.0, 0.0);
                const auto* ranges = row["ranges"].getArray();
                expect (ranges != nullptr);
                if (! ranges) continue;
                int expectedFrames = 0;
                for (const auto& range : *ranges) expectedFrames += static_cast<int> (range[1]) - static_cast<int> (range[0]);
                expectEquals (opened.reader->lengthInSamples, static_cast<juce::int64> (expectedFrames));
                if (opened.reader->lengthInSamples != expectedFrames) continue;
                juce::AudioBuffer<float> expected (layout.size(), expectedFrames), actual (layout.size(), expectedFrames);
                int offset = 0;
                for (const auto& range : *ranges)
                {
                    const auto first = static_cast<int> (range[0]);
                    const auto count = static_cast<int> (range[1]) - first;
                    for (int ch = 0; ch < layout.size(); ++ch) expected.copyFrom (ch, offset, reference, ch, first, count);
                    offset += count;
                }
                const auto read = opened.reader->read (&actual, 0, expectedFrames, 0, true, true);
                expect (read, readError);
                if (! read) continue;
                expectWithinAbsoluteError (difference (actual, expected, 0), 0.0f, 0.0f);

                // A backward read reopens the source and reapplies its presentation cuts.
                const auto start = std::min (37, expectedFrames / 3);
                const auto count = std::min (257, expectedFrames - start);
                juce::AudioBuffer<float> seeked (layout.size(), count);
                expect (opened.reader->read (&seeked, 0, count, start, true, true), readError);
                expectWithinAbsoluteError (difference (seeked, expected, start), 0.0f, 0.0f);
                expect (readError.isEmpty(), readError);
            }
        }

        beginTest ("Reopening detects changed Block trim with identical encoded audio");
        juce::MemoryBlock bytes, replacement;
        expect (root.getChildFile ("fixed-10000000.mka").loadFileAsData (bytes));
        expect (root.getChildFile ("fixed-40000000.mka").loadFileAsData (replacement));
        expectEquals (bytes.getSize(), replacement.getSize());
        if (bytes.getSize() != replacement.getSize() || bytes.isEmpty()) return;
        juce::String changedError;
        auto opened = ObjectAudio::open (formats, std::make_unique<juce::MemoryInputStream> (bytes, false),
                                        juce::AudioChannelSet::stereo(), {},
                                        [&] (juce::String message) { changedError = std::move (message); });
        expect (opened.reader != nullptr, opened.error);
        if (! opened.reader) return;
        juce::AudioBuffer<float> original (2, static_cast<int> (opened.reader->lengthInSamples));
        expect (opened.reader->read (&original, 0, original.getNumSamples(), 0, true, true));
        std::memcpy (bytes.getData(), replacement.getData(), bytes.getSize());
        expect (! opened.reader->read (&original, 0, 19, 0, true, true));
        expect (changedError.isNotEmpty());
    }

private:
    void testTrackSelection (juce::AudioFormatManager& formats, const juce::File& file)
    {
        using Mode = ObjectAudio::DecodeMode;
        beginTest ("The selected AC-3 commentary survives seeks past interleaved video and JOC packets");
        const auto target = juce::AudioChannelSet::create5point1();
        const ObjectAudio::Selection selection { 1, Mode::automatic };
        auto source = ObjectAudio::open (formats, file, target, {}, {}, false, selection);
        expect (source.reader != nullptr, source.error);
        if (! source.reader) return;
        const std::vector<ObjectAudio::AudioTrack> tracks {
            { 1, "AC-3", "eng", "Commentary", 2, false },
            { 2, "E-AC-3", "jpn", "Original", 5, true }
        };
        expect (source.presentation.tracks == tracks);
        expect (source.presentation.selection == selection && source.presentation.selectedStream == 1);
        expect (source.hasVideo && ! source.presentation.hasObjects && ! source.objectScene && ! source.timeline);
        expect (source.reader->getChannelLayout() == juce::AudioChannelSet::stereo());
        constexpr int samples = 128 * 1536, block = 2048;
        expectEquals (source.reader->lengthInSamples, juce::int64 { samples });
        juce::AudioBuffer<float> commentary (2, block);
        for (int start : { samples - block, 13 })
        {
            if (! source.reader->read (&commentary, 0, block, start, true, true))
            { expect (false, "Cannot read the alternate audio track."); return; }
            expect (commentary.getMagnitude (0, 0, block) > 0.1f);
            expectWithinAbsoluteError (commentary.getMagnitude (1, 0, block), 0.0f, 1.0e-5f);
        }

        beginTest ("A video stream, a missing stream and an AC-3 object request each fail without fallback");
        for (const auto request : { ObjectAudio::Selection { 0 }, ObjectAudio::Selection { 3 },
                                    ObjectAudio::Selection { 1, Mode::objects } })
        {
            const auto invalid = ObjectAudio::open (formats, file.createInputStream(), target, {}, {}, false, request);
            expect (! invalid.reader && invalid.error.isNotEmpty());
        }
    }

    void testTrackPriority (juce::AudioFormatManager& formats, const juce::File& file)
    {
        beginTest ("Automatic selection prefers the first eligible E-AC-3 stream over default TrueHD");
        const auto stereo = juce::AudioChannelSet::stereo();
        auto first = ObjectAudio::open (formats, file, stereo);
        auto second = ObjectAudio::open (formats, file, stereo, {}, {}, false, { 2 });
        expect (first.reader != nullptr, first.error);
        expect (second.reader != nullptr, second.error);
        if (! first.reader || ! second.reader) return;
        expect (first.presentation.selectedStream == 1 && second.presentation.selectedStream == 2);
        // These two streams have identical packets, cuts and timestamps.
        expect (first.programme.isNotEmpty() && second.programme.isNotEmpty() && first.programme != second.programme);

        beginTest ("Only a local file with a TrueHD decoder offers the lossless track");
        const auto streamed = ObjectAudio::open (formats, file.createInputStream(), stereo);
        expect (streamed.reader && streamed.presentation.selectedStream == 1 && streamed.presentation.tracks.size() == 2,
                streamed.error);
        auto lossless = ObjectAudio::open (formats, file, stereo, {}, {}, false, { 0 });
        if (avcodec_find_decoder (AV_CODEC_ID_TRUEHD))
        {
            expect (first.presentation.tracks.size() == 3);
            expect (lossless.reader && lossless.presentation.selectedStream == 0 && lossless.sourceChannels == 6,
                    lossless.error);
            if (lossless.reader) expectEquals (lossless.reader->lengthInSamples, juce::int64 { 77 * 40 });
        }
        else
        {
            expect (first.presentation.tracks.size() == 2);
            expect (! lossless.reader && lossless.error.isNotEmpty());
        }
    }

    void testDecodeModes (juce::AudioFormatManager& formats, const juce::File& file, int stream,
                          const juce::AudioChannelSet& target, int samples)
    {
        using Mode = ObjectAudio::DecodeMode;
        beginTest (file.getFileName() + " / JOC rendering and the compatible 5.0 mix share a sample clock");
        const ObjectAudio::Selection objects { stream, Mode::objects }, channels { stream, Mode::channels };
        auto automatic = ObjectAudio::open (formats, file, target);
        auto scene = ObjectAudio::open (formats, file.createInputStream(), target, {}, {}, false, objects);
        auto base = ObjectAudio::open (formats, file, target, {}, {}, false, channels);
        for (const auto* opened : { &automatic, &scene, &base })
        {
            expect (opened->reader != nullptr, opened->error);
            if (! opened->reader) return;
            expect (opened->presentation.selectedStream == stream && opened->presentation.hasObjects);
            expectEquals (opened->sourceChannels, 5);
            expectEquals (opened->reader->lengthInSamples, static_cast<juce::int64> (samples));
        }
        expect (automatic.presentation.selection == ObjectAudio::Selection {});
        expect (scene.presentation.selection == objects && base.presentation.selection == channels);
        expect (automatic.objectScene && automatic.timeline && scene.objectScene && scene.timeline);
        expect (automatic.reader->getChannelLayout() == target && scene.reader->getChannelLayout() == target);
        expect (! base.objectScene && ! base.timeline && base.reader->getChannelLayout() == juce::AudioChannelSet::create5point0());
        expect (automatic.programme.isNotEmpty() && automatic.programme == base.programme);
        if (! automatic.timeline) return;

        juce::AudioBuffer<float> compatible (5, samples);
        if (! base.reader->read (&compatible, 0, samples, 0, true, true))
        { expect (false, "Cannot decode the compatible mix."); return; }
        for (int channel = 0; channel < 5; ++channel)
            expect (compatible.getMagnitude (channel, 0, samples) > 0.01f);

        // Cross the join at sample 2352 in delay-tail.mka as well as JOC frame boundaries.
        constexpr int block = 3072;
        juce::AudioBuffer<float> actual (target.size(), block), expected (target.size(), block);
        for (int start : { 0, samples - block, 13 })
        {
            if (! automatic.reader->read (&actual, 0, block, start, true, true)
                || ! scene.reader->read (&expected, 0, block, start, true, true))
            { expect (false, "Cannot decode the JOC render."); return; }
            expect (expected.getMagnitude (0, block) > 0.0001f);
            expectWithinAbsoluteError (difference (actual, expected, 0), 0.0f, 0.0f);
            for (int64_t sample = start; sample < start + block;)
            {
                const auto frame = automatic.timeline->headphonesAt (sample);
                if (! frame || frame->baseLayout != OutputLayout::fiveZero || frame->base.getNumChannels() != 5
                    || frame->base.getNumSamples() != frame->speakers.getNumSamples()
                    || frame->start < 0 || frame->start + frame->base.getNumSamples() > samples)
                { expect (false, "Missing compatible audio at sample " + juce::String (sample)); return; }
                expectWithinAbsoluteError (difference (frame->base, compatible, static_cast<int> (frame->start)),
                                           0.0f, 1.0e-7f);
                sample = frame->start + frame->base.getNumSamples();
            }
        }
    }

    void testTrueHD (juce::AudioFormatManager& formats, const juce::File& file)
    {
        beginTest ("TrueHD preserves channel roles and exact sample positions across Matroska cues");
        bool cancelled = false;
        const auto stereo = juce::AudioChannelSet::stereo();
        juce::String error;
        auto source = ObjectAudio::open (formats, file, stereo, [&] { return cancelled; },
                                        [&] (juce::String e) { error = e; });
        if (! avcodec_find_decoder (AV_CODEC_ID_TRUEHD))
        {
            expect (! source.reader && source.error.isNotEmpty());
            return;
        }
        expect (source.reader != nullptr, source.error);
        if (! source.reader) return;
        expect (source.hasVideo && ! source.timeline && ! source.objectScene);
        expect (source.reader->getChannelLayout() == juce::AudioChannelSet::create5point1());
        expect (source.sourceChannels == 6 && source.reader->numChannels == 6);
        expectWithinAbsoluteError (source.reader->sampleRate, 48000., 0.);
        expect (source.reader->bitsPerSample == 24);
        expectEquals (source.reader->lengthInSamples, juce::int64 { 105600 });
        expect (ObjectAudio::needsPreparation (file, source.reader->getFormatName(), true));
        expect (! ObjectAudio::open (formats, file, stereo, {}, {}, true).reader);

        constexpr int block = 1339;
        juce::AudioBuffer<float> audio (6, block), expected (6, block);
        cancelled = true;
        expect (! source.reader->read (&audio, 0, block, 97201, true, true));
        cancelled = false;
        for (int start : { 97201, 13, 1352, 85067, 105600 - block, 0, 105591 })
        {
            error.clear();
            expected.clear();
            for (int i = 0; i < block && start + i < 105600; ++i)
            {
                expected.setSample (0, i, static_cast<float> ((start + i) % 997) / 8192.f);
                expected.setSample (5, i, static_cast<float> ((start + i) % 541) / 2048.f);
            }
            if (! source.reader->read (&audio, 0, block, start, true, true))
            { expect (false, error); return; }
            expectWithinAbsoluteError (difference (audio, expected, 0), 0.f, 0.f);
        }
    }

    void testMovie (juce::AudioFormatManager& formats, const juce::File& file)
    {
        beginTest ("Movie seeks preserve the audio origin, decoded tail and scene clock");
        const auto stereo = juce::AudioChannelSet::stereo();
        auto reference = ObjectAudio::open (formats, file.createInputStream(), stereo);
        bool cancelled = false;
        auto local = ObjectAudio::open (formats, file, stereo, [&] { return cancelled; });
        expect (reference.reader != nullptr, reference.error);
        expect (local.reader != nullptr, local.error);
        if (! reference.reader || ! local.reader) return;
        expect (local.hasVideo && local.objectScene && local.timeline);
        if (! local.timeline) return;

        // The video lasts 5 s. Its first audio packet starts 250 ms into the movie.
        constexpr int length = 128 * 1536, block = 2137;
        expectEquals (local.reader->lengthInSamples, static_cast<juce::int64> (length));
        juce::AudioBuffer<float> expected (2, length), actual (2, block);
        if (! reference.reader->read (&expected, 0, length, 0, true, true))
        { expect (false, "Could not decode the continuous reference."); return; }
        for (const auto start : { length - block, 63937, 149743, 13, 99131 })
        {
            if (! local.reader->read (&actual, 0, block, start, true, true))
            { expect (false, "Movie seek failed."); return; }
            expectWithinAbsoluteError (difference (actual, expected, start), 0.0f, 0.0f);
            for (const auto sample : { start, start + block - 1 })
            {
                expect (local.timeline->at (sample / 48000.0).available);
                const auto hp = local.timeline->headphonesAt (sample);
                expect (hp && hp->start <= sample && sample < hp->start + hp->speakers.getNumSamples());
            }
        }

        beginTest ("Reopened speaker layouts use the same movie presentation");
        auto surround = ObjectAudio::open (formats, file, juce::AudioChannelSet::create7point1point2());
        expect (surround.reader != nullptr, surround.error);
        expect (local.programme.isNotEmpty() && surround.programme == local.programme);

        beginTest ("Cancelled seeks can restart at an exact sample");
        cancelled = true;
        expect (! local.reader->read (&actual, 0, block, 51727, true, true));
        cancelled = false;
        expect (local.reader->read (&actual, 0, block, 51727, true, true));
        expectWithinAbsoluteError (difference (actual, expected, 51727), 0.0f, 0.0f);

       #if JUCE_MAC && OOA_ABI_MINOR >= 2
        beginTest ("Replacing a local movie invalidates its active seek cursor");
        const juce::TemporaryFile copy (".mkv");
        expect (file.copyFileTo (copy.getFile()));
        juce::String error;
        auto opened = ObjectAudio::open (formats, copy.getFile(), stereo, {},
            [&] (juce::String message) { error = std::move (message); });
        expect (opened.reader != nullptr, opened.error);
        if (! opened.reader) return;
        juce::MemoryBlock bytes;
        expect (file.loadFileAsData (bytes) && copy.getFile().replaceWithData (bytes.getData(), bytes.getSize()));
        expect (! opened.reader->read (&actual, 0, block, length - block, true, true));
        expect (error.isNotEmpty());
       #endif
    }

    static float difference (const juce::AudioBuffer<float>& actual, const juce::AudioBuffer<float>& expected, int offset)
    {
        float error = 0;
        for (int ch = 0; ch < actual.getNumChannels(); ++ch)
            for (int i = 0; i < actual.getNumSamples(); ++i)
            {
                const auto delta = std::abs (actual.getSample (ch, i) - expected.getSample (ch, offset + i));
                if (! std::isfinite (delta)) return std::numeric_limits<float>::infinity();
                error = std::max (error, delta);
            }
        return error;
    }
};
ObjectAudioContainerTests objectAudioContainerTests;
}
#endif
