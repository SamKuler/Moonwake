#include "audio/ConsoleGraph.h"
#include "fixtures/LibraryAudioBackend.h"
#include "audio/OutputCalibrationProcessor.h"

namespace
{
class ConsoleDelay final : public juce::AudioPluginInstance
{
public:
    ConsoleDelay (int frames, float gain) : AudioPluginInstance (BusesProperties()
        .withInput ("In", juce::AudioChannelSet::stereo(), true)
        .withOutput ("Out", juce::AudioChannelSet::stereo(), true)), latency (frames), multiplier (gain)
    { setLatencySamples (latency); }
    void changeDelay (int frames)
    {
        latency = frames;
        prepareToPlay (48000, 256);
        setLatencySamples (latency);
    }
    void fillInPluginDescription (juce::PluginDescription&) const override {}
    const juce::String getName() const override { return "Console delay"; }
    bool isBusesLayoutSupported (const BusesLayout& l) const override
    { return l.getMainInputChannelSet() == l.getMainOutputChannelSet(); }
    void prepareToPlay (double, int) override
    { history.setSize (getMainBusNumInputChannels(), juce::jmax (latency, 1)); history.clear(); cursor = 0; }
    void releaseResources() override {}
    float firstInput = 0;
    void processBlock (juce::AudioBuffer<float>& audio, juce::MidiBuffer&) override
    {
        firstInput = audio.getSample (0, 0);
        if (latency == 0) { audio.applyGain (multiplier); return; }
        for (int i = 0; i < audio.getNumSamples(); ++i)
        {
            for (int ch = 0; ch < audio.getNumChannels(); ++ch)
            {
                const auto input = audio.getSample (ch, i);
                audio.setSample (ch, i, history.getSample (ch, cursor) * multiplier);
                history.setSample (ch, cursor, input);
            }
            cursor = (cursor + 1) % latency;
        }
    }
    double getTailLengthSeconds() const override { return 0; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    bool hasEditor() const override { return false; }
    juce::AudioProcessorEditor* createEditor() override { return nullptr; }
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const juce::String getProgramName (int) override { return {}; }
    void changeProgramName (int, const juce::String&) override {}
    void getStateInformation (juce::MemoryBlock&) override {}
    void setStateInformation (const void*, int) override {}
private:
    int latency, cursor = 0;
    float multiplier;
    juce::AudioBuffer<float> history;
};

class ConsoleGraphAudioTests final : public juce::UnitTest
{
public:
    ConsoleGraphAudioTests() : UnitTest ("Console graph audio", "audio") {}
    static ConsoleState parallelBus (OutputLayout layout)
    {
        auto state = makeDefaultConsoleState();
        ensureConsoleSpeakersForLayout (state, layout);
        ConsoleChannelState bus;
        bus.id = bus.name = "group";
        bus.busFormat = ConsoleBusFormat::outputLayout;
        state.channels.push_back (bus);
        for (auto speaker : toAudioChannelSet (layout).getChannelTypes())
            state.findChannel (consoleSpeakerId (speaker))->sends.push_back ({ "send-" + consoleSpeakerId (speaker), "group", 0.0f });
        return state;
    }

