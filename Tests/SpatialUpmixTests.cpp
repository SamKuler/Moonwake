#include "audio/ChannelRouter.h"
#include "audio/SpatialPanner.h"
#include "audio/SpatialUpmixer.h"
#include "state/ListeningContext.h"

#include <cmath>

namespace
{
using Set = juce::AudioChannelSet;
using Buffer = juce::AudioBuffer<float>;
constexpr int rate = 48000, frames = 8192;

double energy (const Buffer& buffer)
{
    double sum = 0;
    for (int ch = 0; ch < buffer.getNumChannels(); ++ch)
    {
        const double level = buffer.getRMSLevel (ch, 0, buffer.getNumSamples());
        sum += level * level;
    }
    return sum;
}

class SpatialUpmixTests final : public juce::UnitTest
{
public:
    SpatialUpmixTests() : UnitTest ("Spatial upmix", "SpatialPanner") {}

    void runTest() override
    {
        checkRouting();
        checkImage();
        checkControls();
        checkTransitions();
        checkSettings();
    }

private:
    void process (Spatial::Panner& panner, Buffer& buffer, OutputLayout source, int start = 0, int count = frames)
    {
        juce::UnitTestAllocationChecker allocations (*this);
        panner.process (buffer, start, count, static_cast<double> (start) / rate, source);
    }

    void checkRouting()
    {
        Spatial::Panner panner;
        beginTest ("Only a larger surround bus with room for the entire bed can receive ambience");
        expect (Spatial::canUpmix (OutputLayout::stereo, OutputLayout::fiveOne));
        expect (Spatial::canUpmix (OutputLayout::fiveOne, OutputLayout::fiveOneTwo));
        expect (Spatial::canUpmix (OutputLayout::sevenOne, OutputLayout::nineOneSix));
        expect (! Spatial::canUpmix (OutputLayout::sevenOne, OutputLayout::fiveOneFour));
        expect (! Spatial::canUpmix (OutputLayout::fiveOne, OutputLayout::sevenZero));
        expect (! Spatial::canUpmix (OutputLayout::dualMono, OutputLayout::nineOneSix));
        expect (! Spatial::canUpmix (OutputLayout::fiveOneTwo, OutputLayout::nineOneSix));
        Spatial::Monitor monitor;
        monitor.layout = OutputLayout::sevenOne;
        monitor.input = Spatial::Input::objects;
        expect (! Spatial::canUpmix (monitor, OutputLayout::nineOneSix));
        monitor.input = Spatial::Input::surround;
        expect (Spatial::canUpmix (monitor, OutputLayout::nineOneSix));

        beginTest ("Available controls follow the unoccupied speaker groups");
        const auto bed = Spatial::upmixTargets (OutputLayout::stereo, OutputLayout::fiveOne);
        const auto overhead = Spatial::upmixTargets (OutputLayout::fiveOne, OutputLayout::fiveOneTwo);
        const auto expanded = Spatial::upmixTargets (OutputLayout::fiveOne, OutputLayout::sevenOneTwo);
        expect (bed.center && bed.surround && ! bed.height);
        expect (! overhead.center && ! overhead.surround && overhead.height);
        expect (! expanded.center && expanded.surround && expanded.height);

        beginTest ("Disabled and ineligible paths are sample exact, expanded beds preserve original feeds and LFE");
        for (const auto& bus : outputLayouts())
        {
            panner.prepare (bus.channels, rate);
            for (const auto source : { OutputLayout::stereo, OutputLayout::fiveOne, OutputLayout::sevenOne })
            {
                const auto label = toString (source) + " -> " + bus.id;
                const auto layout = toAudioChannelSet (source);
                Buffer input (layout.size(), frames), routed (bus.channels.size(), frames);
                juce::Random noise (71);
                for (int i = 0; i < frames; ++i)
                {
                    const float common = .16f * std::sin (.11f * static_cast<float> (i));
                    for (int ch = 0; ch < input.getNumChannels(); ++ch)
                        input.setSample (ch, i, .4f * (noise.nextFloat() - .5f) + (ch < 2 ? common : 0));
                }
                ChannelRouter::route (input, layout, routed, bus.channels, 0, frames);
                const bool eligible = Spatial::canUpmix (source, bus.layout);
                for (const bool enabled : { false, true })
                {
                    Spatial::Settings settings;
                    settings.upmix = enabled;
                    // A stereo panner preference has no influence on authored multichannel beds.
                    if (source != OutputLayout::stereo) settings.mode = Spatial::Mode::pair;
                    panner.reset();
                    panner.setSettings (settings);
                    Buffer result (routed);
                    process (panner, result, source);
                    if (enabled && eligible)
                    {
                        const double ratio = energy (result) / energy (routed);
                        expect (ratio > 1.0 && ratio < 1.23, label + " power " + juce::String (ratio));
                        settings.bypassed = true;
                        panner.setSettings (settings);
                        Buffer dry (routed);
                        process (panner, dry, source);
                        for (int ch = 0; ch < dry.getNumChannels(); ++ch)
                            dry.addFrom (ch, 0, routed, ch, 0, frames, -1.f);
                        expectEquals (dry.getMagnitude (frames / 2, frames / 2), 0.f, label);
                    }
                    for (int ch = 0; ch < result.getNumChannels(); ++ch)
                    {
                        const auto speaker = bus.channels.getTypeOfChannel (ch);
                        const auto message = label + " " + Set::getChannelTypeName (speaker);
                        if (enabled && eligible && speaker != Set::LFE)
                        {
                            if (routed.getMagnitude (ch, 0, frames) <= 0)
                            {
                                expect (result.getRMSLevel (ch, frames / 2, frames / 2) > .001f, message);
                                continue;
                            }
                            if (source == OutputLayout::stereo) continue;
                        }
                        result.addFrom (ch, 0, routed, ch, 0, frames, -1.f);
                        expectEquals (result.getMagnitude (ch, 0, frames), 0.f, message);
                    }
                }
            }
        }
    }

