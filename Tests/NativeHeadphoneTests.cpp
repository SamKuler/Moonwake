#include "audio/AppleSpatialMixer.h"
#include "audio/HeadphoneFrame.h"
#include "audio/ObjectAudioReader.h"
#include "fixtures/LibraryAudioBackend.h"
#include "fixtures/ObjectAudioProgramme.h"

#include <algorithm>

namespace
{
using Set = juce::AudioChannelSet;
using Frame = ObjectAudio::HeadphoneFrame;
using Fallback = ObjectAudio::NativeFallback;
using Buffer = juce::AudioBuffer<float>;

#if MOONWAKE_OOA_HAS_916
constexpr auto room = OutputLayout::nineOneSix;
#else
constexpr auto room = OutputLayout::sevenOneFour;
#endif

// The synthetic E-AC-3 carrier is shared with movingProgramme. Each suffix supplies
// the OAMD and JOC payloads, continuous sequence number and syncframe CRC.
juce::MemoryBlock programme (std::initializer_list<const char*> suffixes)
{
    juce::MemoryOutputStream carrier, bytes;
    juce::Base64::convertFromBase64 (carrier, ObjectAudioFixture::frameBase64);
    for (const auto* suffix : suffixes)
    {
        bytes.write (carrier.getData(), 384);
        juce::Base64::convertFromBase64 (bytes, suffix);
    }
    return bytes.getMemoryBlock();
}

float difference (const float* a, const float* b, int count)
{
    float peak = 0;
    for (int n = 0; n < count; ++n)
        peak = std::max (peak, std::abs (a[n] - b[n]));
    return peak;
}

class NativeHeadphoneTests final : public juce::UnitTest
{
public:
    NativeHeadphoneTests() : UnitTest ("Native headphone signals", "object-audio") {}

