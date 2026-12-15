#include "ui/MainComponent.h"
#include "ui/NativeWindowAppearance.h"
#include "ui/ConsoleKnob.h"
#include "ui/ConsoleStripComponent.h"
#include "app/ProductPaths.h"
#include "plugins/PluginScanProcess.h"
#include "fixtures/LibraryAudioBackend.h"

namespace
{
class OfflineNowPlayingBridge final : public NowPlayingBridge
{
public:
    void setCommandHandler (CommandHandler) override {}
    void publish (const NowPlayingSnapshot&) override {}
    void clear() override {}
};
}

class ConsoleMixerTests final : public juce::UnitTest
{
  public:
    ConsoleMixerTests () : UnitTest ("ConsoleMixer", "ui")
    {
    }

    void runTest () override
    {
        beginTest ("Studio mounts the console and inspector, tracks channel selection and keeps Master pinned");
        const auto profile = ProductPaths::applicationDataRoot ();
        expect (profile.createDirectory ().wasOk ());
        juce::XmlElement desktop ("DesktopPreferences");
        desktop.setAttribute ("menuBar", 0);
        desktop.setAttribute ("weekly", 0);
        desktop.setAttribute ("lastCheck", 0);
        desktop.setAttribute ("caption", 0);
        for (int i = 0; i < 5; ++i)
        {
            desktop.setAttribute ("key" + juce::String (i), -1);
            desktop.setAttribute ("mods" + juce::String (i), 0);
        }
        expect (desktop.writeTo (profile.getChildFile ("DesktopPreferences.xml")));
        auto backend = std::make_unique<LibraryAudioBackend> ();
        auto* audio = backend.get ();
        MainComponent main (std::move (backend), std::make_unique<OfflineNowPlayingBridge>());
        main.setVisible (true);
        const auto placed = [&] (const juce::Component& part)
        {
            auto* node = &part;
            while (node != &main)
            {
                if (!node || !node->isVisible () || node->getLocalBounds ().isEmpty ())
                    return false;
                node = node->getParentComponent ();
            }
            return true;
        };
        const auto wait = [&] (auto predicate)
        {
            const auto end = juce::Time::getMillisecondCounterHiRes () + 6000;
            while (!predicate () && juce::Time::getMillisecondCounterHiRes () < end)
                juce::MessageManager::getInstance ()->runDispatchLoopUntil (4);
            return predicate ();
        };
        expect (wait ([&] { return main.restoreStatus != MainComponent::RestoreStatus::loading; }));
        main.setWorkspaceMode (WorkspaceMode::studio);
        auto& player = main.controller;
        const auto findStrip = [&] (auto& self, juce::Component& root,
                                    const juce::String& id) -> ConsoleStripComponent*
        {
            if (auto* strip = dynamic_cast<ConsoleStripComponent*> (&root); strip && strip->id == id)
                return strip;
            for (auto* child : root.getChildren ())
                if (auto* found = self (self, *child, id))
                    return found;
            return nullptr;
        };
        auto* master = findStrip (findStrip, main.consoleMixer, "master");
        auto* left = findStrip (findStrip, main.consoleMixer, "speaker.L");
        const auto details = "entry=" + juce::String (static_cast<int> (main.activeSkinLayoutEntry))
            + " workspace=" + juce::String (static_cast<int> (main.workspaceMode))
            + " preset=" + main.controller.getSkinPersistenceState().activeSkinId
            + " bank=" + main.consoleMixer.getBounds().toString()
            + " inspector=" + main.consoleInspector.getBounds().toString()
            + " left=" + juce::String (left != nullptr ? "yes" : "absent")
            + " Master=" + juce::String (master != nullptr ? "yes" : "absent")
            + " status=" + main.statusLabel.getText();
        expect (master && left && placed (main.consoleMixer) && placed (main.consoleInspector), details);
        if (!master || !left)
            return;
        beginTest ("Notifications copy full details on primary click and close one at a time");
        {
            const auto prior = main.statusFeedback;
            main.statusFeedback = {};
            const auto modals = juce::Component::getNumCurrentlyModalComponents();
            const auto previousCopy = main.copyStatusText;
            juce::StringArray copies;
            main.copyStatusText = [&] (const juce::String& text) { copies.add (text); };
            const auto clickNotice = [&] (juce::Component& target, int modifiers)
            {
                const auto point = target.getLocalBounds().toFloat().getCentre();
                const auto time = juce::Time::getCurrentTime();
                const juce::MouseEvent event (juce::Desktop::getInstance().getMainMouseSource(), point,
                    juce::ModifierKeys (modifiers), 0, 0, 0, 0, 0, &target, &target, time, point, time, 1, false);
                target.mouseDown (event);
                target.mouseUp (event);
                main.mouseUp (event);
            };
            main.showStatus ("Export complete");
            expect (placed (main.statusLabel) && placed (main.statusActions));
            clickNotice (main.statusLabel, juce::ModifierKeys::rightButtonModifier);
            expect (copies.isEmpty() && main.statusShowing);
            clickNotice (main.statusLabel, juce::ModifierKeys::leftButtonModifier);
            expect (main.statusShowing && copies.size() == 1 && copies[0] == main.statusFeedback.message());
            clickNotice (main.statusActions, juce::ModifierKeys::leftButtonModifier);
            expect (! main.statusShowing && copies.size() == 1);

            main.setStatusError (StatusFeedback::ErrorSource::autoSave, "Save failed");
            const auto first = main.statusFeedback.error()->sequence;
            const auto diagnostic = juce::String ("Playback failed\n") + juce::String::repeatedString ("Details ", 80);
            main.showStatus (diagnostic, true);
            expect (placed (main.statusActions));
            const auto actionArea = main.statusLabel.getLocalArea (&main.statusActions, main.statusActions.getLocalBounds());
            const auto textArea = main.statusLabel.getBorderSize().subtractedFrom (main.statusLabel.getLocalBounds());
            expect (! textArea.isEmpty() && ! textArea.intersects (actionArea));
            expect (main.getComponentAt (main.getLocalPoint (&main.statusLabel, textArea.getCentre())) == &main.statusLabel);
            expect (main.getComponentAt (main.getLocalPoint (&main.statusLabel, actionArea.getCentre())) == &main.statusActions);
            expect (! main.statusLabel.getMouseClickGrabsKeyboardFocus() && ! main.statusActions.getMouseClickGrabsKeyboardFocus());
            clickNotice (main.statusLabel, juce::ModifierKeys::rightButtonModifier);
            clickNotice (main.statusActions, juce::ModifierKeys::rightButtonModifier);
           #if JUCE_MAC
            const auto controlClick = juce::ModifierKeys::leftButtonModifier | juce::ModifierKeys::ctrlModifier;
            clickNotice (main.statusLabel, controlClick);
            clickNotice (main.statusActions, controlClick);
           #endif
            expectEquals (juce::Component::getNumCurrentlyModalComponents(), modals);
            expect (copies.size() == 1 && main.statusFeedback.message() == diagnostic);
            clickNotice (main.statusLabel, juce::ModifierKeys::leftButtonModifier);
            expect (copies.size() == 2 && copies[1] == diagnostic && main.statusFeedback.message() == diagnostic);
            clickNotice (main.statusActions, juce::ModifierKeys::leftButtonModifier);
            expect (main.statusFeedback.error() && main.statusFeedback.error()->sequence == first);
            expect (copies.size() == 2 && main.statusLabel.getText() == main.statusFeedback.message());
            expectEquals (juce::Component::getNumCurrentlyModalComponents(), modals);
            main.copyStatusText = previousCopy;
            main.statusFeedback = prior;
            main.updateStatus();
        }

        beginTest ("Compact channels keep access to the rack and expose changed input settings");
        main.setSize (1240, 800);
        main.finishPresentationAnimations();
        const auto childOf = [] (const juce::Component& parent, const juce::String& title) -> juce::Component*
        {
            for (auto* child : parent.getChildren())
                if (child->getTitle() == title) return child;
            return nullptr;
        };
        auto* input = childOf (*left, "Input trim and polarity");
        auto* menu = childOf (*left, "Channel rack actions");
        auto* insert = childOf (*left, "Add insert");
        auto* send = childOf (*left, "Add send");
        expect (input && menu && insert && send);
        if (!input || !menu || !insert || !send) return;
        expect (placed (*menu) && !placed (*input) && !placed (*insert) && !placed (*send));
        const auto revision = player.getStateRevision();
        main.consoleMixer.setDetailedRacks (true);
        expect (placed (*input) && placed (*insert) && placed (*send));
        expect (!insert->getBounds().intersects (send->getBounds()));
        main.consoleMixer.setDetailedRacks (false);
        expect (player.getStateRevision() == revision);
        expect (player.setChannelPre ("speaker.L", -2.0f, false).wasOk());
        main.refreshConsole();
        expect (placed (*input) && placed (*menu));
        expect (player.setChannelPre ("speaker.L", 0.0f, false).wasOk());
        main.refreshConsole();
        expect (!placed (*input));
        beginTest ("Every physical output fits beside Master, with aligned faders and a movable inspector");
        const auto boundsInMain = [&] (const juce::Component& part)
        {
            return main.getLocalArea (&part, part.getLocalBounds());
        };
        const auto faderArea = [&] (const ConsoleStripComponent& strip)
        {
            for (auto* control : strip.getChildren())
                if (auto* slider = dynamic_cast<juce::Slider*> (control);
                    slider && slider->getSliderStyle() == juce::Slider::LinearVertical)
                    return boundsInMain (*slider);
            return juce::Rectangle<int> {};
        };
        for (auto layout : { OutputLayout::stereo, OutputLayout::fiveOne, OutputLayout::fiveOneTwo, OutputLayout::sevenOneTwo })
        {
            const auto change = player.setOutputLayout (layout);
            expect (change.isEmpty(), change);
            main.updateTransportState();
            if (layout == OutputLayout::fiveOne)
                expect (!player.getConsoleState().inspectorExpanded);
            for (int width : {1040, 1127, 1240})
            {
                main.setSize (width, width == 1040 ? 700 : 800);
                main.selectConsoleStrip ("speaker.L", true);
                main.finishPresentationAnimations();
                const auto bank = boundsInMain (main.consoleMixer);
                const auto editor = boundsInMain (main.consoleInspector);
                if (layout == OutputLayout::stereo)
                {
                    expect (editor.getRight() <= bank.getX() && editor.getHeight() == bank.getHeight());
                    expect (faderArea (*left).getHeight() > bank.getHeight() / 2 - 10, "Fader travel: " + faderArea (*left).toString());
                    auto* source = main.consoleMixer.findChildWithID ("console.sourceView");
                    expect (source && placed (*source) && bank.contains (boundsInMain (*source)));
                }
                else
                    expect (editor.getY() >= bank.getBottom());
                const auto verifyStrip = [&] (const ConsoleStripComponent& strip)
                {
                    std::vector<juce::Rectangle<int>> occupied;
                    const auto centre = strip.getWidth() / 2;
                    for (auto* child : strip.getChildren())
                    {
                        if (!child->isVisible()) continue;
                        const auto rect = child->getBounds();
                        expect (!rect.isEmpty() && strip.getLocalBounds().contains (rect), strip.id + " " + child->getTitle());
                        for (const auto other : occupied)
                            expect (!rect.intersects (other), strip.id + " " + rect.toString() + " meets " + other.toString());
                        occupied.push_back (rect);
                        if (const auto* label = dynamic_cast<const juce::Label*> (child); label && !label->isEditable())
                            expectEquals (rect.getCentreX(), centre, strip.id);
                        if (child == insert || child == send)
                        {
                            const auto& button = dynamic_cast<const juce::TextButton&> (*child);
                            const auto style = main.skinAdapter.textStyleFor (button, SkinRenderTarget::textButton, {});
                            expect (style.has_value(), button.getTitle());
                            if (!style) continue;
                            const auto labelWidth = juce::GlyphArrangement::getStringWidth (style->font, button.getButtonText());
                            expect (labelWidth > 0 && labelWidth <= style->bounds.getWidth(), button.getTitle());
                        }
                    }
                };
                const auto verifyBank = [&]
                {
                    const auto visibleBank = boundsInMain (main.consoleMixer);
                    const auto masterArea = boundsInMain (*master);
                    const auto reference = faderArea (*master);
                    verifyStrip (*master);
                    int edge = visibleBank.getX();
                    for (auto speaker : toAudioChannelSet (layout).getChannelTypes())
                    {
                        auto* strip = findStrip (findStrip, main.consoleMixer, consoleSpeakerId (speaker));
                        expect (strip && placed (*strip));
                        if (!strip) continue;
                        verifyStrip (*strip);
                        const auto rail = boundsInMain (*strip);
                        const auto fader = faderArea (*strip);
                        expect (rail.getX() >= edge && rail.getRight() <= masterArea.getX());
                        expect (visibleBank.contains (rail) && rail.contains (fader) && fader.getWidth() >= 22);
                        expect (fader.getY() == reference.getY() && fader.getHeight() == reference.getHeight());
                        edge = rail.getRight();
                    }
                    expectEquals (masterArea.getRight(), visibleBank.getRight());
                };
                verifyBank();
                main.consoleMixer.setDetailedRacks (true);
                verifyBank();
                main.consoleMixer.setDetailedRacks (false);
                if (layout != OutputLayout::stereo)
                {
                    const int shortHeight = faderArea (*left).getHeight();
                    player.setConsoleInspectorExpanded (false);
                    main.refreshConsole();
                    main.finishPresentationAnimations();
                    verifyBank();
                    expect (faderArea (*left).getHeight() > shortHeight + 50);
                    expectEquals (main.consoleInspector.getHeight(), 32);
                }
            }
        }
        beginTest ("Malformed fader edits keep the last valid gain");
        juce::Label* gain = nullptr;
        for (auto* control : left->getChildren())
            if (auto* label = dynamic_cast<juce::Label*> (control); label && label->isEditable())
                gain = label;
        expect (gain != nullptr);
        if (gain)
        {
            gain->setText ("-16.5 dB", juce::sendNotificationSync);
            gain->setText ("--12", juce::sendNotificationSync);
            expectWithinAbsoluteError (player.getConsoleState().findChannel ("speaker.L")->faderDb, -16.5f, 0.001f);
            gain->setText ("0", juce::sendNotificationSync);
        }

        beginTest ("Overflowing banks reveal the newly selected channel and leave Master fixed");
        expect (player.setOutputLayout (OutputLayout::nineOneSix).isEmpty());
        main.updateTransportState();
        const auto masterPosition = boundsInMain (*master);
        auto* map = dynamic_cast<juce::Button*> (master->findChildWithID ("master.map"));
        auto* groups = dynamic_cast<juce::Button*> (master->findChildWithID ("master.groups"));
        expect (map && groups && placed (*map) && placed (*groups));
        if (! map || ! groups) return;
        expect (map->getToggleState() && ! groups->getToggleState());
        expect (! map->getBounds().intersects (groups->getBounds()));
        const auto beforeViewChange = player.getStateRevision();
        const auto attachments = audio->callbackAttachments;
        groups->triggerClick();
        expect (wait ([&] { return groups->getToggleState() && ! map->getToggleState(); }));
        expect (player.getStateRevision() == beforeViewChange);
        expectEquals (audio->callbackAttachments, attachments);
        const auto lastId = consoleSpeakerId (toAudioChannelSet (OutputLayout::nineOneSix).getChannelTypes().getLast());
        main.selectConsoleStrip (lastId, false);
        main.finishPresentationAnimations();
        auto* last = findStrip (findStrip, main.consoleMixer, lastId);
        expect (last && boundsInMain (*last).getRight() <= masterPosition.getX()
                && boundsInMain (main.consoleMixer).contains (boundsInMain (*last)));
        expect (boundsInMain (*master) == masterPosition);
        expect (groups->getToggleState());
        auto& meter = main.consoleMixer.masterMeter();
        map->triggerClick();
        expect (wait ([&] { return map->getToggleState() && ! groups->getToggleState(); }));

        beginTest ("Spatial replaces the strip bank and inspector while keeping the mixer tabs and transport accessible");
        auto& room = main.speakerRoom;
        auto* sourceButton = dynamic_cast<juce::Button*> (main.consoleMixer.findChildWithID ("console.sourceView"));
        auto* sourceControls = main.consoleMixer.findChildWithID ("console.source");
        expect (sourceButton && sourceControls);
        if (! sourceButton || ! sourceControls) return;
        auto* inputButton = dynamic_cast<juce::Button*> (main.consoleMixer.findChildWithID ("console.input"));
        auto* spatialButton = dynamic_cast<juce::Button*> (main.consoleMixer.findChildWithID ("console.spatial"));
        auto* outputButton = dynamic_cast<juce::Button*> (main.consoleMixer.findChildWithID ("console.output"));
        auto* inputs = left->getParentComponent()->findChildWithID ("console.inputs");
        expect (inputButton && spatialButton && outputButton && inputs);
        if (! inputButton || ! spatialButton || ! outputButton || ! inputs) return;
        const auto hitCentre = [&] (juce::Component& part)
        {
            auto* hit = main.getComponentAt (boundsInMain (part).getCentre());
            return hit == &part || (hit && part.isParentOf (hit));
        };
        const auto checkView = [&] (const juce::Button* selected)
        {
            main.finishPresentationAnimations();
            int previousRight = 0, previousOrder = 0;
            for (auto* tab : { sourceButton, inputButton, spatialButton, outputButton })
            {
                expect (placed (*tab) && tab->isEnabled() && hitCentre (*tab), tab->getComponentID());
                expect (tab->getToggleState() == (tab == selected), tab->getComponentID());
                expect (tab->getX() >= previousRight && tab->getExplicitFocusOrder() > previousOrder,
                        tab->getComponentID());
                previousRight = tab->getRight();
                previousOrder = tab->getExplicitFocusOrder();
            }
            const auto spatial = selected == spatialButton;
            const auto source = selected == sourceButton;
            expect (placed (room) == spatial && placed (*master) == ! spatial);
            expect (placed (main.consoleInspector) == (! spatial && ! source));
            expect (placed (*sourceControls) == source);
            if (source)
            {
                expect (! boundsInMain (*sourceControls).intersects (boundsInMain (*master)));
                std::vector<juce::Rectangle<int>> controls;
                for (auto* child : sourceControls->getChildren())
                {
                    if (! child->isVisible()) continue;
                    const auto rect = child->getBounds();
                    expect (! rect.isEmpty() && sourceControls->getLocalBounds().contains (rect), child->getTitle());
                    for (const auto other : controls)
                        expect (! rect.intersects (other), child->getTitle() + " " + rect.toString() + " meets " + other.toString());
                    controls.push_back (rect);
                }
            }
            expect (placed (*inputs) == (selected == inputButton) && placed (*left) == (selected == outputButton));
            if (spatial)
            {
                expect (room.getParentComponent() == &main.consoleMixer && ! room.isCurrentlyModal());
                const auto area = main.consoleMixer.getLocalBounds();
                expect (room.getBounds() == area);
                expect (! boundsInMain (room).intersects (boundsInMain (main.playPauseButton)));
                expect (placed (main.playPauseButton) && hitCentre (main.playPauseButton));
            }
            else
            {
                auto* hit = main.getComponentAt (boundsInMain (meter).getCentre());
                expect (hit && ! dynamic_cast<juce::Button*> (hit), "The Master meter is a readout");
            }
        };
        const auto selectView = [&] (juce::Button* tab)
        {
            expect (hitCentre (*tab));
            tab->triggerClick();
            expect (wait ([&] { return tab->getToggleState() && placed (room) == (tab == spatialButton); }));
            checkView (tab);
        };
        checkView (outputButton);
        const auto fullConsole = boundsInMain (main.consoleMixer).getUnion (boundsInMain (main.consoleInspector));
        const auto beforeOrbit = player.getStateRevision();
        selectView (spatialButton);
        expect (boundsInMain (main.consoleMixer) == fullConsole);
        auto* speakers = dynamic_cast<juce::Button*> (room.findChildWithID ("master.speakers"));
        auto* objects = dynamic_cast<juce::Button*> (room.findChildWithID ("master.objects"));
        auto* combined = dynamic_cast<juce::Button*> (room.findChildWithID ("master.combined"));
        expect (speakers && objects && combined);
        if (! speakers || ! objects || ! combined) return;
        expect (speakers->getToggleState() && ! room.showsObjects());
        expect (room.keyPressed (juce::KeyPress ('4')) && room.editing());
        auto* sidebar = dynamic_cast<juce::Viewport*> (room.findChildWithID ("spatial.viewport"));
        expect (sidebar && placed (*sidebar) && sidebar->getViewedComponent());
        if (! sidebar || ! sidebar->getViewedComponent()) return;
        auto* controls = sidebar->getViewedComponent()->findChildWithID ("spatial.controls");
        if (! controls) { expect (false); return; }
        for (const auto* id : { "spatial.headphones", "spatial.virtualStereo", "spatial.speakerAngle",
                                "spatial.recenter", "spatial.layout.nineOneSix" })
        {
            const auto* control = controls->findChildWithID (id);
            expect (control && ! control->isVisible(), id);
        }
        expect (room.keyPressed (juce::KeyPress ('2')) && objects->getToggleState() && room.editing());
        auto* editSpeakers = dynamic_cast<juce::Button*> (room.findChildWithID ("spatial.editSpeakers"));
        auto* setup = sidebar->getViewedComponent()->findChildWithID ("spatial.setup");
        if (! editSpeakers || ! setup) { expect (false); return; }
        const auto checkToolbar = [&]
        {
            for (int width : { 1040, 1240 })
            {
                main.setSize (width, width == 1040 ? 700 : 800);
                checkView (spatialButton);
                int previousRight = outputButton->getRight(), previousFocus = 0;
                for (auto* button : room.getChildren())
                {
                    if (! button->isVisible() || ! dynamic_cast<juce::Button*> (button)) continue;
                    expect (placed (*button) && room.getLocalBounds().contains (button->getBounds())
                            && hitCentre (*button), button->getComponentID());
                    expect (button->getX() >= previousRight && button->getExplicitFocusOrder() > previousFocus,
                            button->getComponentID());
                    previousRight = button->getRight();
                    previousFocus = button->getExplicitFocusOrder();
                }
                expect (objects->getBounds().getCentreY() == combined->getBounds().getCentreY()
                        && objects->getBounds().getCentreY() == speakers->getBounds().getCentreY());
            }
        };
        checkToolbar();
        editSpeakers->triggerClick();
        expect (wait ([&] { return placed (*setup) && combined->getToggleState(); }));
        checkToolbar();
        expect (! controls->isVisible());
        expect (room.keyPressed (juce::KeyPress (juce::KeyPress::escapeKey)));
        expect (wait ([&] { return placed (*controls) && objects->getToggleState() && ! setup->isVisible(); }));
        expect (room.keyPressed (juce::KeyPress ('4')) && ! room.editing() && room.showsObjects());
        expect (room.keyPressed (juce::KeyPress ('1')) && speakers->getToggleState() && ! room.editing());
        checkToolbar();
        beginTest ("Spatial view changes preserve the camera and Escape restores the output bank");
        const auto image = [&]
        {
            return room.createComponentSnapshot (room.getLocalBounds().reduced (180, 180));
        };
        const auto home = image();
        const auto matches = [&] (const juce::Image& reference)
        {
            const auto current = image();
            for (int y = 0; y < reference.getHeight(); ++y)
                for (int x = 0; x < reference.getWidth(); ++x)
                    if (current.getPixelAt (x, y) != reference.getPixelAt (x, y)) return false;
            return true;
        };
        const auto mouse = [&] (float dx, float dy)
        {
            const auto origin = room.getLocalBounds().getCentre().toFloat();
            const auto now = juce::Time::getCurrentTime();
            return juce::MouseEvent (juce::Desktop::getInstance().getMainMouseSource(),
                origin.translated (dx, dy), juce::ModifierKeys::leftButtonModifier, 0, 0, 0, 0, 0,
                &room, &room, now, origin, now, 1, ! juce::exactlyEqual (dx, 0.0f) || ! juce::exactlyEqual (dy, 0.0f));
        };
        room.mouseDown (mouse (0, 0));
        room.mouseDrag (mouse (130, -45));
        room.mouseUp (mouse (130, -45));
        expect (! matches (home));
        const auto turned = image();
        objects->triggerClick();
        expect (wait ([&] { return objects->getToggleState() && ! speakers->getToggleState(); }));
        expect (room.showsObjects() && ! matches (turned));
        expect (room.keyPressed (juce::KeyPress ('3')) && combined->getToggleState() && ! objects->getToggleState());
        expect (room.keyPressed (juce::KeyPress ('1')) && ! room.showsObjects() && ! combined->getToggleState());
        expect (matches (turned), "Changing spatial modes must preserve the camera");
        room.mouseDoubleClick (mouse (0, 0));
        expect (matches (home));
        juce::MouseWheelDetails wheel {};
        wheel.deltaY = 0.35f;
        room.mouseWheelMove (mouse (0, 0), wheel);
        expect (! matches (home));
        expect (room.keyPressed (juce::KeyPress (juce::KeyPress::homeKey)) && matches (home));
        expect (room.keyPressed (juce::KeyPress ('2')) && objects->getToggleState());
        expect (room.keyPressed (juce::KeyPress (juce::KeyPress::escapeKey)));
        checkView (outputButton);
        expect (boundsInMain (*master) == masterPosition);
        expect (player.getStateRevision() == beforeOrbit);
        expectEquals (audio->callbackAttachments, attachments);
        selectView (spatialButton);
        expect (objects->getToggleState() && room.showsObjects());
        selectView (inputButton);
        expect (player.setOutputLayout (OutputLayout::stereo).isEmpty());
        main.updateTransportState();
        beginTest ("The stereo Spatial tab opens the panner and routes edits without reattaching the device");
        checkView (inputButton);
        expect (! map->isVisible() && ! groups->isVisible());
        const auto stereoConsole = boundsInMain (main.consoleMixer).getUnion (boundsInMain (main.consoleInspector));
        selectView (spatialButton);
        expect (boundsInMain (main.consoleMixer) == stereoConsole && room.editing());
        expect (! room.showsObjects() && ! objects->isVisible() && ! combined->isVisible());
        expect (! room.keyPressed (juce::KeyPress ('2')));
        const auto original = player.getSpatialSettings();
        const auto attached = audio->callbackAttachments;
        const auto click = [&] (juce::Component& owner, const char* id)
        {
            auto* button = dynamic_cast<juce::Button*> (owner.findChildWithID (id));
            if (button) SkinScrollViewport::revealInViewports (*button);
            expect (button && placed (*button) && button->isEnabled() && hitCentre (*button), id);
            if (button && button->isEnabled()) button->triggerClick();
        };
        const auto checkControls = [&]
        {
            for (int width : { 1040, 1240 })
            {
                main.setSize (width, width == 1040 ? 700 : 800);
                checkView (spatialButton);
                room.createComponentSnapshot (room.getLocalBounds());
                for (const auto* child : controls->getChildren())
                {
                    if (! child->isVisible()) continue;
                    expect (placed (*child) && controls->getLocalBounds().contains (child->getBounds()), child->getComponentID());
                    for (const auto* other : controls->getChildren())
                        if (child != other && other->isVisible()) expect (! child->getBounds().intersects (other->getBounds()), child->getComponentID());
                }
            }
        };
        const auto outputChoices = [&] (bool visible)
        {
            for (const auto* id : { "spatial.speakers", "spatial.headphones" })
            {
                auto* choice = controls->findChildWithID (id);
                expect (choice && placed (*choice) == visible, id);
            }
        };
        checkControls();
        outputChoices (false);
        click (*controls, "spatial.virtualStereo");
        expect (wait ([&] { return player.getSpatialSettings().mode == Spatial::Mode::virtualStereo; }));
        expect (player.getSpatialSettings().headphones);
        outputChoices (false);
        auto* angle = dynamic_cast<ConsoleKnob*> (controls->findChildWithID ("spatial.speakerAngle"));
        expect (angle && placed (*angle));
        if (! angle) return;
        checkControls();
        click (room, "spatial.editSpeakers");
        expect (wait ([&] { return placed (*setup); }));
        auto* leftAngle = dynamic_cast<ConsoleKnob*> (setup->findChildWithID ("spatial.setup.azimuth"));
        if (! leftAngle) { expect (false); return; }
        leftAngle->onChange (-37.5);
        auto editedPair = player.getSpatialSettings();
        expect (editedPair.map (OutputLayout::stereo, true).slots[0].moved);
        editedPair.map (OutputLayout::stereo, true).assign (0, 1);
        player.setSpatialSettings (editedPair);
        click (room, "spatial.editSpeakers");
        expect (wait ([&] { return placed (*angle); }));
        angle->onChange (45.);
        expectEquals (player.getSpatialSettings().speakerAngle, 45.f);
        const auto slots = player.getSpatialSettings().map (OutputLayout::stereo, true).slots;
        expect (! slots[0].moved && ! slots[1].moved && slots[0].input (0) == 1 && slots[1].input (1) == 0);
        click (*controls, "spatial.direct");
        expect (wait ([&] { return player.getSpatialSettings().mode == Spatial::Mode::direct; }));
        expect (! angle->isVisible() && ! player.getSpatialSettings().headphones);
        click (*controls, "spatial.source");
        expect (wait ([&] { return player.getSpatialSettings().mode == Spatial::Mode::point; }));
        outputChoices (true);
        checkControls();
        click (*controls, "spatial.pair");
        expect (wait ([&] { return player.getSpatialSettings().mode == Spatial::Mode::pair; }));
        click (*controls, "spatial.headphones");
        expect (wait ([&] { return player.getSpatialSettings().headphones != original.headphones; }));
        checkControls();
        expect (! editSpeakers->isVisible());
        click (*controls, "spatial.speakers");
        expect (wait ([&] { return ! player.getSpatialSettings().headphones && placed (*editSpeakers); }));
        expect (player.getSpatialSettings().mode == Spatial::Mode::pair);
        click (*controls, "spatial.headphones");
        expect (wait ([&] { return player.getSpatialSettings().headphones; }));
        expect (player.getSpatialSettings().mode == Spatial::Mode::pair);
        expectEquals (player.getSpatialSettings().speakerAngle, 45.f);
        click (*controls, "spatial.draw");
        expect (wait ([&] { return player.getSpatialSettings().motion == Spatial::Motion::custom; }));
        room.mouseDown (mouse (-240, -40));
        room.mouseDrag (mouse (-135, -75));
        room.mouseDrag (mouse (0, 50));
        room.mouseUp (mouse (0, 50));
        expect (player.getSpatialSettings().pathSize >= 3);
        click (*controls, "spatial.clear");
        expect (wait ([&] { return player.getSpatialSettings().pathSize == 0; }));
        expectEquals (audio->callbackAttachments, attached);
        player.setSpatialSettings (original);
        selectView (outputButton);
        expect (player.getConsoleState().inspectorExpanded);
        beginTest ("Virtual buses share a bottom inspector and leave the speaker faders in place");
        const auto group = player.createVirtualChannel (ConsoleBusRole::group, ConsoleBusFormat::stereo, "Mix Bus");
        const auto aux = player.createVirtualChannel (ConsoleBusRole::aux, ConsoleBusFormat::stereo, "Plate");
        expect (group.isNotEmpty () && aux.isNotEmpty ());
        expect (
            player.addChannelSend ("speaker.L", {juce::Uuid ().toString (), aux, -12.0f, ConsoleSendTap::preFader})
                .wasOk ());
        expect (player.setChannelOutputRoute ("speaker.R", {group}).wasOk ());
        main.selectConsoleStrip ("speaker.L", true);
        main.refreshConsole ();
        main.finishPresentationAnimations();
        expect (main.consoleMixer.getLocalArea (master, master->getLocalBounds ()).getRight () ==
                main.consoleMixer.getWidth ());
        expect (main.getLocalArea (&main.consoleMixer, main.consoleMixer.getLocalBounds ()).getBottom () <=
                main.getLocalArea (&main.consoleInspector, main.consoleInspector.getLocalBounds ()).getY ());
        const int expanded = main.consoleMixer.getHeight ();
        player.setConsoleInspectorExpanded (false);
        main.resized ();
        main.finishPresentationAnimations ();
        expect (main.consoleMixer.getHeight () > expanded);
        expectEquals (main.consoleInspector.getHeight (), 32);
        main.selectConsoleStrip ("speaker.L", true);

        beginTest ("Offscreen console renders actual PCM clipping, bypass, solo-safe and selectable docked effects");
        const auto output = juce::SystemStats::getEnvironmentVariable ("MOONWAKE_CONSOLE_SNAPSHOTS", {});
        const auto saveImage = [&] (const juce::String& relativeName)
        {
            if (main.appliedSkinSession)
            {
                auto& animations = main.appliedSkinSession->animations();
                animations.setReduceMotionEnabled (true);
                animations.cancelAll();
            }
            if (output.isEmpty()) return;
            const auto file = juce::File (output).getChildFile (relativeName);
            expect (file.getParentDirectory().createDirectory().wasOk());
            auto imageStream = file.createOutputStream();
            expect (imageStream && imageStream->setPosition (0) && imageStream->truncate().wasOk());
            if (imageStream)
                expect (juce::PNGImageFormat().writeImageToStream (main.createComponentSnapshot (main.getLocalBounds()), *imageStream));
        };
        const auto capture = [&] (const juce::String& state)
        {
            const auto* view = placed (room) ? spatialButton : placed (*sourceControls) ? sourceButton
                             : placed (*inputs) ? inputButton : outputButton;
            for (auto theme : {AppearanceMode::dark, AppearanceMode::light})
            {
                player.setAppearanceMode (theme);
                main.updateTransportState ();
                for (int width : {1040, 1127, 1240})
                {
                    main.setSize (width, width == 1040 ? 700 : 800);
                    main.resized ();
                    checkView (view);
                    expect (main.getPeer () == nullptr);
                    const auto envelope = boundsInMain (main.consoleMixer);
                    expect (main.getLocalBounds ().contains (envelope));
                    if (view != spatialButton) expectEquals (boundsInMain (*master).getRight(), envelope.getRight());
                    saveImage (juce::String (theme == AppearanceMode::dark ? "dark-" : "light-") +
                               juce::String (width) + "x" + juce::String (main.getHeight()) + "-" + state + ".png");
                }
            }
        };
        capture ("normal");

#if defined(MOONWAKE_TEST_VST3_PATH)
        juce::TemporaryFile cache (".xml");
        const auto listed = PluginScanProcess::run ({MOONWAKE_PLUGIN_SCANNER_PATH, "--scan", "VST3",
                                                     MOONWAKE_TEST_VST3_PATH, cache.getFile ().getFullPathName ()},
                                                    30000, [] { return false; });
        expect (listed.outcome == PluginScanProcessOutcome::completed, listed.diagnostic);
        if (listed.outcome == PluginScanProcessOutcome::completed)
        {
            PlayerAppState saved;
            juce::String error;
            expect (player.captureStateSnapshot (saved, error), error);
            StateRestoreResult restore;
            restore.state = std::move (saved);
            restore.pluginCache = juce::XmlDocument::parse (cache.getFile ());
            expect (player.applyPreparedState (std::move (restore)));
            const auto plugins = player.getInsertEffectPlugins ();
            expect (!plugins.isEmpty ());
            if (!plugins.isEmpty ())
            {
                bool done = false, inserted = false;
                player.addPluginToChannelAsync (group, plugins[0].createIdentifierString (),
                                                [&] (bool ok, const auto&)
                                                {
                                                    inserted = ok;
                                                    done = true;
                                                });
                expect (wait ([&] { return done; }) && inserted);
                if (inserted)
                    expect (player.setPluginBypassedInChannel (group, 0, true));
            }
        }
#endif

        const auto song = profile.getNonexistentChildFile ("Studio reference", ".wav");
        const juce::ScopeGuard clearSong {[&] { song.deleteFile(); }};
        juce::WavAudioFormat format;
        std::unique_ptr<juce::OutputStream> stream = song.createOutputStream ();
        auto writer = format.createWriterFor (
            stream,
            juce::AudioFormatWriterOptions ().withNumChannels (2).withSampleRate (48000).withBitsPerSample (24));
        expect (writer != nullptr);
        if (!writer)
            return;
        juce::AudioBuffer<float> tone (2, 96000);
        for (int i = 0; i < tone.getNumSamples (); ++i)
        {
            auto sample = 0.85f * std::sin (juce::MathConstants<float>::twoPi * static_cast<float> (i % 48) / 48);
            tone.setSample (0, i, sample);
            tone.setSample (1, i, sample * .5f);
        }
        expect (writer->writeFromAudioSampleBuffer (tone, 0, tone.getNumSamples ()));
        writer.reset ();
        player.addFiles ({song});
        expect (player.setChannelMix ("speaker.R", -4, true, false, false).wasOk ());
        expect (player.setChannelMix ("speaker.L", 4, false, true, false).wasOk ());
        OutputEqualizer eq;
        eq.bands[1].gainDb = -4;
        eq.bands[3].gainDb = 5;
        expect (player.setChannelEqualizer ("speaker.L", eq).wasOk ());
        player.setAllEffectsBypassed (true);
        expect (player.setPlaying (true));
        juce::AudioBuffer<float> frame (2, 256);
        for (int i = 0; i < 72; ++i)
        {
            audio->render (frame);
            juce::MessageManager::getInstance ()->runDispatchLoopUntil (2);
        }
        expect (player.getConsoleMeter ("speaker.L").clipped);
        main.selectConsoleStrip ("speaker.L", true);
        main.updateTransportState ();
        main.consoleMixer.refreshMeters ();
        expect (player.areAllEffectsBypassed() && main.bypassAllEffectsButton.getToggleState());
        capture ("active");

        beginTest ("Input meters keep the original PCM levels when an output clips and another is muted");
        const auto masterBounds = boundsInMain (*master);
        const auto beforeInputs = player.getStateRevision();
        const auto beforeAttachments = audio->callbackAttachments;
        selectView (inputButton);
        expect (boundsInMain (*master) == masterBounds && placed (meter));
        expect (meter.outputLayout() == OutputLayout::stereo);
        expectWithinAbsoluteError (frame.getMagnitude (1, 0, frame.getNumSamples()), 0.0f, 0.001f);
        // The output meter releases peaks from the mute ramp in audio time.
        const auto finalMix = player.getOutputMeterReadings();
        expect (finalMix.available && finalMix.samplePeak[0] > 1.0f && finalMix.samplePeak[1] < 0.425f);
        for (size_t ch = 0; ch < 2; ++ch)
            expectWithinAbsoluteError (meter.samplePeak (ch), finalMix.samplePeak[ch], 0.001f);
        expect (player.getStateRevision() == beforeInputs);
        const auto checkPeak = [&] (const juce::String& name, float amplitude)
        {
            auto* value = dynamic_cast<juce::Label*> (inputs->findChildWithID ("source." + name));
            expect (value && placed (*value) && ! value->isEditable() && ! value->getWantsKeyboardFocus(), name);
            if (value) expectWithinAbsoluteError (value->getText().getFloatValue(),
                juce::Decibels::gainToDecibels (amplitude), 0.06f, name);
        };
        checkPeak ("L", 0.85f);
        checkPeak ("R", 0.425f);
        capture ("inputs");

        beginTest ("One source stays in the playback path across Artwork, Visualizer, Studio and a saved session");
        {
            selectView (sourceButton);
            expect (! player.hasUsedSourceEffects());
            auto* trim = dynamic_cast<ConsoleKnob*> (sourceControls->findChildWithID ("source.trim"));
            expect (trim && trim->isEnabled());
            if (! trim) return;
            const auto press = [&] (const char* id)
            {
                auto* button = dynamic_cast<juce::Button*> (sourceControls->findChildWithID (id));
                expect (button && placed (*button) && hitCentre (*button) && button->isEnabled(), id);
                if (button) button->onClick();
            };
            const auto adjust = [&] (double percent)
            {
                auto* dial = dynamic_cast<juce::Slider*> (trim->getChildComponent (0));
                expect (dial && placed (*dial) && hitCentre (*dial) && dial->isEnabled());
                if (dial) dial->setValue (percent, juce::sendNotificationSync);
            };
            const auto checkDock = [&]
            {
                main.finishPresentationAnimations();
                for (auto* item : { &main.sourceStatus, &main.sourceBypass })
                {
                    expect (placed (*item) && hitCentre (*item), item->getTitle());
                    expect (! boundsInMain (*item).intersects (boundsInMain (main.volumeSlider)));
                    expect (! boundsInMain (*item).intersects (boundsInMain (main.timeLabel)));
                }
                expect (! boundsInMain (main.sourceStatus).intersects (boundsInMain (main.sourceBypass)));
            };
            const auto quickAdjust = [&] (juce::Component& anchor, double percent)
            {
                auto options = main.sourceEffectsMenu (anchor);
                juce::PopupMenu::MenuItemIterator item (options);
                while (item.next())
                {
                    if (auto* control = item.getItem().customComponent.get())
                    {
                        int width = 0, height = 0;
                        control->getIdealSize (width, height);
                        control->setSize (width, height);
                        auto* knob = dynamic_cast<ConsoleKnob*> (control->getChildComponent (0));
                        auto* dial = knob ? dynamic_cast<juce::Slider*> (knob->getChildComponent (0)) : nullptr;
                        expect (dial && dial->isEnabled() && ! dial->getBounds().isEmpty());
                        if (dial) dial->setValue (percent, juce::sendNotificationSync);
                        return;
                    }
                }
                expect (false, "Quick speed adjustment is missing");
            };
            expect (! placed (main.sourceStatus) && ! placed (main.sourceBypass));
            press ("source.tape");
            adjust (-2.5);
            press ("source.vinyl");
            press ("source.rpm");
            adjust (4.);
            expectWithinAbsoluteError (player.getPlaybackRate(), 1., .00001);
            expect (! placed (main.sourceStatus));
            press ("source.power");
            expect (player.hasUsedSourceEffects());
            expectWithinAbsoluteError (player.getPlaybackRate(), 1.404, .00001);
            capture ("vinyl-trim");
            press ("source.lock");
            expect (! trim->isEnabled());
            expectWithinAbsoluteError (trim->getValue(), 0., .00001);
            expectWithinAbsoluteError (player.getPlaybackRate(), 1.35, .00001);
            checkDock();
            capture ("vinyl");
            main.setWorkspaceMode (WorkspaceMode::listening);
            player.setArtworkStyle (ArtworkStyle::vinyl);
            player.setArtworkPresentation (ArtworkStyle::vinyl, { true, false });
            main.setListeningView (ListeningView::artwork);
            main.updateTransportState();
            checkDock();
            expect (! placed (main.artworkSourceBypass) && ! placed (main.artworkSourceStatus));
            for (auto theme : { AppearanceMode::dark, AppearanceMode::light })
            {
                player.setAppearanceMode (theme);
                main.updateTransportState();
                for (auto width : { 1040, 1240 })
                {
                    main.setSize (width, width == 1040 ? 700 : 800);
                    const auto prefix = juce::String (theme == AppearanceMode::dark ? "dark-" : "light-")
                                      + juce::String (width) + "-artwork-";
                    for (bool bypassed : { false, true })
                    {
                        if (bypassed) main.sourceBypass.onClick();
                        checkDock();
                        expect (! placed (main.artworkSourceStatus) && ! placed (main.artworkSourceBypass));
                        expect (main.sourceBypass.getToggleState() == bypassed);
                        expectWithinAbsoluteError (player.getPlaybackRate(), bypassed ? 1. : 1.35, .00001);
                        for (auto* button : { &main.sourceStatus, &main.listeningViewButtons[0],
                                              &main.listeningViewButtons[1], &main.listeningViewButtons[2],
                                              &main.listeningViewButtons[3] })
                        {
                            if (! placed (*button)) continue;
                            const auto style = main.skinAdapter.textStyleFor (*button, SkinRenderTarget::textButton, {});
                            expect (style.has_value(), button->getTitle());
                            if (style)
                                expect (juce::GlyphArrangement::getStringWidth (style->font, button->getButtonText())
                                        <= style->bounds.getWidth(), button->getTitle());
                        }
                        saveImage (prefix + (bypassed ? "bypass.png" : "active.png"));
                        if (bypassed) main.sourceBypass.onClick();
                    }
                }
            }
            player.setArtworkStyle (ArtworkStyle::tapeMachine);
            main.resized();
            main.updateTransportState();
            main.finishPresentationAnimations();
            expect (! placed (main.timeLabel) && ! placed (main.sourceStatus));
            expect (placed (main.artworkSourceStatus) && hitCentre (main.artworkSourceStatus));
            expect (placed (main.artworkSourceBypass) && hitCentre (main.artworkSourceBypass));
            expect (player.getSourceEffects().active (SourceDeck::vinyl));
            auto unlocked = player.getSourceEffects();
            unlocked.vinyl.locked = false;
            main.applySourceEffects (unlocked);
            quickAdjust (main.artworkSourceStatus, 0.);
            expectWithinAbsoluteError (player.getSourceEffects().vinyl.pitch, 0.f, .001f);
            expectWithinAbsoluteError (player.getSourceEffects().tape.speed, -2.5f, .001f);
            expectWithinAbsoluteError (player.getPlaybackRate(), 1.35, .00001);
            unlocked.vinyl.locked = true;
            main.applySourceEffects (unlocked);
            saveImage ("listening-source.png");
            main.artworkSourceBypass.onClick();
            expect (! player.getSourceEffects().enabled && placed (main.artworkSourceBypass));
            main.artworkSourceBypass.onClick();
            expect (player.getSourceEffects().active (SourceDeck::vinyl));
            expectWithinAbsoluteError (player.getPlaybackRate(), 1.35, .00001);
            main.setListeningView (ListeningView::visualizer);
            checkDock();
            expectWithinAbsoluteError (player.getPlaybackRate(), 1.35, .00001);
            main.setListeningView (ListeningView::deck);
            main.setWorkspaceMode (WorkspaceMode::studio);
            checkDock();
            expectEquals (audio->callbackAttachments, beforeAttachments);
            expect (player.isPlaying());
            for (int i = 0; i < 20; ++i) audio->render (frame);
            const auto first = player.getCurrentPositionSeconds();
            for (int i = 0; i < 20; ++i) audio->render (frame);
            expectWithinAbsoluteError (player.getCurrentPositionSeconds() - first, 20 * 256 * 1.35 / 48000, .00005);
            const auto trimBounds = boundsInMain (*trim);
            press ("source.tape");
            expect (boundsInMain (*trim) == trimBounds);
            expectWithinAbsoluteError (player.getPlaybackRate(), .975, .00001);
            quickAdjust (main.sourceStatus, -5.5);
            expectWithinAbsoluteError (trim->getValue(), -5.5, .00001);
            expectWithinAbsoluteError (player.getPlaybackRate(), .945, .00001);
            checkDock();
            capture ("tape");
            selectView (spatialButton);
            expect (main.keyPressed (juce::KeyPress (juce::KeyPress::escapeKey)));
            checkView (sourceButton);
            selectView (outputButton);
            checkDock();
            juce::TemporaryFile saved (".xml"), plugins (".xml");
            expect (player.saveState (saved.getFile(), plugins.getFile()));
            PlayerController restored (std::make_unique<LibraryAudioBackend>());
            expect (restored.loadState (saved.getFile(), plugins.getFile()));
            expect (restored.getSourceEffects() == player.getSourceEffects());
            expectWithinAbsoluteError (restored.getPlaybackRate(), .945, .00001);
            // An explicit shutdown save pauses transport. The same module must survive resuming.
            expect (! player.isPlaying());
            expect (player.setPlaying (true));
            expectWithinAbsoluteError (player.getPlaybackRate(), .945, .00001);
            main.sourceBypass.onClick();
            expectWithinAbsoluteError (player.getPlaybackRate(), 1., .00001);
            checkDock();
            capture ("bypass");
            PlayerAppState bypassed;
            juce::String error;
            expect (player.captureStateSnapshot (bypassed, error), error);
            auto persisted = AppStateStore::fromValueTree (AppStateStore::toValueTree (bypassed));
            expect (persisted.sourceEffectsUsed && ! persisted.sourceEffects.enabled);
            main.sourceBypass.onClick();
            expectWithinAbsoluteError (player.getPlaybackRate(), .945, .00001);
            main.sourceBypass.onClick();
            selectView (sourceButton);
            press ("source.vinyl");
            press ("source.power");
            press ("source.lock");
            expect (trim->isEnabled());
            expectWithinAbsoluteError (trim->getValue(), 4., .00001);
            expectWithinAbsoluteError (player.getPlaybackRate(), 1.404, .00001);
            press ("source.reset");
            expectWithinAbsoluteError (player.getPlaybackRate(), 1., .00001);
            expectWithinAbsoluteError (player.getSourceEffects().tape.speed, -5.5f, .001f);
            main.applySourceEffects ({});
            selectView (inputButton);
        }

        beginTest ("Spatial keeps playback controls usable and Escape restores the input meters");
        selectView (spatialButton);
        capture ("spatial");
        expect (player.isPlaying() && main.playPauseButton.isEnabled(), "Playback remains active");
        main.playPauseButton.triggerClick();
        expect (wait ([&] { return ! player.isPlaying(); }), "Pause in Spatial");
        checkView (spatialButton);
        main.playPauseButton.triggerClick();
        expect (wait ([&] { return player.isPlaying(); }), "Resume in Spatial");
        expect (main.keyPressed (juce::KeyPress (juce::KeyPress::escapeKey)), "Dismiss Spatial");
        checkView (inputButton);
        expectEquals (audio->callbackAttachments, beforeAttachments);

        beginTest ("A new surround source replaces the input rails while Master stays stereo");
        const auto surroundFile = profile.getNonexistentChildFile ("Surround reference", ".wav");
        const juce::ScopeGuard clearSurround {[&] { surroundFile.deleteFile(); }};
        const auto surroundLayout = toAudioChannelSet (OutputLayout::fiveOneFour);
        stream = surroundFile.createOutputStream();
        writer = format.createWriterFor (stream, juce::AudioFormatWriterOptions().withChannelLayout (surroundLayout)
                                                                           .withSampleRate (48000).withBitsPerSample (24));
        expect (writer != nullptr);
        if (! writer) return;
        juce::AudioBuffer<float> surroundTone (surroundLayout.size(), tone.getNumSamples());
        for (int ch = 0; ch < surroundTone.getNumChannels(); ++ch)
            surroundTone.copyFrom (ch, 0, tone.getReadPointer (0), tone.getNumSamples(), 1.0f / static_cast<float> (ch + 1));
        expect (writer->writeFromAudioSampleBuffer (surroundTone, 0, surroundTone.getNumSamples()));
        writer.reset();
        SourceEffects tapeSpeed;
        tapeSpeed.tape.speed = -4.f;
        tapeSpeed.toggle (SourceDeck::tape);
        main.applySourceEffects (tapeSpeed);
        player.addFiles ({surroundFile});
        expect (player.selectTrack (player.getPlaylist().size() - 1));
        expectWithinAbsoluteError (player.getPlaybackRate(), .96, .00001);
        expect (wait ([&]
        {
            audio->render (frame);
            const auto source = player.getSourceMonitor();
            return source.available && source.layout == OutputLayout::fiveOneFour && source.peaks[0] > 0.84f;
        }));
        main.updateTransportState();
        main.consoleMixer.refreshMeters();
        expect (placed (*inputs) && ! placed (*left) && meter.outputLayout() == OutputLayout::stereo);
        for (int ch = 0; ch < surroundLayout.size(); ++ch)
        {
            const auto speaker = surroundLayout.getTypeOfChannel (ch);
            checkPeak (speaker == juce::AudioChannelSet::LFE ? "LFE" : juce::AudioChannelSet::getAbbreviatedChannelTypeName (speaker),
                       0.85f / static_cast<float> (ch + 1));
        }
        capture ("source-surround");
        main.applySourceEffects ({});
        selectView (outputButton);
        expect (boundsInMain (*master) == masterBounds && placed (meter));
        expect (player.getConsoleState().selectedChannelId == "speaker.L");
        expectEquals (audio->callbackAttachments, beforeAttachments);
        main.consoleInspector.onOpenEffects ();
        main.refreshConsole ();
        expect (placed (main.effectsChannel));
        const auto idx = std::find (main.selectableChannels.begin (), main.selectableChannels.end (), group);
        expect (idx != main.selectableChannels.end ());
        if (idx != main.selectableChannels.end ())
            main.effectsChannel.setSelectedId (1 + static_cast<int> (idx - main.selectableChannels.begin ()),
                                               juce::sendNotificationSync);
        expectEquals (player.getConsoleState ().selectedChannelId, group);
        expectEquals (main.effectRackViewport.getSlotCount (), player.getEffectChain ().size ());
        const auto capturePage = [&] (const juce::String& page)
        {
            for (auto appearance : { AppearanceMode::dark, AppearanceMode::light })
            {
                player.setAppearanceMode (appearance);
                main.updateTransportState();
                main.resized();
                main.finishPresentationAnimations();
                expect (main.getPeer() == nullptr);
                saveImage ("other-pages/" + page + (appearance == AppearanceMode::dark ? "-dark.png" : "-light.png"));
            }
        };
        capturePage ("effects");
        main.setWorkspaceMode (WorkspaceMode::listening);
        expect (main.activeSkinLayoutEntry == SkinLayoutEntry::listening);
        expect (main.listeningModeButton.getToggleState() && !main.studioModeButton.getToggleState());
        capturePage ("listening");
        main.settingsDrawerOpen = true;
        main.setSettingsSection (SettingsSection::calibration);
        expect (main.activeSkinLayoutEntry == SkinLayoutEntry::settings && placed (main.outputCalibration));
        capturePage ("calibration");
        player.setPlaying (false);

        beginTest ("Integrated title rows drag over headings and padding while controls retain their gestures");
        const auto canDrag = [&] (juce::Point<int> point, int modifiers = juce::ModifierKeys::leftButtonModifier)
        {
            auto* hit = main.getComponentAt (point);
            return hit != nullptr && WindowDrag::canStart (*hit, juce::ModifierKeys (modifiers));
        };
        const auto checkHeader = [&] (const char* title, const char* action)
        {
            main.finishPresentationAnimations();
            const auto* heading = main.skinBindings.find (title);
            const auto* control = main.skinBindings.find (action);
            expect (heading && control && placed (*heading) && placed (*control), title);
            if (! heading || ! control) return;
            const auto area = boundsInMain (*heading);
            const auto button = boundsInMain (main.fullscreenButton);
            expect (canDrag ({ area.getX() + 6, area.getCentreY() }), title);
            expect (canDrag ({ area.getRight() - 4, area.getCentreY() }), title);
            expect (canDrag ({ button.getCentreX(), button.getY() - 4 }));
            expect (canDrag ({ button.getRight() + 3, button.getCentreY() }));
            expect (! canDrag (button.getCentre()));
            const auto centre = boundsInMain (*control).getCentre();
            auto* hit = main.getComponentAt (centre);
            expect ((hit == control || control->isParentOf (hit)) && ! canDrag (centre), action);
        };
        expect (main.usesIntegratedTitleBar());
        checkHeader ("settings.title", "settings.close");
        main.setWorkspaceMode (WorkspaceMode::studio);
        checkHeader ("nowPlaying.eyebrow", "workspace.listening");
        main.effectsDrawerOpen = true;
        main.resized();
        checkHeader ("effects.title", "effects.outputLayout");
        main.setWorkspaceMode (WorkspaceMode::listening);
        main.setListeningView (ListeningView::deck);
        for (const auto width : { 1040, 1240 })
        {
            main.setSize (width, width == 1040 ? 700 : 800);
            checkHeader ("nowPlaying.eyebrow", "workspace.studio");
            const auto brand = boundsInMain (main.titleLabel).getCentre();
            expect (canDrag (brand) && canDrag (boundsInMain (main.appEyebrowLabel).getCentre()));
            expect (! canDrag (brand, juce::ModifierKeys::rightButtonModifier));
           #if JUCE_MAC
            expect (! canDrag (brand, juce::ModifierKeys::leftButtonModifier | juce::ModifierKeys::ctrlModifier));
           #endif
        }
        main.setListeningView (ListeningView::visualizer);
        main.finishPresentationAnimations();
        expect (placed (main.visualizerTools));
        for (auto* child : main.visualizerTools.getChildren())
            if (placed (*child))
                expect (canDrag (boundsInMain (*child).getCentre()) == (dynamic_cast<juce::Label*> (child) != nullptr));
        main.musicLibraryPanel.showLibrary();
        checkHeader ("library.breadcrumb", "library.gridSearch");
    }
};
static ConsoleMixerTests consoleMixerTests;
