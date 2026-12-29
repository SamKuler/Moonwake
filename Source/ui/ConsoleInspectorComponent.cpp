#include "ui/SkinMenu.h"
#include "ConsoleInspectorComponent.h"
#include "i18n/NumberFormat.h"
#include "i18n/TranslationManager.h"
#include "OutputLayoutMenu.h"
#include "ConsoleChannelName.h"
#include "ConsoleKnob.h"
#include "ConsoleLayout.h"
#include "ConsolePalette.h"
#if JUCE_MAC
#include "NativeWindowAppearance.h"
#endif
#include "skin/PlayerComponentCatalog.h"
#include "EqControls.h"
#include "InteractiveEqDisplay.h"
#include "JuceSkinAdapter.h"
#include "SkinScrollViewport.h"
#include "SkinInputScope.h"
#include "SourcePanelActions.h"
#include "app/PlayerController.h"
#include <utility>

namespace
{

constexpr auto hostTarget = SkinRenderTarget::surface;

int indexOfSlot (const ConsoleChannelState* channel, int slotId)
{
    if (channel)
        for (int i = 0; i < channel->inserts.size(); ++i)
            if (channel->inserts.getSlot (i)->id == slotId) return i;
    return -1;
}

class GlyphButton final : public juce::TextButton
{
public:
    explicit GlyphButton (const char* glyph) : icon (glyph) {}
    void paintButton (juce::Graphics& g, bool over, bool down) override
    {
        juce::TextButton::paintButton (g, over, down);
        if (isIconOnlyAction (*this)) return;
        const ConsolePalette p (*this);
        g.setColour ((over || down ? p.ink : p.ink3).withMultipliedAlpha (isEnabled() ? 1.f : .4f));
        const auto centre = getLocalBounds().toFloat().getCentre();
        const auto transform = juce::AffineTransform::scale (.625f).translated (centre.x - 7.5f, centre.y - 7.5f);
        if (const auto path = PlayerComponentCatalog::fallbackIconPath (icon))
            g.strokePath (*path, juce::PathStrokeType (1.2f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded), transform);
    }
    juce::String icon;
};

class PowerButton final : public juce::TextButton
{
public:
    juce::Colour colour;
    void paintButton (juce::Graphics& g, bool over, bool down) override
    {
        if (isIconOnlyAction (*this)) return juce::TextButton::paintButton (g, over, down);
        const ConsolePalette p (*this);
        const auto bounds = getLocalBounds().toFloat();
        if (over || down)
        {
            g.setColour (colour.withMultipliedAlpha (down ? .22f : .12f));
            g.fillRoundedRectangle (bounds.reduced (1.f), 4.f);
        }
        g.setColour ((getToggleState() ? p.ink3 : colour).withMultipliedAlpha (isEnabled() ? 1.f : .45f));
        if (const auto glyph = PlayerComponentCatalog::fallbackIconPath ("power"))
        {
            const float size = juce::jmin (16.f, bounds.getWidth() - 2.f, bounds.getHeight() - 2.f);
            g.strokePath (*glyph, juce::PathStrokeType (1.4f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded),
                          juce::AffineTransform::scale (size / 24.f).translated (bounds.getCentreX() - size * .5f,
                                                                                bounds.getCentreY() - size * .5f));
        }
        if (JuceSkinAdapter::hasVisibleKeyboardFocus (*this))
        {
            g.setColour (p.accent);
            g.drawRoundedRectangle (bounds.reduced (1.f), 3.f, 1.25f);
        }
    }
};

class InsertName final : public juce::TextButton, public juce::DragAndDropTarget
{
public:
    ConsoleChannelId channel;
    juce::String pluginIdentifier;
    int slotId = 0;
    bool opened = false, hasNameStyle = false;
    juce::ModifierKeys clickMods;
    bool doubleClick = false, dragging = false;
    void clicked (const juce::ModifierKeys& mods) override { clickMods = mods; }
    void mouseDown (const juce::MouseEvent& e) override
    {
        dragging = false;
        doubleClick = e.getNumberOfClicks() > 1;
        juce::TextButton::mouseDown (e);
    }
    void mouseUp (const juce::MouseEvent& e) override
    {
        if (std::exchange (dragging, false))
            setState (juce::Button::buttonNormal);
        else
            juce::TextButton::mouseUp (e);
    }
    void paintButton (juce::Graphics& g, bool over, bool down) override
    {
        if (hasNameStyle) return juce::TextButton::paintButton (g, over, down);
        const ConsolePalette p (*this);
        auto font = getLookAndFeel().getTextButtonFont (*this, getHeight());
        if (auto* adapter = dynamic_cast<JuceSkinAdapter*> (&getLookAndFeel()))
            font = adapter->fontForTokens (*this, SkinRenderTarget::textButton, "fonts.workspaceSemibold", "metrics.textBody", font);
        auto text = getLocalBounds().reduced (2, 0);
        const auto available = juce::jmax (0, text.getWidth() - 14);
        const auto label = p.insertLabel (pluginIdentifier, getButtonText(), font, available);
        text.setWidth (juce::jmin (available, juce::GlyphArrangement::getStringWidthInt (font, label) + 2));
        g.setColour (isEnabled() ? p.ink : p.ink3);
        g.setFont (font);
        g.drawText (label, text, juce::Justification::centredLeft, true);
        g.setColour (over || down ? p.ink : p.ink3);
        juce::Path arrow;
        arrow.startNewSubPath (-1.5f, -3.f);
        arrow.lineTo (1.5f, 0.f);
        arrow.lineTo (-1.5f, 3.f);
        g.strokePath (arrow, juce::PathStrokeType (1.2f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded),
                      juce::AffineTransform::rotation (opened ? juce::MathConstants<float>::halfPi : 0.f)
                          .translated (static_cast<float> (text.getRight() + 7), text.toFloat().getCentreY()));
        if (JuceSkinAdapter::hasVisibleKeyboardFocus (*this))
        {
            g.setColour (p.accent);
            g.drawRoundedRectangle (getLocalBounds().toFloat().reduced (1.f), 3.f, 1.25f);
        }
    }
    std::function<void (const ConsoleChannelId&, int, PlayerController::InsertTransfer)> onDrop;
    void mouseDrag (const juce::MouseEvent& e) override
    {
        juce::TextButton::mouseDrag (e);
        if (dragging || e.getDistanceFromDragStart() < 5) return;
        if (auto* container = juce::DragAndDropContainer::findParentDragContainerFor (this))
            if (! container->isDragAndDropActive())
            {
                auto description = std::make_unique<juce::DynamicObject>();
                description->setProperty ("type", "consoleInsert");
                description->setProperty ("channel", channel);
                description->setProperty ("slot", slotId);
                description->setProperty ("copy", e.mods.isAltDown());
                dragging = true;
                container->startDragging (juce::var (description.release()), this);
            }
    }
    bool isInterestedInDragSource (const SourceDetails& details) override
    {
        return details.description.getProperty ("type", {}).toString() == "consoleInsert";
    }
    void itemDropped (const SourceDetails& details) override
    {
        const bool copy = details.description.getProperty ("copy", false) || juce::ModifierKeys::getCurrentModifiers().isAltDown();
        if (onDrop && isInterestedInDragSource (details))
            onDrop (details.description.getProperty ("channel", {}).toString(),
                    static_cast<int> (details.description.getProperty ("slot", 0)),
                    copy ? PlayerController::InsertTransfer::copy : PlayerController::InsertTransfer::move);
    }
};
}