    void runTest() override
    {
        beginTest ("Capturing JOC signals preserves the stereo render");
        const auto moving = ObjectAudioFixture::movingProgramme();
        Buffer dry, reference;
        auto scene = decode (moving, Set::stereo(), dry);
        if (! scene.timeline || ! decode (moving, Set::stereo(), reference, false).reader) return;
        const auto layout = toAudioChannelSet (room);
        expectEquals (dry.getNumSamples(), 15 * 1536);
        for (int ch = 0; ch < 2; ++ch)
            expectWithinAbsoluteError (difference (dry.getReadPointer (ch), reference.getReadPointer (ch),
                                                   dry.getNumSamples()), 0.0f, 1.0e-7f);

        expect (! scene.timeline->headphonesAt (dry.getNumSamples()));
        for (auto target : { OutputLayout::fiveOne, OutputLayout::fiveOneTwo, OutputLayout::sevenOne,
                             OutputLayout::fiveOneFour, OutputLayout::sevenOneTwo, OutputLayout::sevenOneFour })
            checkPhysical (moving, target, *scene.timeline);
       #if MOONWAKE_OOA_HAS_916
        checkPhysical (moving, OutputLayout::nineOneSix, *scene.timeline);
       #endif

        beginTest ("A backward seek and Matroska leading trim keep motion aligned with the source samples");
        const auto before = scene.timeline->headphonesAt (1700);
        Buffer seek (2, 32);
        expect (scene.reader->read (&seek, 0, 32, 1700, true, true));
        const auto after = scene.timeline->headphonesAt (1700);
        if (! before || ! after || before->native.getNumChannels() != 2 || after->native.getNumChannels() != 2)
        { expect (false, "Both dynamic signals must survive a rewind."); return; }
        expectWithinAbsoluteError (difference (before->native.getReadPointer (0), after->native.getReadPointer (0),
                                              after->native.getNumSamples()), 0.0f, 1.0e-7f);
        const auto root = juce::File (MOONWAKE_SOURCE_DIR).getChildFile ("Tests/fixtures/ContainerTiming");
        juce::MemoryBlock container, raw;
        if (! root.getChildFile ("xiph--40000000.mka").loadFileAsData (container)
            || ! root.getChildFile ("two.ec3").loadFileAsData (raw))
        { expect (false, "Could not load the laced E-AC-3 fixture."); return; }
        const auto at = std::search (container.begin(), container.end(), raw.begin(), raw.end());
        if (at == container.end()) { expect (false, "Missing access units."); return; }
        std::copy_n (moving.begin(), raw.getSize(), at);
        auto trimmed = decode (container, Set::stereo(), dry);
        if (! trimmed.timeline) return;
        auto first = trimmed.timeline->headphonesAt (0);
        if (! first || first->positions.size() != 2) { expect (false, "Missing trim-aligned objects."); return; }
        // Source sample 1920 is 385 steps into a 513-step transition towards top front.
        const auto t = 385.0f / 513;
        const auto right = Spatial::fromCartesian ({ 1 - 30.0f / 62 * t, t, (36.0f - 4 * t) / 62 - 1 });
        expectWithinAbsoluteError (first->positions[1].front().azimuth, right.azimuth, 0.001f);
        expectWithinAbsoluteError (first->positions[1].front().elevation, right.elevation, 0.001f);
        expectWithinAbsoluteError (first->positions[0].front().azimuth, -right.azimuth, 0.001f);
        for (int i = 0; i < 2; ++i)
            expectWithinAbsoluteError (difference (first->native.getReadPointer (i),
                after->native.getReadPointer (i, 1920 - static_cast<int> (after->start)),
                first->native.getNumSamples()), 0.0f, 1.0e-7f);

        beginTest ("Front slots match OOA per sample across interrupted ramps, deactivation and reactivation");
        // The first 2048-sample ramp targets unity on the left and -6 dB on the right.
        // Sample 1536 interrupts both with a 512-sample ramp to silence and unity respectively.
        // At sample 3072 the left slot starts again from silence.
        auto gain = decode (programme ({
            "AAAAWDgAJRrMgCAA4BgjQAD/EACAQJT8BAIDjIAgAJAEQAAQEBXAVAAUAAAFIo+Z",
            "AAAAAAAAAABYOAAgGsyAIACQGCKgAHD8BAIDjIAgAJAEQAAwEBXAVAAUAAAEgicB",
            "AAAAAFg4ACQazIAgANAYIyAAYgAQCAfgIBADjIAgAJAEQABQEBXAVAAUAAAFAmWD"
        }), Set::stereo(), dry);
        if (! gain.timeline) return;
        Buffer mono (2, dry.getNumSamples());
        for (int sample = 0; sample < dry.getNumSamples();)
        {
            auto frame = gain.timeline->headphonesAt (sample);
            if (! frame || frame->native.getNumChannels() != 2 || frame->native.getNumSamples() <= 0)
            { expect (false, "Missing independent front slots."); return; }
            const int count = frame->native.getNumSamples();
            for (int i = 0; i < 2; ++i)
            {
                const auto ch = layout.getChannelIndexForType (i == 0 ? Set::left : Set::right);
                expectWithinAbsoluteError (difference (frame->native.getReadPointer (i),
                    frame->speakers.getReadPointer (ch), count), 0.0f, 1.0e-6f);
                mono.copyFrom (i, sample, frame->native, i, 0, count);
            }
            sample += count;
        }
        expect (mono.getMagnitude (0, 0, 1536) > 0.01f && mono.getMagnitude (0, 3584, 512) > 0.01f);
        expectWithinAbsoluteError (mono.getMagnitude (0, 2048, 1024), 0.0f, 1.0e-7f);
        expect (mono.getMagnitude (1, 2048, 1024) > 0.01f);

        beginTest ("A mixed scene keeps the named top rear bed independent of the right object");
        auto mixed = decode (programme ({ "AAAAWDgAJRrMgCAA4BKAQAABFgABEPwEAgADjIAgAJAEQAAQEBXAVAAUAAAFInIB" }),
                             Set::stereo(), dry);
        auto frame = mixed.timeline ? mixed.timeline->headphonesAt (0) : nullptr;
        if (! frame || frame->positions.size() != 2) { expect (false, "Missing mixed source planes."); return; }
        expect (frame->fallback == Fallback::none && frame->positions[0].front().azimuth < -90
                && frame->positions[0].front().elevation > 0 && frame->positions[1].front().azimuth > 0);
        const auto mixedScene = mixed.timeline->at (1024. / 48000);
        const auto meteredFrame = mixed.timeline->headphonesAt (1024);
        expect (meteredFrame && mixedScene.bed && mixedScene.bed->size() == 1 && mixedScene.bed->front().speaker == Set::topRearLeft
                && juce::approximatelyEqual (mixedScene.bed->front().peak,
                    meteredFrame->native.getMagnitude (0, 0, meteredFrame->native.getNumSamples())));
        expect (mixedScene.signals && mixedScene.signals->size() == 1 && mixedScene.signals->front().id == frame->slots.back().id);
        expect (frame->slots.size() == 2 && ! frame->slots[0].dynamic && frame->slots[0].speaker == Set::topRearLeft
                && frame->slots[1].dynamic && mixedScene.points.size() == 1
                && frame->slots[1].id == mixedScene.points[0].id && frame->slots[1].ordinal == mixedScene.points[0].ordinal);
        expectWithinAbsoluteError (difference (frame->native.getReadPointer (0),
            frame->speakers.getReadPointer (layout.getChannelIndexForType (Set::topRearLeft)),
            frame->native.getNumSamples()), 0.0f, 1.0e-6f);

        beginTest ("The active slot's exemption determines whether a -6 dB surround trim needs the room renderer");
        const auto surroundTrim = programme ({ "AAAAWDgAJRrMgCAA4BhCoAAiA/AIIjAv8FADjIAgAJAEQAAQEBXAVAAUAAAFIh3V" });
        checkFallback (surroundTrim, Fallback::unsupportedControls, room);
        // This stream sets only trim configuration 8. A 5.1 target selects configuration 1.
        auto fiveOne = decode (surroundTrim, Set::create5point1(), dry);
        const auto smallerRoom = fiveOne.timeline ? fiveOne.timeline->headphonesAt (0) : nullptr;
        expect (smallerRoom && smallerRoom->fallback == Fallback::none && smallerRoom->native.getNumChannels() == 2);
        auto exempt = decode (programme ({ "AAAAWDgAJRrMgCAA4BhCoAAiA/AIIjAv8FGDjIAgAJAEQAAQEBXAVAAUAAAFIlhN" }),
                              Set::stereo(), dry);
        auto direct = exempt.timeline ? exempt.timeline->headphonesAt (0) : nullptr;
        expect (direct && direct->fallback == Fallback::none && direct->native.getNumChannels() == 2
                && direct->native.getMagnitude (0, 0, direct->native.getNumSamples()) > 0.01f);

        beginTest ("Snap, ISF and pure beds deliver a single intact virtual speaker mix with the source reason");
        checkFallback (programme ({ "AAAAAFg4ACQazIAgANAYIyAAYgAQCIfgIBADjIAgAJAEQAAQEBXAVAAUAAAFAg83" }),
                       Fallback::unsupportedControls, room);
        checkFallback (programme ({ "AAAAWDgAJRrMgCAAsDEBCgAAiEIQCAADjIAgAMAMQAAQEBAQFcBUAAAUAAAFIr0J" }),
                       Fallback::isf, OutputLayout::sevenOneFour);
        juce::MemoryOutputStream bed;
        juce::Base64::convertFromBase64 (bed, ObjectAudioFixture::frameBase64);
        checkFallback (bed.getMemoryBlock(), Fallback::noDynamicObjects, room);
    }

private:
    void checkPhysical (const juce::MemoryBlock& data, OutputLayout target, const ObjectAudio::SceneTimeline& stereo)
    {
        beginTest (toString (target) + " keeps the primary mix and exposes the same JOC planes and object IDs through the tail");
        const auto layout = toAudioChannelSet (target);
        Buffer speakers, reference;
        auto physical = decode (data, layout, speakers);
        if (! physical.timeline || ! decode (data, layout, reference, false).reader) return;
        const auto points = physical.timeline->at (1535. / 48000).points;
        if (points.size() != 2) { expect (false, "Missing object identities."); return; }
        float maxError = 0;
        for (int ch = 0; ch < layout.size(); ++ch)
            maxError = std::max (maxError, difference (speakers.getReadPointer (ch), reference.getReadPointer (ch),
                                                       speakers.getNumSamples()));
        for (int sample = 0; sample < speakers.getNumSamples();)
        {
            const auto frame = stereo.headphonesAt (sample);
            const auto bus = physical.timeline->headphonesAt (sample);
            if (! frame || ! bus || frame->start != sample || bus->start != sample
                || frame->speakers.getNumChannels() != getChannelCount (room) || bus->speakers.getNumChannels() != 0)
            { expect (false, "Speaker reference or clock mismatch at " + juce::String (sample)); return; }
            const auto count = frame->speakers.getNumSamples();
            if (count <= 0 || count > speakers.getNumSamples() - sample || bus->speakers.getNumSamples() != count
                || frame->native.getNumSamples() != count || bus->native.getNumSamples() != count
                || frame->native.getNumChannels() != 2 || bus->native.getNumChannels() != 2
                || frame->slots.size() != 2 || bus->slots.size() != 2)
            { expect (false, "Missing independent JOC signals."); return; }
            expect (frame->layout == room && bus->layout == target && bus->positions == frame->positions);
            for (size_t i = 0; i < points.size(); ++i)
            {
                const auto& slot = bus->slots[i];
                expect (slot.dynamic && slot.id == points[i].id && slot.ordinal == points[i].ordinal
                        && slot.id == frame->slots[i].id && slot.ordinal == frame->slots[i].ordinal);
                const auto ch = static_cast<int> (i);
                maxError = std::max (maxError, difference (bus->native.getReadPointer (ch),
                                                           frame->native.getReadPointer (ch), count));
            }
            if (target == room)
                for (int ch = 0; ch < layout.size(); ++ch)
                    maxError = std::max (maxError, difference (frame->speakers.getReadPointer (ch),
                                                               speakers.getReadPointer (ch, sample), count));
            sample += count;
        }
        expectWithinAbsoluteError (maxError, 0.0f, 1.0e-7f);
        expect (! physical.timeline->headphonesAt (speakers.getNumSamples()));
    }

