#include "ConsoleInspectorComponent.h"
#include "i18n/TranslationManager.h"
#include "OutputLayoutMenu.h"
#include "ConsoleChannelName.h"
#include "ConsoleKnob.h"
#include "ConsoleLayout.h"
#include "EqControls.h"
#include "InteractiveEqDisplay.h"
#include "JuceSkinAdapter.h"
#include "app/PlayerController.h"

namespace
{
enum class InspectorTab { strip, inserts };
constexpr auto hostTarget = SkinRenderTarget::surface;

int indexOfSlot (const ConsoleChannelState* channel, int slotId)
{
    if (channel)
        for (int i = 0; i < channel->inserts.size(); ++i)
            if (channel->inserts.getSlot (i)->id == slotId) return i;
    return -1;
}

class InsertName final : public juce::TextButton, public juce::DragAndDropTarget
{
public:
    ConsoleChannelId channel;
    int slotId = 0;
    std::function<void (const ConsoleChannelId&, int)> onDrop;
    void mouseDrag (const juce::MouseEvent& e) override
    {
        juce::TextButton::mouseDrag (e);
        if (e.getDistanceFromDragStart() < 5) return;
        if (auto* container = juce::DragAndDropContainer::findParentDragContainerFor (this))
            if (! container->isDragAndDropActive())
            {
                auto description = std::make_unique<juce::DynamicObject>();
                description->setProperty ("type", "consoleInsert");
                description->setProperty ("channel", channel);
                description->setProperty ("slot", slotId);
                container->startDragging (juce::var (description.release()), this);
            }
    }
    bool isInterestedInDragSource (const SourceDetails& details) override
    {
        return details.description.getProperty ("type", {}).toString() == "consoleInsert";
    }
    void itemDropped (const SourceDetails& details) override
    {
        if (onDrop && isInterestedInDragSource (details))
            onDrop (details.description.getProperty ("channel", {}).toString(),
                    static_cast<int> (details.description.getProperty ("slot", 0)));
    }
};
}

struct ConsoleInspectorComponent::Controls
{
    ConsoleInspectorComponent& owner;
    PlayerController& player;
    juce::Label title, preHeading, eqHeading, rackHeading;
    juce::TextButton stripTab, insertsTab, expand;
    juce::TextButton polarity, eqIn, filterType;
    juce::TextButton add, dock;
    ConsoleKnob pre { "studio.trim", -24, 12, 0, ConsoleKnob::Scale::bipolar, "dB", 1 };
    ConsoleKnob frequency { "studio.freq", 20, 20000, 1000, ConsoleKnob::Scale::logarithmic, "Hz", 0 };
    ConsoleKnob gain { "studio.gain", -18, 18, 0, ConsoleKnob::Scale::bipolar, "dB", 1 };
    ConsoleKnob q { "Q", 0.1, 10, 0.707, ConsoleKnob::Scale::logarithmic, {}, 2 };
    InteractiveEqDisplay plot;
    std::array<juce::TextButton, 5> bands, bandPower;
    juce::Viewport rackViewport;
    juce::Component rack;
    struct InsertRow { juce::TextButton power; InsertName name; };
    std::vector<std::unique_ptr<InsertRow>> rows;
    ConsoleChannelId displayed;
    InspectorTab page = InspectorTab::strip;
    bool expanded = true;
    int band = 2;
    double rate = 48000;
    int displayedBand = -1;
    InspectorTab displayedPage = InspectorTab::strip;
    uint64_t lastRevision = std::numeric_limits<uint64_t>::max(), lastInsertRevision = 0;
    juce::Rectangle<int> headerRuleArea, preDividerArea, rackDividerArea;

