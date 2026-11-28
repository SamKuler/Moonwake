#include "app/RemotePlaybackService.h"
#include "audio/ObjectAudioReader.h"
#include "fixtures/ObjectAudioProgramme.h"
#include "fixtures/TemporaryDirectoryCleanup.h"

#include <array>
#include <cmath>
#include <limits>
#include <string_view>

namespace
{
using Layout = juce::AudioChannelSet;
using Buffer = juce::AudioBuffer<float>;
constexpr int samplesPerFrame = 1536;

juce::MemoryBlock programme (int frameCount, bool swapTones = false)
{
    juce::MemoryOutputStream first, second, output;
    juce::Base64::convertFromBase64 (first, ObjectAudioFixture::frameBase64);
    juce::Base64::convertFromBase64 (second, ObjectAudioFixture::nextFrameBase64);
    // Every five-frame window in this cyclic sequence has a distinct tone order.
    constexpr std::string_view order = "00000100011001010011101011011111";
    for (int i = 0; i < frameCount; ++i)
    {
        const bool useSecond = order[static_cast<size_t> (i) % order.size()] == '1';
        const auto& frame = useSecond != swapTones ? second : first;
        output.write (frame.getData(), frame.getDataSize());
    }
    return output.getMemoryBlock();
}

struct StreamTrace
{
    juce::int64 furthestByteRead = 0;
    int destructions = 0;
};

class WatchedStream final : public juce::MemoryInputStream
{
public:
    WatchedStream (const juce::MemoryBlock& data, StreamTrace& trace)
        : MemoryInputStream (data, false), state (trace) {}
    ~WatchedStream() override { ++state.destructions; }
    int read (void* dest, int size) override
    {
        const auto n = MemoryInputStream::read (dest, size);
        if (n > 0) state.furthestByteRead = std::max (state.furthestByteRead, getPosition());
        return n;
    }
private:
    StreamTrace& state;
};

PreparedRead readPrepared (PreparedAudioReader& cursor, Buffer& destination, int frame)
{
    const auto deadline = juce::Time::getMillisecondCounterHiRes() + 8000;
    for (;;)
    {
        const auto state = cursor.read (destination, frame, destination.getNumSamples());
        if (state != PreparedRead::pending || juce::Time::getMillisecondCounterHiRes() >= deadline) return state;
        juce::Thread::sleep (2);
    }
}

float difference (const Buffer& a, int fromA, const Buffer& b, int fromB, int length)
{
    float peak = 0;
    for (int ch = 0; ch < a.getNumChannels(); ++ch)
        for (int i = 0; i < length; ++i)
        {
            const auto delta = std::abs (a.getSample (ch, fromA + i) - b.getSample (ch, fromB + i));
            if (! std::isfinite (delta)) return std::numeric_limits<float>::infinity();
            peak = std::max (peak, delta);
        }
    return peak;
}

class ObjectAudioLifecycleTests final : public juce::UnitTest
{
public:
    ObjectAudioLifecycleTests() : UnitTest ("Object audio cursor lifecycle", "object-audio") {}
    void runTest() override
    {
        juce::AudioFormatManager formats;
        formats.registerBasicFormats();
        checkCancellation (formats);
        checkCursors (formats);
    }
private:
    void checkCancellation (juce::AudioFormatManager& formats)
    {
        const auto data = programme (512);
        const auto half = static_cast<juce::int64> (data.getSize() / 2);
        const auto layout = Layout::stereo();
        beginTest ("Cancelling the initial packet index releases the owned source before EOF");
        StreamTrace indexing;
        auto cancelled = ObjectAudio::open (formats, std::make_unique<WatchedStream> (data, indexing), layout,
                                            [&] { return indexing.furthestByteRead >= half; });
        expect (! cancelled.reader && cancelled.error.isNotEmpty(), cancelled.error);
        expectGreaterOrEqual (indexing.furthestByteRead, half);
        expectLessThan (indexing.furthestByteRead, static_cast<juce::int64> (data.getSize()), "Index read through EOF despite cancellation");
        expectEquals (indexing.destructions, 1);

        beginTest ("An incomplete compressed programme releases the owned stream on open failure");
        auto truncated = programme (17);
        truncated.setSize (truncated.getSize() - 13);
        StreamTrace broken;
        auto failed = ObjectAudio::open (formats, std::make_unique<WatchedStream> (truncated, broken), layout);
        expect (! failed.reader && failed.error.isNotEmpty(), failed.error);
        expectEquals (broken.destructions, 1);

        beginTest ("A backward seek observes cancellation during replay and reports the failed read");
        StreamTrace replay;
        juce::String error;
        bool cancelReplay = false;
        auto playing = ObjectAudio::open (formats, std::make_unique<WatchedStream> (data, replay), layout,
                                           [&] { return cancelReplay && replay.furthestByteRead >= half; }, [&] (juce::String detail) { error = std::move (detail); });
        expect (playing.reader != nullptr, playing.error);
        if (! playing.reader) return;
        Buffer block (layout.size(), 97);
        const auto end = playing.reader->lengthInSamples;
        expect (playing.reader->read (&block, 0, 97, end - 97, true, true), error);
        const auto target = end * 3 / 4;
        replay.furthestByteRead = 0;
        expect (playing.reader->read (&block, 0, 97, target, true, true), error);
        const auto completedSeekExtent = replay.furthestByteRead;

        expect (playing.reader->read (&block, 0, 97, end - 97, true, true), error);
        replay.furthestByteRead = 0;
        cancelReplay = true;
        expect (! playing.reader->read (&block, 0, 97, target, true, true));
        expect (error.isNotEmpty(), "Expected the seek failure through the reader error callback");
        expectGreaterOrEqual (replay.furthestByteRead, half);
        expectLessThan (replay.furthestByteRead, completedSeekExtent, "Cancelled replay read as far as the completed seek");
        expectEquals (replay.destructions, 0);
        playing.reader.reset();
        expectEquals (replay.destructions, 1);
    }