struct ConsoleInspectorComponent::Controls
{
    ConsoleInspectorComponent& owner;
    PlayerController& player;
    struct Section : juce::TextButton
    {
        void setLabel (const juce::String& label, const juce::String& shortLabel = {})
        {
            setTitle (label);
            setButtonText (shortLabel.isEmpty() ? label : shortLabel);
            setOpen (open);
        }
        void setOpen (bool next)
        {
            open = next;
            setToggleState (hasHeadingStyle && open, juce::dontSendNotification);
            setTooltip ((open ? I18n::tr ("player.collapseLabel") : I18n::tr ("player.expandLabel")) + getTitle());
            setDescription (open ? I18n::tr ("studio.consoleExpanded") : I18n::tr ("studio.consoleCollapsed"));
            using Mark = JuceSkinAdapter::ButtonMark;
            JuceSkinAdapter::setButtonMark (*this, open ? Mark::sectionExpanded : Mark::sectionCollapsed);
        }
        int preferredWidth()
        {
            auto font = getLookAndFeel().getTextButtonFont (*this, 28);
            int gutter = 18, padding = 10;
            if (auto* skin = dynamic_cast<JuceSkinAdapter*> (&getLookAndFeel()))
            {
                constexpr auto target = SkinRenderTarget::textButton;
                const auto mark = skin->metricTokenFor (*this, target, "metrics.button.markWidth", 18.f);
                gutter = juce::roundToInt (juce::jlimit (0.f, static_cast<float> (getParentWidth()), mark));
                SkinRenderContext context;
                context.bounds = getLocalBounds().toFloat();
                context.primaryText = getButtonText();
                context.state.selected = getToggleState();
                if (const auto style = skin->textStyleFor (*this, target, context))
                {
                    font = style->font;
                    padding = juce::jmax (padding, juce::roundToInt (style->horizontalInset) + 2);
                }
            }
            return gutter + padding + juce::GlyphArrangement::getStringWidthInt (font, getButtonText());
        }
        bool open = true, hasHeadingStyle = false;
    };
    struct Body final : juce::Component
    {
        explicit Body (Controls& c) : controls (c) {}
        void paint (juce::Graphics&) override;
        Controls& controls;
    };
    int headingHeight = 38, rowHeight = 30, editorHeight = 88, rowGap = 3;
    int bandHeight = 32, knobHeight = 46, rackPadding = 8, emptyHeight = 44;
    bool rackOnly = false;
    SkinScrollViewport viewport { juce::String() };
    Body body { *this };
    juce::Label title, destination, preValue;
    juce::TextButton channelTab, rackTab, all;
    GlyphButton zoom { "openWindow" };
    Section preHeading, rackHeading, eqHeading;
    juce::TextButton expand;
    juce::TextButton polarity;
    juce::TextButton add;
    GlyphButton dock { "externalLink" };
    ConsoleKnob pre { "studio.trim", -24, 12, 0, ConsoleKnob::Scale::bipolar, "dB", 1 };
    struct EqEditor
    {
        juce::Label eqValue;
        juce::TextButton filterType;
        PowerButton eqIn;
        ConsoleKnob frequency { "studio.freq", 20, 20000, 1000, ConsoleKnob::Scale::logarithmic, "Hz", 0 };
        ConsoleKnob gain { "studio.gain", -18, 18, 0, ConsoleKnob::Scale::bipolar, "dB", 1 };
        ConsoleKnob slope { "studio.consoleSlope", 0, outputEqSlopes.size() - 1, 1, ConsoleKnob::Scale::linear, {}, 0 };
        ConsoleKnob q { "Q", 0.1, 10, 0.707, ConsoleKnob::Scale::logarithmic, {}, 2 };
        InteractiveEqDisplay plot;
        bool passFilter = false;
        ConsoleKnob& middleKnob() { return passFilter ? slope : gain; }
        std::array<juce::TextButton, outputEqBandCount> bands;
        std::array<PowerButton, outputEqBandCount> bandPower;
    } inlineEq;
    SkinScrollViewport rackViewport { juce::String() };
    struct InsertRow
    {
        juce::Label number, status;
        PowerButton power;
        InsertName name;
        GlyphButton window { "openWindow" }, options { "more" };
        juce::Rectangle<int> bounds;
        std::unique_ptr<juce::Component> editor;
    };
    struct Rack final : juce::Component
    {
        explicit Rack (Controls& c) : controls (c) {}
        Controls& controls;
        void paint (juce::Graphics& g) override
        {
            const ConsolePalette p (controls.owner);
            for (const auto& r : controls.rows)
            {
                if (!g.clipRegionIntersects (r->bounds)) continue;
                const auto bypassed = r->power.getToggleState();
                const auto key = controls.displayed + ":" + juce::String (r->name.slotId);
                if (! controls.paintSurface (g, "inspector.insertRow", r->bounds, bypassed, key, r->name.isEnabled()))
                {
                    if (bypassed)
                    {
                        g.setColour (p.hair);
                        g.drawRoundedRectangle (r->bounds.toFloat().reduced (.5f), 6.f, 1.f);
                    }
                    else
                    {
                        g.setColour (p.dark ? p.stripMaster : p.well);
                        g.fillRoundedRectangle (r->bounds.toFloat(), 6.f);
                    }
                }
                if (r->editor)
                    controls.paintSurface (g, "inspector.parameters", r->editor->getBounds(), bypassed, key);
            }
        }
    } rack { *this };
    int selectedInsert = 0;
    juce::Array<int> openInRack, visibleEditors;
    ConsoleChannelId editingChannel;
    std::vector<std::unique_ptr<InsertRow>> rows;
    ConsoleChannelId displayed;
    bool expanded = true, opensOnLeft = false;
    int band = 2;
    double rate = 48000;
    int displayedBand = -1;
    bool globalBypass = false;
    uint64_t lastRevision = std::numeric_limits<uint64_t>::max(), lastInsertRevision = 0;
    juce::Rectangle<int> preArea, rackArea, eqArea, tabs;

    struct EqWindow final : juce::DocumentWindow
    {
        static constexpr int minimumWidth = 480;
        struct Panel final : juce::Component
        {
            explicit Panel (Controls& c) : controls (c) { controls.bindEq (editor, *this, 1); }
            Controls& controls;
            EqEditor editor;

            void resized() override
            {
                const auto inset = controls.dimension ("metrics.inspector.moduleInset", 10, 0, 16);
                controls.layoutEq (editor, getLocalBounds().reduced (inset, 0), true);
            }
            void paint (juce::Graphics& g) override
            {
                controls.paintSurface (g, "inspector.equalizer", getLocalBounds(), true);
            }
        } panel;
        SkinInputScope inputScope { *this };

        explicit EqWindow (Controls& c)
            : DocumentWindow ("EQ", ConsolePalette (c.owner).panel, closeButton, false), panel (c)
        {
            setAssociatedComponent (&c.owner);
            setUsingNativeTitleBar (true);
            setResizable (true, false);
            setResizeLimits (minimumWidth, 340, 4096, 4096);
            setContentNonOwned (&panel, false);
            setSize (760, 460);
        }
        ~EqWindow() override
        {
            setVisible (false);
            clearContentComponent();
            panel.setLookAndFeel (nullptr);
        }
        void applySkin()
        {
            auto& inspector = panel.controls.owner;
            const ConsolePalette palette (inspector);
            panel.setLookAndFeel (&inspector.getLookAndFeel());
            setBackgroundColour (palette.panel);
            panel.repaint();
           #if JUCE_MAC
            applyNativeWindowAppearance (*this, palette.dark);
           #endif
        }
        void place()
        {
            const auto& inspector = panel.controls.owner;
            auto room = inspector.getTopLevelComponent()->getScreenBounds();
            if (panel.controls.rightDock())
                room.setRight (inspector.getScreenX());
            else if (panel.controls.opensOnLeft)
                room.setLeft (inspector.getScreenBounds().getRight());
            const auto width = juce::jlimit (minimumWidth, getWidth(), room.reduced (12).getWidth());
            setBounds (getBounds().withWidth (width).withCentre (room.getCentre())
                           .constrainedWithin (inspector.getParentMonitorArea().reduced (12)));
        }
        void closeButtonPressed() override { panel.controls.closeEqWindow(); }
        bool keyPressed (const juce::KeyPress& key) override
        {
            if (key == juce::KeyPress::escapeKey || key == juce::KeyPress ('w', juce::ModifierKeys::commandModifier, 0))
            {
                closeButtonPressed();
                return true;
            }
            return DocumentWindow::keyPressed (key);
        }
    };
    std::unique_ptr<EqWindow> eqWindow;

    Controls (ConsoleInspectorComponent& o, PlayerController& p) : owner (o), player (p)
    {
        int order = 1;
        for (auto* part : std::array<juce::Component*, 6> { &expand, &title, &destination, &channelTab, &rackTab, &viewport })
        {
            owner.addAndMakeVisible (part);
            part->setExplicitFocusOrder (order++);
        }
        viewport.setViewedComponent (&body, false);
        viewport.setScrollBarsShown (true, false);
        viewport.setScrollBarThickness (8);
        juce::Component* components[] = { &preHeading, &pre, &polarity, &preValue, &rackHeading, &add,
            &all, &dock, &rackViewport, &eqHeading, &zoom };
        for (auto* c : components) { body.addAndMakeVisible (c); c->setExplicitFocusOrder (order++); }
        rackViewport.setViewedComponent (&rack, false);
        rackViewport.setScrollBarsShown (true, false);
        rackViewport.setScrollBarThickness (8);
        viewport.watchNestedViewports();
        destination.setInterceptsMouseClicks (false, false);
        channelTab.onClick = [this] { setRackOnly (false); };
        rackTab.onClick = [this] { setRackOnly (true); };
        zoom.onClick = [this] { toggleEqWindow(); };
        all.onClick = [this]
        {
            const auto expandAll = !allExpanded();
            openInRack.clear();
            if (expandAll)
                for (const auto& r : rows)
                    if (r->name.isEnabled()) openInRack.add (r->name.slotId);
            rackViewport.setViewPosition (0, 0);
            update();
        };
        title.setInterceptsMouseClicks (false, false);
        title.setJustificationType (juce::Justification::centredLeft);
        preValue.setInterceptsMouseClicks (false, false);
        preValue.setJustificationType (juce::Justification::centredRight);
        for (auto* section : { &preHeading, &rackHeading, &eqHeading })
        {
            section->setOpen (true);
            section->onClick = [this, section]
            {
                inlineEq.plot.cancelGesture();
                section->setOpen (!section->open);
                layout();
                revealSection (*section);
            };
        }
        add.onClick = [this] { if (owner.onChooseInsert) owner.onChooseInsert (displayed, 0, add); };
        expand.onClick = [this]
        {
            player.setConsoleInspectorExpanded (!viewport.isVisible());
            owner.refresh();
            if (owner.onExpansionChanged) owner.onExpansionChanged();
        };
        pre.onChange = [this] (double v)
        {
            if (auto* c = channel())
                submit (player.setChannelPre (c->id, static_cast<float> (v), c->polarityInverted));
        };
        polarity.setToggleable (true);
        polarity.onClick = [this]
        {
            if (auto* c = channel())
                submit (player.setChannelPre (c->id, c->trimDb, !c->polarityInverted));
        };
        bindEq (inlineEq, body, order);
        dock.onClick = [this] { if (owner.onOpenEffects) owner.onOpenEffects(); };
    }

