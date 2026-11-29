#include "audio/ObjectAudioReader.h"
#include <map>

#if MOONWAKE_OBJECT_AUDIO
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
                    for (int channel = 0; channel < layout.size(); ++channel)
                    {
                        const auto role = layout.getTypeOfChannel (channel);
                        const auto peak = pcm.getMagnitude (channel, 0, pcm.getNumSamples());
                        // The authored bed contains only the two named top-rear speakers.
                        if (role == juce::AudioChannelSet::topRearLeft || role == juce::AudioChannelSet::topRearRight)
                            expect (peak > 0.0001f, "The authored bed did not reach its top-rear speaker.");
                        else
                            expectWithinAbsoluteError (peak, 0.0f, 0.00000001f,
                                                       "The top-rear bed reached a different speaker role.");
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