    void checkImage()
    {
        Spatial::Panner panner;
        const auto channels = Set::create9point1point6();
        const int centre = channels.getChannelIndexForType (Set::centre);
        const int sub = channels.getChannelIndexForType (Set::LFE);
        const int side = channels.getChannelIndexForType (Set::leftSurroundSide);
        const int top = channels.getChannelIndexForType (Set::topSideLeft);
        panner.prepare (channels, rate);
        Spatial::Settings settings;
        settings.upmix = true;
        panner.setSettings (settings);
        Buffer pcm (channels.size(), frames);

        beginTest ("Mono dialogue stays in front with constant power, authored centre and bass stay isolated");
        for (const int isolate : { -1, centre, sub })
        {
            pcm.clear();
            for (int i = 0; i < frames; ++i)
            {
                const float sample = .5f * std::sin (.03f * static_cast<float> (i));
                if (isolate < 0)
                {
                    pcm.setSample (0, i, sample);
                    pcm.setSample (1, i, sample);
                }
                else pcm.setSample (isolate, i, sample);
            }
            const double before = energy (pcm);
            panner.reset();
            process (panner, pcm, isolate < 0 ? OutputLayout::stereo : OutputLayout::fiveOne);
            expectWithinAbsoluteError (energy (pcm), before, 1.e-6);
            expect (pcm.getMagnitude (isolate < 0 ? centre : isolate, 0, frames) > .3f);
            for (int ch = 0; ch < pcm.getNumChannels(); ++ch)
                if (isolate < 0 ? ch > centre : ch != isolate)
                    expectWithinAbsoluteError (pcm.getMagnitude (ch, 0, frames), 0.f, 1.e-6f);
        }

        beginTest ("A lateral impulse gives distinct delayed side and upper arrivals without moving the front transient");
        pcm.clear();
        pcm.setSample (0, 17, 1.f);
        panner.reset();
        process (panner, pcm, OutputLayout::stereo);
        expectEquals (pcm.getSample (0, 17), 1.f);
        expectEquals (pcm.getMagnitude (centre, 0, frames), 0.f);
        const auto first = [&] (int ch)
        {
            for (int i = 0; i < frames; ++i)
                if (std::abs (pcm.getSample (ch, i)) > .001f) return i;
            return frames;
        };
        expect (first (side) > 17 && first (side) < first (top) && first (top) < frames);
        const int tail = first (side) + 32;
        expect (tail < frames && pcm.getMagnitude (side, tail, frames - tail) > .01f);

        beginTest ("Antiphase sine tones leave the centre empty and the ambience rejects low bass");
        const auto level = [&] (float hz)
        {
            pcm.clear();
            for (int i = 0; i < frames; ++i)
            {
                const float tone = .5f * std::sin (juce::MathConstants<float>::twoPi * hz * static_cast<float> (i) / rate);
                pcm.setSample (0, i, tone);
                pcm.setSample (1, i, -tone);
            }
            panner.reset();
            process (panner, pcm, OutputLayout::stereo);
            expectEquals (pcm.getMagnitude (centre, 0, frames), 0.f);
            expectEquals (pcm.getMagnitude (sub, 0, frames), 0.f);
            return pcm.getRMSLevel (top, frames / 2, frames / 2);
        };
        const auto treble = level (1200.f);
        expect (treble > .03f && level (40.f) < .35f * treble);

        beginTest ("Delay and correlation history survive irregular callback boundaries");
        for (const double sampleRate : { 44100., 96000. })
        {
            panner.prepare (channels, sampleRate);
            pcm.clear();
            juce::Random noise (731);
            for (int i = 0; i < frames; ++i)
            {
                const float shared = .3f * (noise.nextFloat() - .5f);
                pcm.setSample (0, i, shared + .1f * (noise.nextFloat() - .5f));
                pcm.setSample (1, i, shared + .1f * (noise.nextFloat() - .5f));
            }
            Buffer split (pcm);
            process (panner, pcm, OutputLayout::stereo);
            panner.reset();
            {
                juce::UnitTestAllocationChecker allocations (*this);
                for (int start = 0; start < frames;)
                {
                    const int count = std::min (frames - start, 1 + start % 251);
                    panner.process (split, start, count, start / sampleRate, OutputLayout::stereo);
                    start += count;
                }
            }
            for (int ch = 0; ch < channels.size(); ++ch)
                split.addFrom (ch, 0, pcm, ch, 0, frames, -1.f);
            expectEquals (split.getMagnitude (0, frames), 0.f);
        }
    }