    void runTest() override
    {
        beginTest ("Strip VU follows each post-fader signal across layouts without altering audio or peak metering");
        for (const auto layout : { OutputLayout::stereo, OutputLayout::fiveOne, OutputLayout::fiveOneTwo,
                                   OutputLayout::sevenOneTwo, OutputLayout::nineOneSix })
        {
            auto mix = parallelBus (layout);
            mix.findChannel ("speaker.L")->faderDb = -6.0f;
            constexpr int frames = 480;
            const auto width = getChannelCount (layout);
            juce::AudioBuffer<float> input (width, frames), out (width, frames);
            input.clear();
            for (int i = 0; i < frames; ++i)
            {
                const float sine = std::sin (juce::MathConstants<float>::twoPi * static_cast<float> (i) / 48.0f);
                input.setSample (0, i, 0.25f * sine);
                input.setSample (1, i, -0.125f * sine);
            }
            ConsoleGraph graph (mix, layout, 48000, frames, {});
            const auto run = [&] (int count)
            {
                juce::UnitTestAllocationChecker allocations (*this);
                for (int i = 0; i < count; ++i)
                    graph.render (input, out, false, 0, true, 0, ConsoleGraph::Metering::stripsWithVu);
            };
            run (1);
            auto first = graph.getMeter ("speaker.R");
            expect (first.vu > 0 && first.vu < first.peak * 0.1f);
            run (59);
            expectWithinAbsoluteError (graph.getMeter ("speaker.L").vu, 0.25f * juce::Decibels::decibelsToGain (-6.f), 0.001f);
            expectWithinAbsoluteError (graph.getMeter ("speaker.R").vu, 0.125f, 0.001f);
            expectWithinAbsoluteError (graph.getMeter ("group").vu, 0.125f, 0.001f);
            if (width > 2) expectEquals (graph.getMeter ("speaker.C").vu, 0.f);
            const auto sample = out.getSample (1, 12);
            graph.render (input, out, false, 0, true);
            expectEquals (out.getSample (1, 12), sample);
            expectEquals (graph.getMeter ("speaker.R").vu, 0.f);
            expectWithinAbsoluteError (graph.getMeter ("speaker.R").peak, 0.125f, 0.0001f);
            run (1);
            expectWithinAbsoluteError (graph.getMeter ("speaker.R").vu, first.vu, 0.0001f);
        }

        beginTest ("Strip and master overs expire in audio time, independently of peak hold");
        for (const auto layout : { OutputLayout::stereo, OutputLayout::fiveOne, OutputLayout::fiveOneTwo,
                                   OutputLayout::sevenOneTwo, OutputLayout::nineOneSix })
        {
            const auto speakers = toAudioChannelSet (layout);
            const auto last = speakers.size() - 1;
            const auto id = consoleSpeakerId (speakers.getTypeOfChannel (last));
            auto mix = makeDefaultConsoleState();
            ensureConsoleSpeakersForLayout (mix, layout);
            constexpr int frames = 1200;
            ConsoleGraph meters (mix, layout, 48000, frames, {});
            juce::AudioBuffer<float> input (speakers.size(), frames), out (speakers.size(), frames);
            const auto feed = [&] (float amplitude, int count = 1)
            {
                input.clear();
                input.setSample (0, 1, -1.0f);
                input.setSample (last, frames - 1, amplitude);
                juce::UnitTestAllocationChecker allocations (*this);
                for (int i = 0; i < count; ++i) meters.render (input, out, false, 0, true);
            };
            feed (-1.25f);
            expect (! meters.getMeter ("speaker.L").clipped, "A full-scale sample is in range");
            expect (meters.getMeter (id).clipped && meters.getMeter ("master").clipped);
            feed (0.25f, 15);
            feed (1.1f);
            feed (0.25f, 19);
            expect (meters.getMeter (id).clipped, "A smaller over restarts the indicator");
            feed (0.25f);
            const auto recovered = meters.getMeter (id);
            expect (! recovered.clipped && ! meters.getMeter ("master").clipped);
            expectEquals (recovered.peak, 0.25f);
            expectEquals (recovered.hold, 1.25f);
            feed (1.1f);
            meters.clearMeter (id);
            expect (! meters.getMeter (id).clipped && meters.getMeter ("master").clipped);
            expectEquals (meters.getMeter (id).hold, 0.0f);
            feed (0.25f);
            expectEquals (meters.getMeter (id).hold, 0.25f);
            feed (1.1f);
            expect (meters.getMeter (id).clipped, "New overloads remain visible after a manual clear");
        }

        beginTest ("Reset, gapless handoff, natural end and stop clear prior console peaks");
        {
            juce::TemporaryFile loud (".wav"), quiet (".wav");
            const auto write = [] (const juce::File& file, float level)
            {
                std::unique_ptr<juce::OutputStream> stream = file.createOutputStream();
                auto writer = juce::WavAudioFormat{}.createWriterFor (stream, juce::AudioFormatWriterOptions{}
                    .withSampleRate (48000).withChannelLayout (juce::AudioChannelSet::stereo()).withBitsPerSample (24));
                juce::AudioBuffer<float> signal (2, 640);
                signal.clear();
                std::fill_n (signal.getWritePointer (0), 640, level);
                return writer && writer->writeFromAudioSampleBuffer (signal, 0, 640);
            };
            expect (write (loud.getFile(), 0.75f) && write (quiet.getFile(), 0.125f));
            auto backend = std::make_unique<LibraryAudioBackend>();
            auto* device = backend.get();
            AudioEngine engine (std::move (backend));
            auto mix = makeDefaultConsoleState();
            mix.findChannel ("speaker.L")->faderDb = 6.0f;
            expect (engine.setConsoleState (mix).wasOk());
            expect (engine.initialise().isEmpty());
            expect (engine.loadPlaybackPlan ({{{loud.getFile(), 1}, {quiet.getFile(), 2}}, -1}));
            juce::AudioBuffer<float> output (2, 256);
            engine.play();
            device->render (output);
            expect (engine.getConsoleMeter ("master").clipped);
            engine.resetOutputMeter();
            expect (! engine.getConsoleMeter ("speaker.L").clipped && ! engine.getConsoleMeter ("master").clipped);
            device->render (output);
            expect (engine.getConsoleMeter ("master").clipped);
            device->render (output);
            expect (output.getSample (0, 127) > 1.0f && output.getSample (0, 128) < 0.3f);
            expect (! engine.getConsoleMeter ("master").clipped);
            expectWithinAbsoluteError (engine.getConsoleMeter ("speaker.L").hold,
                                       0.125f * juce::Decibels::decibelsToGain (6.0f), 0.0001f);
            device->render (output);
            device->render (output);
            device->render (output);
            expectEquals (engine.getConsoleMeter ("master").hold, 0.0f);
            expect (engine.loadFile (loud.getFile()));
            engine.play();
            device->render (output);
            expect (engine.getConsoleMeter ("master").clipped);
            const AudioEngine::ScopedPlaybackEdit edit (engine);
            engine.stop();
            expect (! engine.getConsoleMeter ("master").clipped);
            expectEquals (engine.getConsoleMeter ("speaker.L").hold, 0.0f);
        }

        constexpr int block = 191;
        for (const auto layout : { OutputLayout::stereo, OutputLayout::fiveOne, OutputLayout::fiveOneTwo,
                                   OutputLayout::sevenOneTwo, OutputLayout::nineOneSix })
        {
            const auto channels = getChannelCount (layout);
            beginTest ("Two sends on one strip follow their own fader taps on " + juce::String (channels) + " channels");
            {
                auto mix = makeDefaultConsoleState();
                ensureConsoleSpeakersForLayout (mix, layout);
                for (int i = 0; i < 2; ++i)
                {
                    ConsoleChannelState bus;
                    bus.id = bus.name = i == 0 ? "cue" : "reverb";
                    bus.role = ConsoleBusRole::aux;
                    bus.busFormat = ConsoleBusFormat::mono;
                    bus.outputRoute = { "master", i };
                    mix.channels.push_back (bus);
                }
                auto& channel = *mix.findChannel ("speaker.L");
                channel.outputRoute = { "none" };
                channel.sends = { { "one", "cue", 0, ConsoleSendTap::preFader },
                                  { "two", "reverb", 0, ConsoleSendTap::postFader } };
                ConsoleGraph graph (mix, layout, 48000, block, {});
                juce::AudioBuffer<float> signal (channels, block), result (channels, block);
                signal.clear();
                signal.setSample (0, 0, .25f);
                graph.render (signal, result, false, 0, true);
                expectWithinAbsoluteError (result.getSample (0, 0), .25f, .0001f);
                expectWithinAbsoluteError (result.getSample (1, 0), .25f, .0001f);
                channel.faderDb = juce::Decibels::gainToDecibels (.5f);
                expect (graph.updateParameters (mix));
                for (int i = 0; i < 8; ++i) graph.render (signal, result, false, 0, true);
                expectWithinAbsoluteError (result.getSample (0, 0), .25f, .0001f);
                expectWithinAbsoluteError (result.getSample (1, 0), .125f, .0001f);
            }
            beginTest ("Live VU taps isolate trim, inserts, EQ and fader without changing the " + juce::String (channels) + "-channel mix");
            for (const bool onMaster : { false, true })
            {
                auto state = makeDefaultConsoleState();
                ensureConsoleSpeakersForLayout (state, layout);
                auto* strip = state.findChannel (onMaster ? "master" : "speaker.L");
                strip->trimDb = -6;
                strip->equalizer.bands[2].gainDb = 12;
                strip->faderDb = -12;
                auto effect = std::make_shared<EffectGraph>();
                effect->prepareToPlay (48000, block, onMaster ? toAudioChannelSet (layout) : juce::AudioChannelSet::mono());
                juce::String error;
                if (!effect->addProcessor (1, std::make_unique<ConsoleDelay> (0, 0.5f), error)) { expect (false, error); return; }
                ConsoleGraph::Inserts chain;
                if (!onMaster) chain.emplace (strip->id, effect);
                ConsoleGraph graph (state, layout, 48000, block, chain, onMaster ? effect.get() : nullptr);
                juce::AudioBuffer<float> input (channels, block), out (channels, block);
                input.clear();
                int sample = 0;
                const auto pre = 0.25f * juce::Decibels::decibelsToGain (-6.f);
                const auto equalised = pre * 0.5f * juce::Decibels::decibelsToGain (12.f);
                const auto post = equalised * juce::Decibels::decibelsToGain (-12.f);
                for (auto tap : {ConsoleVuTap::preFx, ConsoleVuTap::preFader, ConsoleVuTap::postFader})
                {
                    for (int b = 0; b < 160; ++b)
                    {
                        for (int i = 0; i < block; ++i, ++sample)
                        {
                            const auto sine = std::sin (juce::MathConstants<float>::twoPi * static_cast<float> (sample % 48) / 48.f);
                            input.setSample (0, i, 0.25f * sine);
                            input.setSample (1, i, -0.125f * sine);
                        }
                        juce::UnitTestAllocationChecker allocations (*this);
                        graph.render (input, out, false, 0, true, 0, ConsoleGraph::Metering::stripsWithVu, 0, tap);
                        graph.measureMaster (out, 0);
                    }
                    const auto reading = graph.getMeter (strip->id);
                    const auto expected = tap == ConsoleVuTap::preFx ? pre : tap == ConsoleVuTap::preFader ? equalised : post;
                    if (!onMaster || tap != ConsoleVuTap::postFader)
                    {
                        expectWithinAbsoluteError (reading.vu, expected, 0.001f);
                        if (onMaster && channels == 2) expectWithinAbsoluteError (reading.vuRight, expected * 0.5f, 0.001f);
                    }
                    expectWithinAbsoluteError (out.getMagnitude (0, 0, block), post, 0.0001f);
                    expectWithinAbsoluteError (reading.peak, post, 0.0001f);
                }
            }
            beginTest ("Speaker and Master inserts receive trim and polarity before EQ and fader on "
                       + juce::String (channels) + " channels");
            for (const bool onMaster : { false, true })
            {
                auto state = makeDefaultConsoleState();
                ensureConsoleSpeakersForLayout (state, layout);
                auto* strip = state.findChannel (onMaster ? "master" : "speaker.L");
                strip->trimDb = -6;
                strip->polarityInverted = true;
                strip->equalizer.bands[2].gainDb = 12;
                strip->faderDb = -12;
                auto insert = std::make_shared<EffectGraph>();
                insert->prepareToPlay (48000, block, onMaster ? toAudioChannelSet (layout) : juce::AudioChannelSet::mono());
                auto probe = std::make_unique<ConsoleDelay> (0, 1.0f);
                auto* tap = probe.get();
                juce::String error;
                if (! insert->addProcessor (1, std::move (probe), error)) { expect (false, error); return; }
                ConsoleGraph::Inserts chains;
                if (! onMaster) chains.emplace (strip->id, insert);
                ConsoleGraph graph (state, layout, 48000, block, chains, onMaster ? insert.get() : nullptr);
                juce::AudioBuffer<float> input (channels, block), output (channels, block);
                input.clear();
                input.setSample (0, 0, 1.0f);
                expect (graph.render (input, output, false, 0, false).processed);
                expectWithinAbsoluteError (tap->firstInput, -juce::Decibels::decibelsToGain (-6.f), 0.00001f, strip->id);
                expect (output.getMagnitude (0, 1, block - 1) > 0.001f && output.getMagnitude (0, 0, block) < 0.2f, strip->id);
            }

            beginTest ("512-sample parallel PDC on " + juce::String (channels) + " channels");
            auto chain = std::make_shared<EffectGraph>();
            chain->prepareToPlay (48000, block, toAudioChannelSet (layout));
            juce::String error;
            expect (chain->addProcessor (1, std::make_unique<ConsoleDelay> (512, 2.0f), error), error);
            auto mix = parallelBus (layout);
            ConsoleGraph graph (mix, layout, 48000, block, {{"group", chain}});
            expectEquals (graph.getLatencySamples(), 512);
            juce::AudioBuffer<float> input (channels, block), out (channels, block);
            float maxError = 0, dryError = 0;
            for (int b = 0; b < 6; ++b)
            {
                input.clear();
                if (b == 0) for (int ch = 0; ch < channels; ++ch) input.setSample (ch, ch, 0.25f);
                graph.render (input, out, true, 0, false);
                for (int ch = 0; ch < channels; ++ch)
                    for (int i = 0; i < block; ++i)
                        dryError = std::max (dryError, std::abs (out.getSample (ch, i) - (b * block + i == ch ? 0.5f : 0.0f)));
                expect (graph.render (input, out, false, 0, false).processed);
                for (int ch = 0; ch < channels; ++ch)
                    for (int i = 0; i < block; ++i)
                        maxError = std::max (maxError, std::abs (out.getSample (ch, i) - (b * block + i == 512 + ch ? 0.75f : 0.0f)));
            }
            expectWithinAbsoluteError (maxError, 0.0f, 1.0e-6f);
            expectWithinAbsoluteError (dryError, 0.0f, 1.0e-6f);

            beginTest ("Speaker solo flags follow the dry mix on " + juce::String (channels) + " channels");
            const auto speakers = toAudioChannelSet (layout);
            input.clear();
            for (int ch = 0; ch < channels; ++ch) input.setSample (ch, 0, 0.25f);
            for (const bool solo : { true, false })
            {
                mix.findChannel ("speaker.L")->solo = solo;
                expect (graph.updateParameters (mix));
                expect (graph.getMeter ("speaker.R").soloSuppressed == solo);
                {
                    juce::UnitTestAllocationChecker allocations (*this);
                    graph.render (input, out, true, 0, false);
                }
                for (int ch = 0; ch < channels; ++ch)
                {
                    const auto id = consoleSpeakerId (speakers.getTypeOfChannel (ch));
                    const bool suppressed = solo && id != "speaker.L";
                    expect (graph.getMeter (id).soloSuppressed == suppressed, id);
                    expectWithinAbsoluteError (out.getSample (ch, 0), suppressed ? 0.0f : 0.5f, 1.0e-6f);
                }
                expect (! graph.getMeter ("group").soloSuppressed);
                expect (! graph.getMeter ("master").soloSuppressed);
            }
        }

        beginTest ("Solo-in-place preserves selected speaker's group and safe aux; bus solo excludes parallel direct routes");
        const auto stereo = OutputLayout::stereo;
        auto state = parallelBus (stereo);
        ConsoleChannelState aux;
        aux.id = aux.name = "aux";
        aux.role = ConsoleBusRole::aux; aux.soloSafe = true;
        state.channels.push_back (aux);
        state.findChannel ("speaker.L")->sends.push_back ({ "pre", "aux", 0.0f, ConsoleSendTap::preFader });
        state.findChannel ("speaker.L")->faderDb = -6.020600f;
        const auto render = [&] (float left, float right, const juce::StringArray& suppressed = {})
        {
            ConsoleGraph graph (state, stereo, 48000, block, {});
            juce::AudioBuffer<float> input (2, block), output (2, block);
            input.clear(); input.setSample (0, 0, 1); input.setSample (1, 0, 1);
            graph.render (input, output, false, 0, false);
            expectWithinAbsoluteError (output.getSample (0, 0), left, 0.0001f);
            expectWithinAbsoluteError (output.getSample (1, 0), right, 0.0001f);
            for (const auto& c : state.channels)
                expect (graph.getMeter (c.id).soloSuppressed == suppressed.contains (c.id), c.id);
        };
        render (2, 2);
        state.findChannel ("speaker.L")->solo = true;
        render (2, 0, { "speaker.R" });
        state.findChannel ("speaker.L")->solo = false;
        state.findChannel ("group")->solo = true;
        render (0.5f, 1, { "aux" });
        state.findChannel ("speaker.R")->sends.front().enabled = false;
        render (0.5f, 0, { "speaker.R", "aux" });
        state.findChannel ("speaker.R")->outputRoute.targetChannelId = "none";
        render (0.5f, 0, { "aux" });
        state.findChannel ("speaker.R")->outputRoute.targetChannelId = "master";
        state.findChannel ("speaker.R")->sends.front().enabled = true;
        state.findChannel ("group")->solo = false;
        state.findChannel ("aux")->solo = true;
        render (1, 0, { "speaker.R", "group" });
        state.findChannel ("speaker.L")->muted = true;
        render (0, 0, { "speaker.R", "group" });

        beginTest ("Soloing a group excludes the parallel direct path of an upstream solo-safe return");
        state = makeDefaultConsoleState();
        state.channels.push_back (aux);
        ConsoleChannelState group;
        group.id = group.name = "group";
        group.solo = true;
        state.channels.push_back (group);
        state.findChannel ("speaker.L")->outputRoute = { "aux", 0 };
        state.findChannel ("speaker.R")->outputRoute = { "none" };
        state.findChannel ("aux")->sends.push_back ({ "group-send", "group", 0.0f });
        render (1, 0);
        state.findChannel ("aux")->solo = true;
        render (2, 0);

        beginTest ("Dry retains strip trim, phase, creative EQ, fader, mute and an explicit output pair");
        state = makeDefaultConsoleState();
        auto* left = state.findChannel ("speaker.L");
        left->outputRoute = {"master", 1};
        left->trimDb = -6; left->faderDb = -6; left->polarityInverted = true;
        left->equalizer.bands[2].gainDb = 12;
        state.findChannel ("speaker.R")->muted = true;
        juce::String error;
        auto insert = std::make_shared<EffectGraph>();
        insert->prepareToPlay (48000, block, juce::AudioChannelSet::mono());
        expect (insert->addProcessor (9, std::make_unique<ConsoleDelay> (0, 0.25f), error), error);
        ConsoleGraph graph (state, stereo, 48000, block, {{"speaker.L", insert}});
        juce::AudioBuffer<float> source (2, block), wet (2, block), dry (2, block);
        source.clear(); source.setSample (0, 0, 1); source.setSample (1, 0, 1);
        graph.render (source, wet, false, 0, false); graph.render (source, dry, true, 0, false);
        expectEquals (dry.getMagnitude (0, 0, block), 0.0f);
        expect (dry.getSample (1, 0) < -0.25f && dry.getMagnitude (1, 1, block - 1) > 0.001f);
        for (int i = 0; i < block; ++i) expectWithinAbsoluteError (wet.getSample (1, i), 0.25f * dry.getSample (1, i), 0.00001f);

        beginTest ("Stereo Master centre-pan and swapped stereo pair map to logical destinations");
        state = makeDefaultConsoleState();
        state.findChannel ("speaker.L")->outputRoute = {"master", 2};
        state.findChannel ("speaker.R")->muted = true;
        render (std::sqrt (0.5f), std::sqrt (0.5f));
        state = parallelBus (stereo);
        state.findChannel ("group")->outputRoute = {"master", 1, 0, 0};
        state.findChannel ("speaker.R")->muted = true;
        render (1, 1);

        beginTest ("Concurrent strip latency changes align two live returns and resume wet after temporary dry");
        {
            juce::TemporaryFile file (".wav");
            std::unique_ptr<juce::OutputStream> stream = file.getFile().createOutputStream();
            auto writer = juce::WavAudioFormat{}.createWriterFor (stream, juce::AudioFormatWriterOptions{}
                .withSampleRate (48000).withChannelLayout (juce::AudioChannelSet::stereo()).withBitsPerSample (24));
            expect (writer != nullptr);
            if (! writer) return;
            juce::AudioBuffer<float> clicks (2, 251);
            clicks.clear();
            clicks.setSample (0, 0, 0.1f);
            for (int i = 0; i < 4000; ++i)
                if (! writer->writeFromAudioSampleBuffer (clicks, 0, 251)) { expect (false); return; }
            writer.reset();
            auto backend = std::make_unique<LibraryAudioBackend>();
            auto* device = backend.get();
            AudioEngine engine (std::move (backend));
            auto live = makeDefaultConsoleState();
            for (auto id : {"one", "two"})
            {
                ConsoleChannelState bus;
                bus.id = bus.name = id; bus.busFormat = ConsoleBusFormat::mono;
                bus.outputRoute = {"master", 1};
                live.channels.push_back (bus);
                live.findChannel ("speaker.L")->sends.push_back ({juce::String ("to-") + id, id, 0});
            }
            live.findChannel ("speaker.L")->outputRoute.targetChannelId = "none";
            expect (engine.setConsoleState (live).wasOk());
            auto a = std::make_unique<ConsoleDelay> (0, 2);
            auto b = std::make_unique<ConsoleDelay> (0, 3);
            auto* aDelay = a.get(); auto* bDelay = b.get();
            expect (engine.addChannelEffectPlugin ("one", 1, std::move (a), error), error);
            expect (engine.addChannelEffectPlugin ("two", 1, std::move (b), error), error);
            expect (engine.addChannelEffectPlugin ("master", 1, std::make_unique<ConsoleDelay> (0, 0.5f), error), error);
            expect (engine.initialise().isEmpty());
            engine.setGain (1);
            engine.setPluginReconfigurationMode (PluginReconfigurationMode::temporaryDry);
            expect (engine.loadFile (file.getFile()));
            engine.play();
            juce::AudioBuffer<float> rendered (2, 256);
            const auto settle = [&]
            {
                for (int n = 0; n < 6; ++n)
                {
                    for (int frame = 0; frame < 10; ++frame) device->render (rendered);
                    juce::Timer::callPendingTimersSynchronously();
                    juce::Thread::sleep (35);
                }
            };
            settle();
            expectWithinAbsoluteError (rendered.getMagnitude (1, 0, 256), 0.25f, 0.0001f);
            aDelay->changeDelay (512); bDelay->changeDelay (1537);
            settle();
            expectWithinAbsoluteError (rendered.getMagnitude (1, 0, 256), 0.25f, 0.0001f);
            expectEquals (rendered.getMagnitude (0, 0, 256), 0.0f);
            engine.setMasterMonoCheck (true); engine.setMasterDim (true);
            settle();
            expectWithinAbsoluteError (rendered.getMagnitude (0, 0, 256), 0.0125f, 0.0001f);
            expectWithinAbsoluteError (rendered.getMagnitude (1, 0, 256), 0.0125f, 0.0001f);
            expectWithinAbsoluteError (engine.getConsoleMeter ("master").peak, 0.25f, 0.0001f);
            engine.setMasterMonoCheck (false); engine.setMasterDim (false);
            engine.setAllEffectsBypassed (true);
            engine.setOutputCalibration (juce::AudioChannelSet::right, -6.020600f, 0, false);
            settle();
            expectWithinAbsoluteError (rendered.getMagnitude (1, 0, 256), 0.1f, 0.0001f);
            engine.setAllEffectsBypassed (false);
            live.findChannel ("two")->outputRoute.targetChannelId = "none";
            expect (engine.setConsoleState (live).wasOk());
            settle();
            expectWithinAbsoluteError (rendered.getMagnitude (1, 0, 256), 0.05f, 0.0001f);
            expect (engine.takeOutputError().isEmpty());
        }

        beginTest ("Room sine and pink noise reach the physical output with the Master muted");
        state.findChannel ("master")->muted = true;
        ConsoleGraph silent (state, stereo, 48000, block, {});
        OutputCalibrationProcessor room;
        room.setCalibration (toAudioChannelSet (stereo), defaultOutputCalibration());
        room.prepare (48000);
        for (auto kind : { CalibrationTestSignal::Kind::sine, CalibrationTestSignal::Kind::pinkNoise })
        {
            room.setTestSignal ({ kind, juce::AudioChannelSet::right });
            for (int i = 0; i < 12; ++i)
            {
                silent.render (source, wet, false, 0, false);
                expectEquals (wet.getMagnitude (0, block), 0.0f);
                expect (room.renderTestSignal (wet)); room.process (wet);
            }
            expect (wet.getMagnitude (1, 0, block) > 0.0001f);
            expectEquals (wet.getMagnitude (0, 0, block), 0.0f);
        }

        beginTest ("Live route and send pan preserve delay history and peak hold");
        {
            auto mix = parallelBus (stereo);
            auto& channel = *mix.findChannel ("speaker.L");
            channel.outputRoute = { "master", 0, -1.0f, 1 };
            auto& send = channel.sends.front();
            send.targetSlot = 2;
            send.pan = 1.0f;
            send.gainDb = -6.020600f;
            auto delayed = std::make_shared<EffectGraph>();
            delayed->prepareToPlay (48000, block, juce::AudioChannelSet::stereo());
            expect (delayed->addProcessor (1, std::make_unique<ConsoleDelay> (block, 1.0f), error), error);
            ConsoleGraph panned (mix, stereo, 48000, block, {{"group", delayed}});
            source.clear();
            source.setSample (0, 0, 0.5f);
            panned.render (source, wet, false, 0, false);
            const auto checkBlock = [&] (float input, float expectedLeft, float expectedRight)
            {
                source.setSample (0, 0, input);
                {
                    juce::UnitTestAllocationChecker allocations (*this);
                    panned.render (source, wet, false, 0, false);
                }
                expectWithinAbsoluteError (wet.getSample (0, 0), expectedLeft, 1.0e-6f);
                expectWithinAbsoluteError (wet.getSample (1, 0), expectedRight, 1.0e-6f);
                expectWithinAbsoluteError (panned.getMeter ("master").hold, 0.5f, 1.0e-6f);
            };
            checkBlock (0.25f, 0.5f, 0.25f);
            channel.outputRoute.pan = 1.0f;
            send.pan = -1.0f;
            expect (panned.updateParameters (mix));
            // The return still contains the previous block's right-panned send.
            checkBlock (0.125f, 0.0f, 0.375f);
            checkBlock (0.0f, 0.0625f, 0.125f);
        }
    }
};
static ConsoleGraphAudioTests consoleGraphAudioTests;
}