    void refreshLanguage()
    {
        viewport.setName (I18n::tr ("studio.consoleModules"));
        viewport.setTitle (viewport.getName());
        rackViewport.setName (I18n::tr ("studio.channelInserts"));
        rackViewport.setTitle (rackViewport.getName());
        preHeading.setLabel (I18n::tr ("studio.preamp"), I18n::tr ("studio.consolePreampShort"));
        eqHeading.setLabel (I18n::tr ("studio.equalizer"), "EQ");
        rackHeading.setLabel (I18n::tr ("studio.inserts"));
        channelTab.setButtonText (I18n::tr ("player.channel"));
        rackTab.setButtonText (I18n::tr ("studio.consoleRack"));
        channelTab.setTitle (channelTab.getButtonText());
        rackTab.setTitle (rackTab.getButtonText());
        channelTab.setTooltip (I18n::tr ("studio.consoleChannelAndEq"));
        rackTab.setTooltip (I18n::tr ("studio.consoleOpenRack"));
        add.setTitle (I18n::tr ("studio.addInsert"));
        dock.setTitle (I18n::tr ("studio.openEffects"));
        dock.setTooltip (I18n::tr ("studio.consoleOpenEffects"));
        polarity.setButtonText (I18n::tr ("studio.consoleInvert"));
        polarity.setTitle (I18n::tr ("studio.invertPolarity"));
        polarity.setTooltip (I18n::tr ("studio.consoleInvertBefore"));
        update();
    }

    void bindEq (EqEditor& e, juce::Component& parent, int order)
    {
        juce::Component* parts[] = { &e.eqIn, &e.eqValue, &e.filterType, &e.plot, &e.frequency, &e.gain, &e.slope, &e.q };
        for (auto* part : parts)
        {
            parent.addAndMakeVisible (part);
            part->setExplicitFocusOrder (order++);
        }
        e.eqValue.setInterceptsMouseClicks (false, false);
        JuceSkinAdapter::setButtonMark (e.filterType, JuceSkinAdapter::ButtonMark::menu);
        e.filterType.onClick = [this, &e]
        {
            const auto* c = channel();
            if (!c) return;
            const auto index = static_cast<size_t> (band);
            EqControls::showTypeMenu (e.filterType, c->equalizer.bands[index].type,
                [safe = juce::Component::SafePointer<ConsoleInspectorComponent> (&owner), index, id = c->id] (OutputEqType type)
                {
                    if (!safe) return;
                    auto& editor = *safe->controls;
                    if (const auto* current = editor.channel(); current && current->id == id && static_cast<size_t> (editor.band) == index)
                    {
                        auto eq = current->equalizer;
                        eq.bands[index].type = type;
                        editor.storeEq (eq);
                    }
                });
        };
        for (size_t i = 0; i < e.bands.size(); ++i)
        {
            auto& power = e.bandPower[i];
            power.setToggleable (true);
            power.setExplicitFocusOrder (order++);
            power.onClick = [this, i]
            {
                if (const auto* c = channel())
                {
                    auto eq = c->equalizer;
                    eq.bands[i].bypassed = !eq.bands[i].bypassed;
                    storeEq (eq);
                }
            };
            parent.addAndMakeVisible (power);
            auto& b = e.bands[i];
            b.setRadioGroupId (2);
            b.setExplicitFocusOrder (order++);
            b.onClick = [this, i] { selectBand (static_cast<int> (i)); };
            parent.addAndMakeVisible (b);
        }
        e.plot.applySkin (owner, hostTarget, "inspector.plot");
        e.plot.onSelect = [this] (int i) { selectBand (i); };
        e.plot.onEdit = [this] (const auto& eq) { storeEq (eq); };
        const auto connectBand = [this] (ConsoleKnob& knob, double OutputEqBand::*parameter)
        {
            knob.onChange = [this, parameter] (double v)
            {
                if (auto* c = channel())
                {
                    auto eq = c->equalizer;
                    eq.bands[static_cast<size_t> (band)].*parameter = v;
                    storeEq (eq);
                }
            };
        };
        connectBand (e.frequency, &OutputEqBand::frequencyHz);
        connectBand (e.gain, &OutputEqBand::gainDb);
        connectBand (e.q, &OutputEqBand::q);
        EqControls::configureSlope (e.slope.slider());
        e.slope.onChange = [this] (double index)
        {
            if (const auto* c = channel())
            {
                auto eq = c->equalizer;
                eq.bands[static_cast<size_t> (band)].slopeDbPerOctave = EqControls::slopeAt (index);
                storeEq (eq);
            }
        };
        e.eqIn.setToggleable (true);
        e.eqIn.onClick = [this]
        {
            if (auto* c = channel())
            {
                auto eq = c->equalizer;
                eq.bypassed = !eq.bypassed;
                storeEq (eq);
            }
        };
    }

    bool eqWindowOpen() const { return eqWindow && eqWindow->isVisible(); }

    void updateWindowButton()
    {
        const auto open = eqWindowOpen();
        zoom.icon = open ? "close" : "openWindow";
        zoom.setTitle (open ? I18n::tr ("studio.consoleCloseEq") : I18n::tr ("studio.consoleOpenEq"));
        zoom.setTooltip (zoom.getTitle());
        if (auto* adapter = skin())
            adapter->applyActionIcon (zoom, owner, hostTarget, "inspector.zoom", "inspector.button", zoom.icon);
        zoom.repaint();
    }

    void closeEqWindow()
    {
        if (!eqWindowOpen()) return;
        eqWindow->panel.editor.plot.cancelGesture();
        eqWindow->setVisible (false);
        updateWindowButton();
    }

    void toggleEqWindow()
    {
        if (eqWindowOpen()) return closeEqWindow();
        if (!eqWindow)
        {
            eqWindow = std::make_unique<EqWindow> (*this);
            if (auto* peer = owner.getPeer(); peer && peer->getNativeHandle())
                eqWindow->addToDesktop();
            eqWindow->place();
        }
        eqWindow->applySkin();
        eqWindow->setVisible (true);
        update();
        if (eqWindow->isOnDesktop()) eqWindow->toFront (true);
    }

