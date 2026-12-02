#include "skin/SkinBuiltInPackages.h"
#include "skin/SkinCompiler.h"
#include "skin/SkinRenderCompiler.h"
#include "skin/SkinSchemaValidator.h"
#include "ui/JuceSkinAdapter.h"
#include "ui/OutputStageComponent.h"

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
                        OutputFaultSink& sink, juce::Colour background = juce::Colours::transparentBlack)
{
    SkinRenderer renderer;
    JuceSkinAdapter adapter ([&] (const juce::Component&, SkinRenderTarget, const juce::String&)
        { return JuceSkinAdapter::RuntimeBinding { &style, nullptr, &sink, true }; }, renderer);
    OutputStageComponent output;
    output.setBounds (0, 0, width, height);
    output.setLookAndFeel (&adapter);
    output.setMeterMode (OutputStageComponent::MeterMode::peak);
    output.setState (layout, WorkspaceMode::studio, true, "Track", "Built-in Output",
                     getChannelCount (layout), peaks);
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
        }
    }
};
class VuReferenceTests final : public juce::UnitTest
{
public:
    VuReferenceTests() : UnitTest ("VU reference", "skin") {}
    void runTest() override
    {
        beginTest ("Tape needle reference follows calibrated RMS while the source readings remain unchanged");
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
            readings.rms[0] = static_cast<float> (std::pow (10.0, leftDb / 20.0) / std::sqrt (2.0));
            readings.rms[1] = static_cast<float> (std::pow (10.0, rightDb / 20.0) / std::sqrt (2.0));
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
        const auto zero = draw (-18, -18, -18);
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
