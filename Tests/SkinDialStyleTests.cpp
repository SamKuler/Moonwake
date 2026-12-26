#include "skin/SkinBuiltInPackages.h"
#include "skin/SkinCompiler.h"
#include "skin/SkinRenderCompiler.h"
#include "skin/SkinSession.h"
#include "ui/JuceSkinAdapter.h"
#include "ui/OutputMixerComponent.h"

namespace
{
template <typename T>
T* childNamed (juce::Component& parent, const juce::String& title)
{
    for (auto* child : parent.getChildren())
    {
        if (auto* match = dynamic_cast<T*> (child); match && child->getTitle() == title) return match;
        if (auto* nested = childNamed<T> (*child, title)) return nested;
    }
    return nullptr;
}

juce::Image paintControl (juce::Component& control)
{
    juce::Image pixels (juce::Image::ARGB, control.getWidth(), control.getHeight(), true, juce::SoftwareImageType {});
    juce::Graphics graphics (pixels);
    control.paint (graphics);
    return pixels;
}

int countPixels (const juce::Image& image, juce::Colour colour, juce::Rectangle<int> area)
{
    juce::Image::BitmapData pixels (image, juce::Image::BitmapData::readOnly);
    int count = 0;
    for (int y = area.getY(); y < area.getBottom(); ++y)
        for (int x = area.getX(); x < area.getRight(); ++x)
            if (pixels.getPixelColour (x, y) == colour) ++count;
    return count;
}

juce::MouseEvent pointer (juce::Component& control, juce::Point<float> start, juce::Point<float> position)
{
    const auto now = juce::Time::getCurrentTime();
    return { juce::Desktop::getInstance().getMainMouseSource(), position, juce::ModifierKeys::leftButtonModifier,
             0, 0, 0, 0, 0, &control, &control, now, start, now, 1, start != position };
}

constexpr std::array dialSlots { "calibration.trimDial", "calibration.delayDial", "calibration.eqFrequencyDial",
                                 "calibration.eqGainDial", "calibration.eqQDial" };

bool addProbeStyles (CompiledSkin& skin, const SkinPackage& package, SkinValidationReport& report)
{
    const auto settings = SkinSchemaValidator::validate (SkinSchemaDocument::tokens, juce::JSON::parse (R"({
        "metrics": {
            "eq.insetLeft":46, "eq.insetRight":24, "eq.insetTop":38, "eq.insetBottom":22,
            "eq.selectedRadius":14, "eq.ringGap":3, "eq.ringWidth":2, "eq.hitRadius":5,
            "eq.gridWidth":3, "eq.traceWidth":4, "eq.bypassWidth":4,
            "outputMixer.stripMinWidth":240, "outputMixer.stripWidthRatio":0.4,
            "outputMixer.stripGap":14, "outputMixer.dockMinStrips":3,
            "outputMixer.stripHeaderHeight":42, "outputMixer.closeStripWidth":96,
            "outputMixer.stripHeaderGap":10
        },
        "colors": {"eq.trace":"#FF00FF", "eq.grid":"#00FF00", "eq.bypassTrace":"#FF0000"}
    })"), "tokens.json", report);
    if (! settings) return false;
    auto tokens = SkinTokenStore::compile (*settings, &skin.tokens, report);
    if (! tokens) return false;
    skin.tokens = std::move (*tokens);

    const auto add = [&] (const juce::String& name, const juce::var& document)
    {
        const auto valid = SkinSchemaValidator::validate (SkinSchemaDocument::render, document, name, report);
        if (! valid) return false;
        const auto program = SkinRenderCompiler::compileProgram (*valid, skin.tokens, report);
        if (! program) return false;
        skin.renderers[name].renderer = *program;
        return true;
    };
    for (auto* target : { "rotarySlider", "linearSlider", "progressBar", "textButton", "label" })
    {
        auto style = juce::JSON::parse (R"({
            "apiVersion":1,
            "layers":[{"id":"face","type":"rect","frame":{"anchor":"bounds"},"fill":"#FF00FF"}],
            "variants":{
                "selected":{"face.fill":"#00FF00"}, "pressed":{"face.fill":"#FF0000"},
                "dragging":{"face.fill":"#0000FF"}, "focused":{"face.fill":"#00FFFF"},
                "disabled":{"face.fill":"#555555"}
            }
        })");
        style.getDynamicObject()->setProperty ("target", target);
        if (juce::String (target) == "rotarySlider")
        {
            if (! add ("rotarySlider.legacy", style)) return false;
            style.getDynamicObject()->setProperty ("ownsRotaryIndicator", true);
        }
        if (! add (juce::String (target) + ".probe", style)) return false;
    }