    ~Controls()
    {
        eqWindow.reset();
        viewport.setViewedComponent (nullptr, false);
        rackViewport.setViewedComponent (nullptr, false);
    }
    const ConsoleChannelState* channel() const
    {
        const auto& state = player.getConsoleState();
        return state.findChannel (state.selectedChannelId);
    }
    void storeEq (const OutputEqualizer& eq)
    {
        if (auto* c = channel())
            submit (player.setChannelEqualizer (c->id, eq));
    }
    void submit (const juce::Result& r)
    {
        if (r.failed() && owner.onError) owner.onError (r.getErrorMessage());
        update();
    }
    void selectBand (int i)
    {
        if (band == i) return;
        band = i;
        update();
    }
    void showSection (Section& section)
    {
        const bool wasCollapsed = !viewport.isVisible();
        if (&section != &rackHeading) rackOnly = false;
        section.setOpen (true);
        player.setConsoleInspectorExpanded (true);
        update();
        if (wasCollapsed && owner.onExpansionChanged) owner.onExpansionChanged();
        revealSection (section);
    }
    void revealSection (Section& section)
    {
        if (&section == &eqHeading && section.open && eqArea.getHeight() <= viewport.getHeight())
            SkinScrollViewport::revealInViewports (inlineEq.q);
        SkinScrollViewport::revealInViewports (section);
    }
    void setRackOnly (bool rackView)
    {
        inlineEq.plot.cancelGesture();
        rackOnly = rackView;
        if (rackOnly)
        {
            rackHeading.setOpen (true);
            if (selectedInsert != 0) openInRack.addIfNotAlreadyThere (selectedInsert);
        }
        viewport.setViewPosition (0, 0);
        update();
        if (selectedInsert != 0) reveal (selectedInsert);
    }
    bool allExpanded() const
    {
        return std::all_of (rows.begin(), rows.end(), [this] (const auto& row)
        {
            return !row->name.isEnabled() || openInRack.contains (row->name.slotId);
        });
    }
    void reveal (int id)
    {
        for (const auto& row : rows)
            if (row->name.slotId == id)
            {
                SkinScrollViewport::revealInViewports (row->name);
                if (row->editor) SkinScrollViewport::revealInViewports (*row->editor);
                break;
            }
    }
    void openInsert (int id, bool toggle)
    {
        if (indexOfSlot (channel(), id) < 0) return;
        if (!toggle)
        {
            selectedInsert = id;
            if (rackOnly) openInRack.addIfNotAlreadyThere (id);
        }
        else if (rackOnly)
        {
            if (openInRack.contains (id)) openInRack.removeFirstMatchingValue (id);
            else openInRack.addIfNotAlreadyThere (id);
        }
        else selectedInsert = id == selectedInsert ? 0 : id;
        showSection (rackHeading);
        reveal (id);
    }
    void transfer (const ConsoleChannelId& from, int index, const ConsoleChannelId& to, int destinationIndex,
                   PlayerController::InsertTransfer mode)
    {
        if (mode == PlayerController::InsertTransfer::move && from == to && index == destinationIndex) return;
        player.movePluginBetweenChannels (from, index, to, destinationIndex,
            [safe = juce::Component::SafePointer<ConsoleInspectorComponent> (&owner)] (bool ok, const auto& error)
            {
                if (!safe) return;
                if (!ok && safe->onError) safe->onError (error);
                safe->refresh();
            }, mode);
    }
    void showOptions (InsertRow& r)
    {
        const auto* c = channel();
        const auto slot = r.name.slotId;
        const int index = indexOfSlot (c, slot);
        if (index < 0) return;
        juce::PopupMenu menu;
        if (! c->inserts.getSlot (index)->available)
            SkinMenu::add (menu, "reload", 6, I18n::tr ("studio.retry"), ! player.isPresetApplyRunning());
        SkinMenu::add (menu, "replace", 1, I18n::tr ("studio.consoleReplace"), owner.onChooseInsert != nullptr);
        SkinMenu::add (menu, "copy", 5, I18n::tr ("studio.duplicate"), r.name.isEnabled());
        SkinMenu::add (menu, "moveUp", 2, I18n::tr ("library.moveUp"), index > 0);
        SkinMenu::add (menu, "moveDown", 3, I18n::tr ("library.moveDown"), index + 1 < c->inserts.size());
        menu.addSeparator();
        SkinMenu::add (menu, "remove", 4, I18n::tr ("studio.removeLabel"));
        SkinMenu::show (std::move (menu), juce::PopupMenu::Options().withTargetComponent (&r.options),
            [safe = juce::Component::SafePointer<ConsoleInspectorComponent> (&owner), id = c->id, slot,
             anchor = juce::Component::SafePointer<juce::Component> (&r.options)] (int command)
            {
                if (!safe || !command) return;
                auto& panel = *safe->controls;
                auto& controller = panel.player;
                const auto targetIndex = indexOfSlot (controller.getConsoleState().findChannel (id), slot);
                if (targetIndex < 0) return;
                if (command == 6)
                {
                    const auto result = controller.retryPluginInChannel (id, slot);
                    if (result.failed() && safe->onError) safe->onError (result.getErrorMessage());
                    safe->refresh();
                    return;
                }
                if (command == 1)
                {
                    if (anchor && safe->onChooseInsert) safe->onChooseInsert (id, slot, *anchor);
                    return;
                }
                if (command == 5)
                    return panel.transfer (id, targetIndex, id, targetIndex + 1, PlayerController::InsertTransfer::copy);
                const bool ok = command == 4 ? controller.removePluginFromChannel (id, targetIndex)
                    : controller.movePluginInChannel (id, targetIndex, targetIndex + (command == 2 ? -1 : 1));
                if (!ok && safe->onError) safe->onError (controller.getLastStatusMessage());
                safe->refresh();
            });
    }
    void updateEditor (InsertRow& row, const EffectSlotState& slot)
    {
        const bool open = rackOnly ? openInRack.contains (slot.id) : selectedInsert == slot.id;
        const bool show = expanded && open && slot.available && owner.onCreateInsertEditor;
        if (!show || row.name.slotId != slot.id || row.name.channel != displayed)
            row.editor.reset();
        if (show && !row.editor)
        {
            row.editor = owner.onCreateInsertEditor (displayed, slot.id);
            if (row.editor) rack.addAndMakeVisible (*row.editor);
        }
        row.name.opened = row.editor != nullptr;
        row.name.setDescription (row.name.opened ? I18n::tr ("studio.consoleExpanded") : I18n::tr ("studio.consoleCollapsed"));
    }
    void updateRows (const ConsoleChannelState& c)
    {
        const auto count = static_cast<size_t> (c.inserts.size());
        if (!c.inserts.getSlotById (selectedInsert)) selectedInsert = 0;
        for (int i = openInRack.size(); --i >= 0;)
            if (!c.inserts.getSlotById (openInRack[i])) openInRack.remove (i);
        rows.resize (count);
        const ConsolePalette p (owner);
        for (size_t i = 0; i < count; ++i)
        {
            const auto& slot = *c.inserts.getSlot (static_cast<int> (i));
            if (rows[i] == nullptr)
            {
                rows[i] = std::make_unique<InsertRow>();
                auto& r = *rows[i];
                r.number.setInterceptsMouseClicks (false, false);
                r.number.setText (juce::String (static_cast<int> (i) + 1), juce::dontSendNotification);
                r.number.setJustificationType (juce::Justification::centred);
                r.status.setInterceptsMouseClicks (false, false);
                r.status.setJustificationType (juce::Justification::centredRight);
                rack.addAndMakeVisible (r.number);
                rack.addAndMakeVisible (r.status);
                rack.addAndMakeVisible (r.power);
                rack.addAndMakeVisible (r.name);
                rack.addAndMakeVisible (r.window);
                rack.addAndMakeVisible (r.options);
                r.power.setToggleable (true);
                r.name.onClick = [this, &r]
                {
                    const bool doubleClick = std::exchange (r.name.doubleClick, false);
                    if (r.name.clickMods.isPopupMenu()) return showOptions (r);
                    if (r.name.clickMods.isAltDown() || doubleClick || !owner.onCreateInsertEditor)
                        return r.window.onClick();
                    openInsert (r.name.slotId, true);
                };
                r.options.onClick = [this, &r] { showOptions (r); };
                r.window.onClick = [this, &r]
                {
                    if (owner.onOpenInsert) owner.onOpenInsert (r.name.channel, r.name.slotId);
                };
                r.power.onClick = [this, &r]
                {
                    const auto* source = player.getConsoleState().findChannel (r.name.channel);
                    const auto index = indexOfSlot (source, r.name.slotId);
                    if (index >= 0)
                    {
                        if (!player.toggleInsertBypass (r.name.channel, index)
                            && owner.onError)
                            owner.onError (I18n::tr ("studio.couldNotChangeTheInsertBypassState"));
                        owner.refresh();
                    }
                };
                r.name.onDrop = [this, &r] (const ConsoleChannelId& from, int id, PlayerController::InsertTransfer mode)
                {
                    const auto& state = player.getConsoleState();
                    const auto src = indexOfSlot (state.findChannel (from), id);
                    const auto dst = indexOfSlot (state.findChannel (r.name.channel), r.name.slotId);
                    if (src < 0 || dst < 0) return;
                    transfer (from, src, r.name.channel, dst, mode);
                };
            }
            auto& r = *rows[i];
            updateEditor (r, slot);
            r.name.channel = c.id;
            r.window.setEnabled (slot.available);
            r.window.setTitle (I18n::format ("studio.consoleWindowFor", {{ "name", slot.pluginName }}));
            r.options.setTitle (I18n::tr ("studio.insertOptionsFor") + slot.pluginName);
            r.window.setTooltip (r.window.getTitle());
            r.options.setTooltip (r.options.getTitle());
            r.name.slotId = slot.id;
            r.name.pluginIdentifier = slot.pluginIdentifier;
            r.name.setButtonText (slot.pluginName);
            r.name.setTitle (I18n::tr ("studio.open") + slot.pluginName);
            r.name.setEnabled (slot.available);
            const bool bypassed = globalBypass || slot.bypassed;
            const auto format = slot.pluginFormat == "AudioUnit" ? juce::String ("AU") : slot.pluginFormat;
            r.status.setText (!slot.available ? I18n::tr ("studio.unavailableLabel") : slot.bypassed ? I18n::tr ("studio.bypassed") : globalBypass ? I18n::tr ("studio.consoleBypassAll") : format,
                              juce::dontSendNotification);
            juce::StringArray details { slot.pluginName, format };
            details.add (slot.available ? I18n::tr ("studio.consoleInsertHelp")
                                        : I18n::effectError (slot.errorMessage));
            details.removeEmptyStrings();
            r.name.setTooltip (details.joinIntoString (juce::String::fromUTF8 (" · ")));
            r.power.colour = p.plugin (slot.pluginIdentifier);
            r.power.setToggleState (bypassed, juce::dontSendNotification);
            r.power.setTitle (consoleInsertPowerTitle (slot, globalBypass));
            r.power.setTooltip (r.power.getTitle());
        }
    }

