#include "app/PlayerViewState.h"
#include "audio/SpatialMonitor.h"
#include "skin/SkinBuiltInPackages.h"
#include "skin/SkinCompiler.h"
#include "skin/SkinRenderCompiler.h"
#include "skin/SkinSchemaValidator.h"
#include "ui/JuceSkinAdapter.h"
#include "ui/OutputStageComponent.h"
#include "ui/OutputSpeakerPosition.h"
#include "ui/SpatialRoomView.h"
#include "ui/SignalPath.h"

#include <algorithm>
#include <cmath>

namespace
{
struct OutputFaultSink final : SkinRuntimeFaultSink
{
    void reportRenderFault (const SkinDiagnostic&, SkinRenderStatus) override { failed = true; }
    bool failed = false;
};

juce::Image drawOutput (const SkinRenderStyleEntry& style, OutputLayout layout,
                        std::array<float, maximumOutputChannels> peaks, int width, int height,
                        OutputFaultSink& sink, juce::Colour background = juce::Colours::transparentBlack,
                        OutputStageComponent::MeterMode mode = OutputStageComponent::MeterMode::peak,
                        OutputMeterReadings readings = {},
                        OutputStageComponent::SpeakerView view = OutputStageComponent::SpeakerView::standard,
                        juce::String device = "Built-in Output", juce::String format = {})
{
    SkinRenderer renderer;
    JuceSkinAdapter adapter ([&] (const juce::Component&, SkinRenderTarget, const juce::String&)
        { return JuceSkinAdapter::RuntimeBinding { &style, nullptr, &sink, true }; }, renderer);
    OutputStageComponent output;
    output.setBounds (0, 0, width, height);
    output.setLookAndFeel (&adapter);
    output.setMeterMode (mode);
    output.setSpeakerView (view);
    output.setState (layout, WorkspaceMode::studio, true, "Track", device,
                     getChannelCount (layout), peaks, format);
    output.setMeterReadings (readings);
    juce::Image image (juce::Image::ARGB, width, height, true);
    {
        juce::Graphics graphics (image);
        graphics.fillAll (background);
        output.paint (graphics);
    }
    output.setLookAndFeel (nullptr);
    return image;
}

class OutputStageTests final : public juce::UnitTest
{
public:
    OutputStageTests() : UnitTest ("OutputStage", "skin") {}

    void runTest() override
    {
        beginTest ("actual output component exposes additive dBFS context without changing linear peaks");
        {
            const auto document = juce::JSON::parse (R"json({
                "apiVersion":1,"target":"outputStage","layers":[
                    {"id":"channels","type":"repeat","source":"meter.channels","limit":10,
                     "template":{"id":"peak","type":"rect","frame":{
                       "x":{"$expr":"item.index * 10"},"y":0,"width":5,
                       "height":{"$expr":"item.peakDb + 61"}},"fill":"#FFFFFFFF"}},
                    {"id":"linear","type":"rect","frame":{"x":0,"y":80,"width":10,"height":10},
                     "visible":{"$expr":"meter.channels[4].peak == 0.5 and meter.channels[6].peak == 2 and meter.channels[6].peakDb > 6 and meter.channels[6].peakDb < 6.03 and meter.channels[0].peakDb == -60"},
                     "fill":"#00FF00FF"}
                ]})json");
            SkinValidationReport report;
            const auto validated = SkinSchemaValidator::validate (
                SkinSchemaDocument::render, document, "output-peak.json", report);
            SkinTokenStore tokens;
            const auto program = validated
                ? SkinRenderCompiler::compileProgram (*validated, tokens, report) : std::nullopt;
            expect (program.has_value(), report.toText());
            if (program)
            {
                SkinRenderStyleEntry style;
                style.renderer = *program;
                OutputFaultSink sink;
                const auto image = drawOutput (style, OutputLayout::sevenOneTwo,
                    { 0.0f, 0.0001f, 0.001f, 0.1f, 0.5f, 1.0f, 2.0f, 0.01f, 0.00099f, 0.25f }, 100, 100, sink);
                const std::array<int, 10> lastSolidPixel { 0, 0, 0, 40, 53, 60, 66, 20, 0, 47 };
                const std::array<int, 10> firstEmptyPixel { 1, 1, 2, 42, 55, 61, 68, 22, 1, 49 };
                for (size_t channel = 0; channel < lastSolidPixel.size(); ++channel)
                {
                    const auto x = static_cast<int> (channel) * 10 + 2;
                    expect (image.getPixelAt (x, lastSolidPixel[channel]).getAlpha() > 250,
                            "channel " + juce::String (channel));
                    expectEquals (static_cast<int> (image.getPixelAt (x, firstEmptyPixel[channel]).getAlpha()), 0);
                }
                expect (image.getPixelAt (5, 85) == juce::Colours::lime,
                        "indexed dB values must retain above-full-scale peaks and the existing linear values");
                expect (! sink.failed);
            }
        }