    Controls (ConsoleInspectorComponent& o, PlayerController& p) : owner (o), player (p)
    {
        juce::Component* components[] = { &title, &stripTab, &insertsTab, &expand, &preHeading, &eqHeading,
            &rackHeading, &pre, &polarity, &plot, &frequency, &gain, &q, &eqIn, &filterType,
            &rackViewport, &add, &dock };
        int order = 1;
        for (auto* c : components) { owner.addAndMakeVisible (c); c->setExplicitFocusOrder (order++); }
        rackViewport.setViewedComponent (&rack, false);
        rackViewport.setScrollBarsShown (true, false);
        rackViewport.setScrollBarThickness (8);
        auto label = [] (juce::Label& l, const juce::String& text)
        {
            l.setText (text, juce::dontSendNotification);
            l.setInterceptsMouseClicks (false, false);
        };
        I18n::bind (stripTab, [this, label]
        {
            stripTab.setButtonText (I18n::tr ("studio.stripEq"));
            insertsTab.setButtonText (I18n::tr ("studio.inserts"));
            polarity.setButtonText (I18n::tr ("studio.phase"));
            add.setButtonText (I18n::tr ("studio.addEffect"));
            dock.setButtonText (I18n::tr ("studio.openEffects"));
            label (preHeading, I18n::tr ("studio.preamp"));
            label (eqHeading, I18n::tr ("studio.equalizer"));
            label (rackHeading, I18n::tr ("studio.inserts"));
            add.setTitle (I18n::tr ("studio.addInsert"));
            dock.setTitle (I18n::tr ("studio.openEffects"));
            rackViewport.setTitle (I18n::tr ("studio.channelInserts"));
            polarity.setTitle (I18n::tr ("studio.invertPolarity"));
            filterType.setTitle (I18n::tr ("studio.bandFilterType"));
            eqIn.setTitle (I18n::tr ("studio.bypassEqualizer"));
            stripTab.setTitle (stripTab.getButtonText());
            insertsTab.setTitle (insertsTab.getButtonText());
            for (size_t i = 0; i < bandPower.size(); ++i)
                bandPower[i].setTitle (I18n::tr ("studio.bypassBand") + juce::String (static_cast<int> (i) + 1));
        });
        label (title, I18n::tr ("studio.master"));
        title.setJustificationType (juce::Justification::centredLeft);
        preHeading.setJustificationType (juce::Justification::centredLeft);
        eqHeading.setJustificationType (juce::Justification::centredLeft);
        rackHeading.setJustificationType (juce::Justification::centredLeft);
        for (auto* b : { &stripTab, &insertsTab })
        {
            b->setRadioGroupId (1);
        }
        JuceSkinAdapter::setButtonMark (filterType, JuceSkinAdapter::ButtonMark::menu);
        expand.onClick = [this]
        {
            player.setConsoleInspectorExpanded (!player.getConsoleState().inspectorExpanded);
            owner.refresh();
            if (owner.onExpansionChanged) owner.onExpansionChanged();
        };
        stripTab.onClick = [this] { selectTab (InspectorTab::strip); };
        insertsTab.onClick = [this] { selectTab (InspectorTab::inserts); };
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
            owner.addAndMakeVisible (power);
            auto& b = bands[i];
            b.setRadioGroupId (2);
            b.setExplicitFocusOrder (order++);
            b.onClick = [this, i] { selectBand (static_cast<int> (i)); };
            owner.addAndMakeVisible (b);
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
    void selectTab (InspectorTab tab)
    {
        page = tab;
        const bool wasCollapsed = !player.getConsoleState().inspectorExpanded;
        player.setConsoleInspectorExpanded (true);
        update();
        if (wasCollapsed && owner.onExpansionChanged) owner.onExpansionChanged();
    }
    void updateRows (const ConsoleChannelState& c)
    {
        const auto count = static_cast<size_t> (c.inserts.size());
        rows.resize (count);
        for (size_t i = 0; i < count; ++i)
        {
            const auto& slot = *c.inserts.getSlot (static_cast<int> (i));
            if (rows[i] == nullptr)
            {
                rows[i] = std::make_unique<InsertRow>();
                auto& r = *rows[i];
                rack.addAndMakeVisible (r.power);
                rack.addAndMakeVisible (r.name);
                r.power.setToggleable (true);
                r.name.onClick = [this, &r]
                {
                    if (owner.onOpenInsert) owner.onOpenInsert (r.name.channel, r.name.slotId);
                };
                r.power.onClick = [this, &r]
                {
                    const auto* source = player.getConsoleState().findChannel (r.name.channel);
                    const auto index = indexOfSlot (source, r.name.slotId);
                    if (index >= 0)
                    {
                        if (!player.setPluginBypassedInChannel (r.name.channel, index, !source->inserts.getSlot (index)->bypassed)
                            && owner.onError)
                            owner.onError (I18n::tr ("studio.couldNotChangeTheInsertBypassState"));
                        owner.refresh();
                    }
                };
                r.name.onDrop = [this, &r] (const ConsoleChannelId& from, int id)
                {
                    const auto& state = player.getConsoleState();
                    const auto src = indexOfSlot (state.findChannel (from), id);
                    const auto dst = indexOfSlot (state.findChannel (r.name.channel), r.name.slotId);
                    if (src < 0 || dst < 0) return;
                    if (from == r.name.channel)
                    {
                        if (src != dst && !player.movePluginInChannel (from, src, dst) && owner.onError)
                            owner.onError (I18n::tr ("studio.couldNotReorderTheInserts"));
                        owner.refresh();
                    }
                    else player.movePluginBetweenChannels (from, src, r.name.channel, dst,
                        [safe = juce::Component::SafePointer<ConsoleInspectorComponent> (&owner)] (bool ok, const auto& error)
                        { if (safe) { if (!ok && safe->onError) safe->onError (error); safe->refresh(); } });
                };
            }
            auto& r = *rows[i];
            r.name.channel = c.id;
            r.name.slotId = slot.id;
            r.name.setButtonText (slot.pluginName);
            r.name.setTitle (I18n::tr ("studio.open") + slot.pluginName);
            r.name.setEnabled (slot.available);
            r.name.setTooltip (slot.available ? I18n::tr ("studio.openFloatingEditorDragToReorder") : I18n::effectError (slot.errorMessage));
            EqControls::setPower (r.power, !slot.bypassed);
            r.power.setTitle (I18n::tr ("studio.bypass") + slot.pluginName);
            r.power.setTooltip ((slot.bypassed ? I18n::tr ("studio.enable") : I18n::tr ("studio.bypass")) + slot.pluginName);
        }
    }

    void update()
    {
        auto* c = channel();
        if (!c) return;
        const auto& state = player.getConsoleState();
        const bool replaceDraft = displayed != c->id || displayedBand != band || displayedPage != page
                                  || expanded != state.inspectorExpanded;
        if (replaceDraft) plot.cancelGesture();
        displayedPage = page;
        displayedBand = band;
        if (displayed != c->id)
        {
            displayed = c->id;
            rackViewport.setViewPosition (0, 0);
        }
        expanded = state.inspectorExpanded;
        const auto view = player.getViewState();
        rate = view.audioSampleRate;
        const auto width = consoleChannelWidth (*c, view.outputLayout);
        const auto format = width == 1 ? I18n::tr ("studio.mono") : width == 2 ? I18n::tr ("studio.stereo") : localisedOutputLayoutName (view.outputLayout);
        const auto name = c->kind == ConsoleChannelKind::speaker ? localisedSpeakerName (c->speaker)
                        : consoleChannelDisplayName (*c);
        const auto role = c->kind == ConsoleChannelKind::speaker ? I18n::tr ("studio.speaker")
                        : c->kind == ConsoleChannelKind::master ? I18n::tr ("studio.mix")
                        : c->role == ConsoleBusRole::aux ? I18n::tr ("studio.aux") : I18n::tr ("studio.group");
        const auto separator = juce::String::fromUTF8 ("  ·  ");
        title.setText (role + separator + name + separator + format, juce::dontSendNotification);
        title.setTooltip (title.getText());
        stripTab.setToggleState (page == InspectorTab::strip, juce::dontSendNotification);
        insertsTab.setToggleState (page == InspectorTab::inserts, juce::dontSendNotification);
        expand.setTitle (expanded ? I18n::tr ("studio.hideChannelInspector") : I18n::tr ("studio.showChannelInspector"));
        expand.setTooltip (expand.getTitle());
        JuceSkinAdapter::setButtonMark (expand, expanded ? JuceSkinAdapter::ButtonMark::hideInspector
                                                        : JuceSkinAdapter::ButtonMark::showInspector);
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
        filterType.setButtonText (EqControls::typeName (b.type));
        filterType.setTooltip (I18n::tr ("studio.changeFilterTypeForBand") + juce::String (band + 1));
        for (size_t i = 0; i < bands.size(); ++i)
        {
            const auto& filter = eq.bands[i];
            const auto number = juce::String (static_cast<int> (i) + 1);
            const auto hz = filter.frequencyHz;
            const auto label = hz >= 1000.0 ? juce::String (hz / 1000.0, 1).trimCharactersAtEnd ("0").trimCharactersAtEnd (".") + "k"
                                            : juce::String (hz, 0);
            bands[i].setTitle (I18n::tr ("studio.band") + number);
            bands[i].setButtonText (label);
            const auto tip = I18n::tr ("studio.band") + number + "  " + EqControls::typeName (filter.type) + "  " + juce::String (hz, 0) + " Hz";
            bands[i].setTooltip (tip);
            bands[i].setToggleState (i == static_cast<size_t> (band), juce::dontSendNotification);
            bands[i].setAlpha (filter.bypassed ? 0.60f : 1.0f);
            bandPower[i].setTooltip ((filter.bypassed ? I18n::tr ("studio.enable") : I18n::tr ("studio.bypass")) + tip);
            bandPower[i].setToggleState (filter.bypassed, juce::dontSendNotification);
        }
        EqControls::setPower (eqIn, !eq.bypassed);
        eqIn.setTooltip (eq.bypassed ? I18n::tr ("studio.enableEqualizer") : I18n::tr ("studio.bypassEqualizer"));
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
            for (auto* label : { &title, &preHeading, &eqHeading, &rackHeading })
                adapter->applySlotStyle (*label, owner, hostTarget, "inspector.label");
            for (auto* b : { &stripTab, &insertsTab, &expand, &polarity, &eqIn, &filterType, &add, &dock })
                adapter->applySlotStyle (*b, owner, hostTarget, "inspector.button");
            for (auto& b : bands) adapter->applySlotStyle (b, owner, hostTarget, "inspector.button");
            for (auto& power : bandPower) adapter->applySlotStyle (power, owner, hostTarget, "inspector.button");
            for (auto& r : rows)
            {
                adapter->applySlotStyle (r->power, owner, hostTarget, "inspector.button");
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

    void layoutEqHeading (juce::Rectangle<int> heading)
    {
        auto row = heading.withSizeKeepingCentre (heading.getWidth(), juce::jmin (26, heading.getHeight()));
        eqHeading.setBounds (row.removeFromLeft (67));
        eqIn.setBounds (row.removeFromLeft (28));
        filterType.setBounds (row.removeFromRight (96));
    }

    void layoutVerticalStrip (juce::Rectangle<int> area)
    {
        const auto knobHeight = juce::jlimit (102, 121, juce::roundToInt (area.getHeight() * 0.24));
        auto input = area.removeFromTop (ConsoleLayout::rackRow);
        preHeading.setBounds (input.removeFromLeft (76));
        polarity.setBounds (input.removeFromRight (76).withSizeKeepingCentre (76, 28));
        const auto trimWidth = juce::jmin (168, input.getWidth() - 6);
        pre.setBounds (input.withSizeKeepingCentre (trimWidth, juce::jmin (input.getHeight() - 6, trimWidth * 3 / 5)));
        preDividerArea = area.removeFromTop (1);
        layoutEqHeading (area.removeFromTop (40));
        auto knobs = area.removeFromBottom (knobHeight).reduced (0, 1);
        int remaining = 3;
        for (auto* knob : { &frequency, &gain, &q })
        {
            const auto column = knobs.removeFromLeft (knobs.getWidth() / remaining--);
            const int fieldWidth = juce::jmin (144, column.getWidth() - 16);
            knob->setBounds (column.withSizeKeepingCentre (fieldWidth, knobs.getHeight()));
        }
        layoutBands (area.removeFromBottom (48).reduced (0, 10));
        plot.setBounds (area);
    }

    void layout()
    {
        const bool side = owner.getHeight() > 400;
        auto area = owner.getLocalBounds().reduced (12, 0);
        auto header = area.removeFromTop (expanded ? (side ? ConsoleLayout::sideHeader : ConsoleLayout::compactHeader)
                                                  : area.getHeight());
        header = header.withSizeKeepingCentre (header.getWidth(), juce::jmin (26, header.getHeight()));
        expand.setBounds (header.removeFromRight (28));
        insertsTab.setBounds (header.removeFromRight (64).reduced (2, 0));
        stripTab.setBounds (header.removeFromRight (84).reduced (2, 0));
        title.setBounds (header);
        headerRuleArea = expanded ? area.removeFromTop (1) : juce::Rectangle<int> {};
        preDividerArea = {};
        rackDividerArea = {};

        const bool insertsPage = page == InspectorTab::inserts;
        const bool showRack = expanded && (insertsPage || (!rows.empty() && area.getWidth() >= 640));
        const bool edit = expanded && !insertsPage;
        for (auto* c : std::array<juce::Component*, 10> { &preHeading, &eqHeading, &pre, &polarity, &plot, &frequency, &gain, &q, &eqIn, &filterType })
            c->setVisible (edit);
        for (auto& b : bands) b.setVisible (edit);
        for (auto& power : bandPower) power.setVisible (edit);
        rackHeading.setVisible (showRack);
        rackViewport.setVisible (showRack);
        add.setVisible (showRack);
        dock.setVisible (expanded && insertsPage);
        if (!expanded) return;
        area.removeFromBottom (side ? 10 : 6);
        if (insertsPage) area.removeFromTop (6);
        if (showRack)
        {
            auto panel = insertsPage ? area : area.removeFromRight (juce::jlimit (120, 200, area.getWidth() / 5));
            if (!insertsPage)
            {
                rackDividerArea = { panel.getX(), area.getY() + 2, 1, juce::jmax (0, area.getHeight() - 4) };
                panel.removeFromLeft (12);
            }
            if (!insertsPage) panel.removeFromTop (4);
            rackHeading.setBounds (panel.removeFromTop (17));
            panel.removeFromTop (2);
            auto actions = panel.removeFromBottom (24);
            if (insertsPage) dock.setBounds (actions.removeFromRight (115).reduced (2, 0));
            add.setBounds (actions.reduced (0, 1));
            rackViewport.setBounds (panel);
            const int rowHeight = 25;
            const int rowWidth = juce::jmax (0, panel.getWidth() - (static_cast<int> (rows.size()) * rowHeight > panel.getHeight() ? 8 : 0));
            rack.setSize (rowWidth, static_cast<int> (rows.size()) * rowHeight);
            int y = 0;
            for (auto& r : rows)
            {
                r->power.setBounds (0, y, 24, rowHeight - 2);
                r->name.setBounds (26, y, juce::jmax (0, rowWidth - 26), rowHeight - 2);
                y += rowHeight;
            }
        }
        if (!edit) return;
        if (side)
        {
            layoutVerticalStrip (area);
            return;
        }
        auto input = area.removeFromLeft (juce::jlimit (92, 134, area.getWidth() / 5));
        preDividerArea = { input.getRight(), area.getY() + 4, 1, juce::jmax (0, area.getHeight() - 4) };
        input.removeFromRight (12);
        preHeading.setBounds (input.removeFromTop (28));
        polarity.setBounds (input.removeFromBottom (24));
        pre.setBounds (input.withSizeKeepingCentre (input.getWidth(), juce::jmin (114, input.getHeight())));
        area.removeFromLeft (12);
        auto knobRack = area.removeFromRight (juce::jlimit (96, 148, area.getWidth() / 3));
        knobRack.removeFromTop (4);
        area.removeFromRight (6);
        int remaining = 3;
        for (auto* knob : { &frequency, &gain, &q })
            knob->setBounds (knobRack.removeFromTop (knobRack.getHeight() / remaining--));
        layoutEqHeading (area.removeFromTop (28));
        layoutBands (area.removeFromBottom (24));
        area.removeFromBottom (4);
        plot.setBounds (area);
    }
};

ConsoleInspectorComponent::ConsoleInspectorComponent (PlayerController& player)
    : controls (std::make_unique<Controls> (*this, player))
{
    I18n::bind (*this, [this]
    {
        setTitle (I18n::tr ("studio.channelInspector"));
        controls->update();
    });
}
ConsoleInspectorComponent::~ConsoleInspectorComponent() = default;
void ConsoleInspectorComponent::refresh()
{
    if (controls->lastRevision != controls->player.getStateRevision()
        || controls->lastInsertRevision != controls->player.getEffectChainRevision())
        controls->update();
}
void ConsoleInspectorComponent::showStrip() { controls->selectTab (InspectorTab::strip); }
void ConsoleInspectorComponent::resized() { if (controls) controls->layout(); }
void ConsoleInspectorComponent::lookAndFeelChanged() { if (controls) controls->update(); }
void ConsoleInspectorComponent::paint (juce::Graphics& g)
{
    juce::Colour ink = findColour (juce::Label::textColourId);
    if (auto* adapter = dynamic_cast<JuceSkinAdapter*> (&getLookAndFeel()))
    {
        SkinRenderContext context;
        context.bounds = getLocalBounds().toFloat();
        context.state.enabled = isEnabled();
        adapter->drawCustomSlot (g, *this, hostTarget, "inspector.surface", SkinRenderTarget::surface, context);
        if (const auto style = adapter->slotTextStyleFor (*this, hostTarget, "inspector.label", context))
            if (!style->colour.isTransparent()) ink = style->colour;
    }
    g.setColour (ink.withMultipliedAlpha (0.10f));
    if (!controls->headerRuleArea.isEmpty()) g.fillRect (controls->headerRuleArea);
    if (!controls->preDividerArea.isEmpty()) g.fillRect (controls->preDividerArea);
    if (!controls->rackDividerArea.isEmpty()) g.fillRect (controls->rackDividerArea);
}

void ConsoleInspectorComponent::paintOverChildren (juce::Graphics& g)
{
    if (!controls->expanded || controls->page == InspectorTab::inserts) return;
    for (size_t i = 0; i < controls->bandPower.size(); ++i)
    {
        const auto& button = controls->bandPower[i];
        const auto centre = button.getBounds().toFloat().getCentre();
        const auto radius = juce::jmin (5.5f, static_cast<float> (button.getWidth()) * 0.25f);
        const auto colour = controls->plot.bandColour (static_cast<int> (i));
        juce::Path power;
        power.addCentredArc (centre.x, centre.y, radius, radius, 0.0f, 0.72f,
                             juce::MathConstants<float>::twoPi - 0.72f, true);
        power.startNewSubPath (centre.x, centre.y - radius - 0.5f);
        power.lineTo (centre.x, centre.y);
        g.setColour (colour.withMultipliedAlpha (button.getToggleState() || !button.isEnabled() ? 0.45f : 1.0f));
        g.strokePath (power, juce::PathStrokeType (1.6f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    }
}