    void checkCursors (juce::AudioFormatManager& formats)
    {
        beginTest ("Two prepared layout cursors seek independently against full sequential PCM");
        const auto root = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile (juce::Uuid().toString());
        juce::ScopeGuard cleanup { [&] { deleteTestDirectory (root); } };
        auto file = root.getChildFile ("scene.ec3");
        constexpr int frameCount = 36;
        auto data = programme (frameCount);
        if (root.createDirectory().failed() || ! file.replaceWithData (data.getData(), data.getSize()))
        { expect (false, "Could not create the compressed test programme"); return; }
        RemotePlaybackService service (root.getChildFile ("cache"), MusicSourceStore (root.getChildFile ("sources.json")));
        TrackSource source;
        source.path = file.getFullPathName();
        const auto factory = service.reference (source);
        const std::array layouts { Layout::stereo(), Layout::create7point1point2() };
        std::array<Buffer, 2> reference;
        std::array<std::shared_ptr<PreparedAudioReader>, 2> cursors;
        constexpr int window = 5 * samplesPerFrame;
        // Equal within-frame offsets make a stale PCM block detectable by tone order.
        constexpr std::array starts { 1, 27, 6, 20, 9, 2 };
        juce::String identity;
        for (size_t i = 0; i < layouts.size(); ++i)
        {
            auto opened = ObjectAudio::open (formats, std::make_unique<juce::MemoryInputStream> (data, false), layouts[i]);
            expect (opened.reader && opened.objectScene, opened.error);
            if (! opened.reader) return;
            expectEquals (opened.reader->lengthInSamples, static_cast<juce::int64> (frameCount * samplesPerFrame));
            expect (opened.reader->getChannelLayout() == layouts[i]);
            if (i == 0) identity = opened.programme;
            expect (identity.isNotEmpty() && opened.programme == identity);
            reference[i].setSize (layouts[i].size(), frameCount * samplesPerFrame);
            if (! opened.reader->read (&reference[i], 0, reference[i].getNumSamples(), 0, true, true))
            { expect (false, "Could not render the sequential reference"); return; }
            Buffer direct (layouts[i].size(), window);
            for (size_t seek = 0; seek < starts.size(); ++seek)
            {
                const int at = starts[seek] * samplesPerFrame + 113;
                for (size_t earlier = 0; earlier < seek; ++earlier)
                    expect (difference (reference[i], at, reference[i], starts[earlier] * samplesPerFrame + 113, window) > 0.001f,
                            "The selected seek positions have indistinguishable PCM");
                expect (opened.reader->read (&direct, 0, window, at, true, true));
                expectWithinAbsoluteError (difference (direct, 0, reference[i], at, window), 0.0f, 1.0e-6f,
                                           "Decoder replay at sample " + juce::String (at));
            }
            cursors[i] = factory (layouts[i]);
            if (! cursors[i]) { expect (false, "Could not obtain a prepared cursor"); return; }
        }
        for (size_t step = 0; step < starts.size(); ++step)
            for (size_t i = 0; i < cursors.size(); ++i)
            {
                const auto which = i == 0 ? step : starts.size() - step - 1;
                const auto at = starts[which] * samplesPerFrame + 113;
                Buffer block (layouts[i].size(), window);
                auto& reader = *cursors[i];
                const auto result = readPrepared (reader, block, at);
                expect (result == PreparedRead::ready, reader.error());
                if (result != PreparedRead::ready) return;
                expect (reader.format().layout == layouts[i]);
                expectEquals (reader.format().programme, identity);
                expectWithinAbsoluteError (difference (block, 0, reference[i], at, window), 0.0f, 1.0e-6f,
                                           layouts[i].getDescription() + " at sample " + juce::String (at));
            }

        beginTest ("A factory rejects changed bytes after the original cursors release the programme");
        for (auto& cursor : cursors) cursor.reset();
        const auto oldSize = file.getSize();
        const auto oldTime = file.getLastModificationTime();
        auto changed = programme (frameCount, true);
        if (! file.replaceWithData (changed.getData(), changed.getSize()) || ! file.setLastModificationTime (oldTime))
        { expect (false, "Could not replace the programme while retaining its file attributes"); return; }
        expectEquals (file.getSize(), oldSize);
        expectEquals (file.getLastModificationTime().toMilliseconds(), oldTime.toMilliseconds());
        auto reopened = factory (layouts.front());
        if (! reopened) { expect (false, "Could not obtain the replacement cursor"); return; }
        Buffer block (layouts.front().size(), 97);
        expect (readPrepared (*reopened, block, 0) == PreparedRead::failed, "Replacement published audio from a different programme");
        expect (reopened->error().isNotEmpty());
        auto fresh = service.reference (source) (layouts.front());
        if (! fresh) { expect (false, "Could not create a fresh programme reference"); return; }
        expect (readPrepared (*fresh, block, 0) == PreparedRead::ready, fresh->error());
        expect (fresh->format().programme.isNotEmpty() && fresh->format().programme != identity);
    }
};

static ObjectAudioLifecycleTests objectAudioLifecycleTests;
}
