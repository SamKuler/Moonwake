#include "audio/SpatialSpeakers.h"

#include <cmath>
#include <numeric>

namespace
{
using C = juce::AudioChannelSet;
using Frame = std::array<float, maximumOutputChannels>;

Frame image (Spatial::Speakers& speakers, float azimuth, float elevation)
{
    speakers.reset();
    constexpr float input = 1.0f;
    Frame frame {};
    std::array<float*, maximumOutputChannels> channels {};
    for (size_t i = 0; i < channels.size(); ++i)
        channels[i] = &frame[i];
    speakers.render (0, &input, 1, azimuth, elevation, channels.data());
    return frame;
}

class SpatialSpeakersTests final : public juce::UnitTest
{
public:
    SpatialSpeakersTests() : UnitTest ("Speaker panning", "SpatialPanner") {}

    void runTest() override
    {
        Spatial::Speakers speakers;
        beginTest ("Each named speaker receives a source at its own bearing");
        struct Direction { C::ChannelType type; float azimuth, elevation; };
        constexpr Direction directions[] {
            { C::left, -30, 0 }, { C::right, 30, 0 }, { C::centre, 0, 0 },
            { C::leftSurround, -110, 0 }, { C::rightSurround, 110, 0 }, { C::centreSurround, 180, 0 },
            { C::leftSurroundRear, -135, 0 }, { C::rightSurroundRear, 135, 0 },
            { C::leftSurroundSide, -90, 0 }, { C::rightSurroundSide, 90, 0 },
            { C::wideLeft, -60, 0 }, { C::wideRight, 60, 0 },
            { C::topFrontLeft, -45, 45 }, { C::topFrontRight, 45, 45 },
            { C::topRearLeft, -135, 45 }, { C::topRearRight, 135, 45 },
            { C::topSideLeft, -90, 45 }, { C::topSideRight, 90, 45 }
        };
        for (const auto& layout : outputLayouts())
        {
            speakers.prepare (layout.channels);
            for (const auto& d : directions)
                if (const auto index = layout.channels.getChannelIndexForType (d.type); index >= 0)
                {
                    const auto frame = image (speakers, d.azimuth, d.elevation);
                    expectWithinAbsoluteError (frame[static_cast<size_t> (index)], 1.0f, 1.0e-5f,
                                               juce::String (layout.id) + " " + C::getChannelTypeName (d.type));
                }
        }

        beginTest ("Edited directions follow output indices and restoring the room recovers the original image");
        for (const auto& layout : outputLayouts())
        {
            speakers.prepare (layout.channels);
            const auto original = image (speakers, 19, 23);
            Spatial::SpeakerMap edits, nominal;
            for (const auto& d : directions)
                if (const auto index = layout.channels.getChannelIndexForType (d.type); index >= 0)
                {
                    const auto ch = static_cast<size_t> (index);
                    edits.slots[ch].setPosition ({ static_cast<float> (-163 + index * 20),
                                                   static_cast<float> (-68 + index * 9) });
                    nominal.slots[ch].setPosition ({ d.azimuth >= 180 ? -180.0f : d.azimuth, d.elevation });
                }

            speakers.setPositions (edits);
            for (size_t ch = 0; ch < edits.slots.size(); ++ch)
                if (edits.slots[ch].moved)
                {
                    const auto p = edits.slots[ch].position ({});
                    const auto frame = image (speakers, p.azimuth, p.elevation);
                    expectWithinAbsoluteError (frame[ch], 1.0f, 1.0e-6f, layout.id);
                }
            const auto between = image (speakers, 19, 23);
            expectWithinAbsoluteError (std::inner_product (between.begin(), between.end(), between.begin(), 0.0f),
                                       1.0f, 1.0e-5f, layout.id);
            if (const auto sub = layout.channels.getChannelIndexForType (C::LFE); sub >= 0)
                expectEquals (between[static_cast<size_t> (sub)], 0.0f, layout.id);
            speakers.setPositions (nominal);
            expect (image (speakers, 19, 23) == original, layout.id);
            speakers.setPositions (edits);
            speakers.setPositions ({});
            expect (image (speakers, 19, 23) == original, layout.id);
        }

        beginTest ("Coincident speakers share a pole and off-axis gains follow spherical chord distance");
        speakers.prepare (C::createLCR());
        Spatial::SpeakerMap vertical;
        vertical.slots[0].setPosition ({ -55, 90 });
        vertical.slots[1].setPosition ({ 75, 90 });
        vertical.slots[2].setPosition ({ -180, 0 });
        speakers.setPositions (vertical);
        const auto pole = image (speakers, 133, 90);
        expectWithinAbsoluteError (pole[0], std::sqrt (0.5f), 1.0e-6f);
        expectWithinAbsoluteError (pole[1], std::sqrt (0.5f), 1.0e-6f);
        expectEquals (pole[2], 0.0f);
        expectEquals (image (speakers, 180, 0)[2], 1.0f);
        const auto frontImage = image (speakers, 0, 0);
        expectWithinAbsoluteError (frontImage[0], 2.0f / 3, 1.0e-6f);
        expectWithinAbsoluteError (frontImage[1], 2.0f / 3, 1.0e-6f);
        expectWithinAbsoluteError (frontImage[2], 1.0f / 3, 1.0e-6f);
        expectWithinAbsoluteError (speakers.roomRightMix (0), 0.5f, 1.0e-6f);

        beginTest ("Power, rear wrap, poles and LFE isolation across all output layouts");
        for (const auto& layout : outputLayouts())
        {
            speakers.prepare (layout.channels);
            const auto sub = layout.channels.getChannelIndexForType (C::LFE);
            bool unitPower = true, silentSub = true, continuous = true;
            for (const auto elevation : { -90.0f, -42.0f, 0.0f, 24.0f, 45.0f, 78.0f, 90.0f })
            {
                const auto rear = image (speakers, -180.0f, elevation);
                for (int a = -180; a <= 180; a += 5)
                {
                    const auto frame = image (speakers, static_cast<float> (a), elevation);
                    const auto power = std::inner_product (frame.begin(), frame.end(), frame.begin(), 0.0f);
                    unitPower &= std::abs (power - 1.0f) < 1.0e-5f;
                    silentSub &= sub < 0 || std::abs (frame[static_cast<size_t> (sub)]) < 1.0e-7f;
                    if (a == 180 || std::abs (elevation) >= 90.0f)
                        for (size_t i = 0; i < frame.size(); ++i)
                            continuous &= std::abs (frame[i] - rear[i]) < 1.0e-5f;
                }
            }
            expect (unitPower, layout.id);
            expect (silentSub, layout.id);
            expect (continuous, layout.id);
        }

        beginTest ("Surround systems preserve bearing and reproduce elevation within their speaker coverage");
        for (const auto& layout : outputLayouts())
        {
            if (layout.channels.getChannelIndexForType (C::rightSurround) < 0
                && layout.channels.getChannelIndexForType (C::rightSurroundSide) < 0)
                continue;
            const auto hasHeights = layout.channels.getChannelIndexForType (C::topSideRight) >= 0
                                 || layout.channels.getChannelIndexForType (C::topFrontRight) >= 0;
            speakers.prepare (layout.channels);
            for (const auto elevation : { -75.0f, -20.0f, 17.0f, 45.0f, 75.0f })
                for (const auto azimuth : { -173.0f, -75.0f, 0.0f, 21.0f, 112.0f })
                {
                    const auto frame = image (speakers, azimuth, elevation);
                    float right = 0, front = 0, up = 0;
                    for (const auto& d : directions)
                        if (const auto index = layout.channels.getChannelIndexForType (d.type); index >= 0)
                        {
                            const auto gain = frame[static_cast<size_t> (index)];
                            const auto horizontal = gain * std::cos (juce::degreesToRadians (d.elevation));
                            right += horizontal * std::sin (juce::degreesToRadians (d.azimuth));
                            front += horizontal * std::cos (juce::degreesToRadians (d.azimuth));
                            up += gain * std::sin (juce::degreesToRadians (d.elevation));
                        }
                    expectWithinAbsoluteError (juce::radiansToDegrees (std::atan2 (right, front)),
                                               azimuth, 0.001f, layout.id);
                    const auto expected = hasHeights && elevation > 0 ? elevation : 0.0f;
                    expectWithinAbsoluteError (juce::radiansToDegrees (std::atan2 (up, std::hypot (right, front))),
                                               expected, 0.001f, layout.id);
                }
        }

        beginTest ("Independent voices add signed samples to an existing stereo mix");
        speakers.prepare (C::stereo());
        juce::AudioBuffer<float> output (maximumOutputChannels, 128);
        std::array<float, 128> mono {};
        mono.fill (1.0f);
        output.clear();
        output.setSample (0, 0, 0.25f);
        auto* const* channels = output.getArrayOfWritePointers();
        constexpr float negative = -0.5f;
        {
            juce::UnitTestAllocationChecker checker (*this);
            speakers.render (0, mono.data(), 1, 0, 0, channels);
            speakers.render (1, &negative, 1, 90, 0, channels);
        }
        expectWithinAbsoluteError (output.getSample (0, 0), 0.25f + std::sqrt (0.5f), 1.0e-6f);
        expectWithinAbsoluteError (output.getSample (1, 0), std::sqrt (0.5f) - 0.5f, 1.0e-6f);

        beginTest ("A pair can address an edited output and an untouched height speaker independently");
        const auto surround = C::create5point1point2();
        const auto moved = surround.getChannelIndexForType (C::leftSurround);
        const auto fixed = surround.getChannelIndexForType (C::topSideRight);
        speakers.prepare (surround);
        Spatial::SpeakerMap partial;
        partial.slots[static_cast<size_t> (moved)].setPosition ({ 90, -35 });
        speakers.setPositions (partial);
        output.clear();
        speakers.render (0, mono.data(), 1, 90, -35, output.getArrayOfWritePointers());
        speakers.render (1, &negative, 1, 90, 45, output.getArrayOfWritePointers());
        expectEquals (output.getSample (moved, 0), 1.0f);
        expectEquals (output.getSample (fixed, 0), negative);
        expectEquals (speakers.roomRightMix (static_cast<size_t> (moved)), 1.0f);

        const auto layout = C::create9point1point6();
        const auto start = layout.getChannelIndexForType (C::centre);
        const auto end = layout.getChannelIndexForType (C::topRearLeft);
        Spatial::SpeakerMap swap;
        swap.slots[static_cast<size_t> (start)].setPosition ({ -135, 45 });
        swap.slots[static_cast<size_t> (end)].setPosition ({ 0, 0 });
        for (bool moveSpeakers : { false, true })
        {
            beginTest (moveSpeakers ? "A live speaker swap keeps unit power across short callbacks"
                                    : "A front to overhead move stays smooth and at unit power across short callbacks");
            speakers.prepare (layout);
            float last = 0;
            bool smooth = true, unitPower = true;
            output.clear();
            {
                juce::UnitTestAllocationChecker checker (*this);
                speakers.render (0, mono.data(), 1, 0, 0, output.getArrayOfWritePointers());
                for (int count : { 1, 6, 43, 78 })
                {
                    output.clear();
                    if (moveSpeakers) speakers.setPositions (swap);
                    speakers.render (0, mono.data(), count, moveSpeakers ? 0 : -135, moveSpeakers ? 0 : 45,
                                     output.getArrayOfWritePointers());
                    for (int i = 0; i < count; ++i)
                    {
                        const auto a = output.getSample (start, i);
                        const auto b = output.getSample (end, i);
                        smooth &= b >= last && b - last < 0.02f;
                        unitPower &= std::abs (a * a + b * b - 1.0f) < 1.0e-5f;
                        last = b;
                    }
                }
            }
            expect (smooth);
            expect (unitPower);
            expectWithinAbsoluteError (last, 1.0f, 1.0e-6f);
        }
    }
};

SpatialSpeakersTests spatialSpeakersTests;
}
