#include "audio/SpatialBinaural.h"
#include "audio/HrtfProfile.h"
#include "audio/HeadphonePage.h"
#include "audio/SpatialPanner.h"
#include "fixtures/TemporaryDirectoryCleanup.h"
#include <juce_core/juce_core.h>
#include <numeric>

namespace
{
using Signal = std::array<float, 1152>;
struct Ears { Signal left {}, right {}; };

double energy (const Signal& s)
{
    return std::inner_product (s.begin(), s.end(), s.begin(), 0.0);
}

int arrival (const Signal& s)
{
    const auto threshold = 0.01 * energy (s);
    double sum = 0;
    for (size_t i = 0; i < s.size(); ++i)
        if ((sum += s[i] * s[i]) > threshold)
            return static_cast<int> (i);
    return -1;
}

float difference (const Signal& a, const Signal& b, size_t first = 0, size_t end = Signal {}.size())
{
    auto maximum = 0.0f;
    for (auto i = first; i < end; ++i)
        maximum = std::max (maximum, std::abs (a[i] - b[i]));
    return maximum;
}

class SpatialBinauralTests final : public juce::UnitTest
{
public:
    SpatialBinauralTests() : UnitTest ("Binaural panning", "SpatialPanner") {}

    void runTest() override
    {
        Spatial::Binaural renderer;
        const auto impulse = [&] (float azimuth, float elevation)
        {
            Ears out;
            const Signal input { 1 };
            renderer.reset();
            for (size_t i = 0; i < input.size(); i += 128)
                renderer.render (0, input.data() + i, 128, azimuth, elevation, out.left.data() + i, out.right.data() + i);
            return out;
        };

        beginTest ("The lateral impulse reproduces both KEMAR H0e090a ear responses at 44.1 kHz");
        renderer.prepare (44100);
        const auto lateral = impulse (90, 0);
        expectWithinAbsoluteError (lateral.left[43], 5026.0f / 32768, 1.0e-6f);
        expectWithinAbsoluteError (lateral.right[6], -28001.0f / 32768, 1.0e-6f);

        beginTest ("The acoustic delay, head shadow and response gain survive device rate changes");
        for (const auto rate : { 44100, 48000, 96000, 192000, 384000 })
        {
            renderer.prepare (rate);
            const auto right = impulse (90, 0);
            const auto delayMs = (arrival (right.left) - arrival (right.right)) * 1000.0 / rate;
            expectWithinAbsoluteError (delayMs, 0.68, 0.06);
            expect (energy (right.right) > 16 * energy (right.left));
            expectWithinAbsoluteError (energy (right.right) * rate / 44100, energy (lateral.right), 0.15);
        }

        beginTest ("Both axes interpolate arrival times, including rings with different azimuth spacing");
        renderer.prepare (44100);
        const auto high = impulse (0, 65);
        const auto midpoint = (arrival (impulse (0, 60).left) + arrival (impulse (0, 70).left)) * 0.5;
        expectWithinAbsoluteError (static_cast<double> (arrival (high.left)), midpoint, 1.0);
        expect (energy (high.left) > 0.3);
        const auto offGrid = impulse (37.25f, 46);
        const auto mirrored = impulse (-37.25f, 46);
        expect (difference (offGrid.left, mirrored.right) < 1.0e-6f);
        expect (difference (offGrid.right, mirrored.left) < 1.0e-6f);
        expect (difference (offGrid.left, impulse (37.75f, 46).left) > 0.001f);

        beginTest ("The odd 50-degree ring wraps behind the listener and both poles are azimuth-independent");
        const auto rear = impulse (180, 50);
        expect (difference (rear.left, rear.right) < 1.0e-6f);
        expect (difference (impulse (179.99f, 50).left, impulse (-179.99f, 50).left) < 0.01f);
        for (const auto elevation : { -90.0f, 90.0f })
        {
            const auto pole = impulse (73, elevation);
            expect (difference (pole.left, impulse (-137, elevation).right) < 1.0e-6f);
            expect (energy (pole.left) > 0.05);
        }

        beginTest ("Independent voices add to existing output across irregular blocks, then reset clears both tails");
        renderer.prepare (96000);
        const auto a = impulse (37, 22);
        const auto b = impulse (-55, -18);
        Ears mixed, expected, silence;
        Signal first { 1 }, second {};
        second[37] = 1;
        mixed.left.fill (0.125f);
        mixed.right.fill (-0.125f);
        for (size_t i = 0; i < first.size(); ++i)
        {
            expected.left[i] = 0.125f + a.left[i] + (i >= 37 ? b.left[i - 37] : 0);
            expected.right[i] = -0.125f + a.right[i] + (i >= 37 ? b.right[i - 37] : 0);
        }
        {
            juce::UnitTestAllocationChecker allocations (*this);
            renderer.reset();
            for (size_t i = 0; i < first.size(); i += 41)
            {
                const auto count = std::min (41, static_cast<int> (first.size() - i));
                renderer.render (0, first.data() + i, count, 37, 22, mixed.left.data() + i, mixed.right.data() + i);
                renderer.render (1, second.data() + i, count, -55, -18, mixed.left.data() + i, mixed.right.data() + i);
            }
            for (auto voice : { 0, 1 })
                renderer.render (voice, first.data(), 1, 10, 0, silence.left.data(), silence.right.data());
            renderer.reset();
            for (auto voice : { 0, 1 })
                renderer.render (voice, first.data() + 1, 128, 10, 0, silence.left.data() + 1, silence.right.data() + 1);
        }
        expect (difference (mixed.left, expected.left) < 1.0e-6f);
        expect (difference (mixed.right, expected.right) < 1.0e-6f);
        expect (difference (silence.left, Signal {}, 1) < 1.0e-7f && difference (silence.right, Signal {}, 1) < 1.0e-7f);

        beginTest ("A sudden pan starts at the previous filter and settles on the new one without losing history");
        renderer.prepare (48000);
        Signal tone;
        for (size_t i = 0; i < tone.size(); ++i)
            tone[i] = std::sin (static_cast<float> (i) * 0.183f);
        const auto pan = [&] (float start, float end)
        {
            Ears out;
            renderer.reset();
            for (size_t i = 0; i < tone.size(); i += 128)
                renderer.render (0, tone.data() + i, 128, i < 384 ? start : end, 0,
                                 out.left.data() + i, out.right.data() + i);
            return out.left;
        };
        const auto initial = pan (-90, -90);
        const auto final = pan (90, 90);
        const auto moved = pan (-90, 90);
        expect (difference (initial, final, 384, 400) > 0.1f);
        expect (difference (initial, moved, 384, 400) < 0.1f);
        expect (difference (final, moved, 640) < 1.0e-6f);
        checkPersonalProfile();
    }