    void updateDockMark()
    {
        using Mark = JuceSkinAdapter::ButtonMark;
        const bool open = viewport.isVisible();
        JuceSkinAdapter::setButtonMark (expand, rightDock()
            ? (open ? Mark::hideRightInspector : Mark::showRightInspector)
            : opensOnLeft ? (open ? Mark::hideLeftInspector : Mark::showLeftInspector)
                          : (open ? Mark::hideBottomInspector : Mark::showBottomInspector));
    }

    void update()
    {
        auto* c = channel();
        if (!c) return closeEqWindow();
        const auto& state = player.getConsoleState();
        const bool replaceDraft = displayed != c->id || displayedBand != band
                                  || expanded != state.inspectorExpanded;
        displayedBand = band;
        if (displayed != c->id)
        {
            displayed = c->id;
            selectedInsert = 0;
            openInRack.clear();
            viewport.setViewPosition (0, 0);
            rackViewport.setViewPosition (0, 0);
        }
        expanded = state.inspectorExpanded;
        const auto view = player.getViewState();
        rate = view.audioSampleRate;
        const auto width = consoleChannelWidth (*c, view.outputLayout);
        const auto format = width == 1 ? I18n::tr ("studio.mono") : width == 2 ? I18n::tr ("studio.stereo") : localisedOutputLayoutName (view.outputLayout);
        const auto name = c->kind == ConsoleChannelKind::speaker ? localisedSpeakerName (c->speaker) : consoleChannelDisplayName (*c);
        const auto role = c->kind == ConsoleChannelKind::speaker ? I18n::tr ("studio.speaker")
                        : c->kind == ConsoleChannelKind::master ? I18n::tr ("studio.mix")
                        : c->role == ConsoleBusRole::aux ? I18n::tr ("studio.aux") : I18n::tr ("studio.group");
        const auto separator = juce::String::fromUTF8 (" · ");
        const auto* output = state.findChannel (c->outputRoute.targetChannelId);
        auto target = c->kind == ConsoleChannelKind::master
            ? (view.monitorMode == MonitorMode::speakers ? I18n::tr ("studio.speakers") : (view.monitorMode == MonitorMode::before ? I18n::tr ("studio.hrtfMix") : monitorModeDisplayName (view.monitorMode)))
            : output ? consoleChannelTargetName (state, *output) : juce::String();
        if (c->kind != ConsoleChannelKind::master && output && output->kind != ConsoleChannelKind::master)
            if (const auto* bus = state.findChannel (output->outputRoute.targetChannelId))
                target += juce::String::fromUTF8 (" → ") + consoleChannelTargetName (state, *bus);
        title.setText (c->name.isNotEmpty() ? consoleChannelDisplayName (*c) : name, juce::dontSendNotification);
        destination.setText (target.isEmpty() ? juce::String() : juce::String::fromUTF8 ("→ ") + target, juce::dontSendNotification);
        title.setTooltip (role + separator + name + separator
            + (c->kind == ConsoleChannelKind::virtualBus ? ConsoleLayout::busFormatName (c->busFormat, view.outputLayout) : format)
            + " " + destination.getText());
        add.setTooltip (I18n::format ("studio.consoleInsertTo", {{ "name", name }}));
        preValue.setText (I18n::decimal (c->trimDb, 1) + " dB" + separator + (c->polarityInverted ? I18n::tr ("studio.consolePolarityInverted") : I18n::tr ("studio.consolePolarityNormal")),
                          juce::dontSendNotification);
        rackHeading.setButtonText (I18n::tr ("studio.inserts") + (c->inserts.isEmpty() ? juce::String() : "   " + juce::String (c->inserts.size())));
        pre.setValue (c->trimDb, replaceDraft);
        polarity.setToggleState (c->polarityInverted, juce::dontSendNotification);
        juce::Colour neutralAccent = owner.findColour (juce::Label::textColourId).withMultipliedAlpha (0.55f);
        if (auto* adapter = dynamic_cast<JuceSkinAdapter*> (&owner.getLookAndFeel()))
            neutralAccent = adapter->colourTokenFor (owner, hostTarget, "colors.console.bevel", neutralAccent);
        pre.setAccent (neutralAccent);
        updateEq (inlineEq, c->equalizer, replaceDraft);
        if (eqWindowOpen())
        {
            const auto windowTitle = "EQ" + separator + title.getText();
            eqWindow->setName (windowTitle);
            eqWindow->setTitle (windowTitle);
            updateEq (eqWindow->panel.editor, c->equalizer, replaceDraft);
        }
        globalBypass = player.areAllEffectsBypassed();
        updateRows (*c);
        add.setButtonText (rows.empty() ? "+ " + I18n::tr ("studio.insert") : I18n::tr ("studio.consoleAdd"));
        JuceSkinAdapter::setButtonMark (add, rows.empty() ? JuceSkinAdapter::ButtonMark::none
                                                        : JuceSkinAdapter::ButtonMark::showSection);
        applySkin();
        layout();
        lastRevision = player.getStateRevision();
        lastInsertRevision = player.getEffectChainRevision();
        owner.repaint();
    }

    void updateEq (EqEditor& e, const OutputEqualizer& eq, bool replaceDraft)
    {
        if (replaceDraft) e.plot.cancelGesture();
        const auto separator = juce::String::fromUTF8 (" · ");
        e.plot.setEqualizer (eq, rate);
        e.plot.setSelectedBand (band);
        const auto& b = eq.bands[static_cast<size_t> (band)];
        e.frequency.setValue (b.frequencyHz, replaceDraft);
        e.passFilter = !b.usesGain();
        e.gain.setValue (b.gainDb, replaceDraft);
        e.slope.setValue (EqControls::slopeIndex (b.slopeDbPerOctave), replaceDraft);
        e.q.setValue (b.q, replaceDraft);
        const auto bandAccent = e.plot.bandColour (band);
        for (auto* knob : { &e.frequency, &e.gain, &e.slope, &e.q }) knob->setAccent (bandAccent);
        e.q.setEnabled (b.usesQ());
        e.filterType.setTitle (I18n::tr ("studio.bandFilterType"));
        e.slope.setHelp (I18n::tr ("studio.consoleSlopeHelp"));
        e.eqIn.setTitle (I18n::tr ("studio.bypassEqualizer"));
        e.q.setHelp (b.usesQ() ? I18n::tr ("studio.consoleResonance") : I18n::tr ("studio.consoleFirstOrder"));
        e.eqValue.setTooltip (b.usesGain() ? juce::String() : EqControls::typeName (b.type) + "   " + juce::String (b.slopeDbPerOctave) + " dB/oct");
        const auto hzText = b.frequencyHz >= 1000 ? I18n::decimal (b.frequencyHz / 1000, 2) + " kHz" : juce::String (b.frequencyHz, 0) + " Hz";
        const auto dbText = b.usesGain() ? separator + (b.gainDb > 0 ? "+" : "") + I18n::decimal (b.gainDb, 1) + " dB" : juce::String();
        e.eqValue.setText (eq.bypassed ? I18n::tr ("studio.bypassed") : b.bypassed ? I18n::tr ("studio.consoleBandOff") :
                         hzText + dbText + (b.usesQ() ? separator + "Q " + I18n::decimal (b.q, 2) : juce::String()), juce::dontSendNotification);
        e.filterType.setButtonText (EqControls::abbreviation (b.type));
        e.filterType.setTooltip (I18n::tr ("studio.changeFilterTypeForBand") + juce::String (band + 1));
        for (size_t i = 0; i < e.bands.size(); ++i)
        {
            const auto& filter = eq.bands[i];
            const auto number = juce::String (static_cast<int> (i) + 1);
            const auto hz = filter.frequencyHz;
            const auto label = hz >= 1000.0 ? juce::String (hz / 1000.0, 1).trimCharactersAtEnd ("0").trimCharactersAtEnd (".") + "k"
                                            : juce::String (hz, 0);
            e.bandPower[i].setTitle (I18n::tr ("studio.bypassBand") + number);
            e.bands[i].setTitle (I18n::tr ("studio.band") + number);
            e.bands[i].setButtonText (label);
            const auto tip = I18n::tr ("studio.band") + number + "  " + EqControls::typeName (filter.type) + "  " + juce::String (hz, 0) + " Hz";
            e.bands[i].setTooltip (tip);
            e.bands[i].setToggleState (i == static_cast<size_t> (band), juce::dontSendNotification);
            e.bandPower[i].colour = e.plot.bandColour (static_cast<int> (i));
            e.bandPower[i].setTooltip ((filter.bypassed ? I18n::tr ("studio.enable") : I18n::tr ("studio.bypass")) + tip);
            e.bandPower[i].setToggleState (filter.bypassed, juce::dontSendNotification);
        }
        e.eqIn.colour = ConsolePalette (owner).accentInk;
        e.eqIn.setToggleState (eq.bypassed, juce::dontSendNotification);
        e.eqIn.setTooltip (eq.bypassed ? I18n::tr ("studio.enableEqualizer") : I18n::tr ("studio.bypassEqualizer"));
    }

