#include "ConsoleInspectorComponent.h"
#include "ConsoleKnob.h"
#include "ConsoleLayout.h"
#include "ConsolePalette.h"
#include "skin/PlayerComponentCatalog.h"
#include "EqControls.h"
#include "InteractiveEqDisplay.h"
#include "JuceSkinAdapter.h"
#include "SkinScrollViewport.h"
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

class InspectorReadout final : public juce::Label
{
public:
    void paint (juce::Graphics& g) override
    {
        const ConsolePalette palette (*this);
        auto* skin = dynamic_cast<JuceSkinAdapter*> (&getLookAndFeel());
        if (!skin || palette.ink3.isTransparent()) return juce::Label::paint (g);
        g.setFont (skin->fontForTokens (*this, SkinRenderTarget::label, "fonts.workspaceControl", "metrics.textCaption", getFont()));
        g.setColour (palette.ink3);
        g.drawText (getText(), getLocalBounds(), getJustificationType(), true);
    }
};

class GlyphButton final : public juce::TextButton
{
public:
    explicit GlyphButton (const char* glyph) : icon (glyph) {}
    void paintButton (juce::Graphics& g, bool over, bool down) override
    {
        juce::TextButton::paintButton (g, over, down);
        const ConsolePalette p (*this);
        g.setColour ((over || down ? p.ink : p.ink3).withMultipliedAlpha (isEnabled() ? 1.f : .4f));
        const auto centre = getLocalBounds().toFloat().getCentre();
        const auto transform = juce::AffineTransform::scale (.625f).translated (centre.x - 7.5f, centre.y - 7.5f);
        if (const auto path = PlayerComponentCatalog::fallbackIconPath (icon))
            g.strokePath (*path, juce::PathStrokeType (1.2f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded), transform);
    }
    juce::String icon;
};