    auto geometry = juce::JSON::parse (R"json({
        "apiVersion":1, "target":"rotarySlider", "ownsRotaryIndicator":true,
        "layers":[{"id":"track","type":"rect","visible":{"$context":"rotary.inspector"},
                   "fill":{"$context":"rotary.accent"}}],
        "controlStyle":{
            "trackBounds":{
                "x":{"$expr":"round(rotary.startAngle / 30)"},
                "y":{"$expr":"round((rotary.endAngle - rotary.startAngle) / 30)"},
                "width":{"$expr":"round(bounds.width * value.normalized)"},
                "height":{"$expr":"min(40, value.maximum - value.minimum)"}
            },
            "thumbRadius":{"$expr":"2 + 12 * rotary.zero"}
        }
    })json");
    geometry["layers"][0].getDynamicObject()->setProperty ("frame", geometry["controlStyle"]["trackBounds"]);
    if (! add ("rotarySlider.geometry", geometry)) return false;
    if (! add ("surface.focusPlot", juce::JSON::parse (R"({
        "apiVersion":1, "target":"surface",
        "layers":[{"id":"focus","type":"rect","frame":{"anchor":"bounds"},
                   "visible":{"$context":"state.focused"},"fill":"#00FFFF"}]
    })"))) return false;

    auto form = juce::JSON::parse (package.readText ("components/output-calibration.json", report));
    auto row = form["rowLayout"];
    row.getDynamicObject()->setProperty ("rowHeight", 900);
    auto* slots = row["slots"].getDynamicObject();
    for (size_t index = 0; index < dialSlots.size(); ++index)
    {
        auto frame = juce::JSON::parse (R"({"x":0,"y":730,"width":52,"height":48})");
        frame.getDynamicObject()->setProperty ("x", 4 + static_cast<int> (index) * 60);
        slots->setProperty (dialSlots[index], frame);
    }
    slots->setProperty ("calibration.eqMasterBypass", juce::JSON::parse (R"({"x":4,"y":790,"width":116,"height":34})"));
    slots->setProperty ("calibration.eqType", juce::JSON::parse (R"({"x":126,"y":790,"width":110,"height":34})"));
    slots->getProperty ("calibration.status").getDynamicObject()->setProperty ("y", 850);
    if (! add ("outputCalibration.probe", form)) return false;
    auto& calibration = skin.renderers.at ("outputCalibration.probe").slotStyles;
    calibration = skin.renderers.at ("outputCalibration.default").slotStyles;
    calibration["calibration.eqResponse"] = "surface.default";
    calibration["calibration.eqMasterBypass"] = calibration["calibration.eqType"] = "textButton.probe";
    for (auto* slot : dialSlots) calibration[slot] = "rotarySlider.probe";
    auto& inspector = skin.renderers["surface.probe"];
    inspector = skin.renderers.at ("surface.consoleInspector");
    inspector.slotStyles["inspector.knob"] = "rotarySlider.probe";
    inspector.slotStyles["inspector.plot"] = "surface.focusPlot";
    auto& mixer = skin.renderers["channelMixer.probe"];
    mixer = skin.renderers.at ("channelMixer.strips");
    mixer.slotStyles["panel.heading"] = "label.probe";
    mixer.slotStyles["row.gain"] = "linearSlider.probe";
    mixer.slotStyles["row.meter"] = "progressBar.probe";
    return ! report.hasErrors();
}