    JuceSkinAdapter* skin() const { return dynamic_cast<JuceSkinAdapter*> (&owner.getLookAndFeel()); }

    bool paintSurface (juce::Graphics& g, const juce::String& slot, juce::Rectangle<int> bounds,
                       bool selected, const juce::String& key = {}, bool enabled = true) const
    {
        auto* adapter = skin();
        if (bounds.isEmpty() || !adapter || !adapter->hasSlotStyle (owner, hostTarget, slot)) return false;
        SkinRenderContext context;
        context.bounds = bounds.toFloat();
        context.state.enabled = owner.isEnabled() && enabled;
        context.state.selected = selected;
        return adapter->drawCustomSlot (g, owner, hostTarget, slot, hostTarget, context, key);
    }

    int dimension (const char* token, int fallback, int minimum, int maximum) const
    {
        const auto* adapter = skin();
        if (!adapter) return fallback;
        const auto value = adapter->metricTokenFor (owner, hostTarget, token, static_cast<float> (fallback));
        return juce::roundToInt (juce::jlimit (static_cast<float> (minimum), static_cast<float> (maximum), value));
    }

    void applySkin()
    {
        auto* adapter = skin();
        const auto opacity = [&] (const char* token, float fallback)
        {
            return adapter ? juce::jlimit (0.f, 1.f, adapter->metricTokenFor (owner, hostTarget, token, fallback)) : fallback;
        };
        const auto nameAlpha = opacity ("metrics.inspector.bypassNameOpacity", .6f);
        const auto editorAlpha = opacity ("metrics.inspector.bypassEditorOpacity", .55f);
        for (auto& r : rows)
        {
            const auto bypassed = r->power.getToggleState();
            r->name.setAlpha (bypassed && r->name.isEnabled() ? nameAlpha : 1.f);
            if (r->editor) r->editor->setAlpha (bypassed ? editorAlpha : 1.f);
        }
        updateWindowButton();
        const auto bandAlpha = opacity ("metrics.inspector.bypassBandOpacity", .6f);
        const auto disabledAlpha = opacity ("metrics.inspector.disabledGainOpacity", .5f);
        const auto setEqOpacity = [=] (EqEditor& e)
        {
            e.q.setAlpha (e.q.isEnabled() ? 1.f : disabledAlpha);
            for (size_t i = 0; i < e.bands.size(); ++i)
                e.bands[i].setAlpha (e.bandPower[i].getToggleState() ? bandAlpha : 1.f);
        };
        setEqOpacity (inlineEq);
        if (eqWindowOpen()) setEqOpacity (eqWindow->panel.editor);
        if (!adapter) return;

        const auto button = [&] (juce::TextButton& b, const char* slot)
        {
            adapter->applySlotStyle (b, owner, hostTarget, slot, "inspector.button");
        };
        const auto icon = [&] (auto& b, const char* slot, const juce::String& glyph)
        {
            adapter->applyActionIcon (b, owner, hostTarget, slot, "inspector.button", glyph);
        };
        const auto* readout = adapter->hasSlotStyle (owner, hostTarget, "inspector.readout")
                            ? "inspector.readout" : "inspector.label";
        adapter->applySlotStyle (title, owner, hostTarget, "inspector.title", "inspector.label");
        for (auto* label : { &destination, &preValue })
            adapter->applySlotStyle (*label, owner, hostTarget, readout);
        for (auto* heading : { &preHeading, &rackHeading, &eqHeading })
        {
            button (*heading, "inspector.heading");
            heading->hasHeadingStyle = adapter->hasSlotStyle (owner, hostTarget, "inspector.heading");
            heading->setToggleState (heading->hasHeadingStyle && heading->open, juce::dontSendNotification);
        }
        button (channelTab, "inspector.tab");
        button (rackTab, "inspector.tab");
        button (expand, "inspector.expand");
        button (polarity, "inspector.polarity");
        button (add, "inspector.add");
        button (all, "inspector.button");
        icon (dock, "inspector.dock", dock.icon);
        const auto styleEq = [&] (EqEditor& e)
        {
            adapter->applySlotStyle (e.eqValue, owner, hostTarget, readout);
            button (e.filterType, "inspector.filter");
            icon (e.eqIn, "inspector.power", "power");
            for (auto& b : e.bands) button (b, "inspector.band");
            for (auto& power : e.bandPower) icon (power, "inspector.power", "power");
            for (auto* k : { &e.frequency, &e.gain, &e.slope, &e.q })
                k->applySkin (owner, hostTarget, "inspector.knob", "inspector.field", "inspector.label");
        };
        styleEq (inlineEq);
        if (eqWindowOpen()) styleEq (eqWindow->panel.editor);
        for (auto& r : rows)
        {
            adapter->applySlotStyle (r->number, owner, hostTarget, "inspector.insertNumber", readout);
            adapter->applySlotStyle (r->status, owner, hostTarget, "inspector.insertStatus", readout);
            icon (r->power, "inspector.power", "power");
            icon (r->window, "inspector.window", r->window.icon);
            icon (r->options, "inspector.options", r->options.icon);
            button (r->name, "inspector.insertName");
            r->name.hasNameStyle = adapter->hasSlotStyle (owner, hostTarget, "inspector.insertName");
            r->name.setToggleState (r->name.hasNameStyle && r->name.opened, juce::dontSendNotification);
        }
        pre.applySkin (owner, hostTarget, "inspector.knob", "inspector.field", "inspector.label");
    }

    static int bandRows (int width) { return width < outputEqBandCount * 60 ? 2 : 1; }

    void layoutBands (EqEditor& e, juce::Rectangle<int> area)
    {
        const auto columns = e.bands.size() / static_cast<size_t> (bandRows (area.getWidth()));
        juce::Rectangle<int> row;
        const auto cellWidth = dimension ("metrics.inspector.bandWidth", 74, 44, 256);
        const auto powerWidth = dimension ("metrics.inspector.powerWidth", 26, 18, 48);
        for (size_t i = 0; i < e.bands.size(); ++i)
        {
            if (i % columns == 0) row = area.removeFromTop (bandHeight).reduced (0, juce::jmin (3, (bandHeight - 24) / 2));
            auto cell = row.removeFromLeft (row.getWidth() / static_cast<int> (columns - i % columns));
            const auto width = juce::jlimit (0, cellWidth, cell.getWidth() - 2);
            auto group = cell.withSizeKeepingCentre (width, cell.getHeight());
            e.bandPower[i].setBounds (group.removeFromLeft (juce::jmin (powerWidth, group.getWidth() * 2 / 5)));
            e.bands[i].setBounds (group);
        }
    }

    void layoutEq (EqEditor& e, juce::Rectangle<int> area, bool floating)
    {
        auto row = area.removeFromTop (headingHeight).reduced (0, headingHeight < 30 ? 2 : 3);
        if (!floating)
        {
            eqHeading.setBounds (row.removeFromLeft (juce::jmin (eqHeading.preferredWidth(), row.getWidth() / 3)));
            zoom.setBounds (row.removeFromRight (dimension ("metrics.inspector.actionWidth", 24, 20, 40)));
        }
        e.eqIn.setBounds (row.removeFromLeft (dimension ("metrics.inspector.powerWidth", 21, 18, 48)));
        row.removeFromLeft (4);
        const auto open = floating || eqHeading.open;
        if (open) e.filterType.setBounds (row.removeFromRight (54));
        e.eqValue.setBounds (row);
        if (!open) return;
        auto knobs = area.removeFromBottom (knobHeight);
        const auto knobWidth = dimension ("metrics.inspector.knobWidth", 122, 64, 320);
        const int gap = dimension ("metrics.inspector.parameterGap", 4, 0, 12);
        int remaining = 3;
        e.gain.setVisible (!e.passFilter);
        e.slope.setVisible (e.passFilter);
        for (auto* knob : { &e.frequency, &e.middleKnob(), &e.q })
        {
            auto cell = knobs.removeFromLeft ((knobs.getWidth() - (remaining - 1) * gap) / remaining);
            --remaining;
            knobs.removeFromLeft (gap);
            knob->setBounds (cell.withSizeKeepingCentre (juce::jlimit (0, knobWidth, cell.getWidth()), cell.getHeight()));
        }
        layoutBands (e, area.removeFromBottom (bandHeight * bandRows (area.getWidth())));
        e.plot.setBounds (area);
    }

    int rowsHeight() const
    {
        int height = 0;
        for (const auto& row : rows)
            height += rowHeight + rowGap + (row->editor ? editorHeight : 0);
        return juce::jmax (0, height - rowGap);
    }