    void checkControls()
    {
        Spatial::Panner panner;
        const auto channels = Set::create7point1point2();
        const int centre = channels.getChannelIndexForType (Set::centre);
        const int side = channels.getChannelIndexForType (Set::leftSurroundSide);
        const int rear = channels.getChannelIndexForType (Set::leftSurroundRear);
        const int top = channels.getChannelIndexForType (Set::topSideLeft);
        panner.prepare (channels, rate);
        Spatial::Settings settings;
        settings.upmix = true;
        Buffer input (channels.size(), frames);
        input.clear();
        input.setSample (0, 0, 1.f);
        for (int ch = 0; ch < 2; ++ch) input.setSample (ch, frames / 2, .5f);
        const auto render = [&] (OutputLayout source)
        {
            Buffer pcm (input);
            panner.reset();
            panner.setSettings (settings);
            process (panner, pcm, source);
            return pcm;
        };

        beginTest ("Amount scales the generated channels and zero restores the exact stereo input");
        const auto full = render (OutputLayout::stereo);
        settings.upmixAmount = .5f;
        auto half = render (OutputLayout::stereo);
        for (const int ch : { centre, side, rear, top })
        {
            expect (full.getMagnitude (ch, 0, frames) > .01f);
            half.addFrom (ch, 0, full, ch, 0, frames, -.5f);
            expectWithinAbsoluteError (half.getMagnitude (ch, 0, frames), 0.f, 1.e-6f);
        }
        settings.upmixAmount = 0;
        auto dry = render (OutputLayout::stereo);
        for (int ch = 0; ch < channels.size(); ++ch) dry.addFrom (ch, 0, input, ch, 0, frames, -1.f);
        expectEquals (dry.getMagnitude (0, frames), 0.f);

        beginTest ("Centre extraction, horizontal level and height level are independent");
        settings.upmixAmount = 1;
        settings.upmixCenter = 0;
        settings.upmixSurround = .25f;
        settings.upmixHeight = .75f;
        auto adjusted = render (OutputLayout::stereo);
        for (const int ch : { 0, 1 }) adjusted.addFrom (ch, 0, input, ch, 0, frames, -1.f);
        for (const int ch : { side, rear, top })
            adjusted.addFrom (ch, 0, full, ch, 0, frames, ch == top ? -.75f : -.25f);
        for (const int ch : { 0, 1, centre, side, rear, top })
            expectWithinAbsoluteError (adjusted.getMagnitude (ch, 0, frames), 0.f, 1.e-6f);

        beginTest ("Muting generated centre and surrounds leaves authored 5.1 speakers intact");
        input.clear();
        input.setSample (centre, 0, .75f);
        input.setSample (side, 0, 1.f);
        settings.upmixSurround = 0;
        settings.upmixHeight = 1;
        const auto expanded = render (OutputLayout::fiveOne);
        expectEquals (expanded.getSample (centre, 0), .75f);
        expectEquals (expanded.getSample (side, 0), 1.f);
        expectEquals (expanded.getMagnitude (rear, 0, frames), 0.f);
        expect (expanded.getMagnitude (top, 0, frames) > .01f);

        beginTest ("Ambience spreads a lateral impulse over time at equal energy");
        settings.upmixAmbience = 0;
        const auto shortTail = render (OutputLayout::fiveOne);
        settings.upmixAmbience = 1;
        const auto longTail = render (OutputLayout::fiveOne);
        expect (shortTail.getMagnitude (top, 2048, frames - 2048) < 1.e-6f);
        expect (longTail.getMagnitude (top, 2048, frames - 2048) > .005f);
        expectWithinAbsoluteError (shortTail.getRMSLevel (top, 0, frames), longTail.getRMSLevel (top, 0, frames), 1.e-5f);
    }

