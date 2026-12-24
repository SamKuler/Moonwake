#include "ui/ConsoleInspectorComponent.h"
#include "ui/ConsoleKnob.h"
#include "ui/InteractiveEqDisplay.h"
#include "ui/OutputCalibrationComponent.h"
#include "app/PlayerController.h"
#include "fixtures/LibraryAudioBackend.h"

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
        expect (edited.bands[2].frequencyHz > 1800.0 && edited.bands[2].gainDb > 3.0);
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
        inspector.onAddInsert = [&] (const auto& id) { destination = id; };
        expect (player.selectConsoleChannel ("speaker.R"));
        inspector.refresh();
        add->onClick();
        expectEquals (destination, juce::String ("speaker.R"));
        expect (!plot->isVisible() && trim->isVisible());
        eqHeading->onClick();
        plot->mouseDrag (eventAt (*plot, selected.translated (18, 12), selected));
        expect (player.getConsoleState().findChannel ("speaker.R")->equalizer == OutputEqualizer {});
        expect (leftEq() == afterDrag);

        beginTest ("Switching to a pass filter disables gain only for the selected band");
        auto filters = OutputEqualizer {};
        filters.bands[3].type = OutputEqType::lowPass;
        const auto changed = player.setChannelEqualizer ("speaker.R", filters);
        expect (changed.wasOk(), changed.getErrorMessage());
        inspector.refresh();
        peak->onClick();
        expect (!gain->isEnabled() && freq->isEnabled() && q->isEnabled());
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
}
