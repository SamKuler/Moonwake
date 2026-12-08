#include "audio/SpatialHeadphones.h"
#include "audio/OutputLayout.h"

#include <numeric>

namespace
{
using Block = std::array<float, Spatial::Binaural::blockSize>;
using Spatial::Voice;
struct Stereo { Block left {}, right {}; };

double energy (const Block& b)
{
    return std::inner_product (b.begin(), b.end(), b.begin(), 0.0);
}

float difference (const Stereo& a, const Stereo& b)
{
    float peak = 0;
    for (size_t i = 0; i < a.left.size(); ++i)
        peak = std::max ({ peak, std::abs (a.left[i] - b.left[i]), std::abs (a.right[i] - b.right[i]) });
    return peak;
}

class SpatialHeadphonesTests final : public juce::UnitTest
{
public:
    SpatialHeadphonesTests() : UnitTest ("Headphone scenes", "SpatialPanner") {}

    void runTest() override
    {
        using C = juce::AudioChannelSet;
        Spatial::Headphones mix;
        mix.prepare (44100, 32);
        const Block impulse { 1 };
        const auto render = [&] (std::span<const Voice> voices, Spatial::Settings settings = {})
        {
            Stereo out;
            mix.render (voices, Spatial::Binaural::blockSize, settings, out.left.data(), out.right.data());
            return out;
        };

        beginTest ("Every speaker reaches the ears independently across bed, wide and height layouts");
        for (const auto& layout : outputLayouts())
        {
            std::array<Voice, maximumOutputChannels> slots {};
            const auto voices = std::span (slots).first (static_cast<size_t> (layout.channels.size()));
            for (size_t i = 0; i < voices.size(); ++i)
            {
                const auto type = layout.channels.getTypeOfChannel (static_cast<int> (i));
                const auto p = Spatial::speakerPosition (type);
                voices[i] = { nullptr, p.azimuth, p.elevation, type == C::LFE };
            }
            for (auto& voice : voices)
            {
                mix.reset();
                voice.samples = impulse.data();
                const auto out = render (voices);
                voice.samples = nullptr;
                const auto l = energy (out.left), r = energy (out.right);
                expect (l > 0 && r > 0, layout.id);
                if (voice.azimuth < 0) expect (l > r, layout.id);
                else if (voice.azimuth > 0 && voice.azimuth < 180) expect (r > l, layout.id);
                else expectWithinAbsoluteError (l, r, 1.0e-6, layout.id);
            }
        }

        beginTest ("Listener yaw reverses the near ear and pitch rotates around the local right axis");
        const auto response = [&] (float azimuth, float elevation, float yaw, float pitch)
        {
            mix.reset();
            Spatial::Settings settings;
            settings.yaw = yaw;
            settings.pitch = pitch;
            return render (std::array { Voice { impulse.data(), azimuth, elevation } }, settings);
        };
        const auto right = response (0, 0, -90, 0);
        const auto left = response (0, 0, 90, 0);
        expectWithinAbsoluteError (right.right[6], -28001.0f / 65536, 1.0e-6f);
        expect (energy (right.right) > 16 * energy (right.left));
        expect (energy (left.left) > 16 * energy (left.right));
        expect (difference (response (65, 40, 65, 40), response (0, 0, 0, 0)) < 1.0e-5f);
        expect (difference (response (135, 0, 45, 70), right) < 1.0e-5f);
        expect (difference (response (-150, 0, 30, 45), response (180, 45, 0, 0)) < 1.0e-5f);

        beginTest ("Sparse object slots keep separate histories through short reads and null inputs");
        std::array<Voice, 32> objects {};
        Stereo mixed, expected;
        mix.reset();
        constexpr float negative = -0.35f;
        constexpr size_t offset = 13;
        {
            juce::UnitTestAllocationChecker checker (*this);
            objects[31] = { impulse.data(), 90, 0 };
            mix.render (objects, static_cast<int> (offset), {}, mixed.left.data(), mixed.right.data());
            objects[31] = {};
            objects[18] = { &negative, -90, 0 };
            mix.render (objects, 1, {}, mixed.left.data() + offset, mixed.right.data() + offset);
            objects[18] = {};
            mix.render (objects, static_cast<int> (impulse.size() - offset - 1), {},
                        mixed.left.data() + offset + 1, mixed.right.data() + offset + 1);
        }
        for (size_t i = 0; i < impulse.size(); ++i)
        {
            expected.left[i] = right.left[i] + (i >= offset ? negative * left.left[i - offset] : 0);
            expected.right[i] = right.right[i] + (i >= offset ? negative * left.right[i - offset] : 0);
        }
        expect (difference (mixed, expected) < 1.0e-6f);

        beginTest ("LFE folds equally into both ears and stays out of the room");
        mix.reset();
        Spatial::Settings wet;
        wet.room = 1;
        wet.yaw = 45;
        std::array sub { Voice { impulse.data(), -90, 0, true } };
        const auto bass = render (sub, wet);
        expectWithinAbsoluteError (bass.left[0], 0.25f, 1.0e-7f);
        expectWithinAbsoluteError (bass.right[0], 0.25f, 1.0e-7f);
        const auto tailEnergy = [&] (std::span<const Voice> voices)
        {
            double sum = 0;
            for (int i = 0; i < 24; ++i)
            {
                const auto tail = render (voices, wet);
                sum += energy (tail.left) + energy (tail.right);
            }
            return sum;
        };
        sub[0].samples = nullptr;
        expect (tailEnergy (sub) < 1.0e-12);

        beginTest ("Seeking clears both room reflections and a pending high-rate impulse");
        mix.prepare (96000, 1);
        std::array source { Voice { impulse.data(), 35, 45 } };
        render (source, wet);
        source[0].samples = nullptr;
        for (int i = 0; i < 3; ++i) render (source, wet);
        expect (tailEnergy (source) > 1.0e-7);
        source[0].samples = impulse.data();
        {
            juce::UnitTestAllocationChecker checker (*this);
            mix.render (source, 1, wet, mixed.left.data(), mixed.right.data());
            mix.reset();
        }
        source[0].samples = nullptr;
        expect (tailEnergy (source) < 1.0e-12);

        beginTest ("A head turn crossfades the live stream and converges on the new response");
        mix.prepare (48000, 1);
        Block tone;
        for (size_t i = 0; i < tone.size(); ++i)
            tone[i] = std::sin (0.26f * static_cast<float> (i));
        source[0] = { tone.data(), 0, 0 };
        Spatial::Settings before, after;
        before.yaw = -70;
        after.yaw = 65;
        after.pitch = 30;
        render (source, before);
        render (source, before);
        const auto steady = render (source, before);
        Stereo transition, settled;
        {
            juce::UnitTestAllocationChecker checker (*this);
            transition = render (source, after);
            render (source, after);
            settled = render (source, after);
        }
        mix.reset();
        render (source, after);
        render (source, after);
        const auto turned = render (source, after);
        expect (difference (steady, turned) > 0.1f);
        expectWithinAbsoluteError (transition.left[0], steady.left[0], 0.01f);
        expectWithinAbsoluteError (transition.right[0], steady.right[0], 0.01f);
        expect (difference (settled, turned) < 1.0e-6f);
    }
};

SpatialHeadphonesTests spatialHeadphonesTests;
}