class PowerDot final : public juce::TextButton
{
public:
    juce::Colour colour;
    void paintButton (juce::Graphics& g, bool over, bool down) override
    {
        const ConsolePalette p (*this);
        const auto bounds = getLocalBounds().toFloat();
        const auto dot = bounds.withSizeKeepingCentre (6.5f, 6.5f);
        g.setColour ((getToggleState() ? p.ink3 : colour).withMultipliedAlpha (isEnabled() ? 1.f : .45f));
        if (over || down)
        {
            if (const auto glyph = PlayerComponentCatalog::fallbackIconPath ("power"))
                g.strokePath (*glyph, juce::PathStrokeType (1.5f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded),
                              juce::AffineTransform::scale (.6f).translated (bounds.getCentreX() - 7.2f, bounds.getCentreY() - 7.2f));
        }
        else if (getToggleState()) g.drawEllipse (dot.reduced (.55f), 1.35f);
        else g.fillEllipse (dot);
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
    int slotId = 0;
    bool opened = false;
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
        const ConsolePalette p (*this);
        auto font = getLookAndFeel().getTextButtonFont (*this, getHeight());
        if (auto* adapter = dynamic_cast<JuceSkinAdapter*> (&getLookAndFeel()))
            font = adapter->fontForTokens (*this, SkinRenderTarget::textButton, "fonts.workspaceSemibold", "metrics.textBody", font);
        auto text = getLocalBounds().reduced (2, 0);
        text.setWidth (juce::jlimit (0, juce::jmax (0, text.getWidth() - 14),
                                    juce::GlyphArrangement::getStringWidthInt (font, getButtonText()) + 2));
        g.setColour (isEnabled() ? p.ink : p.ink3);
        g.setFont (font);
        g.drawText (getButtonText(), text, juce::Justification::centredLeft, true);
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
        explicit Section (const juce::String& label) : juce::TextButton (label) { setTitle (label); }
        void setOpen (bool next)
        {
            open = next;
            setTooltip ((open ? juce::String ("Collapse ") : juce::String ("Expand ")) + getTitle());
            setDescription (open ? "Expanded" : "Collapsed");
            using Mark = JuceSkinAdapter::ButtonMark;
            JuceSkinAdapter::setButtonMark (*this, open ? Mark::sectionExpanded : Mark::sectionCollapsed);
        }
        int preferredWidth()
        {
            auto font = getLookAndFeel().getTextButtonFont (*this, 28);
            if (auto* skin = dynamic_cast<JuceSkinAdapter*> (&getLookAndFeel()))
                if (const auto style = skin->textStyleFor (*this, SkinRenderTarget::textButton, {}))
                    font = style->font;
            return 28 + juce::GlyphArrangement::getStringWidthInt (font, getButtonText());
        }
        bool open = true;
    };
    struct Body final : juce::Component
    {
        explicit Body (Controls& c) : controls (c) {}
        void paint (juce::Graphics&) override;
        Controls& controls;
    };
    static constexpr int gap = 6, bandHeight = 32, knobHeight = 46;
    int headingHeight = 38, rowHeight = 30, editorHeight = 88;
    bool rackOnly = false, plotOnly = false;
    SkinScrollViewport viewport { "Channel strip modules" };
    Body body { *this };
    juce::Label title;
    InspectorReadout destination, preValue, eqValue;
    juce::TextButton channelTab { "Channel" }, rackTab { "Rack" }, all;
    GlyphButton zoom { "expandPlot" };
    Section preHeading { "Preamp" }, rackHeading { "Inserts" }, eqHeading { "Equalizer" };
    juce::TextButton expand;
    juce::TextButton polarity { juce::String::fromUTF8 ("Ø  Phase") }, filterType;
    PowerDot eqIn;
    juce::TextButton add { "Add" };
    GlyphButton dock { "externalLink" };
    ConsoleKnob pre { "Trim", -24, 12, 0, ConsoleKnob::Scale::bipolar, "dB", 1 };
    ConsoleKnob frequency { "Freq", 20, 20000, 1000, ConsoleKnob::Scale::logarithmic, "Hz", 0 };
    ConsoleKnob gain { "Gain", -18, 18, 0, ConsoleKnob::Scale::bipolar, "dB", 1 };
    ConsoleKnob q { "Q", 0.1, 10, 0.707, ConsoleKnob::Scale::logarithmic, {}, 2 };
    InteractiveEqDisplay plot;
    std::array<juce::TextButton, 5> bands;
    std::array<PowerDot, 5> bandPower;
    SkinScrollViewport rackViewport { "Channel inserts" };
    struct InsertRow
    {
        InspectorReadout number, status;
        PowerDot power;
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
                if (r->power.getToggleState())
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