    ObjectAudio::Opened decode (const juce::MemoryBlock& data, const Set& layout, Buffer& pcm, bool capture = true)
    {
        juce::AudioFormatManager formats;
        auto result = ObjectAudio::open (formats, std::make_unique<juce::MemoryInputStream> (data, true),
            layout, {}, [this] (const juce::String& error) { expect (false, error); }, true);
        if (! result.reader || ! result.timeline) { expect (false, result.error); return {}; }
        if (! capture) result.timeline.reset();
        pcm.setSize (layout.size(), static_cast<int> (result.reader->lengthInSamples));
        if (! result.reader->read (&pcm, 0, pcm.getNumSamples(), 0, true, true))
        { expect (false, "Could not read the complete programme."); return {}; }
        return result;
    }

    void checkFallback (const juce::MemoryBlock& data, Fallback reason, OutputLayout layout)
    {
        Buffer dry;
        const auto result = decode (data, Set::stereo(), dry);
        const auto frame = result.timeline ? result.timeline->headphonesAt (0) : nullptr;
        if (! frame) { expect (false, "Missing virtual speaker mix."); return; }
        expect (frame->layout == layout && frame->fallback == reason && ! result.timeline->at (0).editable);
        expect (frame->native.getNumChannels() == 0 && frame->slots.empty() && frame->positions.empty());
        expect (frame->speakers.getMagnitude (0, frame->speakers.getNumSamples()) > 0.01f);
        auto physical = decode (data, toAudioChannelSet (layout), dry);
        const auto fallback = physical.timeline ? physical.timeline->headphonesAt (0) : nullptr;
        expect (fallback && ! physical.timeline->at (0).editable && fallback->fallback == reason && fallback->native.getNumChannels() == 0
                && fallback->slots.empty() && fallback->speakers.getNumChannels() == 0);
        expect (dry.getMagnitude (0, dry.getNumSamples()) > 0.01f);
    }
};

NativeHeadphoneTests nativeHeadphoneTests;

class ObjectMixControls final : public juce::UnitTest
{
    static constexpr int rate = 48000, block = 256, period = 1536, interval = 2 * period;
    static constexpr int length = 10 * interval, settled = 2048;

