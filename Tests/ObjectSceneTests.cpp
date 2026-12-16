#include "audio/ObjectAudioReader.h"
#include "audio/HeadphoneFrame.h"
#include "fixtures/ObjectAudioProgramme.h"

#include <algorithm>
#include <array>

namespace
{
class ObjectSceneTests final : public juce::UnitTest
{
public:
    ObjectSceneTests() : UnitTest ("Object scene timeline", "object-audio") {}

    void runTest() override
    {
        using Timeline = ObjectAudio::SceneTimeline;
        beginTest ("Trimmed samples, interrupted ramps and activation boundaries follow the reader clock");
        Timeline scene (48000);
        constexpr uint64_t id = 0x300000000ULL;
        const std::array<Timeline::Update, 3> changes {{
            { 0, 0, {{ id, 0, { 0, 0, 0 } }} },
            { 100, 511, {{ id, 0, { 1, 0, 0 } }} },
            { 356, 511, {{ id, 0, { 0, 1, 0 } }} }
        }};
        const std::array<Timeline::Interval, 2> kept {{ { 100, 228 }, { 356, 3000 } }};
        scene.append (0, 1, changes, kept);
        const auto middle = scene.at (383.0 / 48000);
        expect (middle.available && middle.points.size() == 1);
        if (! middle.points.empty())
        {
            // At the interruption X was 0.5. 256 more samples traverse half the second ramp.
            expectWithinAbsoluteError (middle.points[0].x, .25f, .00001f);
            expectWithinAbsoluteError (middle.points[0].y, .50f, .00001f);
        }
        beginTest ("Object editing follows the playhead after read-ahead evicts the original voice buffers");
        auto retained = std::make_shared<ObjectAudio::HeadphoneFrame>();
        retained->native.setSize (1, 2772);
        retained->native.clear();
        retained->native.setSample (0, 53, -.25f);
        retained->speakers.setSize (2, 2772);
        retained->slots.push_back ({ id, 0, true, juce::AudioChannelSet::unknown });
        scene.appendHeadphones (retained);
        auto ahead = std::make_shared<ObjectAudio::HeadphoneFrame>();
        ahead->start = 131072;
        scene.appendHeadphones (ahead);
        const auto retainedScene = scene.at (383.0 / 48000);
        expect (! scene.headphonesAt (383) && retainedScene.editable);
        expect (retainedScene.signals && retainedScene.signals->size() == 1
                && retainedScene.signals->front().id == id
                && juce::approximatelyEqual (retainedScene.signals->front().peak, .25f));

        beginTest ("An object reactivation starts a fresh trail");
        const std::array<Timeline::Update, 2> reactivated {{
            { 3000, 0, {} }, { 3001, 0, {{ id, 0, { 1, 0, 0 } }} }
        }};
        scene.append (2772, 1, reactivated, std::array<Timeline::Interval, 1> {{ { 3000, 4600 } }});
        expect (scene.at (2772.0 / 48000).points.empty());
        const auto returned = scene.at (3000.0 / 48000);
        expect (returned.points.size() == 1 && returned.points.front().trail.empty());
        scene.append (4372, 2, {}, std::array<Timeline::Interval, 1> {{ { 4600, 5000 } }});
        const auto nextEpoch = scene.at (4372.0 / 48000);
        expect (nextEpoch.available && nextEpoch.points.empty());
        expect (! scene.at (4772.0 / 48000).available);

        beginTest ("A decoded bed carries speaker roles without dynamic points");
        juce::AudioFormatManager formats;
        juce::MemoryOutputStream bed;
        expect (juce::Base64::convertFromBase64 (bed, ObjectAudioFixture::frameBase64));
        const auto open = [&] (const juce::MemoryBlock& data)
        {
            return ObjectAudio::open (formats, std::make_unique<juce::MemoryInputStream> (data, true),
                                      juce::AudioChannelSet::stereo(), {}, {}, true);
        };
        auto fixed = open (bed.getMemoryBlock());
        juce::AudioBuffer<float> block (2, 128);
        expect (fixed.reader && fixed.timeline && fixed.reader->read (&block, 0, 128, 0, true, true), fixed.error);
        if (fixed.timeline) expect (fixed.timeline->at (0).available && fixed.timeline->at (0).points.empty());

        beginTest ("The codec delay and history snapshots leave JOC updates aligned through read-ahead and rewind");
        const auto programme = ObjectAudioFixture::movingProgramme();
        auto moving = open (programme);
        expect (moving.reader && moving.timeline, moving.error);
        if (! moving.reader || ! moving.timeline) return;
        const auto& timeline = *moving.timeline;
        expect (! timeline.at (0).available);
        expect (moving.reader->read (&block, 0, 128, 15 * 1536 - 128, true, true));
        const auto checkHeight = [&] (int sample, float height)
        {
            const auto visible = timeline.at (sample / 48000.0);
            expect (visible.available && visible.points.size() == 2);
            if (visible.points.size() != 2) return;
            expect (visible.points[0].id != visible.points[1].id && visible.points[0].id > UINT32_MAX);
            expect (visible.points[0].ordinal == 0 && visible.points[1].ordinal == 1);
            expectWithinAbsoluteError (visible.points[0].z, height, .00001f);
        };
        checkHeight (1535, 0);
        checkHeight (1536, 1.0f / 513);
        checkHeight (2048, 1);
        checkHeight (15 * 1536 - 1, 0);
        expect (moving.reader->read (&block, 0, 128, 1700, true, true));
        checkHeight (1700, 165.0f / 513);
        const auto afterSeek = timeline.at (1700.0 / 48000, 1700.0 / 48000);
        expect (afterSeek.points.size() == 2 && afterSeek.points.front().trail.empty());

        beginTest ("Matroska leading DiscardPadding cuts into the same ramp as the audio");
        const auto root = juce::File (MOONWAKE_SOURCE_DIR).getChildFile ("Tests/fixtures/ContainerTiming");
        juce::MemoryBlock container, raw;
        if (! root.getChildFile ("xiph--40000000.mka").loadFileAsData (container)
            || ! root.getChildFile ("two.ec3").loadFileAsData (raw))
        { expect (false, "Could not load the laced E-AC-3 fixture."); return; }
        const auto at = std::search (container.begin(), container.end(), raw.begin(), raw.end());
        if (at == container.end() || raw.getSize() > programme.getSize())
        { expect (false, "The fixture needs two contiguous access units."); return; }
        std::copy_n (programme.begin(), raw.getSize(), at);
        auto trimmed = open (container);
        expect (trimmed.reader && trimmed.timeline && trimmed.reader->read (&block, 0, 128, 0, true, true), trimmed.error);
        if (! trimmed.timeline) return;
        const auto initial = trimmed.timeline->at (0);
        expect (initial.points.size() == 2);
        // The first audible sample is source sample 1920, 384 samples into update two.
        if (! initial.points.empty()) expectWithinAbsoluteError (initial.points.front().z, 385.0f / 513, .00001f);
    }
};

ObjectSceneTests objectSceneTests;
}