    void layoutInserts (juce::Rectangle<int> area)
    {
        auto heading = area.removeFromTop (headingHeight).reduced (0, headingHeight < 30 ? 2 : 3);
        const auto actionWidth = dimension ("metrics.inspector.actionWidth", 24, 20, 40);
        dock.setBounds (heading.removeFromRight (actionWidth));
        constexpr int addWidth = 56, allMinimum = 72;
        const int reserved = rackHeading.open && !rows.empty() ? addWidth + (all.isVisible() ? allMinimum : 0) : 0;
        rackHeading.setBounds (heading.removeFromLeft (juce::jlimit (0, rackHeading.preferredWidth(), heading.getWidth() - reserved)));
        if (!rackHeading.open) return;
        area.removeFromBottom (rackPadding);
        if (rows.empty())
        {
            add.setBounds (rackOnly ? area.removeFromTop (emptyHeight) : area);
            return;
        }
        add.setBounds (heading.removeFromRight (addWidth));
        if (all.isVisible())
        {
            all.setTitle (allExpanded() ? I18n::tr ("studio.consoleCollapseAll") : I18n::tr ("studio.consoleExpandAll"));
            all.setButtonText (all.getTitle());
            all.setBounds (heading.removeFromRight (88));
        }
        rackViewport.setBounds (area);
        const int height = rowsHeight();
        const int width = area.getWidth() - (height > area.getHeight() ? rackViewport.getScrollBarThickness() : 0);
        rack.setSize (width, height);
        const auto inset = dimension ("metrics.inspector.insertInset", 4, 0, 12);
        const auto editorInset = dimension ("metrics.inspector.editorInset", 6, 0, 16);
        const auto numberWidth = dimension ("metrics.inspector.numberWidth", 17, 14, 48);
        const auto powerWidth = dimension ("metrics.inspector.powerWidth", 18, 18, 48);
        const auto iconWidth = dimension ("metrics.inspector.actionWidth", 23, 20, 40);
        const auto statusWidth = dimension ("metrics.inspector.statusWidth", 34, 26, 140);
        const auto extendedWidth = dimension ("metrics.inspector.extendedStatusWidth", 67, 32, 180);
        constexpr int minimumName = 48, minimumStatus = 32, actionGap = 3;
        constexpr int rightColumns = minimumName + minimumStatus + actionGap;
        const auto available = [] (int requested, int remaining, int reserve)
        {
            return juce::jlimit (0, requested, remaining - reserve);
        };
        // Keep the name reachable even when a skin requests wide action columns.
        const auto lineWidth = width - inset * 2;
        const auto number = available (numberWidth, lineWidth, 18 + 2 * 20 + rightColumns);
        const auto power = available (powerWidth, lineWidth - number, 2 * 20 + rightColumns);
        const auto action = available (iconWidth * 2, lineWidth - number - power, rightColumns) / 2;
        int y = 0;
        for (auto& r : rows)
        {
            const int total = rowHeight + (r->editor ? editorHeight : 0);
            r->bounds = { 0, y, width, total };
            auto line = r->bounds.withHeight (rowHeight).reduced (inset, 1);
            r->number.setBounds (line.removeFromLeft (number));
            r->power.setBounds (line.removeFromLeft (power));
            r->options.setBounds (line.removeFromRight (action));
            r->window.setBounds (line.removeFromRight (action));
            const bool extended = r->status.getText().length() > 6;
            line.removeFromRight (actionGap);
            r->status.setBounds (line.removeFromRight (available (extended ? extendedWidth : statusWidth, line.getWidth(), minimumName)));
            r->name.setBounds (line);
            if (r->editor)
                r->editor->setBounds (r->bounds.withTrimmedTop (rowHeight).reduced (editorInset, 2));
            y += total + rowGap;
        }
        rack.repaint();
    }

    bool rightDock() const
    {
        return owner.getProperties()[JuceSkinAdapter::presentationProperty].toString() == "rightDock";
    }

    void layoutHeader (juce::Rectangle<int> header, bool visible, bool rail)
    {
        header = header.withSizeKeepingCentre (header.getWidth(), juce::jmax (0, header.getHeight() - 4));
        expand.setTitle (visible ? I18n::tr ("studio.hideChannelInspector") : I18n::tr ("studio.showChannelInspector"));
        expand.setTooltip (expand.getTitle());
        expand.setBounds (rail ? header : header.removeFromLeft (26));
        updateDockMark();
        title.setVisible (!rail);
        destination.setVisible (!rail);
        channelTab.setVisible (visible);
        rackTab.setVisible (visible);
        tabs = {};
        if (rail) return;
        if (visible)
        {
            const auto tabsWidth = dimension ("metrics.inspector.tabsWidth", 120, 96, 320);
            tabs = header.removeFromRight (juce::jmin (tabsWidth, header.getWidth() / 2));
            auto buttons = tabs.reduced (dimension ("metrics.inspector.tabsInset", 2, 0, 4));
            channelTab.setBounds (buttons.removeFromLeft (buttons.getWidth() * 56 / 100));
            rackTab.setBounds (buttons);
            channelTab.setToggleState (!rackOnly, juce::dontSendNotification);
            rackTab.setToggleState (rackOnly, juce::dontSendNotification);
        }
        auto font = title.getFont();
        int inset = 7;
        if (auto* adapter = skin())
            if (auto style = adapter->textStyleFor (title, SkinRenderTarget::label, {}))
            {
                font = style->font;
                inset = juce::jmax (inset, juce::roundToInt (style->horizontalInset) + 2);
            }
        const auto titleWidth = juce::GlyphArrangement::getStringWidthInt (font, title.getText()) + inset;
        title.setBounds (header.removeFromLeft (juce::jmin (titleWidth, header.getWidth() * 3 / 5)));
        destination.setBounds (header);
    }

    void publishSelection()
    {
        juce::Array<int> editing;
        if (rackViewport.isVisible())
            for (const auto& row : rows)
                if (row->editor) editing.add (row->name.slotId);
        if (editing == visibleEditors && (editing.isEmpty() || editingChannel == displayed)) return;
        visibleEditors.swapWith (editing);
        editingChannel = displayed;
        if (owner.onInsertSelectionChanged) owner.onInsertSelectionChanged();
    }

