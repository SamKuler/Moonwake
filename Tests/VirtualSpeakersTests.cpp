#include "audio/VirtualSpeakers.h"
#include "audio/SpatialHeadphones.h"

#include <algorithm>
#include <cmath>

namespace
{
class VirtualSpeakersTests final : public juce::UnitTest
{
public:
    VirtualSpeakersTests() : UnitTest ("Virtual speaker layouts", "SpatialPanner") {}

    void runTest() override
    {
        using namespace Spatial;
        using Set = juce::AudioChannelSet;
        VirtualSpeakers speakers;
        speakers.prepare();

        beginTest ("Source retains the original format and each virtual room selects its own layout");
        for (const auto& source : outputLayouts())
        {
            expect (virtualLayout (source.layout, Layout::source) == source.layout);
            expect (virtualLayout (source.layout, Layout::fiveOne) == OutputLayout::fiveOne);
            expect (virtualLayout (source.layout, Layout::sevenOneFour) == OutputLayout::sevenOneFour);
            expect (virtualLayout (source.layout, Layout::nineOneSix) == OutputLayout::nineOneSix);
        }

        beginTest ("Every speaker retains unit power and direction, with exact matches and LFE isolated");
        for (const auto& source : outputLayouts())
        {
            // Stagger impulses so each frame measures a single column of the routing matrix.
            const auto count = source.channels.size();
            juce::AudioBuffer<float> input (count, count);
            input.clear();
            for (int ch = 0; ch < count; ++ch) input.setSample (ch, ch, 1.0f);

            for (const auto choice : { Layout::source, Layout::fiveOne, Layout::sevenOneFour, Layout::sevenOneSix,
                                       Layout::nineOneFour, Layout::nineOneSix })
            {
                const auto target = virtualLayout (source.layout, choice);
                const auto channels = toAudioChannelSet (target);
                juce::AudioBuffer<float> output (channels.size(), count);
                for (int ch = 0; ch < channels.size(); ++ch)
                    std::fill_n (output.getWritePointer (ch), count, -1.0f);
                const float* bass = nullptr;
                {
                    juce::UnitTestAllocationChecker checker (*this);
                    bass = speakers.route (source.layout, target, input.getArrayOfReadPointers(),
                                           output.getArrayOfWritePointers(), count);
                }
                expect (bass == nullptr);

                for (int i = 0; i < count; ++i)
                {
                    const auto type = source.channels.getTypeOfChannel (i);
                    const auto exact = channels.getChannelIndexForType (type);
                    const auto label = juce::String (source.id) + " " + Set::getChannelTypeName (type)
                                     + " -> " + toString (target);
                    float power = 0;
                    Cartesian image {};
                    for (int ch = 0; ch < channels.size(); ++ch)
                    {
                        const auto gain = output.getSample (ch, i);
                        if (exact >= 0)
                        {
                            expectEquals (gain, ch == exact ? 1.0f : 0.0f, label);
                            continue;
                        }
                        const auto role = channels.getTypeOfChannel (ch);
                        if (role == Set::LFE) expectEquals (gain, 0.0f, label);
                        power += gain * gain;
                        const auto direction = toCartesian (speakerPosition (role));
                        image.x += gain * direction.x;
                        image.y += gain * direction.y;
                        image.z += gain * direction.z;
                    }
                    if (exact >= 0) continue;
                    const auto original = speakerPosition (type);
                    const auto rendered = fromCartesian (image);
                    const auto elevation = target == OutputLayout::fiveOne ? 0.0f : original.elevation;
                    expectWithinAbsoluteError (power, 1.0f, 1.0e-5f, label);
                    expectWithinAbsoluteError (std::remainder (rendered.azimuth - original.azimuth, 360.0f),
                                               0.0f, 0.001f, label);
                    expectWithinAbsoluteError (rendered.elevation, elevation, 0.001f, label);
                }
            }
        }

        beginTest ("Every selectable room preserves the LFE impulse separately from directional speakers");
        for (const auto& preset : virtualLayouts())
        {
            const auto out = toAudioChannelSet (preset.target);
            const auto in = Set::create9point1point6();
            const int count = in.size();
            juce::AudioBuffer<float> signal (count, count), result (out.size(), count);
            signal.clear();
            for (int i = 0; i < count; ++i) signal.setSample (i, i, 1);
            const auto* bass = speakers.route (OutputLayout::nineOneSix, preset.target, signal.getArrayOfReadPointers(),
                                                result.getArrayOfWritePointers(), count);
            const auto sub = out.getChannelIndexForType (Set::LFE);
            expect ((bass != nullptr) == (sub < 0), toString (preset.target));
            for (int i = 0; i < count; ++i)
            {
                const auto type = in.getTypeOfChannel (i);
                float power = 0;
                for (int j = 0; j < out.size(); ++j)
                    power += result.getSample (j, i) * result.getSample (j, i);
                const auto label = toString (preset.target) + " / " + Set::getChannelTypeName (type);
                const float low = sub >= 0 ? result.getSample (sub, i) : bass ? bass[i] : 0.f;
                expectEquals (low, type == Set::LFE ? 1.f : 0.f, label);
                expectWithinAbsoluteError (power + (bass ? bass[i] * bass[i] : 0.f), 1.f, .001f, label);
            }
        }

        beginTest ("A signed wide-left signal adds equally to the front and side of a 7.1.4 room");
        const auto source = Set::create9point1point6();
        const auto target = Set::create7point1point4();
        juce::AudioBuffer<float> input (source.size(), 1), output (target.size(), 1);
        input.clear();
        input.setSample (source.getChannelIndexForType (Set::left), 0, 0.5f);
        input.setSample (source.getChannelIndexForType (Set::wideLeft), 0, -0.5f);
        input.setSample (source.getChannelIndexForType (Set::leftSurroundSide), 0, -0.25f);
        expect (speakers.route (OutputLayout::nineOneSix, OutputLayout::sevenOneFour,
                                input.getArrayOfReadPointers(), output.getArrayOfWritePointers(), 1) == nullptr);
        const auto wide = -0.5f * std::sqrt (0.5f);
        expectWithinAbsoluteError (output.getSample (target.getChannelIndexForType (Set::left), 0),
                                   0.5f + wide, 1.0e-6f);
        expectWithinAbsoluteError (output.getSample (target.getChannelIndexForType (Set::leftSurroundSide), 0),
                                   -0.25f + wide, 1.0e-6f);
    }
};

VirtualSpeakersTests virtualSpeakersTests;
}