    void checkTransitions()
    {
        Spatial::Panner panner;
        beginTest ("Live edits ramp the centre in and out while headphone bypass preserves the upmix");
        const auto channels = Set::create7point1point2();
        const int centre = channels.getChannelIndexForType (Set::centre);
        panner.prepare (channels, rate);
        panner.setMonitorMode (MonitorMode::binaural);
        Buffer pcm (channels.size(), frames);
        pcm.clear();
        for (int ch = 0; ch < 2; ++ch) std::fill_n (pcm.getWritePointer (ch), frames, .5f);
        Spatial::Settings settings;
        panner.setSettings (settings);
        process (panner, pcm, OutputLayout::stereo, 0, 137);
        settings.upmix = true;
        panner.setSettings (settings);
        process (panner, pcm, OutputLayout::stereo, 137, 1093);
        settings.upmix = false;
        panner.setSettings (settings);
        process (panner, pcm, OutputLayout::stereo, 1230, 1000);
        settings.upmix = true;
        settings.monitorBypassed = true;
        settings.upmixCenter = .4f;
        panner.setSettings (settings);
        process (panner, pcm, OutputLayout::stereo, 2230, 1000);
        settings.upmixCenter = 1;
        panner.setSettings (settings);
        process (panner, pcm, OutputLayout::stereo, 3230, 1000);
        settings.upmixAmount = 0;
        panner.setSettings (settings);
        process (panner, pcm, OutputLayout::stereo, 4230, frames - 4230);
        expect (pcm.getSample (centre, 1100) > .3f);
        expectWithinAbsoluteError (pcm.getSample (centre, 3100), .2f, 1.e-6f);
        expectWithinAbsoluteError (pcm.getSample (centre, 4100), .5f, 1.e-6f);
        float step = 0;
        for (int i = 1; i < frames; ++i)
            step = std::max (step, std::abs (pcm.getSample (centre, i) - pcm.getSample (centre, i - 1)));
        expect (step < .002f);
        expectEquals (pcm.getSample (centre, 2048), 0.f);
        expectEquals (pcm.getSample (0, 2048), .5f);
        expectEquals (pcm.getMagnitude (centre, 5000, frames - 5000), 0.f);
        expectEquals (pcm.getSample (0, 5000), .5f);

        beginTest ("Reset discards delayed energy and a point or pair owns the entire stereo image");
        settings.upmixAmount = 1;
        panner.setSettings (settings);
        pcm.clear();
        pcm.setSample (0, 0, 1.f);
        panner.reset();
        process (panner, pcm, OutputLayout::stereo, 0, 96);
        panner.reset();
        pcm.clear();
        process (panner, pcm, OutputLayout::stereo);
        expectEquals (pcm.getMagnitude (0, frames), 0.f);
        for (const auto mode : { Spatial::Mode::pair, Spatial::Mode::point })
        {
            settings.mode = mode;
            const auto render = [&] (bool enabled)
            {
                pcm.clear();
                pcm.setSample (0, 0, 1.f);
                settings.upmix = enabled;
                panner.setSettings (settings);
                panner.reset();
                process (panner, pcm, OutputLayout::stereo);
            };
            render (false);
            const Buffer baseline (pcm);
            render (true);
            for (int ch = 0; ch < pcm.getNumChannels(); ++ch)
                pcm.addFrom (ch, 0, baseline, ch, 0, frames, -1.f);
            expectEquals (pcm.getMagnitude (0, frames), 0.f);
        }
    }