    void layout()
    {
        const bool rail = rightDock() && owner.getWidth() <= 36;
        const bool visible = expanded && !rail;
        const bool small = owner.getHeight() < 600;
        const bool compact = rightDock() && owner.getHeight() < 540;
        auto area = owner.getLocalBounds();
        viewport.setVisible (visible);
        const auto toolbar = dimension ("metrics.inspector.toolbarHeight", ConsoleLayout::toolbarHeight, 32, 80);
        layoutHeader (area.removeFromTop (toolbar), visible, rail);

        const bool showPre = visible && !rackOnly;
        const bool showRack = visible;
        const bool showEq = visible && !rackOnly;
        preHeading.setVisible (showPre);
        pre.setVisible (showPre && preHeading.open);
        polarity.setVisible (pre.isVisible());
        preValue.setVisible (showPre && !preHeading.open);
        rackHeading.setVisible (showRack);
        dock.setVisible (showRack);
        add.setVisible (showRack && rackHeading.open);
        rackViewport.setVisible (add.isVisible() && !rows.empty());
        all.setVisible (add.isVisible() && rackOnly && rows.size() > 1 && owner.onCreateInsertEditor);
        publishSelection();
        eqHeading.setVisible (showEq);
        auto& e = inlineEq;
        e.eqIn.setVisible (showEq);
        e.eqValue.setVisible (showEq);
        zoom.setVisible (showEq);
        for (auto* c : std::array<juce::Component*, 4> { &e.plot, &e.frequency, &e.q, &e.filterType })
            c->setVisible (showEq && eqHeading.open);
        if (!e.plot.isVisible())
        {
            e.gain.setVisible (false);
            e.slope.setVisible (false);
        }
        for (auto& bandButton : e.bands) bandButton.setVisible (e.plot.isVisible());
        for (auto& power : e.bandPower) power.setVisible (e.plot.isVisible());

        headingHeight = dimension ("metrics.inspector.headingHeight", compact ? 28 : small ? 34 : 38, 28, 80);
        rowHeight = dimension ("metrics.inspector.rowHeight", compact ? 26 : small ? 28 : 30, 26, 100);
        const int editorDefault = rackOnly ? (compact ? 74 : small ? 84 : 88) : (compact ? 56 : small ? 58 : 60);
        editorHeight = dimension ("metrics.inspector.editorHeight", editorDefault, 54, 320);
        rowGap = dimension ("metrics.inspector.rowGap", compact ? 2 : 3, 0, 48);
        bandHeight = dimension ("metrics.inspector.bandHeight", compact ? 26 : 32, 26, 80);
        knobHeight = dimension ("metrics.inspector.knobHeight", compact ? 40 : 46, 40, 160);
        if (eqWindowOpen()) eqWindow->panel.resized();
        if (!visible) return;

        rackPadding = dimension ("metrics.inspector.rackPadding", compact ? 4 : 8, 0, 48);
        emptyHeight = dimension ("metrics.inspector.emptyHeight", 44, 28, 120);
        const auto gap = dimension ("metrics.inspector.moduleGap", compact ? 4 : 6, 0, 48);
        const auto inset = dimension ("metrics.inspector.moduleInset", 10, 0, 16);
        if (rightDock()) area.removeFromBottom (8);
        area = area.reduced (dimension ("metrics.inspector.contentInset", 0, 0, 12));
        viewport.setBounds (area);
        const auto preampHeight = dimension ("metrics.inspector.preampHeight", compact ? 40 : small ? 42 : 46, 40, 160);
        const int preHeight = showPre ? headingHeight + (preHeading.open ? preampHeight : 0) : 0;
        const int plotHeight = dimension ("metrics.inspector.plotHeight", compact ? 80 : small ? 160 : 184, 80, 800);
        const int bandsHeight = bandHeight * bandRows (area.getWidth() - 2 * inset - viewport.getScrollBarThickness());
        const int eqMin = showEq ? headingHeight + (eqHeading.open ? plotHeight + knobHeight + bandsHeight : 0) : 0;
        const int spaces = showPre ? gap * 2 : 0;
        const int rackSpace = area.getHeight() - preHeight - eqMin - spaces;
        int rackHeight = showRack ? headingHeight : 0;
        if (showRack && rackHeading.open)
        {
            // The first insert opens its editor immediately. Reserve the same space before it loads.
            const auto firstSlot = rowHeight + (owner.onCreateInsertEditor ? editorHeight : 0);
            const auto visibleSlots = juce::jlimit (1, 3, static_cast<int> (rows.size()));
            const auto slotsHeight = firstSlot + (visibleSlots - 1) * (rowHeight + rowGap);
            const auto minimum = headingHeight + juce::jmax (emptyHeight, slotsHeight) + rackPadding;
            const auto preferred = juce::jmax (minimum, headingHeight + rowsHeight() + rackPadding);
            rackHeight = rackOnly ? juce::jmax (minimum, rackSpace)
                                  : juce::jmin (preferred, juce::jmax (minimum, rackSpace));
            // Give the EQ any space left over after the last complete slot.
            if (! rackOnly && rackHeight < preferred)
            {
                int used = headingHeight + rackPadding, rackHeightForRows = 0;
                for (const auto& row : rows)
                {
                    const int bottom = used + rowHeight + (row->editor ? editorHeight : 0);
                    if (bottom > rackHeight) break;
                    if (bottom >= minimum) rackHeightForRows = bottom;
                    used = bottom + rowGap;
                }
                if (rackHeightForRows > 0) rackHeight = rackHeightForRows;
            }
        }
        const int required = preHeight + rackHeight + eqMin + spaces;
        const int plotFlex = showEq && eqHeading.open && rows.size() > 1 ? plotHeight - 80 : 0;
        const int height = juce::jmax (area.getHeight(), required - plotFlex);
        body.setSize (area.getWidth() - (height > area.getHeight() ? viewport.getScrollBarThickness() : 0), height);
        auto sections = body.getLocalBounds();
        preArea = sections.removeFromTop (preHeight);
        if (showPre)
        {
            auto input = preArea.reduced (inset, 0);
            auto header = input.removeFromTop (headingHeight).reduced (0, headingHeight < 30 ? 2 : 3);
            preHeading.setBounds (header.removeFromLeft (juce::jmin (preHeading.preferredWidth(), header.getWidth() / 3)));
            preValue.setBounds (header);
            if (preHeading.open)
            {
                auto phase = input.removeFromRight (input.getWidth() / 2);
                polarity.setBounds (phase.withSizeKeepingCentre (juce::jmin (96, phase.getWidth()), 28));
                pre.setBounds (input.withSizeKeepingCentre (juce::jmin (116, input.getWidth()), input.getHeight()));
            }
            sections.removeFromTop (gap);
        }
        rackArea = sections.removeFromTop (rackHeight);
        if (showRack) layoutInserts (rackArea.reduced (inset, 0));
        if (showPre) sections.removeFromTop (gap);
        eqArea = !showEq ? juce::Rectangle<int>() : eqHeading.open ? sections : sections.removeFromTop (headingHeight);
        if (showEq) layoutEq (inlineEq, eqArea.reduced (inset, 0), false);
        body.repaint();
        owner.repaint();
    }
};

ConsoleInspectorComponent::ConsoleInspectorComponent (PlayerController& player)
    : controls (std::make_unique<Controls> (*this, player))
{
    I18n::bind (*this, [this]
    {
        setTitle (I18n::tr ("studio.channelInspector"));
        controls->refreshLanguage();
    });
}
ConsoleInspectorComponent::~ConsoleInspectorComponent() = default;
void ConsoleInspectorComponent::refresh()
{
    if (controls->lastRevision != controls->player.getStateRevision()
        || controls->globalBypass != controls->player.areAllEffectsBypassed()
        || controls->lastInsertRevision != controls->player.getEffectChainRevision())
        controls->update();
}
void ConsoleInspectorComponent::setOpensOnLeft (bool left)
{
    controls->opensOnLeft = left;
    controls->updateDockMark();
}
void ConsoleInspectorComponent::closeEqualizerWindow() { controls->closeEqWindow(); }
void ConsoleInspectorComponent::showEqualizer() { controls->showSection (controls->eqHeading); }
void ConsoleInspectorComponent::showInserts()
{
    controls->setRackOnly (true);
    controls->showSection (controls->rackHeading);
}
void ConsoleInspectorComponent::showPreamp() { controls->showSection (controls->preHeading); }
void ConsoleInspectorComponent::revealInsert (int slotId)
{
    if (controls->viewport.isVisible()) editInsert (slotId);
}
void ConsoleInspectorComponent::editInsert (int slotId)
{
    refresh();
    controls->openInsert (slotId, false);
}
bool ConsoleInspectorComponent::isEditingInsert (const ConsoleChannelId& id, int slotId) const
{
    return isVisible() && controls->editingChannel == id && controls->visibleEditors.contains (slotId);
}
void ConsoleInspectorComponent::resized()
{
    if (!controls) return;
    // The layout host can rebind a style at unchanged bounds.
    controls->applySkin();
    for (auto& row : controls->rows)
        if (row->editor) row->editor->lookAndFeelChanged();
    controls->layout();
}
void ConsoleInspectorComponent::lookAndFeelChanged()
{
    if (!controls) return;
    if (controls->eqWindowOpen()) controls->eqWindow->applySkin();
    controls->update();
}
void ConsoleInspectorComponent::paint (juce::Graphics& g)
{
    if (auto* adapter = controls->skin())
        adapter->drawCustomComponent (g, *this, hostTarget, {});
    if (controls->tabs.isEmpty() || controls->paintSurface (g, "inspector.tabs", controls->tabs, controls->rackOnly))
        return;
    const ConsolePalette p (*this);
    g.setColour (p.sink);
    g.fillRoundedRectangle (controls->tabs.toFloat(), 6.f);
}

void ConsoleInspectorComponent::Controls::Body::paint (juce::Graphics& g)
{
    const ConsolePalette p (controls.owner);
    if (auto* adapter = controls.skin(); adapter && !adapter->slotUsesOwnerStyle (controls.owner, hostTarget, "inspector.surface"))
        controls.paintSurface (g, "inspector.surface", getLocalBounds(), controls.rackOnly);
    const auto panel = [&] (const char* slot, juce::Rectangle<int> area, bool open)
    {
        if (area.isEmpty() || controls.paintSurface (g, slot, area, open)) return;
        g.setColour (p.panel);
        const auto radius = ConsoleLayout::StripMetrics (controls.owner).panelRadius();
        g.fillRoundedRectangle (area.toFloat(), radius);
        if (!p.dark)
        {
            g.setColour (p.hair);
            g.drawRoundedRectangle (area.toFloat().reduced (.5f), radius, 1.f);
        }
    };
    panel ("inspector.preamp", controls.preArea, controls.preHeading.open);
    panel ("inspector.inserts", controls.rackArea, controls.rackHeading.open);
    panel ("inspector.equalizer", controls.eqArea, controls.eqHeading.open);
    const auto* adapter = controls.skin();
    if (controls.polarity.isVisible() && !(adapter && adapter->hasSlotStyle (controls.owner, hostTarget, "inspector.polarity")))
    {
        g.setColour (p.lift);
        g.fillRoundedRectangle (controls.polarity.getBounds().toFloat(), 5.f);
    }
    if (controls.rows.empty() && controls.add.isVisible()
        && !(adapter && adapter->hasSlotStyle (controls.owner, hostTarget, "inspector.add")))
    {
        const auto slot = controls.add.getBounds().toFloat();
        g.setColour (p.well);
        g.fillRoundedRectangle (slot, 6.f);
        g.setColour (p.hair);
        g.drawRoundedRectangle (slot.reduced (.5f), 6.f, 1.f);
    }
}