class SkinDialStyleTests final : public juce::UnitTest
{
public:
    SkinDialStyleTests() : UnitTest ("Skin dial styles", "skin") {}

    void runTest() override
    {
        beginTest ("The rotary renderer owns every dial pixel, including the bipolar zero and endpoint arcs");
        SkinValidationReport report;
        const auto package = SkinBuiltInPackages::create (SkinBuiltInPackages::Package::foundation, report);
        const auto base = package ? SkinCompiler::compile (*package, {}, report) : nullptr;
        if (! base) { expect (false, report.toText()); return; }
        auto skin = std::make_shared<CompiledSkin> (*base);
        if (! addProbeStyles (*skin, *package, report)) { expect (false, report.toText()); return; }
        SkinSession session (skin, false);
        SkinRenderer renderer;
        JuceSkinAdapter adapter ([&] (const juce::Component&, SkinRenderTarget target, const juce::String& style)
        {
            return JuceSkinAdapter::RuntimeBinding { skin->resolveStyle (target, style), nullptr, &session, false, &session };
        }, renderer);
        struct Host final : juce::Component
        {
            int wheelEvents = 0;
            void mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails&) override { ++wheelEvents; }
        } host;
        host.setLookAndFeel (&adapter);
        const juce::ScopeGuard detach ([&] { host.setLookAndFeel (nullptr); });
        const auto choose = [] (juce::Component& owner, const char* style)
        {
            owner.getProperties().set (JuceSkinAdapter::styleProperty, style);
        };
        ConsoleKnob knob ("Trim", -24, 12, 0, ConsoleKnob::Scale::bipolar, "dB", 1, false);
        host.addAndMakeVisible (knob);
        knob.setSize (50, 52);
        knob.setAccent (juce::Colours::lime);
        choose (host, "surface.probe");
        knob.applySkin (host, SkinRenderTarget::surface, "inspector.knob", {}, {});
        for (const auto value : { -24., 0., 12. })
        {
            knob.setValue (value);
            const auto image = paintControl (knob.slider());
            expectEquals (countPixels (image, juce::Colours::magenta, image.getBounds()), 2500);
        }
        beginTest ("Legacy rotary faces retain the moving pointer and bipolar arc");
        choose (knob.slider(), "rotarySlider.legacy");
        for (const auto value : { -24., 12. })
        {
            knob.setValue (value);
            const auto image = paintControl (knob.slider());
            expect (image.getPixelAt (2, 2) == juce::Colours::magenta);
            expect ((image.getPixelAt (17, 32) != juce::Colours::magenta) == (value < 0));
            expect ((image.getPixelAt (32, 32) != juce::Colours::magenta) == (value > 0));
            expect (countPixels (image, juce::Colours::lime, image.getBounds()) > 20);
        }

        beginTest ("Rotary track geometry, thumb radius and painted frame share the dial range and angles");
        {
            auto& dial = knob.slider();
            choose (dial, "rotarySlider.geometry");
            const auto originalAngles = dial.getRotaryParameters();
            dial.setRotaryParameters (juce::degreesToRadians (270.f), juce::degreesToRadians (480.f), true);
            const auto checkTrack = [&] (juce::Rectangle<int> track, int thumbRadius)
            {
                expect (adapter.getSliderLayout (dial).sliderBounds == track);
                expectEquals (adapter.getSliderThumbRadius (dial), thumbRadius);
                const auto painted = paintControl (dial);
                const auto area = track.getWidth() * track.getHeight();
                expectEquals (countPixels (painted, juce::Colours::lime, track), area);
                expectEquals (countPixels (painted, juce::Colours::lime, painted.getBounds()), area);
            };
            knob.setValue (0);
            checkTrack ({ 6, 7, 25, 36 }, 8);

            beginTest ("Rotary layout and painting round a 17.5 pixel track to the same width");
            const auto originalRange = dial.getNormalisableRange();
            dial.setNormalisableRange ({ 0., 200. });
            knob.setValue (70);
            checkTrack ({ 6, 7, 18, 40 }, 2);
            dial.setNormalisableRange (originalRange);
            dial.setRotaryParameters (originalAngles);
        }

