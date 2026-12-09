#include "audio/HeadphoneFrame.h"
#include "audio/ObjectAudioReader.h"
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
        beginTest ("Stereo remains unchanged and every virtual channel matches a separate room render through the tail");
        const auto moving = ObjectAudioFixture::movingProgramme();
        Buffer dry, reference, speakers;
        auto scene = decode (moving, Set::stereo(), dry);
        if (! scene.timeline || ! decode (moving, Set::stereo(), reference, false).reader) return;
        const auto layout = toAudioChannelSet (room);
        auto physical = decode (moving, layout, speakers);
        if (! physical.timeline) return;
        expect (! physical.timeline->headphonesAt (0));
        expectEquals (dry.getNumSamples(), 15 * 1536);
        for (int ch = 0; ch < 2; ++ch)
            expectWithinAbsoluteError (difference (dry.getReadPointer (ch), reference.getReadPointer (ch),
                                                   dry.getNumSamples()), 0.0f, 1.0e-7f);

        float maxError = 0;
        for (int sample = 0; sample < dry.getNumSamples();)
        {
            const auto frame = scene.timeline->headphonesAt (sample);
            if (! frame || frame->start != sample || frame->speakers.getNumChannels() != layout.size())
            { expect (false, "Virtual channel or time discontinuity at " + juce::String (sample)); return; }
            const int count = frame->speakers.getNumSamples();
            if (count <= 0 || count > dry.getNumSamples() - sample)
            { expect (false, "Invalid retained frame length."); return; }
            expect (frame->layout == room && frame->native.getNumSamples() == count);
            for (int ch = 0; ch < layout.size(); ++ch)
                maxError = std::max (maxError, difference (frame->speakers.getReadPointer (ch),
                                                          speakers.getReadPointer (ch, sample), count));
            sample += count;
        }
        expectWithinAbsoluteError (maxError, 0.0f, 1.0e-7f);
        expect (! scene.timeline->headphonesAt (dry.getNumSamples()));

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
        expectWithinAbsoluteError (difference (frame->native.getReadPointer (0),
            frame->speakers.getReadPointer (layout.getChannelIndexForType (Set::topRearLeft)),
            frame->native.getNumSamples()), 0.0f, 1.0e-6f);

        beginTest ("The active slot's exemption determines whether a -6 dB surround trim needs the room renderer");
        checkFallback (programme ({ "AAAAWDgAJRrMgCAA4BhCoAAiA/AIIjAv8FADjIAgAJAEQAAQEBXAVAAUAAAFIh3V" }),
                       Fallback::unsupportedControls, room);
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
        expect (frame->layout == layout && frame->fallback == reason);
        expect (frame->native.getNumChannels() == 0 && frame->positions.empty());
        expect (frame->speakers.getMagnitude (0, frame->speakers.getNumSamples()) > 0.01f);
    }
};

NativeHeadphoneTests nativeHeadphoneTests;
}
