#include "audio/AppleSpatialMixer.h"
#include "audio/OutputLayout.h"
#include "audio/SpatialHeadphones.h"

namespace
{
using C = juce::AudioChannelSet;
using Buffer = juce::AudioBuffer<float>;

class AppleSpatialMixerTests final : public juce::UnitTest
{
public:
    AppleSpatialMixerTests() : UnitTest ("Apple Spatial Mixer", "SpatialPanner") {}

    void runTest() override
    {
        AppleSpatialMixer mixer;
        if (! AppleSpatialMixer::available())
        {
            beginTest ("An unavailable system mixer reports a preparation error");
            expect (mixer.prepare (C::create5point1(), 48000, block).failed());
            return;
        }

        beginTest ("Speaker identity determines the near ear as the listener turns and tilts");
        for (const auto& layout : outputLayouts())
        {
            const auto& set = layout.channels;
            const auto result = mixer.prepare (set, 48000, block);
            expect (result.wasOk(), juce::String (layout.id) + " " + result.getErrorMessage());
            if (result.failed()) continue;
            Buffer input (set.size(), block), ears (2, block);
            for (int ch = 0; ch < set.size(); ++ch)
            {
                const auto type = set.getTypeOfChannel (ch);
                const auto name = juce::String (layout.id) + " " + C::getChannelTypeName (type);
                const auto check = [&] (float yaw, float pitch, float roll, int side)
                {
                    input.clear();
                    // Let the system mixer's orientation interpolation settle before the impulse.
                    bool ok = true;
                    {
                        juce::UnitTestAllocationChecker checker (*this);
                        mixer.reset();
                        for (int i = 0; i < 12; ++i)
                            ok &= mixer.process (input, ears, block, yaw, pitch, roll);
                        input.setSample (ch, 0, 0.5f);
                        ok &= mixer.process (input, ears, block, yaw, pitch, roll);
                    }
                    const float left = ears.getRMSLevel (0, 0, block);
                    const float right = ears.getRMSLevel (1, 0, block);
                    const auto label = name + " yaw " + juce::String (yaw) + " pitch " + juce::String (pitch)
                                       + " roll " + juce::String (roll);
                    expect (ok && left > 0 && right > 0, label);
                    if (side < 0) expect (left > 1.25f * right, label + " should favour the left ear");
                    if (side > 0) expect (right > 1.25f * left, label + " should favour the right ear");
                    if (side == 0) expect (std::max (left, right) < 1.25f * std::min (left, right), label);
                };

                const auto position = Spatial::speakerPosition (type);
                const float bearing = std::abs (position.azimuth);
                const int side = position.azimuth < 0 ? -1 : 1;
                const bool height = position.elevation > 0;
                check (0, 0, 0, bearing > 0 && bearing < 180 ? side : 0);
                if (type == C::LFE)
                {
                    check (90, 0, 0, 0);
                    continue;
                }

                // Looking right places the front pair on the left and the rear pair on
                // the right. Top middle becomes centred. Rolling right isolates height.
                if (height || ! juce::exactlyEqual (bearing, 90.f))
                    check (90, 0, 0, bearing < 90 ? -1 : bearing > 90 ? 1 : 0);
                if (set.getChannelIndexForType (C::topFrontLeft) >= 0 || set.getChannelIndexForType (C::topSideLeft) >= 0)
                    check (0, 0, 90, height ? -1 : 0);

                // Face between same-side neighbours to catch swaps within a hemisphere.
                if (! height && bearing > 0 && bearing < 90 && set.getChannelIndexForType (C::wideLeft) >= 0)
                    check (std::copysign (45.f, position.azimuth), 0, 0, bearing < 45 ? -side : side);
                if (! height && bearing >= 90 && set.getChannelIndexForType (C::leftSurroundRear) >= 0)
                    check (std::copysign (125.f, position.azimuth), 0, 0, bearing < 125 ? -side : side);
                if (type == C::centre)
                    check (0, 90, 90, 1);
            }
        }

        beginTest ("Short slices preserve filter history until reset, without writing beyond either ear");
        const auto result = mixer.prepare (C::create9point1point6(), 44100, block);
        expect (result.wasOk(), result.getErrorMessage());
        if (result.failed()) return;
        Buffer input (16, block), ears (3, block);
        input.clear();
        ears.clear();
        constexpr int count = 37;
        input.setSample (C::create9point1point6().getChannelIndexForType (C::LFE), count - 1, 1.0f);
        ears.setSample (0, count, 0.25f);
        ears.setSample (1, count, -0.25f);
        ears.setSample (2, 0, 0.75f);
        bool ok = false;
        {
            juce::UnitTestAllocationChecker checker (*this);
            ok = mixer.process (input, ears, count, 0, 0, 0);
        }
        expect (ok);
        expectEquals (ears.getSample (0, count), 0.25f);
        expectEquals (ears.getSample (1, count), -0.25f);
        expectEquals (ears.getSample (2, 0), 0.75f);
        input.clear();
        expect (mixer.process (input, ears, count, 0, 0, 0));
        expect (ears.getMagnitude (0, 0, count) > 0);
        mixer.reset();
        expect (mixer.process (input, ears, count, 0, 0, 0));
        expectEquals (ears.getMagnitude (0, 0, count), 0.f);
        expectEquals (ears.getMagnitude (1, 0, count), 0.f);
    }

private:
    static constexpr int block = 256;
};

AppleSpatialMixerTests appleSpatialMixerTests;
}