        beginTest ("The built-in rotary renderer draws both sides of the bipolar zero");
        choose (host, "surface.consoleInspector");
        knob.applySkin (host, SkinRenderTarget::surface, "inspector.knob", {}, {});
        knob.setSize (65, 67);
        for (const auto value : { -24., 0., 12. })
        {
            knob.setValue (value);
            const auto image = paintControl (knob.slider());
            const auto left = countPixels (image, juce::Colours::lime, { 0, 0, 29, 65 });
            const auto right = countPixels (image, juce::Colours::lime, { 36, 0, 29, 65 });
            expect (value < 0 ? left > 20 : left == 0);
            expect (value > 0 ? right > 20 : right == 0);
            expect (image.getPixelAt (32, 6).getGreen() > 220, "The accent starts at the top on both sides of zero");
        }

        beginTest ("Calibration preserves independently placed actions, all five dials, and numeric fields while scrolling");
        OutputCalibrationComponent form;
        host.addAndMakeVisible (form);
        choose (form, "outputCalibration.probe");
        form.setState (OutputLayout::stereo, defaultOutputCalibration(), {});
        form.setSize (388, 196);
        auto* view = dynamic_cast<juce::Viewport*> (form.getChildComponent (0));
        auto* bypass = childNamed<juce::TextButton> (form, "Bypass speaker equalizer");
        auto* band = childNamed<juce::TextButton> (form, "Bypass selected equalizer band");
        auto* type = childNamed<juce::TextButton> (form, "Equalizer band filter type");
        auto* trim = childNamed<juce::TextEditor> (form, "Speaker trim in decibels");
        if (! view || ! bypass || ! band || ! type || ! trim) { expect (false); return; }
        auto* content = view->getViewedComponent();
        expectEquals (content->getHeight(), 900);
        expectEquals (trim->getX(), 0);
        expectEquals (band->getWidth(), 76);
        expect (bypass->getBounds() == juce::Rectangle<int> (4, 790, 116, 34));
        expect (type->getBounds() == juce::Rectangle<int> (126, 790, 110, 34));
        expect (paintControl (*bypass).getPixelAt (2, 2) == juce::Colours::magenta);
        expect (paintControl (*type).getPixelAt (2, 2) == juce::Colours::magenta);
        view->setViewPosition (0, 900);
        int x = 4;
        for (const auto* name : { "Acoustic trim", "Acoustic delay", "Band frequency", "Band gain", "Band Q" })
        {
            auto* dial = childNamed<ConsoleKnob> (form, name);
            if (! dial) { expect (false, name); return; }
            expect (dial->getBounds() == juce::Rectangle<int> (x, 730, 52, 48), name);
            expect (view->getViewArea().contains (dial->getBounds()), name);
            const auto image = paintControl (dial->slider());
            expectEquals (countPixels (image, juce::Colours::magenta, image.getBounds()), 52 * 48, name);
            x += 60;
        }
        form.setHeadphoneState ({}, 48000);
        auto* acoustic = childNamed<ConsoleKnob> (form, "Acoustic trim");
        auto* gain = childNamed<ConsoleKnob> (form, "Band gain");
        expect (acoustic && ! acoustic->isVisible());
        expect (gain && gain->isVisible() && gain->getY() == 730 - 176);
        form.setState (OutputLayout::stereo, defaultOutputCalibration(), {});
        choose (form, "outputCalibration.default");
        form.resized();
        expect (acoustic && acoustic->isVisible() && acoustic->getRight() < trim->getX());
        expect (type->getRight() <= band->getX() && ! type->getBounds().isEmpty());

