#include "ui/ConsoleInspectorComponent.h"
#include "ui/ConsoleChannelName.h"
#include "ui/ConsoleInsertParameters.h"
#include "ui/ConsoleKnob.h"
#include "i18n/TranslationManager.h"
#include "ui/InteractiveEqDisplay.h"
#include "ui/JuceSkinAdapter.h"
#include "ui/OutputCalibrationComponent.h"
#include "app/PlayerController.h"
#include "fixtures/LibraryAudioBackend.h"
#include "fixtures/PluginScan.h"
#include "skin/SkinBuiltInPackages.h"
#include "skin/SkinCompiler.h"
#include "skin/SkinSession.h"

namespace
{
template <typename T>
T* control (juce::Component& owner, const juce::String& title)
{
    for (auto* child : owner.getChildren())
    {
        if (child->getTitle() == title)
            if (auto* found = dynamic_cast<T*> (child)) return found;
        if (auto* found = control<T> (*child, title)) return found;
    }
    return nullptr;
}

juce::MouseEvent eventAt (juce::Component& target, juce::Point<float> point,
                          juce::Point<float> start, int modifiers = 0)
{
    const auto now = juce::Time::getCurrentTime();
    return { juce::Desktop::getInstance().getMainMouseSource(), point, juce::ModifierKeys (modifiers),
             0, 0, 0, 0, 0, &target, &target, now, start, now, 1, point != start };
}

class ConsoleInspectorTests final : public juce::UnitTest
{
public:
    ConsoleInspectorTests() : UnitTest ("ConsoleInspector", "ui") {}
    void runTest() override
    {
        beginTest ("Routing targets stay distinct when a bus name matches the translated master");
        {
            const auto initial = I18n::currentLanguage();
            I18n::setLanguage (I18n::Language::simplifiedChinese);
            auto state = makeDefaultConsoleState();
            ConsoleChannelState bus;
            bus.id = "bus";
            bus.name = I18n::tr ("studio.master");
            state.channels.push_back (bus);
            const auto master = consoleChannelTargetName (state, *state.findChannel ("master"));
            const auto target = consoleChannelTargetName (state, bus);
            expect (target != master && target.contains (bus.name) && target.contains (I18n::tr ("studio.virtualBus")));
            expect (master.contains (I18n::tr ("studio.masterOutput")));
            expectEquals (state.findChannel ("bus")->name, bus.name);
            I18n::setLanguage (I18n::Language::english);
            expectEquals (consoleChannelTargetName (state, bus), bus.name);
            expectEquals (consoleChannelTargetName (state, *state.findChannel ("master")), juce::String ("Master"));
            I18n::setLanguage (initial);
        }
        beginTest ("Logarithmic node drag, fine adjustment, Q wheel and double-click edit the selected band");
        InteractiveEqDisplay response;
        response.setBounds (0, 0, 410, 140);
        OutputEqualizer original, edited;
        response.setEqualizer (original, 48000);
        response.onEdit = [&] (const OutputEqualizer& v) { edited = v; };
        const auto start = response.bandPosition (2);
        const auto end = start + juce::Point<float> (52, -19);
        response.mouseDown (eventAt (response, start, start));
        response.mouseDrag (eventAt (response, end, start));
        expect (edited.bands[2].frequencyHz > original.bands[2].frequencyHz * 1.8 && edited.bands[2].gainDb > 3.0);
        const auto coarse = edited.bands[2];
        response.setEqualizer (original, 48000);
        response.mouseDown (eventAt (response, start, start));
        response.mouseDrag (eventAt (response, end, start, juce::ModifierKeys::shiftModifier));
        expect (edited.bands[2].gainDb > 0.0 && edited.bands[2].gainDb < coarse.gainDb / 2.0);
        const auto afterFine = edited;
        const auto node = response.bandPosition (2);
        juce::MouseWheelDetails wheel {};
        wheel.deltaY = 0.3f;
        const auto farFromNode = juce::Point<float> (12.0f, 12.0f);
        response.mouseWheelMove (eventAt (response, farFromNode, farFromNode), wheel);
        expectEquals (edited.bands[2].q, afterFine.bands[2].q);
        response.mouseWheelMove (eventAt (response, node, node), wheel);
        expect (edited.bands[2].q > afterFine.bands[2].q);
        response.mouseDoubleClick (eventAt (response, node, node));
        expectEquals (edited.bands[2].gainDb, 0.0);
        expect (edited.bands[0] == original.bands[0]);

        beginTest ("Cutoff handles adjust frequency and resonance without touching stored bell gain");
        auto pass = original;
        pass.bands[2].type = OutputEqType::highPass;
        pass.bands[2].gainDb = 8.0;
        response.setEqualizer (pass, 48000);
        const auto cutoff = response.bandPosition (2);
        response.mouseDown (eventAt (response, cutoff, cutoff));
        response.mouseDrag (eventAt (response, cutoff.translated (10, -5), cutoff));
        expect (edited.bands[2].frequencyHz > pass.bands[2].frequencyHz && edited.bands[2].q > pass.bands[2].q);
        expectEquals (edited.bands[2].gainDb, 8.0);
        expectWithinAbsoluteError (response.bandPosition (2).y, cutoff.y - 5.0f, 0.1f);
        response.mouseDoubleClick (eventAt (response, response.bandPosition (2), cutoff));
        expectEquals (edited.bands[2].q, pass.bands[2].q);
        expectEquals (edited.bands[2].gainDb, 8.0);

        beginTest ("OLED precision commits through the knob range and rejects an invalid value");
        ConsoleKnob knob ("Gain", -18, 18, 0, ConsoleKnob::Scale::bipolar, "dB", 2);
        auto* field = control<juce::TextEditor> (knob, "Gain value");
        expect (field != nullptr);
        if (!field) return;
        int commits = 0; knob.onChange = [&] (double) { ++commits; };
        field->setText ("-4.25 dB", false); field->onReturnKey();
        expectEquals (knob.getValue(), -4.25);
        field->setText ("200", false); field->onReturnKey();
        expectEquals (knob.getValue(), -4.25);
        expectEquals (commits, 1);
        ConsoleKnob hz ("Freq", 20, 20000, 1000, ConsoleKnob::Scale::logarithmic, "Hz", 0);
        auto* frequencyBox = control<juce::TextEditor> (hz, "Freq value");
        expect (frequencyBox != nullptr);
        if (!frequencyBox) return;
        frequencyBox->setText ("2.75 kHz", false); frequencyBox->onReturnKey();
        expectEquals (hz.getValue(), 2750.0);
        frequencyBox->setText ("750", false); frequencyBox->onReturnKey();
        expectEquals (hz.getValue(), 750.0);

        beginTest ("Localized audio text and accessibility writes reject invalid values without resetting a control");
        {
            const auto previous = I18n::currentLanguage();
            juce::ScopeGuard restore { [previous] { I18n::setLanguage (previous); } };
            I18n::setLanguage (I18n::Language::french);
            field->setText (juce::String::fromUTF8 ("−3,5 dB"), false);
            field->onReturnKey();
            expectEquals (knob.getValue(), -3.5);
            expectEquals (field->getText(), juce::String ("-3,50 dB"));
            frequencyBox->setText ("2,75 kHz", false);
            frequencyBox->onReturnKey();
            expectEquals (hz.getValue(), 2750.0);
            expectEquals (frequencyBox->getText(), juce::String ("2,75 kHz"));

            juce::Slider pan;
            pan.setRange (-1.0, 1.0, 0.01);
            ConsoleKnob::configureInput (pan, {});
            auto handler = pan.createAccessibilityHandler();
            auto* accessible = handler ? handler->getValueInterface() : nullptr;
            expect (accessible != nullptr);
            if (accessible)
            {
                accessible->setValueAsString ("0,75");
                for (const auto* invalid : { "", "0,75oops", "0,7.5", "nan", "1.5", "--12", "1e309", "1e-500" })
                {
                    accessible->setValueAsString (invalid);
                    expectWithinAbsoluteError (pan.getValue(), 0.75, 1e-6, invalid);
                }
            }
        }

        beginTest ("Inspector edits the selected channel strip independently of room calibration at compact size");
        PlayerController player (std::make_unique<LibraryAudioBackend>());
        expect (player.selectConsoleChannel ("speaker.L"));
        ConsoleInspectorComponent inspector (player);
        inspector.setSize (414, 556);
        auto* plot = control<InteractiveEqDisplay> (inspector, "Equalizer response");
        auto* roomTab = control<juce::TextButton> (inspector, "Room Cal");
        auto* preHeading = control<juce::TextButton> (inspector, "Preamp");
        auto* rackHeading = control<juce::TextButton> (inspector, "Inserts");
        auto* eqHeading = control<juce::TextButton> (inspector, "Equalizer");
        auto* gainBox = control<juce::TextEditor> (inspector, "Gain value");
        auto* expand = control<juce::TextButton> (inspector, "Hide channel inspector");
        expect (plot && !roomTab && preHeading && rackHeading && eqHeading && gainBox && expand);
        if (!plot || !preHeading || !rackHeading || !eqHeading || !gainBox || !expand) return;
        expect (plot->getHeight() >= 120);
        gainBox->setText ("3.5", false); gainBox->onReturnKey();
        expectEquals (player.getConsoleState().findChannel ("speaker.L")->equalizer.bands[2].gainDb, 3.5);
        const auto room = player.getOutputCalibration();
        const auto l = std::find_if (room.begin(), room.end(), [] (const auto& c) { return c.channel == juce::AudioChannelSet::left; });
        expect (l != room.end() && juce::exactlyEqual (l->equalizer.bands[2].gainDb, 0.0));
        eqHeading->onClick();
        expect (!plot->isVisible());
        eqHeading->onClick();
        expect (plot->isVisible());
        expectEquals (gainBox->getText().getDoubleValue(), 3.5);
        expand->onClick();
        expect (!player.getConsoleState().inspectorExpanded && !plot->isVisible());
        inspector.showEqualizer();
        expect (player.getConsoleState().inspectorExpanded && plot->isVisible());

        beginTest ("Inspector modules keep the selected band, parameter edits and bypass across resize");
        auto* peak = control<juce::TextButton> (inspector, "Band 4");
        auto* enable = control<juce::TextButton> (inspector, "Bypass equalizer");
        auto* trim = control<ConsoleKnob> (inspector, "Trim");
        auto* freq = control<ConsoleKnob> (inspector, "Freq");
        auto* gain = control<ConsoleKnob> (inspector, "Gain");
        auto* q = control<ConsoleKnob> (inspector, "Q");
        auto* add = control<juce::TextButton> (inspector, "Add insert");
        auto* dock = control<juce::TextButton> (inspector, "Open Effects");
        auto* rack = control<juce::Viewport> (inspector, "Channel inserts");
        expect (peak && enable && trim && freq && gain && q && add && dock && rack);
        if (!peak || !enable || !trim || !freq || !gain || !q || !add || !dock || !rack) return;
        const auto checkLayout = [&]
        {
            for (auto* knobControl : { trim, freq, gain, q })
            {
                if (!knobControl->isVisible()) continue;
                auto* value = control<juce::TextEditor> (*knobControl, knobControl->getTitle() + " value");
                for (auto* child : knobControl->getChildren())
                    if (auto* label = dynamic_cast<juce::Label*> (child))
                    {
                        expect (value && std::abs (label->getBounds().getCentreX() - value->getBounds().getCentreX()) <= 1);
                        expect (value && label->getBottom() <= value->getY());
                    }
            }
            for (auto* parent : { static_cast<juce::Component*> (&inspector), plot->getParentComponent() })
            {
                std::vector<juce::Rectangle<int>> occupied;
                for (auto* child : parent->getChildren())
                {
                    if (!child->isVisible()) continue;
                    const auto bounds = child->getBounds();
                    expect (!bounds.isEmpty() && parent->getLocalBounds().contains (bounds), child->getTitle());
                    for (const auto& other : occupied)
                        expect (!bounds.intersects (other), child->getTitle() + " overlaps " + other.toString());
                    occupied.push_back (bounds);
                }
            }
        };
        expect (!rack->isVisible() && add->isVisible() && dock->isVisible());
        expect (preHeading->getBottom() <= trim->getY(), "Expanded Trim belongs below the Pre header");
        expect (add->getY() >= rackHeading->getBottom() && add->getWidth() > trim->getWidth());
        expect (trim->getBottom() <= add->getY() && add->getBottom() <= plot->getY());
        peak->onClick();
        gainBox->setText ("5 dB", false);
        gainBox->onReturnKey();
        const auto leftEq = [&] { return player.getConsoleState().findChannel ("speaker.L")->equalizer; };
        expectEquals (leftEq().bands[3].gainDb, 5.0);
        expectEquals (leftEq().bands[2].gainDb, 3.5);
        auto* secondPower = control<juce::TextButton> (inspector, "Bypass band 3");
        expect (secondPower && secondPower->isVisible());
        if (!secondPower) return;
        secondPower->onClick();
        expect (leftEq().bands[2].bypassed && !leftEq().bands[3].bypassed && !leftEq().bypassed);
        expect (plot->getSelectedBand() == 3 && secondPower->getToggleState());
        enable->onClick();
        for (const auto size : { juce::Point<int> (378, 488), juce::Point<int> (474, 588) })
        {
            inspector.setSize (size.x, size.y);
            checkLayout();
            expect (plot->getWidth() >= size.x - 40 && plot->getHeight() >= 160, plot->getBounds().toString());
            expect (trim->getBottom() <= plot->getY() && enable->getBottom() <= plot->getY());
            expect (plot->getBottom() <= peak->getY() && peak->getBottom() <= freq->getY());
            expect (freq->getY() == gain->getY() && gain->getY() == q->getY());
            expect (freq->getRight() <= gain->getX() && gain->getRight() <= q->getX());
            expect (peak->getToggleState() && plot->getSelectedBand() == 3);
            expect (leftEq().bypassed && enable->getToggleState());
            expectEquals (gain->getValue(), 5.0);
        }
        enable->onClick();
        expect (leftEq().bands[2].bypassed && !leftEq().bypassed);
        secondPower->onClick();
        expect (!leftEq().bands[2].bypassed && juce::exactlyEqual (leftEq().bands[2].gainDb, 3.5));
        const auto selected = plot->bandPosition (3);
        plot->mouseDown (eventAt (*plot, selected, selected));
        plot->mouseDrag (eventAt (*plot, selected.translated (0, -12), selected, juce::ModifierKeys::altModifier));
        const auto afterDrag = leftEq();
        expect (!afterDrag.bypassed && afterDrag.bands[3].q > original.bands[3].q);
        expectEquals (afterDrag.bands[3].gainDb, 5.0);
        expectEquals (q->getValue(), afterDrag.bands[3].q);
        inspector.setSize (414, 556);
        checkLayout();
        expect (plot->getBottom() <= freq->getY() && freq->getRight() <= gain->getX());

        beginTest ("Each module folds independently of channel selection and the main inspector switch");
        const auto revision = player.getStateRevision();
        const int originalHeight = plot->getHeight();
        rackHeading->onClick();
        expect (!add->isVisible() && trim->isVisible() && plot->getHeight() > originalHeight);
        preHeading->onClick();
        expect (!trim->isVisible() && !add->isVisible() && plot->isVisible());
        expectEquals (player.getStateRevision(), revision);
        inspector.showPreamp();
        expect (trim->isVisible() && !add->isVisible());
        rackHeading->onClick();
        eqHeading->onClick();
        expand->onClick();
        inspector.setSize (414, 32);
        expect (!rack->isVisible() && !plot->isVisible() && !trim->isVisible());
        expand->onClick();
        inspector.setSize (378, 488);
        checkLayout();
        expect (player.getConsoleState().inspectorExpanded && trim->isVisible() && add->isVisible() && !plot->isVisible());
        ConsoleChannelId destination;
        inspector.onChooseInsert = [&] (const auto& id, int, juce::Component&) { destination = id; };
        expect (player.selectConsoleChannel ("speaker.R"));
        inspector.refresh();
        add->onClick();
        expectEquals (destination, juce::String ("speaker.R"));
        expect (!plot->isVisible() && trim->isVisible());
        eqHeading->onClick();
        plot->mouseDrag (eventAt (*plot, selected.translated (18, 12), selected));
        expect (player.getConsoleState().findChannel ("speaker.R")->equalizer == OutputEqualizer {});
        expect (leftEq() == afterDrag);

        beginTest ("Pass filters replace gain with a stepped slope and leave the other bands independent");
        auto filters = OutputEqualizer {};
        filters.bands[3].type = OutputEqType::lowPass;
        const auto changed = player.setChannelEqualizer ("speaker.R", filters);
        expect (changed.wasOk(), changed.getErrorMessage());
        inspector.refresh();
        peak->onClick();
        auto* slope = control<ConsoleKnob> (inspector, "Slope");
        expect (slope && slope->isVisible() && !gain->isVisible() && freq->isEnabled() && q->isEnabled());
        if (!slope) return;
        const auto selectedSlope = [&] { return player.getConsoleState().findChannel ("speaker.R")->equalizer.bands[3].slopeDbPerOctave; };
        expectEquals (selectedSlope(), 12);
        auto* slopeField = control<juce::TextEditor> (*slope, "Slope value");
        expect (slopeField != nullptr);
        if (!slopeField) return;
        slopeField->setText ("6 dB/oct", false);
        slopeField->onReturnKey();
        expectEquals (selectedSlope(), 6);
        const auto firstOrder = player.getConsoleState().findChannel ("speaker.R")->equalizer;
        expect (!plot->keyPressed (juce::KeyPress (juce::KeyPress::upKey)));
        expect (player.getConsoleState().findChannel ("speaker.R")->equalizer == firstOrder);
        expect (!q->isEnabled());
        slopeField->setText ("30", false);
        slopeField->onReturnKey();
        expectEquals (selectedSlope(), 6);
        slope->slider().setValue (5, juce::sendNotificationSync);
        {
            auto handler = slope->slider().createAccessibilityHandler();
            auto* accessibleSlope = handler ? handler->getValueInterface() : nullptr;
            expect (accessibleSlope != nullptr);
            if (accessibleSlope) accessibleSlope->setValueAsString ("30 dB/oct");
            expectEquals (selectedSlope(), 48);
        }
        expect (q->isEnabled());
        expect (plot->keyPressed (juce::KeyPress ('8')));
        expect (plot->getSelectedBand() == 7 && gain->isVisible() && !slope->isVisible());
        peak->onClick();
        expectEquals (selectedSlope(), 48);
        inspector.setSize (340, 390);
        inspector.showEqualizer();
        auto* modules = control<juce::Viewport> (inspector, "Channel strip modules");
        expect (modules && modules->getViewArea().contains (eqHeading->getBounds())
                && modules->getViewArea().contains (slope->getBounds()));
        inspector.setSize (378, 488);
        auto* bell = control<juce::TextButton> (inspector, "Band 2");
        if (bell) bell->onClick();
        expect (bell && gain->isEnabled());

        beginTest ("Restored inserts and EQ share the inspector, with an empty slot after removal");
        StateRestoreResult saved;
        auto& session = saved.state.emplace();
        session.console = player.getConsoleState();
        session.console.findChannel ("speaker.R")->inserts.addSlot ("Saved insert", "missing-test-effect");
        expect (player.applyPreparedState (std::move (saved)));
        inspector.refresh();
        expect (rack->isVisible() && plot->isVisible());
        rackHeading->onClick();
        expect (!rack->isVisible() && !add->isVisible() && plot->isVisible());
        rackHeading->onClick();
        auto* power = control<juce::TextButton> (inspector, "Bypass Saved insert");
        expect (rack->isVisible() && power && !power->getToggleState());
        if (!power) return;
        power->onClick();
        expect (player.getEffectChain().getSlot (0)->bypassed && power->getToggleState());
        inspector.setSize (474, 588);
        checkLayout();
        expect (rack->isVisible() && trim->getBottom() <= rack->getY() && rack->getBottom() <= plot->getY());
        inspector.setSize (414, 556);
        checkLayout();
        expect (rack->isVisible() && plot->isVisible() && trim->isVisible());
        expect (trim->getBottom() <= rack->getY() && rack->getBottom() <= plot->getY());
        expect (player.removePluginFromChannel ("speaker.R", 0));
        inspector.refresh();
        expect (!rack->isVisible() && add->isVisible() && plot->isVisible());

        beginTest ("A long insert chain reveals the chosen slot and shares reclaimed space with the EQ");
        StateRestoreResult longer;
        auto& restored = longer.state.emplace();
        restored.console = player.getConsoleState();
        auto& chain = restored.console.findChannel ("speaker.R")->inserts;
        int lastSlot = 0;
        for (int i = 1; i <= 10; ++i)
            lastSlot = chain.addSlot ("Insert " + juce::String (i), "missing-test-effect");
        expect (player.applyPreparedState (std::move (longer)));
        inspector.setSize (356, 456);
        inspector.refresh();
        auto* last = control<juce::TextButton> (inspector, "Open Insert 10");
        expect (last && !rack->getViewArea().contains (last->getBounds()));
        if (!last) return;
        const int sharedHeight = rack->getHeight();
        rackHeading->onClick();
        inspector.revealInsert (lastSlot);
        expect (rack->isVisible() && rack->getViewArea().contains (last->getBounds()) && plot->isVisible());
        eqHeading->onClick();
        expect (rack->getHeight() > sharedHeight && rack->getViewArea().contains (last->getBounds()));
        eqHeading->onClick();
        checkLayout();

        beginTest ("Calibration form shares the node editor while preserving its selected hardware speaker");
        OutputCalibrationComponent form;
        form.setState (OutputLayout::stereo, defaultOutputCalibration(), {});
        expect (form.selectSpeaker (juce::AudioChannelSet::right));
        auto* roomPlot = control<InteractiveEqDisplay> (form, "Speaker EQ response");
        expect (roomPlot != nullptr);
        if (!roomPlot) return;
        roomPlot->setSize (400, 140);
        OutputChannelCalibration accepted;
        form.onChange = [&] (const auto& next) { accepted = next; return juce::Result::ok(); };
        const auto p = roomPlot->bandPosition (3);
        roomPlot->mouseDown (eventAt (*roomPlot, p, p));
        roomPlot->mouseDrag (eventAt (*roomPlot, p + juce::Point<float> (-20, -8), p));
        expect (accepted.channel == juce::AudioChannelSet::right);
        expect (accepted.equalizer.bands[3].frequencyHz < 4000 && accepted.equalizer.bands[3].gainDb > 0);
    }
} consoleInspectorTests;

std::shared_ptr<const CompiledSkin> inspectorSkin (SkinValidationReport& report)
{
    const auto base = SkinBuiltInPackages::create (SkinBuiltInPackages::Package::foundation, report);
    const auto foundation = base ? SkinCompiler::compile (*base, {}, report) : nullptr;
    if (!foundation) return {};
    const auto bytes = [] (const juce::String& json) { return juce::MemoryBlock (json.toRawUTF8(), json.getNumBytesAsUTF8()); };
    const auto package = SkinPackage::fromEmbedded ("inspector-fixture", {
        { "manifest.json", bytes (R"({
          "skinApi":1, "id":"test.inspector", "name":"Inspector", "version":"1.0.0",
          "author":{"name":"Tests"}, "minAppVersion":"0.14.0", "extends":"builtin.foundation",
          "capabilities":["renderers","tokens"], "entrypoints":{"components":"components/index.json","tokens":"tokens.json"}
        })") },
        { "tokens.json", bytes (R"({"metrics":{
          "inspector.moduleGap":12, "inspector.moduleInset":14, "inspector.preampHeight":50, "inspector.contentInset":8,
          "inspector.rowHeight":42, "inspector.rowGap":9, "inspector.editorHeight":98,
          "inspector.parameterWidth":90, "inspector.bypassEditorOpacity":0.75, "inspector.bypassNameOpacity":1
        }})") },
        { "components/index.json", bytes (R"({
          "surface":{
            "frame":{"renderer":"components/frame.json","slots":{
              "inspector.surface":"surface.liner", "inspector.tabs":"surface.tile",
              "inspector.preamp":"surface.tile", "inspector.inserts":"surface.tile",
              "inspector.equalizer":"surface.tile", "inspector.insertRow":"surface.tile",
              "inspector.parameters":"surface.liner", "inspector.empty":"label.chip",
              "inspector.readout":"label.chip", "inspector.insertNumber":"label.chip",
              "inspector.title":"label.chip", "inspector.tab":"textButton.square",
              "inspector.heading":"textButton.square", "inspector.expand":"textButton.square",
              "inspector.band":"textButton.square", "inspector.insertName":"textButton.square",
              "inspector.power":"textButton.square", "inspector.zoom":"textButton.square",
              "inspector.dock":"textButton.square", "inspector.window":"textButton.square",
              "inspector.options":"textButton.square", "inspector.filter":"textButton.square",
              "inspector.add":"textButton.square", "inspector.polarity":"textButton.square"
            }},
            "partial":{"renderer":"components/frame.json","slots":{
              "inspector.power":"textButton.partial","inspector.button":"textButton.square"}},
            "loop":{"renderer":"components/frame.json","slots":{"inspector.surface":"surface.loop"}},
            "bare":{"renderer":"components/frame.json","slots":{"inspector.button":"textButton.square","inspector.label":"label.chip"}},
            "liner":"components/liner.json", "tile":"components/tile.json"
          },
          "textButton":{"partial":{"renderer":"components/partial.json","slots":{"icon.reload":"surface.tile"}},
                        "square":{"renderer":"components/button.json","slots":{
            "icon.sectionExpanded":"surface.liner","icon.sectionCollapsed":"surface.tile"
          }}}, "label":{"chip":"components/chip.json"}
        })") },
        { "components/frame.json", bytes (R"({"apiVersion":1,"target":"surface","layers":[
          {"id":"face","type":"roundedRect","frame":{"anchor":"bounds"},"radius":12,"fill":"#FF00FF80",
           "stroke":{"color":"#00FFFFFF","width":3,"placement":"inside"}},
          {"id":"accent","type":"rect","frame":{"x":160,"y":6,"width":20,"height":14},"fill":"#00FFFFFF",
           "shadow":{"color":"#000000FF","radius":3,"offsetX":8,"offsetY":0}}]})") },
        { "components/liner.json", bytes (R"({"apiVersion":1,"target":"surface","layers":[
          {"id":"mat","type":"rect","frame":{"anchor":"bounds"},"fill":"#FF0000FF"}]})") },
        { "components/tile.json", bytes (R"({"apiVersion":1,"target":"surface","layers":[
          {"id":"tile","type":"rect","frame":{"anchor":"bounds"},"fill":"#0000FFFF"}],
          "variants":{"selected":{"tile.fill":"#FFFF00FF"}}})") },
        { "components/chip.json", bytes (R"({"apiVersion":1,"target":"label","layers":[
          {"id":"chip","type":"rect","frame":{"anchor":"bounds"},"fill":"#00FF00FF"}],
          "variants":{"disabled":{"chip.fill":"#FF8800FF"}}})") },
        { "components/partial.json", bytes (R"({"apiVersion":1,"target":"textButton",
          "layers":[{"id":"back","type":"rect","frame":{"anchor":"bounds"},"fill":"#123456FF"}],
          "variants":{"focused":{"back.fill":"#FFFFFFFF"}}})") },
        { "components/button.json", bytes (R"({"apiVersion":1,"target":"textButton","layers":[
          {"id":"face","type":"rect","frame":{"anchor":"bounds"},"fill":"#332244FF"},
          {"id":"mark","type":"rect","frame":{"anchor":"bounds","inset":3},"fill":"#996633FF",
           "visible":{"$expr":"icon.name != ''"}}],
          "variants":{"selected":{"face.fill":"#CC4400FF"},"focused":{"face.fill":"#00FFFFFF"}}})") }
    }, report);
    return package ? SkinCompiler::compile (*package, foundation, report) : nullptr;
}