    void checkSettings()
    {
        beginTest ("Listening contexts retain upmix levels through XML even during bypass");
        ListeningContext context;
        context.spatial.upmixAmount = .6f;
        context.spatial.upmixCenter = 0;
        context.spatial.upmixSurround = .4f;
        context.spatial.upmixHeight = .8f;
        context.spatial.upmixAmbience = .7f;
        for (const bool enabled : { false, true })
        {
            context.spatial.upmix = enabled;
            const auto xml = ListeningContextStore::serialize (context).toXmlString();
            const auto restored = ListeningContextStore::deserialize (juce::ValueTree::fromXml (xml));
            expect (restored && restored->spatial == context.spatial);
        }

        beginTest ("Older sessions use the original gains and malformed settings are rejected");
        context.spatial = {};
        context.spatial.upmix = true;
        auto tree = ListeningContextStore::serialize (context);
        auto node = tree.getChildWithName ("Spatial");
        for (const auto key : { "upmixAmount", "upmixCenter", "upmixSurround", "upmixHeight", "upmixAmbience" })
        {
            node.setProperty (key, 1.5, nullptr);
            expect (! ListeningContextStore::deserialize (tree));
            node.removeProperty (key, nullptr);
        }
        const auto restored = ListeningContextStore::deserialize (tree);
        expect (restored && restored->spatial.upmix && restored->spatial == context.spatial);
        node.removeProperty ("upmix", nullptr);
        const auto legacy = ListeningContextStore::deserialize (tree);
        expect (legacy && ! legacy->spatial.upmix && legacy->spatial != context.spatial);
        node.setProperty ("upmix", 2, nullptr);
        expect (! ListeningContextStore::deserialize (tree));
    }
};

SpatialUpmixTests spatialUpmixTests;
}