    struct Programme final : PreparedAudioReader
    {
        PreparedAudioFormat metadata;
        std::shared_ptr<ObjectAudio::SceneTimeline> timeline;
        Buffer pcm;
        juce::WaitableEvent prefetched;
        int completed = 0;

        PreparedAudioFormat format() const override { return metadata; }
        juce::String error() const override { return {}; }
        std::shared_ptr<const ObjectAudio::SceneTimeline> objectTimeline() const override { return timeline; }
        PreparedRead read (Buffer& destination, juce::int64 first, int count) override
        {
            for (int ch = 0; ch < pcm.getNumChannels(); ++ch)
                destination.copyFrom (ch, 0, pcm, ch, static_cast<int> (first), count);
            // Both occurrences fit in the FIFO. A free-running offline callback
            // can overtake the worker after the initial 4096-frame prefill.
            if (first + count == length && ++completed % 2 == 0)
                prefetched.signal();
            return PreparedRead::ready;
        }
    };

public:
    ObjectMixControls() : UnitTest ("Object mix controls", "object-audio") {}

    void runTest() override
    {
        beginTest ("Decode a repeating wide-left and upper-right pair");
        juce::MemoryOutputStream frame, source;
        expect (juce::Base64::convertFromBase64 (frame, ObjectAudioFixture::wideAndTopSideBase64));
        for (int i = 0; i < length / period; ++i) source.write (frame.getData(), frame.getDataSize());

        for (const auto layout : { OutputLayout::stereo, OutputLayout::fiveOne, OutputLayout::fiveOneTwo,
                                   OutputLayout::sevenOneTwo, room })
        {
            const auto bus = toAudioChannelSet (layout);
            juce::AudioFormatManager formats;
            auto opened = ObjectAudio::open (formats, std::make_unique<juce::MemoryInputStream> (source.getMemoryBlock(), true),
                                             bus, {}, {}, true);
            if (! opened.reader || ! opened.timeline) { expect (false, opened.error); return; }
            auto track = std::make_shared<Programme>();
            track->metadata = { bus, rate, length, true, opened.programme };
            track->timeline = opened.timeline;
            track->pcm.setSize (bus.size(), length);
            if (! opened.reader->read (&track->pcm, 0, length, 0, true, true))
            { expect (false, "Could not decode the JOC pair."); return; }
            check (track, layout, MonitorMode::speakers);
            if (layout == OutputLayout::stereo)
                check (track, layout, MonitorMode::before);
            else if (layout == room)
            {
                check (track, layout, MonitorMode::binaural);
                if (AppleSpatialMixer::available()) check (track, layout, MonitorMode::apple);
            }
        }
    }

private:
    void check (const std::shared_ptr<Programme>& track, OutputLayout layout, MonitorMode mode)
    {
        const auto name = toString (layout) + "-" + monitorModeId (mode);
        beginTest (name + " changes individual objects during prefetched playback");
        auto backend = std::make_unique<LibraryAudioBackend>();
        auto& device = *backend;
        AudioEngine engine (std::move (backend));
        engine.setGain (1);
        for (auto error : { engine.initialise(), engine.setOutputLayout (layout), engine.setMonitorMode (mode) })
            if (error.isNotEmpty()) { expect (false, error); return; }
        Spatial::Settings settings;
        settings.renderer = Spatial::Renderer::native;
        engine.setSpatialSettings (settings);

        AudioPlaybackItem first { {}, 41 };
        first.openRemote = [track] (Set) { return track; };
        auto next = first;
        next.token = 42;
        if (! engine.loadPlaybackPlan ({ { first, next } }))
        { expect (false, "Could not load both occurrences."); return; }
        if (! track->prefetched.wait (5000)) { expect (false, "Second occurrence did not prefetch."); return; }
        const auto scene = engine.getObjectScene();
        if (! scene.editable || scene.points.size() != 2)
        { expect (false, "The decoded scene needs two editable objects."); return; }

        const auto width = getChannelCount (engine.getDeviceOutputLayout());
        const auto path = juce::SystemStats::getEnvironmentVariable ("MOONWAKE_OBJECT_EXPORT_DIR", {});
        Buffer recording (width, path.isEmpty() ? 0 : 10 * interval);
        int written = 0;
        const auto render = [&]
        {
            const auto before = engine.getPlaybackProgress();
            Buffer result (width, interval);
            for (int pos = 0; pos < interval; pos += block)
            {
                Buffer slice (result.getArrayOfWritePointers(), width, pos, block);
                juce::UnitTestAllocationChecker allocations (*this);
                device.renderPhysicalOutputs (slice);
            }
            const auto after = engine.getPlaybackProgress();
            const auto advanced = static_cast<int> (after.sequence - before.sequence) * length
                                + juce::roundToInt ((after.positionSeconds - before.positionSeconds) * rate);
            expectEquals (advanced, interval, "Consumed frames at " + juce::String (before.positionSeconds, 4) + " s");
            if (path.isNotEmpty())
            {
                for (int ch = 0; ch < width; ++ch) recording.copyFrom (ch, written, result, ch, 0, interval);
                written += interval;
            }
            return result;
        };
        // The encoded signal repeats each period after codec preroll. Compare
        // equal phases after the edit ramp and the headphone filters settle.
        const auto compare = [&] (const Buffer& actual, const Buffer& reference, float scale, const juce::String& label)
        {
            float peak = 0;
            for (int ch = 0; ch < width; ++ch)
                for (int i = settled; i < interval; ++i)
                    peak = std::max (peak, std::abs (actual.getSample (ch, i) - scale * reference.getSample (ch, i)));
            expectWithinAbsoluteError (peak, 0.f, 2.e-5f, label);
        };
        engine.play();
        const auto dry = render();
        expect (dry.getMagnitude (settled, interval - settled) > .001f);
        if (mode == MonitorMode::speakers) compare (dry, track->pcm, 1, "Original OOA mix");
        if (mode == MonitorMode::before) expect (engine.spatialMonitor().native);

        const auto reset = engine.getObjectMix();
        auto mute = reset;
        // Edits arrive in selection order, independently of the decoded plane index.
        mute.edits[0].id = scene.points[1].id;
        mute.edits[0].muted = true;
        expect (engine.setObjectMix (mute));
        const auto muted = render();

        auto solo = reset;
        solo.edits[0].id = scene.points[0].id;
        solo.edits[0].solo = true;
        expect (engine.setObjectMix (solo));
        const auto isolated = render();
        expect (isolated.getMagnitude (settled, interval - settled) > .001f);
        compare (isolated, muted, 1, "Solo left and mute right isolate the same object");

        auto quiet = solo;
        quiet.edits[0].gainDb = juce::Decibels::gainToDecibels (.5f);
        quiet.edits[0].position = ObjectAudio::Position { 1, .5f, 0 };
        settings.bypassed = true;
        engine.setSpatialSettings (settings);
        expect (engine.setObjectMix (quiet));
        compare (render(), isolated, .5f, "Spatial bypass preserves object gain and solo at the authored position");
        settings.bypassed = false;
        engine.setSpatialSettings (settings);

        solo.edits[0].position = ObjectAudio::Position { 0, .5f, 0 };
        expect (engine.setObjectMix (solo));
        const auto left = render();
        solo.edits[0].position->x = 1;
        expect (engine.setObjectMix (solo));
        const auto right = render();
        const auto& bus = track->metadata.layout;
        const auto l = width == 2 ? 0 : std::max (bus.getChannelIndexForType (Set::leftSurroundSide),
                                                 bus.getChannelIndexForType (Set::leftSurround));
        const auto r = width == 2 ? 1 : std::max (bus.getChannelIndexForType (Set::rightSurroundSide),
                                                 bus.getChannelIndexForType (Set::rightSurround));
        const auto rms = [] (const Buffer& pcm, int ch) { return pcm.getRMSLevel (ch, settled, interval - settled); };
        expect (rms (left, l) > rms (left, r) && rms (right, r) > rms (right, l), "The solo object follows the edited side");

        expect (engine.setObjectMix (reset));
        compare (render(), dry, 1, "Reset restores the unedited signal");
        mute.edits[1].id = scene.points[0].id;
        mute.edits[1].muted = true;
        expect (engine.setObjectMix (mute));
        compare (render(), dry, 0, "Both objects muted");

        beginTest (name + " retains mutes across seek and releases them at the next occurrence");
        if (! engine.seekToSeconds (static_cast<double> (length - interval) / rate))
        { expect (false, "Could not seek to the final two access units."); return; }
        if (! track->prefetched.wait (5000)) { expect (false, "Second occurrence did not prefetch after seek."); return; }
        expectEquals (juce::roundToInt (engine.getCurrentPositionSeconds() * rate), length - interval);
        settings.bypassed = true;
        engine.setSpatialSettings (settings);
        compare (render(), dry, 0, "Mute after seek and spatial bypass");
        settings.bypassed = false;
        engine.setSpatialSettings (settings);
        const auto input = engine.getSourceMonitor();
        expect (input.available && *std::max_element (input.peaks.begin(), input.peaks.end()) > .01f,
                "Object edits leave the compatible channel feed intact");
        compare (render(), dry, 1, "The next track reuses the element IDs with its original mix");
        expect (engine.getPlaybackProgress().token == next.token && ! engine.getObjectMix().active());
        expect (! engine.setObjectMix (mute));
        if (path.isNotEmpty()) exportAudio (juce::File (path), name, recording);
    }

    void exportAudio (const juce::File& folder, const juce::String& name, const Buffer& audio)
    {
        expect (folder.createDirectory().wasOk());
        juce::TemporaryFile target (folder.getChildFile (name + ".wav"));
        std::unique_ptr<juce::OutputStream> stream = target.getFile().createOutputStream();
        const auto layout = audio.getNumChannels() == 2 ? Set::stereo() : Set::discreteChannels (audio.getNumChannels());
        auto writer = juce::WavAudioFormat().createWriterFor (stream, juce::AudioFormatWriterOptions()
            .withSampleRate (rate).withChannelLayout (layout).withBitsPerSample (32)
            .withSampleFormat (juce::AudioFormatWriterOptions::SampleFormat::floatingPoint));
        expect (writer && writer->writeFromAudioSampleBuffer (audio, 0, audio.getNumSamples()));
        writer.reset();
        expect (target.overwriteTargetFileWithTemporary());
    }
};

ObjectMixControls objectMixControls;
}