    Controls (ConsoleInspectorComponent& o, PlayerController& p) : owner (o), player (p)
    {
        int order = 1;
        for (auto* part : std::array<juce::Component*, 6> { &expand, &title, &destination, &channelTab, &rackTab, &viewport })
        {
            owner.addAndMakeVisible (part);
            part->setExplicitFocusOrder (order++);
        }
        viewport.setTitle ("Channel strip modules");
        viewport.setViewedComponent (&body, false);
        viewport.setScrollBarsShown (true, false);
        viewport.setScrollBarThickness (8);
        juce::Component* components[] = { &preHeading, &pre, &polarity, &preValue, &rackHeading, &add,
            &all, &dock, &rackViewport, &eqHeading, &eqIn, &eqValue, &filterType, &zoom, &plot, &frequency, &gain, &q };
        for (auto* c : components) { body.addAndMakeVisible (c); c->setExplicitFocusOrder (order++); }
        rackViewport.setViewedComponent (&rack, false);
        rackViewport.setScrollBarsShown (true, false);
        rackViewport.setScrollBarThickness (8);
        viewport.watchNestedViewports();
        for (auto* label : { &eqValue, &destination })
            label->setInterceptsMouseClicks (false, false);
        preHeading.setButtonText ("Pre");
        eqHeading.setButtonText ("EQ");
        channelTab.setTitle ("Channel");
        rackTab.setTitle ("Rack");
        channelTab.setTooltip ("Channel strip and EQ");
        rackTab.setTooltip ("Open multiple insert editors in the effects rack");
        channelTab.onClick = [this] { setMode (false, false); };
        rackTab.onClick = [this] { setMode (true, false); };
        zoom.onClick = [this] { setMode (false, !plotOnly); };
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
                plot.cancelGesture();
                if (plotOnly) return setMode (false, false);
                section->setOpen (!section->open);
                layout();
                SkinScrollViewport::revealInViewports (*section);
            };
        }
        JuceSkinAdapter::setButtonMark (add, JuceSkinAdapter::ButtonMark::showSection);
        add.setTitle ("Add insert");
        dock.setTitle ("Open Effects");
        dock.setTooltip ("Open the full Effects workspace");
        rackViewport.setTitle ("Channel inserts");
        JuceSkinAdapter::setButtonMark (filterType, JuceSkinAdapter::ButtonMark::menu);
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
        polarity.setTitle ("Invert polarity");
        polarity.setToggleable (true);
        polarity.onClick = [this]
        {
            if (auto* c = channel())
                submit (player.setChannelPre (c->id, c->trimDb, !c->polarityInverted));
        };
        filterType.setTitle ("Band filter type");
        filterType.onClick = [this]
        {
            const auto* c = channel();
            if (!c) return;
            const auto index = static_cast<size_t> (band);
            EqControls::showTypeMenu (filterType, c->equalizer.bands[index].type,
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
        for (size_t i = 0; i < bands.size(); ++i)
        {
            auto& power = bandPower[i];
            power.setTitle ("Bypass band " + juce::String (static_cast<int> (i) + 1));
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
            body.addAndMakeVisible (power);
            auto& b = bands[i];
            b.setRadioGroupId (2);
            b.setExplicitFocusOrder (order++);
            b.onClick = [this, i] { selectBand (static_cast<int> (i)); };
            body.addAndMakeVisible (b);
        }
        plot.applySkin (owner, hostTarget, "inspector.plot");
        plot.onSelect = [this] (int i) { selectBand (i); };
        plot.onEdit = [this] (const auto& eq) { storeEq (eq); };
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
        connectBand (frequency, &OutputEqBand::frequencyHz);
        connectBand (gain, &OutputEqBand::gainDb);
        connectBand (q, &OutputEqBand::q);
        eqIn.setTitle ("Bypass equalizer");
        eqIn.setToggleable (true);
        eqIn.onClick = [this]
        {
            if (auto* c = channel())
            {
                auto eq = c->equalizer;
                eq.bypassed = !eq.bypassed;
                storeEq (eq);
            }
        };
        add.onClick = [this] { if (owner.onAddInsert) owner.onAddInsert (displayed); };
        dock.onClick = [this] { if (owner.onOpenEffects) owner.onOpenEffects(); };
    }

    ~Controls()
    {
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
        if (&section != &eqHeading) plotOnly = false;
        section.setOpen (true);
        player.setConsoleInspectorExpanded (true);
        update();
        if (wasCollapsed && owner.onExpansionChanged) owner.onExpansionChanged();
        SkinScrollViewport::revealInViewports (section);
    }
    void setMode (bool rackView, bool enlarged)
    {
        plot.cancelGesture();
        rackOnly = rackView;
        plotOnly = enlarged;
        if (rackOnly)
        {
            rackHeading.setOpen (true);
            if (selectedInsert != 0) openInRack.addIfNotAlreadyThere (selectedInsert);
        }
        if (plotOnly) eqHeading.setOpen (true);
        viewport.setViewPosition (0, 0);
        update();
        if (selectedInsert != 0 && !plotOnly) reveal (selectedInsert);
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
            menu.addItem (6, "Retry", ! player.isPresetApplyRunning());
        menu.addItem (1, juce::String::fromUTF8 ("Replace…"), owner.onReplaceInsert != nullptr);
        menu.addItem (5, "Duplicate", r.name.isEnabled());
        menu.addItem (2, "Move up", index > 0);
        menu.addItem (3, "Move down", index + 1 < c->inserts.size());
        menu.addSeparator();
        menu.addItem (4, "Remove");
        SkinMenu::show (std::move (menu), juce::PopupMenu::Options().withTargetComponent (&r.options),
            [safe = juce::Component::SafePointer<ConsoleInspectorComponent> (&owner), id = c->id, slot] (int command)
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
                    if (safe->onReplaceInsert) safe->onReplaceInsert (id, slot);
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
        const bool show = expanded && !plotOnly && open && slot.available && owner.onCreateInsertEditor;
        if (!show || row.name.slotId != slot.id || row.name.channel != displayed)
            row.editor.reset();
        if (show && !row.editor)
        {
            row.editor = owner.onCreateInsertEditor (displayed, slot.id);
            if (row.editor) rack.addAndMakeVisible (*row.editor);
        }
        if (row.editor) row.editor->setAlpha (globalBypass || slot.bypassed ? .55f : 1.f);
        row.name.opened = row.editor != nullptr;
        row.name.setDescription (row.name.opened ? "Expanded" : "Collapsed");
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
                            owner.onError ("Could not change the insert bypass state.");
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
            r.window.setTitle ("Open window for " + slot.pluginName);
            r.options.setTitle ("Insert options for " + slot.pluginName);
            r.window.setTooltip (r.window.getTitle());
            r.options.setTooltip (r.options.getTitle());
            r.name.slotId = slot.id;
            r.name.setButtonText (slot.pluginName);
            r.name.setTitle ("Open " + slot.pluginName);
            r.name.setEnabled (slot.available);
            const bool bypassed = globalBypass || slot.bypassed;
            r.name.setAlpha (bypassed && slot.available ? 0.6f : 1.0f);
            const auto format = slot.pluginFormat == "AudioUnit" ? juce::String ("AU") : slot.pluginFormat;
            r.status.setText (!slot.available ? "Unavailable" : slot.bypassed ? "Bypassed" : globalBypass ? "Bypass all" : format,
                              juce::dontSendNotification);
            juce::StringArray details { slot.pluginName, format };
            details.add (slot.available ? "Click for parameters, double-click for a window, drag to move or Option-drag to copy"
                                        : slot.errorMessage);
            details.removeEmptyStrings();
            r.name.setTooltip (details.joinIntoString (juce::String::fromUTF8 (" · ")));
            r.power.colour = p.plugin (slot.pluginIdentifier);
            r.power.setToggleState (bypassed, juce::dontSendNotification);
            r.power.setTitle ((bypassed ? "Enable " : "Bypass ") + slot.pluginName);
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
        if (!c) return;
        const auto& state = player.getConsoleState();
        const bool replaceDraft = displayed != c->id || displayedBand != band
                                  || expanded != state.inspectorExpanded;
        if (replaceDraft) plot.cancelGesture();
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
        const auto format = width == 1 ? "Mono" : width == 2 ? "Stereo" : outputLayoutDisplayName (view.outputLayout);
        const auto name = c->kind == ConsoleChannelKind::speaker ? juce::AudioChannelSet::getChannelTypeName (c->speaker) : c->name;
        const auto role = c->kind == ConsoleChannelKind::speaker ? "Speaker"
                        : c->kind == ConsoleChannelKind::master ? "Mix"
                        : c->role == ConsoleBusRole::aux ? "Aux" : "Group";
        const auto separator = juce::String::fromUTF8 (" · ");
        const auto* output = state.findChannel (c->outputRoute.targetChannelId);
        auto target = c->kind == ConsoleChannelKind::master
            ? (view.monitorMode == MonitorMode::speakers ? juce::String ("Speakers") : monitorModeDisplayName (view.monitorMode))
            : output ? output->name : juce::String();
        if (c->kind != ConsoleChannelKind::master && output && output->kind != ConsoleChannelKind::master)
            if (const auto* bus = state.findChannel (output->outputRoute.targetChannelId))
                target += juce::String::fromUTF8 (" → ") + bus->name;
        title.setText (c->name.isNotEmpty() ? c->name : name, juce::dontSendNotification);
        destination.setText (target.isEmpty() ? juce::String() : juce::String::fromUTF8 ("→ ") + target, juce::dontSendNotification);
        title.setTooltip (role + separator + name + separator + format + " " + destination.getText());
        add.setTooltip ("Add insert to " + name + " after input trim and before EQ");
        preValue.setText (juce::String (c->trimDb, 1) + " dB" + (c->polarityInverted ? separator + "Inverted" : juce::String()),
                          juce::dontSendNotification);
        rackHeading.setButtonText (c->inserts.isEmpty() ? juce::String ("Inserts") : "Inserts   " + juce::String (c->inserts.size()));
        pre.setValue (c->trimDb, replaceDraft);
        polarity.setToggleState (c->polarityInverted, juce::dontSendNotification);
        const auto& eq = c->equalizer;
        plot.setEqualizer (eq, rate);
        plot.setSelectedBand (band);
        const auto& b = eq.bands[static_cast<size_t> (band)];
        frequency.setValue (b.frequencyHz, replaceDraft);
        gain.setValue (b.gainDb, replaceDraft);
        q.setValue (b.q, replaceDraft);
        const auto bandAccent = plot.bandColour (band);
        for (auto* knob : { &frequency, &gain, &q }) knob->setAccent (bandAccent);
        juce::Colour neutralAccent = owner.findColour (juce::Label::textColourId).withMultipliedAlpha (0.55f);
        if (auto* adapter = dynamic_cast<JuceSkinAdapter*> (&owner.getLookAndFeel()))
            neutralAccent = adapter->colourTokenFor (owner, hostTarget, "colors.console.bevel", neutralAccent);
        pre.setAccent (neutralAccent);
        gain.setEnabled (b.usesGain());
        gain.setAlpha (b.usesGain() ? 1.0f : 0.5f);
        const auto hzText = b.frequencyHz >= 1000 ? juce::String (b.frequencyHz / 1000, 2) + " kHz" : juce::String (b.frequencyHz, 0) + " Hz";
        const auto dbText = b.usesGain() ? separator + (b.gainDb > 0 ? "+" : "") + juce::String (b.gainDb, 1) + " dB" : juce::String();
        eqValue.setText (eq.bypassed ? "Bypassed" : b.bypassed ? "Band off" :
                         hzText + dbText + separator + "Q " + juce::String (b.q, 2), juce::dontSendNotification);
        filterType.setButtonText (EqControls::abbreviation (b.type));
        filterType.setTooltip ("Change filter type for band " + juce::String (band + 1));
        for (size_t i = 0; i < bands.size(); ++i)
        {
            const auto& filter = eq.bands[i];
            const auto number = juce::String (static_cast<int> (i) + 1);
            const auto hz = filter.frequencyHz;
            const auto label = hz >= 1000.0 ? juce::String (hz / 1000.0, 1).trimCharactersAtEnd ("0").trimCharactersAtEnd (".") + "k"
                                            : juce::String (hz, 0);
            bands[i].setTitle ("Band " + number);
            bands[i].setButtonText (label);
            const auto tip = "Band " + number + "  " + EqControls::typeName (filter.type) + "  " + juce::String (hz, 0) + " Hz";
            bands[i].setTooltip (tip);
            bands[i].setToggleState (i == static_cast<size_t> (band), juce::dontSendNotification);
            bands[i].setAlpha (filter.bypassed ? 0.60f : 1.0f);
            bandPower[i].colour = plot.bandColour (static_cast<int> (i));
            bandPower[i].setTooltip ((filter.bypassed ? "Enable " : "Bypass ") + tip);
            bandPower[i].setToggleState (filter.bypassed, juce::dontSendNotification);
        }
        eqIn.colour = ConsolePalette (owner).accentInk;
        eqIn.setToggleState (eq.bypassed, juce::dontSendNotification);
        eqIn.setTooltip (eq.bypassed ? "Enable equalizer" : "Bypass equalizer");
        globalBypass = player.areAllEffectsBypassed();
        updateRows (*c);
        applySkin();
        layout();
        lastRevision = player.getStateRevision();
        lastInsertRevision = player.getEffectChainRevision();
        owner.repaint();
    }

    void applySkin()
    {
        if (auto* adapter = dynamic_cast<JuceSkinAdapter*> (&owner.getLookAndFeel()))
        {
            for (auto* label : std::array<juce::Label*, 4> { &title, &destination, &preValue, &eqValue })
                adapter->applySlotStyle (*label, owner, hostTarget, "inspector.label");
            for (auto* b : std::array<juce::TextButton*, 13> { &preHeading, &rackHeading, &eqHeading, &expand, &polarity, &eqIn, &filterType, &add, &dock, &zoom, &channelTab, &rackTab, &all })
                adapter->applySlotStyle (*b, owner, hostTarget, "inspector.button");
            for (auto& b : bands) adapter->applySlotStyle (b, owner, hostTarget, "inspector.button");
            for (auto& power : bandPower) adapter->applySlotStyle (power, owner, hostTarget, "inspector.button");
            for (auto& r : rows)
            {
                adapter->applySlotStyle (r->number, owner, hostTarget, "inspector.label");
                adapter->applySlotStyle (r->status, owner, hostTarget, "inspector.label");
                adapter->applySlotStyle (r->power, owner, hostTarget, "inspector.button");
                adapter->applySlotStyle (r->window, owner, hostTarget, "inspector.button");
                adapter->applySlotStyle (r->options, owner, hostTarget, "inspector.button");
                adapter->applySlotStyle (r->name, owner, hostTarget, "inspector.button");
            }
            for (auto* k : { &pre, &frequency, &gain, &q })
                k->applySkin (owner, hostTarget, "inspector.knob", "inspector.field", "inspector.label");
        }
    }

    void layoutBands (juce::Rectangle<int> row)
    {
        for (size_t i = 0; i < bands.size(); ++i)
        {
            auto cell = row.removeFromLeft (row.getWidth() / static_cast<int> (bands.size() - i));
            const int width = juce::jmin (cell.getWidth() - 2, 74);
            auto group = cell.withSizeKeepingCentre (width, cell.getHeight());
            bandPower[i].setBounds (group.removeFromLeft (juce::jmin (26, group.getWidth() * 2 / 5)));
            bands[i].setBounds (group);
        }
    }

    void layoutEq (juce::Rectangle<int> area)
    {
        auto row = area.removeFromTop (headingHeight).reduced (0, 3);
        eqHeading.setBounds (row.removeFromLeft (eqHeading.preferredWidth()));
        eqIn.setBounds (row.removeFromLeft (21));
        zoom.icon = plotOnly ? "restorePlot" : "expandPlot";
        zoom.setTitle (plotOnly ? "Restore channel view" : "Enlarge equalizer");
        zoom.setTooltip (zoom.getTitle());
        zoom.setBounds (row.removeFromRight (24));
        if (eqHeading.open) filterType.setBounds (row.removeFromRight (54));
        eqValue.setBounds (row);
        if (!eqHeading.open) return;
        auto knobs = area.removeFromBottom (knobHeight);
        int remaining = 3;
        for (auto* knob : { &frequency, &gain, &q })
        {
            auto cell = knobs.removeFromLeft (knobs.getWidth() / remaining--);
            knob->setBounds (cell.withSizeKeepingCentre (juce::jmin (122, cell.getWidth() - 2), cell.getHeight()));
        }
        layoutBands (area.removeFromBottom (bandHeight).reduced (0, 3));
        plot.setBounds (area);
    }

    int rowsHeight() const
    {
        int height = 0;
        for (const auto& row : rows)
            height += rowHeight + 3 + (row->editor ? editorHeight : 0);
        return juce::jmax (0, height - 3);
    }

    void layoutInserts (juce::Rectangle<int> area)
    {
        auto heading = area.removeFromTop (headingHeight).reduced (0, 3);
        rackHeading.setBounds (heading.removeFromLeft (rackHeading.preferredWidth()));
        dock.setBounds (heading.removeFromRight (24));
        if (!rackHeading.open) return;
        area.removeFromBottom (8);
        if (rows.empty())
        {
            add.setButtonText ("Add the first insert");
            add.setBounds (area.removeFromTop (44));
            return;
        }
        add.setButtonText ("Add");
        add.setBounds (heading.removeFromRight (56));
        if (all.isVisible())
        {
            all.setTitle (allExpanded() ? "Collapse all" : "Expand all");
            all.setButtonText (all.getTitle());
            all.setBounds (heading.removeFromRight (88));
        }
        rackViewport.setBounds (area);
        const int height = rowsHeight();
        const int width = area.getWidth() - (height > area.getHeight() ? rackViewport.getScrollBarThickness() : 0);
        rack.setSize (width, height);
        int y = 0;
        for (auto& r : rows)
        {
            const int total = rowHeight + (r->editor ? editorHeight : 0);
            r->bounds = { 0, y, width, total };
            auto line = r->bounds.withHeight (rowHeight).reduced (4, 1);
            r->number.setBounds (line.removeFromLeft (17));
            r->power.setBounds (line.removeFromLeft (18));
            r->options.setBounds (line.removeFromRight (23));
            r->window.setBounds (line.removeFromRight (23));
            const bool extended = r->status.getText().length() > 6;
            line.removeFromRight (3);
            r->status.setBounds (line.removeFromRight (extended ? 67 : 34));
            r->name.setBounds (line);
            if (r->editor)
                r->editor->setBounds (r->bounds.withTrimmedTop (rowHeight).reduced (6, 2));
            y += total + 3;
        }
        rack.repaint();
    }

    bool rightDock() const
    {
        return owner.getProperties()[JuceSkinAdapter::presentationProperty].toString() == "rightDock";
    }

    void layoutHeader (juce::Rectangle<int> header, bool visible, bool rail)
    {
        header = header.withSizeKeepingCentre (header.getWidth(), juce::jmin (28, header.getHeight()));
        expand.setTitle (visible ? "Hide channel inspector" : "Show channel inspector");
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
            tabs = header.removeFromRight (juce::jmin (120, header.getWidth() / 2));
            auto buttons = tabs.reduced (2);
            channelTab.setBounds (buttons.removeFromLeft (buttons.getWidth() * 56 / 100));
            rackTab.setBounds (buttons);
            channelTab.setToggleState (!rackOnly, juce::dontSendNotification);
            rackTab.setToggleState (rackOnly, juce::dontSendNotification);
        }
        const auto titleWidth = juce::GlyphArrangement::getStringWidthInt (title.getFont(), title.getText()) + 7;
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
        headingHeight = compact ? 32 : small ? 34 : 38;
        rowHeight = compact ? 26 : small ? 28 : 30;
        editorHeight = compact ? 74 : small ? 84 : 88;
        viewport.setVisible (visible);
        layoutHeader (area.removeFromTop (ConsoleLayout::toolbarHeight), visible, rail);

        const bool showPre = visible && !rackOnly && !plotOnly;
        const bool showRack = visible && !plotOnly;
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
        eqIn.setVisible (showEq);
        eqValue.setVisible (showEq);
        zoom.setVisible (showEq);
        for (auto* c : std::array<juce::Component*, 5> { &plot, &frequency, &gain, &q, &filterType })
            c->setVisible (showEq && eqHeading.open);
        for (auto& bandButton : bands) bandButton.setVisible (plot.isVisible());
        for (auto& power : bandPower) power.setVisible (plot.isVisible());
        if (!visible) return;

        if (rightDock()) area.removeFromBottom (8);
        viewport.setBounds (area);
        const int preHeight = showPre ? (preHeading.open ? (compact ? 40 : small ? 42 : 46) : headingHeight) : 0;
        const int plotHeight = compact ? 80 : small ? 138 : 184;
        const int eqMin = showEq ? headingHeight + (eqHeading.open ? plotHeight + knobHeight + bandHeight : 0) : 0;
        const int spaces = showPre ? gap * 2 : 0;
        const int rackSpace = area.getHeight() - preHeight - eqMin - spaces;
        int rackHeight = showRack ? headingHeight : 0;
        if (showRack && rackHeading.open)
        {
            const auto preferred = headingHeight + (rows.empty() ? 44 : rowsHeight()) + 8;
            const auto minimum = headingHeight + (rows.empty() ? 44 : rowHeight + (selectedInsert != 0 ? editorHeight : 0)) + 8;
            rackHeight = rackOnly ? juce::jmax (minimum, rackSpace)
                                  : juce::jmin (preferred, juce::jmax (minimum, rackSpace));
            // Give the EQ any space left over after the last complete slot.
            if (! rackOnly && rackHeight < preferred)
            {
                int used = headingHeight + 8, rackHeightForRows = 0;
                for (const auto& row : rows)
                {
                    const int bottom = used + rowHeight + (row->editor ? editorHeight : 0);
                    if (bottom > rackHeight) break;
                    if (bottom >= minimum) rackHeightForRows = bottom;
                    used = bottom + 3;
                }
                if (rackHeightForRows > 0) rackHeight = rackHeightForRows;
            }
        }
        const int height = juce::jmax (area.getHeight(), preHeight + rackHeight + eqMin + spaces);
        body.setSize (area.getWidth() - (height > area.getHeight() ? viewport.getScrollBarThickness() : 0), height);
        auto sections = body.getLocalBounds();
        preArea = sections.removeFromTop (preHeight);
        if (showPre)
        {
            auto input = preArea.reduced (10, 0);
            const auto width = preHeading.preferredWidth();
            preHeading.setBounds (input.removeFromLeft (width).withSizeKeepingCentre (width, 28));
            if (preHeading.open)
            {
                polarity.setBounds (input.removeFromRight (68).withSizeKeepingCentre (68, 28));
                pre.setBounds (input.removeFromRight (116));
            }
            else preValue.setBounds (input);
            sections.removeFromTop (gap);
        }
        rackArea = sections.removeFromTop (rackHeight);
        if (showRack) layoutInserts (rackArea.reduced (10, 0));
        if (showPre) sections.removeFromTop (gap);
        eqArea = !showEq ? juce::Rectangle<int>() : eqHeading.open ? sections : sections.removeFromTop (headingHeight);
        if (showEq) layoutEq (eqArea.reduced (10, 0));
        body.repaint();
        owner.repaint();
    }
};

ConsoleInspectorComponent::ConsoleInspectorComponent (PlayerController& player)
    : controls (std::make_unique<Controls> (*this, player))
{
    setTitle ("Channel inspector");
    refresh();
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
void ConsoleInspectorComponent::showEqualizer() { controls->showSection (controls->eqHeading); }
void ConsoleInspectorComponent::showInserts()
{
    controls->setMode (true, false);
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
void ConsoleInspectorComponent::resized() { if (controls) controls->layout(); }
void ConsoleInspectorComponent::lookAndFeelChanged() { if (controls) controls->update(); }
void ConsoleInspectorComponent::paint (juce::Graphics& g)
{
    if (auto* adapter = dynamic_cast<JuceSkinAdapter*> (&getLookAndFeel()))
    {
        SkinRenderContext context;
        context.bounds = getLocalBounds().toFloat();
        context.state.enabled = isEnabled();
        adapter->drawCustomSlot (g, *this, hostTarget, "inspector.surface", SkinRenderTarget::surface, context);
    }
    const ConsolePalette p (*this);
    g.setColour (p.sink);
    g.fillRoundedRectangle (controls->tabs.toFloat(), 6.f);
}

void ConsoleInspectorComponent::Controls::Body::paint (juce::Graphics& g)
{
    const ConsolePalette p (controls.owner);
    for (const auto& area : { controls.preArea, controls.rackArea, controls.eqArea })
    {
        if (area.isEmpty()) continue;
        g.setColour (p.panel);
        g.fillRoundedRectangle (area.toFloat(), 7.f);
        if (!p.dark)
        {
            g.setColour (p.hair);
            g.drawRoundedRectangle (area.toFloat().reduced (.5f), 7.f, 1.f);
        }
    }
    if (controls.polarity.isVisible())
    {
        g.setColour (p.lift);
        g.fillRoundedRectangle (controls.polarity.getBounds().toFloat(), 5.f);
    }
    if (controls.add.isVisible() && controls.rows.empty())
    {
        g.setColour (p.hair);
        g.drawRoundedRectangle (controls.add.getBounds().toFloat().reduced (.5f), 6.f, 1.f);
    }
}