juce::Image renderInspectorPart (juce::Component& part)
{
    juce::Image image (juce::Image::ARGB, part.getWidth(), part.getHeight(), true);
    juce::Graphics graphics (image);
    part.paint (graphics);
    return image;
}

class ConsoleInspectorSkinTests final : public juce::UnitTest
{
public:
    ConsoleInspectorSkinTests() : UnitTest ("Console inspector skin", "skin") {}
    void runTest() override
    {
        beginTest ("Distinct inner surfaces leave the inspector renderer and tab tray intact");
        SkinValidationReport report;
        auto skin = inspectorSkin (report);
        expect (skin != nullptr, report.toText());
        if (!skin) return;
        SkinSession session (skin, false);
        SkinRenderer renderer;
        JuceSkinAdapter adapter ([&] (const juce::Component&, SkinRenderTarget target, const juce::String& style)
        {
            return JuceSkinAdapter::RuntimeBinding { skin->resolveStyle (target, style), nullptr, &session, true, &session };
        }, renderer);
        PlayerController player (std::make_unique<LibraryAudioBackend>());
        player.selectConsoleChannel ("master");
        ConsoleInspectorComponent inspector (player);
        inspector.getProperties().set (JuceSkinAdapter::styleProperty, "surface.frame");
        inspector.setLookAndFeel (&adapter);
        inspector.setSize (364, 600);
        auto* body = control<juce::Viewport> (inspector, "Channel strip modules");
        auto* channel = control<juce::TextButton> (inspector, "Channel");
        auto* heading = control<juce::TextButton> (inspector, "Preamp");
        auto* power = control<juce::TextButton> (inspector, "Bypass band 2");
        auto* zoom = control<juce::TextButton> (inspector, "Open equalizer window");
        auto* band = control<juce::TextButton> (inspector, "Band 2");
        expect (body && channel && heading && power && zoom && band);
        if (!body || !channel || !heading || !power || !zoom || !band) return;
        const auto frame = renderInspectorPart (inspector);
        expect (frame.getPixelAt (0, 0).isTransparent());
        expect (frame.getPixelAt (100, 1) == juce::Colours::cyan);
        expect (frame.getPixelAt (184, 12).getAlpha() > frame.getPixelAt (196, 12).getAlpha());
        expectWithinAbsoluteError (int (frame.getPixelAt (100, 300).getAlpha()), 128, 1);
        expect (frame.getPixelAt (channel->getX(), channel->getY()) == juce::Colours::blue);
        const auto composite = inspector.createComponentSnapshot (inspector.getLocalBounds());
        expect (composite.getPixelAt (1, 300) == juce::Colours::cyan);
        expect (composite.getPixelAt (10, 55) == juce::Colours::yellow);
        auto& modules = *body->getViewedComponent();
        const auto panels = renderInspectorPart (modules);
        auto* trim = control<ConsoleKnob> (inspector, "Trim");
        expect (trim && trim->getHeight() == 50);
        if (!trim) return;
        const int boundary = trim->getBottom();
        expect (panels.getPixelAt (5, boundary - 2) == juce::Colours::yellow);
        expect (panels.getPixelAt (5, boundary + 6) == juce::Colours::red);
        expect (panels.getPixelAt (5, boundary + 14) == juce::Colours::yellow);
        expectEquals (heading->getX(), 14);

        beginTest ("Button slots own the icon and selection states across folds and bypass");
        const juce::Colour neutral (0xff332244), selected (0xffcc4400), icon (0xff996633);
        const auto open = renderInspectorPart (*heading);
        expect (open.getPixelAt (1, 1) == juce::Colours::red);
        expect (open.getPixelAt (heading->getWidth() - 2, 1) == selected);
        heading->onClick();
        const auto closed = renderInspectorPart (*heading);
        expect (closed.getPixelAt (1, 1) == juce::Colours::blue);
        expect (closed.getPixelAt (heading->getWidth() - 2, 1) == neutral);
        expect (renderInspectorPart (modules).getPixelAt (5, 5) == juce::Colours::blue);
        heading->onClick();
        for (auto* button : { power, zoom })
        {
            const auto image = renderInspectorPart (*button);
            expect (image.getPixelAt (1, 1) == neutral);
            expect (image.getPixelAt (button->getWidth() / 2, button->getHeight() / 2) == icon);
        }
        inspector.getProperties().set (JuceSkinAdapter::styleProperty, "surface.partial");
        inspector.resized();
        auto partialPower = renderInspectorPart (*power);
        expect (partialPower.getPixelAt (1, 1).isTransparent(), "Partial icon sets retain the host power glyph");
        expect (! partialPower.getPixelAt (power->getWidth() / 2, power->getHeight() / 2).isTransparent());
        inspector.getProperties().set (JuceSkinAdapter::styleProperty, "surface.frame");
        inspector.resized();
        power->onClick();
        expect (renderInspectorPart (*power).getPixelAt (1, 1) == selected);
        expectWithinAbsoluteError (band->getAlpha(), .6f, .005f);
        band->onClick();
        expect (renderInspectorPart (*band).getPixelAt (1, 1) == selected);

        beginTest ("A self reference paints once and same-size rebinding refreshes inherited control slots");
        inspector.getProperties().set (JuceSkinAdapter::styleProperty, "surface.loop");
        inspector.resized();
        expect (renderInspectorPart (modules).getPixelAt (5, 56).isTransparent());
        expectWithinAbsoluteError (int (renderInspectorPart (inspector).getPixelAt (100, 300).getAlpha()), 128, 1);
        inspector.getProperties().set (JuceSkinAdapter::styleProperty, "surface.bare");
        inspector.resized();
        expect (renderInspectorPart (modules).getPixelAt (5, 56).isTransparent());
        expect (renderInspectorPart (*channel).getPixelAt (1, 1) == selected);
        for (auto* child : inspector.getChildren())
            if (auto* label = dynamic_cast<juce::Label*> (child))
                expect (renderInspectorPart (*label).getPixelAt (1, 1) == juce::Colours::lime);

        beginTest ("Missing processors expose the disabled parameter message through its own label slot");
        inspector.getProperties().set (JuceSkinAdapter::styleProperty, "surface.frame");
        inspector.resized();
        auto missing = makeConsoleInsertParameters (player, inspector, "master", 1);
        missing->setSize (220, 88);
        expect (renderInspectorPart (*missing).getPixelAt (100, 44) == juce::Colour (0xffff8800));

        beginTest ("Two expanded VST3 inserts share row geometry, independent bypass and parameter columns");
        juce::String error;
        const auto descriptions = scanWithHelper ("VST3", MOONWAKE_TEST_VST3_PATH, error);
        expectEquals (descriptions.size(), 1, error);
        if (descriptions.isEmpty()) return;
        juce::KnownPluginList plugins;
        plugins.addType (descriptions[0]);
        StateRestoreResult restore;
        restore.pluginCache = plugins.createXml();
        auto& state = restore.state.emplace();
        state.console = player.getConsoleState();
        auto& inserts = state.console.findChannel ("master")->inserts;
        const juce::String longName ("Long insert name with multiple words and a trailing version number 2026");
        const auto identifier = descriptions[0].createIdentifierString();
        const auto first = inserts.addSlot (longName, identifier, "VST3");
        const auto second = inserts.addSlot ("Second", identifier, "VST3");
        expect (player.applyPreparedState (std::move (restore)));
        const auto deadline = juce::Time::getMillisecondCounterHiRes() + 10000.;
        while (player.isPresetApplyRunning() && juce::Time::getMillisecondCounterHiRes() < deadline)
            juce::MessageManager::getInstance()->runDispatchLoopUntil (5);
        expect (!player.isPresetApplyRunning(), player.getLastStatusMessage());
        inspector.onCreateInsertEditor = [&] (const ConsoleChannelId& id, int slot)
        {
            return makeConsoleInsertParameters (player, inspector, id, slot);
        };
        inspector.setVisible (true);
        inspector.showInserts();
        inspector.editInsert (first);
        inspector.editInsert (second);
        auto* rack = control<juce::Viewport> (inspector, "Channel inserts");
        auto* firstName = control<juce::TextButton> (inspector, "Open " + longName);
        auto* secondName = control<juce::TextButton> (inspector, "Open Second");
        auto* firstPower = control<juce::TextButton> (inspector, "Bypass " + longName);
        expect (rack && firstName && secondName && firstPower, player.getLastStatusMessage());
        if (!rack || !firstName || !secondName || !firstPower) return;
        expect (inspector.isEditingInsert ("master", first) && inspector.isEditingInsert ("master", second));
        auto& rows = *rack->getViewedComponent();
        std::vector<juce::Component*> editors;
        for (auto* child : rows.getChildren())
            if (child->getTitle() == "Insert parameters") editors.push_back (child);
        expectEquals (int (editors.size()), 2, player.getLastStatusMessage());
        if (editors.size() != 2) return;
        std::sort (editors.begin(), editors.end(), [] (auto* a, auto* b) { return a->getY() < b->getY(); });
        for (const auto width : { 260, 364, 848 })
        {
            inspector.setSize (width, 420);
            expectEquals (secondName->getY() - firstName->getY(), 42 + 98 + 9);
            expectEquals (rows.getHeight(), 2 * (42 + 98) + 9);
            expect (firstName->getWidth() >= 48 && firstPower->getRight() <= firstName->getX());
            expect (firstName->getBottom() <= editors[0]->getY() && editors[0]->getBottom() <= secondName->getY());
            for (auto* editor : editors)
            {
                expectEquals (editor->getHeight(), 94);
                auto* mix = control<ConsoleKnob> (*editor, "Mix");
                expect (mix && mix->getWidth() == 90 && editor->getLocalBounds().contains (mix->getBounds()));
            }
        }
        expect (renderInspectorPart (*firstName).getPixelAt (1, 1) == selected);
        const auto before = renderInspectorPart (rows);
        expect (before.getPixelAt (4, 4) == juce::Colours::blue);
        expect (before.getPixelAt (editors[0]->getX() + 2, editors[0]->getY() + 2) == juce::Colours::red);
        firstPower->onClick();
        expect (renderInspectorPart (rows).getPixelAt (4, 4) == juce::Colours::yellow);
        expectWithinAbsoluteError (editors[0]->getAlpha(), .75f, .005f);
        expectWithinAbsoluteError (editors[1]->getAlpha(), 1.f, .005f);
        expectWithinAbsoluteError (firstName->getAlpha(), 1.f, .005f);
        firstName->onClick();
        expect (!inspector.isEditingInsert ("master", first) && inspector.isEditingInsert ("master", second));
        expectEquals (rows.getHeight(), 2 * 42 + 98 + 9);
        inspector.getProperties().set (JuceSkinAdapter::styleProperty, "surface.bare");
        inspector.resized();
        auto* mix = control<ConsoleKnob> (*editors[1], "Mix");
        auto* caption = mix ? control<juce::Label> (*mix, {}) : nullptr;
        expect (caption && renderInspectorPart (*caption).getPixelAt (1, 1) == juce::Colours::lime);
        expect (!session.runtimeReport().hasErrors(), session.runtimeReport().toText());
    }
} consoleInspectorSkinTests;
}