        beginTest ("EQ focus uses the surface treatment or one fallback border in active and bypass states");
        {
            constexpr auto calibration = SkinRenderTarget::outputCalibration;
            const auto surface = [&] (bool inspector, bool focused, bool bypassed)
            {
                juce::Image image (juce::Image::ARGB, 160, 80, true, juce::SoftwareImageType {});
                juce::Graphics graphics (image);
                SkinRenderContext context;
                context.bounds = image.getBounds().toFloat();
                context.state.focused = focused;
                context.state.selected = bypassed;
                if (inspector)
                    EqPlotStyle::drawSurface (graphics, adapter, host, SkinRenderTarget::surface, "inspector.plot", context);
                else
                    EqPlotStyle::drawSurface (graphics, adapter, form, calibration, "calibration.eqResponse", context);
                return image;
            };
            choose (host, "surface.probe");
            for (const auto bypassed : { false, true })
            {
                const auto custom = surface (true, true, bypassed);
                expectEquals (countPixels (custom, juce::Colours::cyan, custom.getBounds()), 160 * 80);
                expect (surface (true, false, bypassed).getPixelAt (80, 1).isTransparent());
                for (const auto legacy : { false, true })
                {
                    choose (form, legacy ? "outputCalibration.probe" : "outputCalibration.default");
                    const auto normal = surface (false, false, bypassed);
                    const auto focused = surface (false, true, bypassed);
                    expect (adapter.slotUsesContext (form, calibration, "calibration.eqResponse",
                                                     SkinRenderTarget::surface, "state.focused") == ! legacy);
                    expect (normal.getPixelAt (80, 1) != focused.getPixelAt (80, 1));
                    expect (normal.getPixelAt (80, 40) == focused.getPixelAt (80, 40));
                }
            }
            choose (form, "outputCalibration.default");
            choose (host, "surface.consoleInspector");
        }

        beginTest ("Both response graphs use the rendered plot for logarithmic drags and wheel targeting");
        InteractiveEqDisplay response;
        host.addAndMakeVisible (response);
        response.setSize (430, 180);
        for (const auto inspector : { false, true })
        {
            if (inspector) response.applySkin (host, SkinRenderTarget::surface, "inspector.plot");
            else response.applySkin (form, SkinRenderTarget::outputCalibration, "calibration.eqResponse");
            response.setEqualizer ({}, 48000);
            response.setSelectedBand (2);
            const auto image = paintControl (response);
            expect (image.getPixelAt (46, 50) == juce::Colours::lime);
            expect (image.getPixelAt (60, 98) == juce::Colours::magenta);
            const auto node = response.bandPosition (2);
            expectWithinAbsoluteError (node.y, 98.f, .01f);
            OutputEqualizer edited;
            int changes = 0;
            response.onEdit = [&] (const OutputEqualizer& result) { edited = result; ++changes; };
            juce::MouseWheelDetails wheel {};
            wheel.deltaY = .1f;
            const auto outside = node.translated (0.f, -24.f);
            const auto ring = node.translated (0.f, -17.f);
            response.mouseWheelMove (pointer (response, outside, outside), wheel);
            expectEquals (changes, 0);
            response.mouseWheelMove (pointer (response, ring, ring), wheel);
            expectEquals (changes, 1);
            expect (edited.bands[2].q > OutputEqBand {}.q);
            const auto first = response.bandPosition (0);
            response.mouseDown (pointer (response, first, first));
            response.mouseDrag (pointer (response, first, first.translated (120.f, -20.f)));
            expectEquals (response.getSelectedBand(), 0);
            expectWithinAbsoluteError (edited.bands[0].frequencyHz, OutputEqualizer {}.bands[0].frequencyHz * 10., .01);
            expectWithinAbsoluteError (edited.bands[0].gainDb, 6., .01);
            edited.bypassed = true;
            response.setEqualizer (edited, 48000);
            expect (countPixels (paintControl (response), juce::Colours::red, response.getLocalBounds()) > 20);
            response.onEdit = {};
        }