        beginTest ("sine-referenced RMS is additive and silence stays at the meter floor");
        {
            const auto doc = juce::JSON::parse (R"({"apiVersion":1,"target":"outputStage","layers":[
                {"id":"reference","type":"rect","frame":{"x":0,"y":0,"width":20,"height":20},
                 "fill":"#00FF00FF","visible":{"$expr":"meter.channels[0].rmsDb > -3.02 and meter.channels[0].rmsDb < -3 and meter.channels[0].rmsSineDb > -0.01 and meter.channels[0].rmsSineDb < 0.01 and meter.channels[1].rmsSineDb == -60"}}]})");
            SkinTokenStore tokens;
            SkinValidationReport report;
            const auto validated = SkinSchemaValidator::validate (SkinSchemaDocument::render, doc, "rms-reference.json", report);
            const auto program = validated ? SkinRenderCompiler::compileProgram (*validated, tokens, report) : std::nullopt;
            expect (program.has_value(), report.toText());
            if (program)
            {
                SkinRenderContext context;
                context.bounds = { 0, 0, 20, 20 };
                context.meterRms[0] = 1.0f / std::sqrt (2.0f);
                juce::Image image (juce::Image::ARGB, 20, 20, true);
                juce::Graphics graphics (image);
                SkinRenderer renderer;
                OutputFaultSink sink;
                expect (renderer.draw (graphics, *program, context, true, sink) == SkinRenderStatus::ok);
                expect (image.getPixelAt (10, 10) == juce::Colours::lime);
            }
        }

        beginTest ("Listening format follows the open output and the active renderer");
        {
            PlayerViewState state;
            state.selectedTrackSampleRate = 96000;
            state.audioSampleRate = 44100;
            state.audioDeviceName = "DAC";
            expect (OutputStageComponent::deviceFormat (state).isEmpty());
            state.availableOutputChannels = 8;
            expectEquals (OutputStageComponent::deviceFormat (state), juce::String::fromUTF8 ("44.1 kHz · Stereo"));
            state.audioSampleRate = 22050;
            expectEquals (OutputStageComponent::deviceFormat (state), juce::String::fromUTF8 ("22.05 kHz · Stereo"));
            state.deviceOutputLayout = state.outputLayout = OutputLayout::fiveOneTwo;
            state.audioSampleRate = 48000;
            expectEquals (OutputStageComponent::deviceFormat (state), juce::String::fromUTF8 ("48 kHz · 5.1.2"));

            Spatial::Monitor monitor;
            Spatial::Parameters settings;
            monitor.input = Spatial::Input::stereo;
            const auto rendering = [&] { return OutputStageComponent::rendering (state, monitor, settings); };
            state.isPlaying = true;
            expect (! rendering().binaural);
            state.deviceOutputLayout = state.outputLayout = OutputLayout::stereo;
            state.monitorMode = MonitorMode::before;
            expect (rendering().binaural);
            settings.mode = Spatial::Mode::point;
            expect (rendering().transform.isNotEmpty());
            settings.bypassed = true;
            expect (rendering().transform.isEmpty() && rendering().binaural);
            settings.monitorBypassed = true;
            settings.bypassed = false;
            expect (rendering().transform.isNotEmpty() && ! rendering().binaural);
            settings.monitorBypassed = false;
            monitor.input = Spatial::Input::objects;
            expect (! rendering().binaural);
            monitor.binaural = true;
            monitor.layout = OutputLayout::sevenOneFour;
            const auto bed = rendering();
            monitor.native = true;
            expect (bed.binaural && rendering().binaural && rendering().monitor != bed.monitor);
            state.availableOutputChannels = 2;
            state.outputLayout = OutputLayout::sevenOneTwo;
            for (const auto mode : { MonitorMode::apple, MonitorMode::binaural })
            {
                state.monitorMode = mode;
                expectEquals (OutputStageComponent::deviceFormat (state), juce::String::fromUTF8 ("48 kHz · Stereo"));
                expect (rendering().binaural && rendering().monitor != bed.monitor);
                settings.monitorBypassed = true;
                expect (! rendering().binaural);
                settings.monitorBypassed = false;
            }
            state.isPlaying = false;
            const auto console = makeDefaultConsoleState();
            SignalPath::Inputs inputs (state, console);
            inputs.monitor = monitor;
            inputs.spatial = settings;
            const auto paused = SignalPath::overview (inputs, {}, -1).listeningFormat;
            expect (paused == OutputStageComponent::deviceFormat (state));
        }

        beginTest ("Default compiles and renders compact dB meters for every actual output layout");
        {
            SkinValidationReport report;
            const auto foundationPackage = SkinBuiltInPackages::create (SkinBuiltInPackages::Package::foundation, report);
            const auto foundation = foundationPackage ? SkinCompiler::compile (*foundationPackage, {}, report) : nullptr;
            const auto package = SkinBuiltInPackages::create (SkinBuiltInPackages::Package::defaultSkin, report);
            const auto skin = package && foundation ? SkinCompiler::compile (*package, foundation, report) : nullptr;
            expect (skin != nullptr, report.toText());
            if (! skin) return;
            const auto* style = skin->resolveStyle (SkinRenderTarget::outputStage, "outputStage.studio");
            expect (style != nullptr);
            if (! style) return;
            const auto background = *skin->tokens.find<juce::Colour> ("colors.studio.surface");
            const auto changedPixels = [] (const juce::Image& image, const juce::Image& silent)
            {
                int count = 0;
                for (int y = 0; y < image.getHeight(); ++y)
                    for (int x = 0; x < image.getWidth(); ++x)
                        if (image.getPixelAt (x, y) != silent.getPixelAt (x, y)) ++count;
                return count;
            };
            for (const auto layout : { OutputLayout::stereo, OutputLayout::fiveOne,
                                       OutputLayout::fiveOneTwo, OutputLayout::sevenOneTwo,
                                       OutputLayout::sevenOneFour, OutputLayout::sevenOneSix,
                                       OutputLayout::nineOneSix })
                for (const auto size : { juce::Point<int> (329, 368), juce::Point<int> (405, 468) })
                {
                    OutputFaultSink sink;
                    std::array<float, maximumOutputChannels> peaks {};
                    const auto silent = drawOutput (*style, layout, peaks, size.x, size.y, sink, background);
                    peaks.fill (0.0005f);
                    const auto belowFloor = drawOutput (*style, layout, peaks, size.x, size.y, sink, background);
                    expectEquals (changedPixels (belowFloor, silent), 0, "levels below -60 dBFS share the silent meter floor");
                    peaks.fill (0.1f);
                    const auto loud = drawOutput (*style, layout, peaks, size.x, size.y, sink, background);
                    peaks.fill (0.01f);
                    const auto quiet = drawOutput (*style, layout, peaks, size.x, size.y, sink, background);
                    const auto loudArea = changedPixels (loud, silent), quietArea = changedPixels (quiet, silent);
                    expect (quietArea > 0, toString (layout));
                    expectWithinAbsoluteError (static_cast<double> (loudArea) / juce::jmax (1, quietArea),
                                               2.0, 0.12, "-20 vs -40 dBFS occupy 2:1 areas on a -60 dB scale");
                    int representedChannels = 0;
                    for (int channel = 0; channel < getChannelCount (layout); ++channel)
                    {
                        peaks.fill (0.0f);
                        peaks[static_cast<size_t> (channel)] = 0.1f;
                        if (changedPixels (drawOutput (*style, layout, peaks, size.x, size.y, sink, background), silent) > 0)
                            ++representedChannels;
                    }
                    expectEquals (representedChannels, getChannelCount (layout), "every channel including heights must render");
                    expect (! sink.failed, toString (layout));
                }

            beginTest ("Listening meters follow channel levels, with an independent output device and format");
            for (const auto* styleName : { "outputStage.listeningRoomMeters", "outputStage.darkListeningRoomMeters" })
            {
                const auto* room = skin->resolveStyle (SkinRenderTarget::outputStage, styleName);
                expect (room != nullptr, styleName);
                if (room == nullptr) continue;
                OutputFaultSink sink;
                OutputMeterReadings levels;
                levels.available = true;
                for (const int width : { 320, 806, 992 })
                {
                    for (const auto layout : { OutputLayout::stereo, OutputLayout::fiveOne, OutputLayout::fiveOneTwo,
                                               OutputLayout::sevenOneTwo, OutputLayout::nineOneSix })
                    {
                        levels.channels = getChannelCount (layout);
                        const auto draw = [&] (juce::String device, juce::String format)
                        {
                            return drawOutput (*room, layout, {}, width, 100, sink, background,
                                OutputStageComponent::MeterMode::rms, levels, OutputStageComponent::SpeakerView::standard,
                                device, format);
                        };
                        const auto silent = draw ("DAC", "48 kHz");
                        for (int channel = 0; channel < levels.channels; ++channel)
                        {
                            levels.rms[static_cast<size_t> (channel)] = 0.4f;
                            expect (changedPixels (silent, draw ("DAC", "48 kHz")) > 0, toString (layout));
                            levels.rms[static_cast<size_t> (channel)] = 0.0f;
                        }
                        if (width < 600) continue;
                        levels.maxTruePeak[0] = 0.75f;
                        expectEquals (changedPixels (silent, draw ("DAC", "48 kHz")), 0);
                        levels.maxTruePeak[0] = 0.0f;
                        expect (changedPixels (silent, draw ("Headphones", "48 kHz")) > 0);
                        expect (changedPixels (silent, draw ("DAC", "96 kHz")) > 0);
                    }
                }
                expect (! sink.failed, styleName);
            }

            beginTest ("Every speaker has a distinct position in both surround views");
            for (const auto& description : outputLayouts())
            {
                const auto& channels = description.channels;
                if (channels.size() <= 2) continue;
                const SpeakerMeterLayout plan (channels.getChannelTypes());
                for (int i = 0; i < channels.size(); ++i)
                {
                    const auto& a = plan.speakers[static_cast<size_t> (i)];
                    expect (juce::isPositiveAndBelow (a.bankIndex, a.bankCount), description.id);
                    for (int j = 0; j < i; ++j)
                    {
                        const auto& b = plan.speakers[static_cast<size_t> (j)];
                        expect (std::abs (a.x - b.x) > 0.18f || std::abs (a.y - b.y) > 0.23f, description.id);
                    }
                }
            }

            beginTest ("Speaker fronts aim at the listening position across all surround layouts");
            for (const auto& description : outputLayouts())
            {
                const auto channels = description.channels.getChannelTypes();
                if (channels.size() <= 2) continue;
                const SpeakerMeterLayout plan (channels);
                for (int i = 0; i < channels.size(); ++i)
                {
                    const auto& speaker = plan.speakers[static_cast<size_t> (i)];
                    const bool sub = channels[i] == juce::AudioChannelSet::LFE;
                    const auto box = SpatialRoom::outputCabinet (speaker, sub);
                    const float targetY = sub ? box.centre.y : SpatialRoom::listener.y;
                    const auto distance = std::hypot (box.centre.x, targetY - box.centre.y, box.centre.z);
                    const auto atListener = box.point (0, 0, distance);
                    const auto channel = juce::String (description.id) + " " + juce::AudioChannelSet::getChannelTypeName (channels[i]);
                    expectWithinAbsoluteError (atListener.x, 0.0f, 0.0001f, channel);
                    expectWithinAbsoluteError (atListener.y, targetY, 0.0001f, channel);
                    expectWithinAbsoluteError (atListener.z, 0.0f, 0.0001f, channel);
                    if (speaker.bankRow == 1 && ! sub)
                        expect (box.front.y < 0 && box.up.y > 0, channel);
                    else
                        expectWithinAbsoluteError (box.point (0, -box.halfSize.y, 0).y,
                                                   SpatialRoom::floorY, 0.0001f, channel);
                }
            }

            beginTest ("Rotating a prepared room keeps level changes on the original speaker");
            {
                const auto channels = toAudioChannelSet (OutputLayout::nineOneSix).getChannelTypes();
                const SpeakerMeterLayout plan (channels);
                std::array<SpatialRoom::Speaker, 16> speakers;
                std::array<SpatialRoom::Level, 16> levels;
                levels.fill ({ -60, -60 });
                for (size_t i = 0; i < speakers.size(); ++i)
                {
                    const auto channel = channels[static_cast<int> (i)];
                    speakers[i] = { SpatialRoom::outputCabinet (plan.speakers[i], channel == juce::AudioChannelSet::LFE),
                                    juce::AudioChannelSet::getAbbreviatedChannelTypeName (channel) };
                }
                SpatialRoom::Style palette;
                palette.well = juce::Colours::black;
                palette.ink = palette.bed = palette.height = palette.bass = juce::Colours::white;
                auto reversed = speakers;
                std::reverse (reversed.begin(), reversed.end());
                for (float turn : { 0.0f, juce::MathConstants<float>::pi })
                {
                    auto camera = SpatialRoom::home;
                    camera.yaw += turn;
                    const juce::Rectangle<int> area (1064, 578);
                    const SpatialRoom::View room (area, camera, palette.font, speakers);
                    const SpatialRoom::View reverseRoom (area, camera, palette.font, reversed);
                    const auto render = [&] (const SpatialRoom::View& view)
                    {
                        juce::Image image (juce::Image::ARGB, area.getWidth(), area.getHeight(), true);
                        juce::Graphics g (image);
                        view.draw (g, palette, levels, true);
                        return image;
                    };
                    const auto silent = render (room);
                    for (size_t i = 0; i < speakers.size(); ++i)
                    {
                        levels[i] = { -6, -3 };
                        const auto active = render (room);
                        const auto centre = room.project (speakers[i].cabinet.centre).roundToInt();
                        const auto box = juce::Rectangle<int> (10, 10).withCentre (centre);
                        expect (changedPixels (active.getClippedImage (box), silent.getClippedImage (box)) > 0, speakers[i].label);

                        // The same physical speaker must light up regardless of buffer order, even in an overlap.
                        std::reverse (levels.begin(), levels.end());
                        expectEquals (changedPixels (active, render (reverseRoom)), 0, speakers[i].label);
                        levels.fill ({ -60, -60 });
                    }
                }
            }

            beginTest ("The 9.1.6 map and grouped meters preserve all 16 independent signals");
            using View = OutputStageComponent::SpeakerView;
            using Mode = OutputStageComponent::MeterMode;
            const auto* surround = skin->resolveStyle (SkinRenderTarget::outputStage, "outputStage.consoleSurround");
            expect (surround != nullptr);
            if (! surround) return;
            for (const auto view : { View::spatial, View::grouped })
            {
                OutputFaultSink sink;
                OutputMeterReadings readings;
                readings.available = true;
                readings.channels = 16;
                const auto draw = [&] (Mode mode)
                {
                    return drawOutput (*surround, OutputLayout::nineOneSix, {}, 156, 60, sink, background, mode, readings, view);
                };
                const auto silent = draw (Mode::rms);
                std::vector<juce::Rectangle<int>> signals;
                for (size_t index = 0; index < 16; ++index)
                {
                    readings.rms.fill (0);
                    readings.rms[index] = 0.1f;
                    const auto level = draw (Mode::rms);
                    juce::Rectangle<int> changed;
                    for (int y = 0; y < level.getHeight(); ++y)
                        for (int x = 0; x < level.getWidth(); ++x)
                            if (level.getPixelAt (x,y) != silent.getPixelAt (x,y))
                                changed = changed.getUnion ({ x, y, 1, 1 });
                    expect (! changed.isEmpty());
                    for (const auto& other : signals) expect (! other.intersects (changed));
                    signals.push_back (changed);
                    readings.truePeak[index] = 0.8f;
                    expect (changedPixels (level, draw (Mode::rms)) > 0);
                    readings.truePeak[index] = 0;
                }
                const auto sampleOnly = draw (Mode::peak);
                readings.truePeak.back() = 1.1f;
                const auto transient = draw (Mode::rms);
                readings.rms.back() = 0.5f;
                expect (changedPixels (transient, draw (Mode::rms)) > 0,
                        "A true peak over still leaves the RMS level readable");
                expectEquals (changedPixels (sampleOnly, draw (Mode::peak)), 0,
                              "The peak view ignores RMS and true peak");
                const auto quiet = draw (Mode::loudness);
                readings.integratedLufs = -23.0;
                expect (changedPixels (quiet, draw (Mode::loudness)) > 0);
                expect (! sink.failed);
            }

            beginTest ("Vertical Master indicators distinguish calibrated VU, overload and loudness");
            const auto* levels = skin->resolveStyle (SkinRenderTarget::outputStage, "outputStage.consoleLevels");
            expect (levels != nullptr);
            if (! levels) return;
            for (const auto layout : { OutputLayout::mono, OutputLayout::stereo })
            {
                OutputFaultSink sink;
                OutputMeterReadings readings;
                readings.available = true;
                readings.channels = getChannelCount (layout);
                const auto draw = [&] (Mode mode)
                {
                    return drawOutput (*levels, layout, {}, 59, 83, sink, background, mode, readings);
                };
                const auto silent = draw (Mode::rms);
                readings.vu[0] = juce::Decibels::decibelsToGain (-18.f);
                const auto reference = draw (Mode::rms);
                expect (changedPixels (reference, silent) > 0);
                readings.truePeak[0] = 1.1f;
                expect (changedPixels (draw (Mode::rms), reference) > 0);
                auto prior = draw (Mode::loudness);
                for (auto* value : { &readings.momentaryLufs, &readings.shortTermLufs, &readings.integratedLufs })
                {
                    *value = -16.2;
                    const auto current = draw (Mode::loudness);
                    expect (changedPixels (current, prior) > 0);
                    prior = current;
                }
                expect (! sink.failed);
            }

            beginTest ("Horizontal Master skins keep each output visible below the front gauges and loudness readouts");
            for (const auto* packageSkin : { foundation.get(), skin.get() })
            {
                const auto* master = packageSkin->resolveStyle (SkinRenderTarget::outputStage, "outputStage.consoleMaster");
                expect (master != nullptr);
                if (! master) continue;
                for (const auto size : { juce::Point<int> (160, 60), juce::Point<int> (198, 60), juce::Point<int> (202, 94) })
                    for (const auto layout : { OutputLayout::mono, OutputLayout::stereo, OutputLayout::fiveOne, OutputLayout::fiveOneTwo,
                                               OutputLayout::sevenOneTwo, OutputLayout::nineOneSix })
                    {
                        OutputFaultSink sink;
                        OutputMeterReadings readings;
                        readings.channels = getChannelCount (layout);
                        readings.available = true;
                        const auto draw = [&] (Mode mode)
                        {
                            return drawOutput (*master, layout, {}, size.x, size.y, sink, background, mode, readings);
                        };
                        const auto horizontal = readings.channels <= 2;
                        const auto split = horizontal ? size.y - 15 : juce::roundToInt (0.56 * size.y);
                        const auto upper = juce::Rectangle<int> (0, 0, size.x, split);
                        const auto lower = juce::Rectangle<int> (0, split, size.x, size.y - split);
                        const auto changes = [&] (const auto& a, const auto& b, juce::Rectangle<int> region)
                        {
                            return changedPixels (a.getClippedImage (region), b.getClippedImage (region));
                        };
                        const auto silent = draw (Mode::peak);
                        for (int i = 0; i < readings.channels; ++i)
                        {
                            readings.samplePeak.fill (0.0f);
                            readings.samplePeak[static_cast<size_t> (i)] = 0.5f;
                            const auto image = draw (Mode::peak);
                            const auto left = i * size.x / readings.channels;
                            const auto right = (i + 1) * size.x / readings.channels;
                            const auto channel = lower.withLeft (left).withRight (right);
                            const auto changed = changes (image, silent, channel);
                            expect (changed > 0, toString (layout) + " output " + juce::String (i));
                            expectEquals (changes (image, silent, lower), changed, "Other outputs remain silent");
                            expect ((changes (image, silent, upper) > 0) == (i < 2), "Front gauges follow L and R");
                        }
                        const auto last = static_cast<size_t> (readings.channels - 1);
                        const auto silentRms = draw (Mode::rms);
                        readings.rms[last] = 0.03f;
                        const auto rms = draw (Mode::rms);
                        expect (changes (rms, silentRms, lower) > 0, "RMS body");
                        expectEquals (changes (rms, silentRms, upper), 0, "RMS changes leave the VU needles in place");
                        readings.truePeak[last] = 0.6f;
                        const auto tp = draw (Mode::rms);
                        expect (changes (tp, rms, lower) > 0, "True peak marker");
                        expectEquals (changes (tp, rms, upper), 0, "True peaks leave the VU needles in place");
                        if (horizontal)
                        {
                            const auto rail = lower.withLeft (size.x - size.x / readings.channels);
                            const auto start = rail.withWidth (rail.getWidth() / 2);
                            const auto end = rail.withTrimmedLeft (rail.getWidth() * 3 / 4);
                            expect (changes (rms, silentRms, start) > 0 && changes (rms, silentRms, end) == 0,
                                    "The RMS bar fills from the left");
                            expectEquals (changes (tp, rms, end), changes (tp, rms, lower),
                                          "The true peak sits ahead of the RMS bar on the same channel");
                        }
                        readings.vu[0] = juce::Decibels::decibelsToGain (-18.0f);
                        const auto vu = draw (Mode::rms);
                        expect (changes (vu, tp, upper) > 0, "The front needle follows VU");
                        expectEquals (changes (vu, tp, lower), 0, "VU leaves the RMS bar and true peak marker in place");
                        const auto loudness = draw (Mode::loudness);
                        readings.samplePeak.fill (0.0f);
                        expect (changes (draw (Mode::loudness), loudness, lower) > 0, "Peaks stay live in Loudness");
                        readings.integratedLufs = -16.0;
                        expect (changes (draw (Mode::loudness), loudness, upper) > 0, "Integrated LUFS");
                        expect (! sink.failed, toString (layout));
                    }
            }
        }
    }
};
class VuReferenceTests final : public juce::UnitTest
{
public:
    VuReferenceTests() : UnitTest ("VU reference", "skin") {}
    void runTest() override
    {
        beginTest ("Tape needle deflection follows calibrated VU independently of RMS");
        SkinValidationReport report;
        const auto fp = SkinBuiltInPackages::create (SkinBuiltInPackages::Package::foundation, report);
        const auto foundation = fp ? SkinCompiler::compile (*fp, {}, report) : nullptr;
        const auto dp = SkinBuiltInPackages::create (SkinBuiltInPackages::Package::defaultSkin, report);
        const auto skin = dp && foundation ? SkinCompiler::compile (*dp, foundation, report) : nullptr;
        expect (skin != nullptr, report.toText());
        if (! skin) return;
        const auto* style = skin->resolveStyle (SkinRenderTarget::outputStage, "outputStage.tapeVu");
        expect (style != nullptr);
        if (! style) return;
        SkinRenderer renderer;
        OutputFaultSink sink;
        JuceSkinAdapter adapter ([&] (const juce::Component&, SkinRenderTarget, const juce::String&)
            { return JuceSkinAdapter::RuntimeBinding { style, nullptr, &sink, true }; }, renderer);
        OutputStageComponent output;
        output.setBounds (0, 0, 320, 140);
        output.setLookAndFeel (&adapter);
        output.setState (OutputLayout::stereo, WorkspaceMode::listening, true, {}, {}, 2, {});
        const auto draw = [&] (int reference, double leftDb, double rightDb)
        {
            OutputMeterReadings readings;
            readings.available = true;
            readings.channels = 2;
            readings.vu[0] = static_cast<float> (juce::Decibels::decibelsToGain (leftDb));
            readings.vu[1] = static_cast<float> (juce::Decibels::decibelsToGain (rightDb));
            output.setMeterReadings (readings);
            output.setVuReferenceDb (reference);
            juce::Image image (juce::Image::ARGB, 320, 140, true);
            juce::Graphics g (image);
            output.paint (g);
            return image;
        };
        const auto difference = [] (const juce::Image& a, const juce::Image& b, int x0, int x1)
        {
            int changed = 0;
            for (int y = 0; y < 140; ++y)
                for (int x = x0; x < x1; ++x)
                    if (std::abs (static_cast<int> (a.getPixelAt (x, y).getAlpha())
                        - static_cast<int> (b.getPixelAt (x, y).getAlpha())) > 5) ++changed;
            return changed;
        };
        // The Tape face has fixed radial ticks on its 320 x 140 layout. Measure the
        // painted needle above the pivot, excluding the hub and channel labels.
        const auto angle = [] (const juce::Image& image)
        {
            double xMoment = 0.0, yMoment = 0.0;
            for (int y = 0; y < 90; ++y)
                for (int x = 0; x < 160; ++x)
                {
                    const auto alpha = image.getPixelAt (x, y).getAlpha();
                    xMoment += (x + 0.5 - 80.0) * alpha;
                    yMoment += (100.6542 - y - 0.5) * alpha;
                }
            return juce::radiansToDegrees (std::atan2 (xMoment, yMoment));
        };
        const auto zero = draw (-18, -18, -18);
        expectWithinAbsoluteError (angle (zero), 17.16, 0.4);
        expectWithinAbsoluteError (angle (draw (-18, -33, -18)), -42.05, 0.4, "The -15 VU tick follows linear needle deflection");
        expectWithinAbsoluteError (angle (draw (-18, -21, -18)), -3.87, 0.4, "The -3 VU tick follows linear needle deflection");
        expectWithinAbsoluteError (angle (draw (-18, -15, -18)), 46.88, 0.4);
        for (const auto reference : vuReferenceLevelsDb)
        {
            expect (difference (zero, draw (reference, reference, reference), 0, 320) <= 4,
                    "Each calibrated input lands on the same 0 VU tick");
            expect (difference (draw (reference, reference + 3, reference + 3),
                                draw (reference, reference + 12, reference + 12), 0, 320) <= 4,
                    "Over-range signals remain at the physical +3 end stop");
        }
        const auto lowReference = draw (-18, -12, -18);
        const auto matchingReference = draw (-12, -12, -18);
        expect (difference (lowReference, matchingReference, 0, 160) > 50,
                "Changing reference moves a fixed signal away from the end stop");
        const auto changedLeft = draw (-12, -6, -18);
        expect (difference (matchingReference, changedLeft, 0, 160) > 50);
        expectEquals (difference (matchingReference, changedLeft, 160, 320), 0,
                      "Left and right needles keep independent source readings");
        expect (! sink.failed);
        output.setLookAndFeel (nullptr);
    }
};
VuReferenceTests vuReferenceTests;

OutputStageTests outputStageTests;
}