    void checkPersonalProfile()
    {
        using namespace Spatial;
        beginTest ("Import validates a SOFA file and restores the stored copy independently of its source");
        const auto root = juce::File::getSpecialLocation (juce::File::tempDirectory)
                              .getNonexistentChildFile ("MoonwakeHrtf", {}, true);
        expect (root.createDirectory().wasOk());
        const auto fixture = juce::File (MOONWAKE_SOURCE_DIR).getChildFile ("Tests/fixtures/Hrtf/asymmetric.sofa");
        const auto file = root.getChildFile ("Listener.sofa");
        const auto empty = root.getChildFile ("Empty.sofa");
        expect (empty.create().wasOk());
        Settings emptySettings;
        expectEquals (HrtfProfile::install (root, empty, emptySettings).getErrorMessage(),
                      juce::String ("The SOFA file is empty."));
        expect (fixture.copyFileTo (file));
        Settings original;
        const auto result = HrtfProfile::install (root, file, original);
        expect (result.wasOk(), result.getErrorMessage());
        if (result.failed()) { expect (deleteTestDirectory (root)); return; }
        expect (HrtfProfile::installed (root).contains (original.hrtfId));
        expect (file.replaceWithText ("invalid SOFA"));
        const auto active = original.hrtf;
        expect (HrtfProfile::install (root, file, original).failed());
        expect (active == original.hrtf);
        Settings settings;
        settings.hrtfId = original.hrtfId;
        expect (HrtfProfile::restore (root, settings).wasOk());
        expect (settings.hrtf != nullptr);
        if (! settings.hrtf) { expect (deleteTestDirectory (root)); return; }

        beginTest ("SOFA azimuth and asymmetric Data.Delay reach the virtual pair at the device rate");
        Panner panner;
        panner.prepare (juce::AudioChannelSet::stereo(), 48000);
        panner.setMonitorMode (MonitorMode::before);
        settings.speakerAngle = 90;
        panner.setSettings (settings);
        constexpr int count = Binaural::blockSize;
        juce::AudioBuffer<float> output (2, count);
        const auto render = [&] (int side)
        {
            panner.reset();
            output.clear();
            output.setSample (side, 0, 1.f);
            juce::UnitTestAllocationChecker guard (*this);
            panner.process (output, 0, count, 0);
        };
        const auto peak = [&] (int side)
        {
            const auto* signal = output.getReadPointer (side);
            return static_cast<int> (std::max_element (signal, signal + count) - signal);
        };
        render (1);
        expectEquals (peak (0) - peak (1), 12);
        expect (output.getMagnitude (1, 0, count) > 2.5f * output.getMagnitude (0, 0, count));
        render (0);
        expectEquals (peak (1) - peak (0), 24);
        expect (output.getMagnitude (0, 0, count) > 3.f * output.getMagnitude (1, 0, count));
        const juce::AudioBuffer<float> reference (output);
        settings.speakerAngle = 30;
        panner.setSettings (settings);
        render (0);
        const auto intermediate = peak (1) - peak (0);
        expect (intermediate > 0 && intermediate < 24);

        beginTest ("Virtual beds and a native object at the same position share the personal filters");
        HeadphonePage page {};
        page.pcm.setSize (maximumOutputChannels + 1, count);
        page.pcm.clear();
        page.pcm.setSample (0, 0, 1);
        const auto compare = [&]
        {
            panner.reset();
            panner.setSettings (settings);
            output.clear();
            {
                juce::UnitTestAllocationChecker guard (*this);
                panner.monitor (output, 0, count, page, 0);
            }
            for (int ch = 0; ch < 2; ++ch)
            {
                output.addFrom (ch, 0, reference, ch, 0, count, -1.f);
                expect (output.getMagnitude (ch, 0, count) < 1.e-5f);
            }
        };
        for (const auto layout : { OutputLayout::stereo, OutputLayout::fiveOne,
                                   OutputLayout::fiveOneTwo, OutputLayout::sevenOneTwo })
        {
            page.layout = layout;
            settings.map (layout, true).slots[0].setPosition ({ -90, 0 });
            compare();
        }
        auto frame = std::make_shared<ObjectAudio::HeadphoneFrame>();
        frame->native.setSize (1, count);
        frame->positions = { { { -90, 0 } } };
        frame->lfe = { false };
        page.controls.resize (count / HeadphonePage::stride, { frame, 0 });
        page.pcm.clear();
        page.pcm.setSample (maximumOutputChannels, 0, 1);
        compare();
        expect (panner.status().native);

        beginTest ("Returning to MIT KEMAR crossfades a stationary source and damaged storage falls back");
        Binaural ears;
        ears.prepare (44100);
        Signal tone;
        tone.fill (0.25f);
        const auto steady = [&] (bool change)
        {
            Ears out;
            ears.reset();
            juce::UnitTestAllocationChecker guard (*this);
            for (size_t i = 0; i < tone.size(); i += count)
                ears.render (0, tone.data() + i, count, 90, 0, out.left.data() + i, out.right.data() + i,
                             change && i < 384 ? settings.hrtf.get() : nullptr);
            return out.right;
        };
        const auto kemar = steady (false);
        const auto changed = steady (true);
        expect (difference (kemar, changed, 256, 384) > 0.01f);
        expect (std::abs (changed[384] - changed[383]) < 0.005f);
        expect (difference (kemar, changed, 640) < 1.e-6f);
        const auto copy = root.getChildFile ("HRTFs").getChildFile (settings.hrtfId + ".sofa");
        expect (copy.replaceWithText ("invalid SOFA"));
        expect (HrtfProfile::restore (root, settings).failed());
        expect (! settings.hrtf && settings.hrtfId.isEmpty());
        expect (deleteTestDirectory (root));
    }
};

static SpatialBinauralTests spatialBinauralTests;
}