        beginTest ("Pass-filter traces exit the plot without following its bottom edge or covering the frequency labels");
        for (const auto filterType : { OutputEqType::highPass, OutputEqType::lowPass })
        {
            const auto highPass = filterType == OutputEqType::highPass;
            OutputEqualizer filters;
            auto& pass = highPass ? filters.bands.front() : filters.bands.back();
            pass = { highPass ? 100.0 : 8000.0, 0, 0.707, filterType, false, 36 };
            // The test skin places the plot at (46, 38) with a 360 x 120 response area.
            const juce::Rectangle<int> stopBand (highPass ? 48 : 384, 154, 20, 8);
            for (const auto bypassed : { false, true })
            {
                filters.bypassed = bypassed;
                response.setEqualizer (filters, 48000);
                const auto image = paintControl (response);
                const auto trace = bypassed ? juce::Colours::red : juce::Colours::magenta;
                expectEquals (countPixels (image, trace, stopBand), 0);
                expectEquals (countPixels (image, trace, { 46, 158, 360, 22 }), 0);
                if (!bypassed)
                    expect (countPixels (image, trace, { 46, 152, 360, 6 }) > 0);
            }
        }

        beginTest ("Collapsed EQ insets cancel active drags and suspend edits until the curve fits again");
        {
            response.applySkin (form, SkinRenderTarget::outputCalibration, "calibration.eqResponse");
            OutputEqualizer initial, edited;
            initial.bands[0].gainDb = 5;
            initial.bands[2].gainDb = 3;
            response.setEqualizer (initial, 48000);
            response.setSelectedBand (2);
            const auto node = response.bandPosition (2);
            const auto drag = pointer (response, node, node.translated (0.f, -20.f));
            response.mouseDown (pointer (response, node, node));
            int selections = 0, changes = 0;
            response.onSelect = [&] (int) { ++selections; };
            response.onEdit = [&] (const OutputEqualizer& result) { edited = result; ++changes; };
            juce::MouseWheelDetails wheel {};
            wheel.deltaY = .1f;
            // Insets leave 2 px of height, 24 px of width, or extend beyond both bounds.
            for (const auto size : { juce::Point<int> (430, 62), juce::Point<int> (94, 180), juce::Point<int> (60, 55) })
            {
                response.setSize (size.x, size.y);
                expectEquals (countPixels (paintControl (response), juce::Colours::magenta, response.getLocalBounds()), 0);
                response.mouseDrag (drag);
                const auto hidden = response.bandPosition (0);
                const auto down = pointer (response, hidden, hidden);
                response.mouseDown (down);
                response.mouseDrag (pointer (response, hidden, hidden.translated (10.f, -1.f)));
                response.mouseDoubleClick (down);
                const auto before = host.wheelEvents;
                response.mouseWheelMove (down, wheel);
                expectEquals (host.wheelEvents, before + 1);
                expect (! response.keyPressed (juce::KeyPress ('1')));
                expect (! response.keyPressed (juce::KeyPress (juce::KeyPress::upKey)));
                expectEquals (response.getSelectedBand(), 2);
                expectEquals (selections, 0);
                expectEquals (changes, 0);
            }
            response.setSize (430, 180);
            response.mouseDrag (drag);
            expectEquals (changes, 0);
            expect (countPixels (paintControl (response), juce::Colours::magenta, response.getLocalBounds()) > 20);
            response.mouseDown (pointer (response, node, node));
            response.mouseDrag (drag);
            expectEquals (selections, 1);
            expectEquals (changes, 1);
            expectWithinAbsoluteError (edited.bands[2].gainDb, 9., .01);
            expect (edited.bands[0] == initial.bands[0]);
            response.onSelect = {};
            response.onEdit = {};
        }

        beginTest ("EQ focus loss ends a captured drag until the next mouse press");
        {
            response.setEqualizer ({}, 48000);
            const auto node = response.bandPosition (2);
            const auto down = pointer (response, node, node);
            const auto drag = pointer (response, node, node.translated (0.f, -20.f));
            int changes = 0;
            response.onEdit = [&] (const OutputEqualizer&) { ++changes; };
            response.mouseDown (down);
            response.focusLost (juce::Component::focusChangedDirectly);
            response.mouseDrag (drag);
            expectEquals (changes, 0);
            expect (response.bandPosition (2) == node);
            response.mouseDown (down);
            response.mouseDrag (drag);
            expectEquals (changes, 1);
            expectWithinAbsoluteError (response.bandPosition (2).y, node.y - 20.f, .01f);
            response.onEdit = {};
        }

        beginTest ("Output fader press, drag, release and mute reach the selected renderer without extra opacity");
        OutputMixerComponent mixer;
        host.addAndMakeVisible (mixer);
        choose (mixer, "channelMixer.probe");
        mixer.setSize (800, 360);
        auto mix = defaultOutputChannelMix();
        mixer.setState (OutputLayout::stereo, mix, {});
        auto* slider = childNamed<juce::Slider> (mixer, "L gain");
        auto* edit = childNamed<juce::TextButton> (mixer, "Edit L channel strip");
        if (! slider || ! edit) { expect (false); return; }
        const auto colour = [&] { return paintControl (*slider).getPixelAt (2, 2); };
        const auto start = slider->getLocalBounds().toFloat().getCentre();
        const auto down = pointer (*slider, start, start);
        const auto move = pointer (*slider, start, start.translated (0.f, 20.f));
        slider->mouseDown (down);
        expect (colour() == juce::Colours::red);
        slider->mouseDrag (down);
        expect (colour() == juce::Colours::red);
        slider->mouseDrag (move);
        expect (colour() == juce::Colours::blue);
        slider->mouseUp (move);
        expect (colour() == juce::Colours::magenta);
        slider->mouseDown (down);
        slider->mouseDrag (move);
        slider->setEnabled (false);
        const auto disabledGain = slider->getValue();
        slider->mouseDrag (pointer (*slider, start, start.translated (0.f, -20.f)));
        expectEquals (slider->getValue(), disabledGain);
        expect (colour() == juce::Colour (0xff555555));
        slider->setEnabled (true);
        expect (colour() == juce::Colours::magenta);
        slider->mouseUp (move);
        for (auto& channel : mix) channel.muted = true;
        mixer.setState (OutputLayout::stereo, mix, {});
        expect (colour() == juce::Colours::lime);
        expect (paintControl (*slider->getParentComponent()).getPixelAt (8, 48) == juce::Colours::lime);

        beginTest ("Mixer panel dimensions and docking follow the skin, with the same speaker after resizing");
        auto& editor = mixer.channelStripEditor();
        editor.setState (OutputLayout::stereo, defaultOutputCalibration(), {});
        edit->onClick();
        expect (editor.getBounds() == juce::Rectangle<int> (480, 42, 320, 318));
        auto* close = childNamed<juce::TextButton> (mixer, "Close channel strip editor");
        expect (close && close->getBounds() == juce::Rectangle<int> (704, 0, 96, 42));
        expectEquals (mixer.getChildComponent (0)->getWidth(), 466);
        const auto heading = paintControl (mixer);
        expect (heading.getPixelAt (693, 10) == juce::Colours::magenta);
        expect (heading.getPixelAt (694, 10) != juce::Colours::magenta);
        mixer.setSize (450, 360);
        expect (editor.getBounds() == juce::Rectangle<int> (0, 42, 450, 318));
        expect (! mixer.getChildComponent (0)->isVisible());
        expectEquals (editor.getSelectedSpeaker(), juce::AudioChannelSet::left);
        expect (session.health() == SkinSessionHealth::healthy, session.runtimeReport().toText());
    }
} skinDialStyleTests;
}
