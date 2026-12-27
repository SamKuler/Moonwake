#include "ObjectInspector.h"
#include "i18n/NumberFormat.h"
#include "i18n/TranslationManager.h"
#include "ConsoleActions.h"
#include "ConsoleMixerComponent.h"
#include "JuceSkinAdapter.h"
#include "SkinScrollViewport.h"
#include "SpatialRoomView.h"

#include <algorithm>

juce::String ObjectInspector::Item::label() const
{
    return I18n::tr ("studio.objectPrefix") + juce::String (ordinal + 1);
}

class ObjectInspector::RowControls final : public juce::Component
{
public:
    static constexpr int trimWidth = 92, controlsWidth = trimWidth + 64;

    explicit RowControls (ObjectInspector& panel) : owner (panel)
    {
        setInterceptsMouseClicks (false, true);
        mute.setComponentID ("spatial.object.mute");
        solo.setComponentID ("spatial.object.solo");
        trim.setComponentID ("spatial.object.trim");
        mute.setExplicitFocusOrder (1);
        solo.setExplicitFocusOrder (2);
        trim.setExplicitFocusOrder (3);
        trim.useInlineReadout();
        addAndMakeVisible (mute);
        addAndMakeVisible (solo);
        addAndMakeVisible (trim);
        mute.onClick = [this] { state.muted = mute.getToggleState(); publish(); };
        solo.onClick = [this] { state.solo = solo.getToggleState(); publish(); };
        trim.onChange = [this] (double value) { state.gainDb = static_cast<float> (value); publish(); };
        I18n::bind (*this, [this]
        {
            if (ordinal) updateTitles (I18n::tr ("studio.objectPrefix") + juce::String (*ordinal + 1));
        });
        applySkin();
    }

    void updateTitles (const juce::String& name)
    {
        setTitle (name);
        mute.setTitle (I18n::tr ("studio.mute") + name);
        mute.setTooltip (mute.getTitle());
        solo.setTitle (I18n::tr ("studio.solo") + name);
        solo.setTooltip (solo.getTitle());
        trim.setTitle (name + I18n::tr ("studio.trimInDb"));
    }

    void applySkin()
    {
        trim.applySkin (owner, SkinRenderTarget::surface, "inspector.knob", "inspector.field", "inspector.label");
        trim.setAccent (owner.style.hold);
        if (auto* skin = dynamic_cast<JuceSkinAdapter*> (&owner.getLookAndFeel()))
            if (auto* mixer = owner.findParentComponentOfClass<ConsoleMixerComponent>())
            {
                skin->applySlotStyle (mute, *mixer, SkinRenderTarget::channelMixer, "strip.mute");
                skin->applySlotStyle (solo, *mixer, SkinRenderTarget::channelMixer, "strip.solo");
            }
    }

    void sync (const Item& item)
    {
        const bool reassigned = state.id != item.state.id || ordinal != item.ordinal;
        state = item.state;
        if (reassigned)
        {
            ordinal = item.ordinal;
            const auto name = item.label();
            setComponentID ("spatial.object.row." + juce::String (state.id));
            updateTitles (name);
        }
        mute.setToggleState (state.muted, juce::dontSendNotification);
        solo.setToggleState (state.solo, juce::dontSendNotification);
        if (reassigned || ! juce::exactlyEqual (trim.getValue(), static_cast<double> (state.gainDb)))
            trim.setValue (state.gainDb, reassigned);
    }

    void resized() override
    {
        auto area = getLocalBounds().reduced (6, 4).removeFromRight (controlsWidth);
        area = area.withSizeKeepingCentre (area.getWidth(), std::min (38, area.getHeight()));
        mute.setBounds (area.removeFromLeft (28));
        area.removeFromLeft (4);
        solo.setBounds (area.removeFromLeft (28));
        trim.setBounds (area.removeFromRight (trimWidth));
    }

private:
    void publish()
    {
        if (owner.onEdit) owner.onEdit (state);
    }
    ObjectInspector& owner;
    ObjectAudio::ObjectEdit state;
    std::optional<uint32_t> ordinal;
    juce::ToggleButton mute { "M" }, solo { "S" };
    ConsoleKnob trim { "studio.trim", -60, 12, 0, ConsoleKnob::Scale::bipolar, "dB", 1 };
};

juce::Component* ObjectInspector::refreshComponentForRow (int row, bool, juce::Component* existing)
{
    auto* controls = static_cast<RowControls*> (existing);
    if (! showMix || ! juce::isPositiveAndBelow (row, getNumRows()))
    {
        delete controls;
        return nullptr;
    }
    if (! controls) controls = new RowControls (*this);
    controls->sync (items[static_cast<size_t> (row)]);
    return controls;
}

ObjectInspector::ObjectInspector (const SpatialRoom::Style& roomStyle) : style (roomStyle)
{
    setComponentID ("spatial.object");
    I18n::bind (*this, [this]
    {
        follow.setButtonText (I18n::tr ("studio.followSource"));
        fixed.setButtonText (I18n::tr ("studio.fixed"));
        reset.setButtonText (I18n::tr ("studio.resetObject"));
        resetAll.setButtonText (I18n::tr ("studio.resetAll"));
        list.setName (I18n::tr ("studio.sourceObjects"));
        setTitle (I18n::tr ("studio.objectInspector"));
        list.setDescription (I18n::tr ("studio.selectAnObjectToViewItsCoordinates"));
        for (auto* axis : { &x, &y, &z }) axis->setHelp (I18n::tr ("studio.adjustToFixThePositionFollowSource"));
        repaint();
    });
    setFocusContainerType (FocusContainerType::focusContainer);
    int order = 1;
    const auto add = [&] (juce::Component& child, const char* id)
    {
        child.setComponentID (getComponentID() + "." + id);
        child.setExplicitFocusOrder (order++);
        addAndMakeVisible (child);
    };
    const auto button = [&] (juce::Button& key, const char* id, const char* tipId)
    {
        add (key, id);
        I18n::bind (key, [&key, tipId]
        {
            key.setTitle (I18n::tr (tipId));
            key.setTooltip (key.getTitle());
        });
    };
    add (list, "list");
    list.setRowHeight (style.panel.objectRowHeight);
    list.setMultipleSelectionEnabled (false);
    list.setWantsKeyboardFocus (true);
    list.getViewport()->setScrollBarThickness (7);
    list.setColour (juce::ListBox::backgroundColourId, juce::Colours::transparentBlack);
    list.addMouseListener (this, true);
    button (follow, "follow", "studio.followTheRecordedTrajectory");
    button (fixed, "fixed", "studio.holdTheObjectAtItsCurrentPosition");
    follow.setRadioGroupId (1);
    fixed.setRadioGroupId (1);
    follow.onClick = [this]
    {
        if (! edit.position) return;
        edit.position.reset();
        publish();
    };
    fixed.onClick = [this]
    {
        if (edit.position) return;
        edit.position = source;
        publish();
    };
    const auto axis = [&] (ConsoleKnob& knob, const char* id, float ObjectAudio::Position::* coordinate)
    {
        add (knob, id);
        knob.onChange = [this, coordinate] (double value)
        {
            auto point = edit.position.value_or (source);
            point.*coordinate = static_cast<float> (value);
            edit.position = point;
            publish();
        };
    };
    axis (x, "x", &ObjectAudio::Position::x);
    axis (y, "y", &ObjectAudio::Position::y);
    axis (z, "z", &ObjectAudio::Position::z);
    button (reset, "reset", "studio.restoreTheOriginalMixAndTrajectoryFor");
    button (resetAll, "resetAll", "studio.restoreEveryObjectInThisTrack");
    reset.onClick = [this] { edit = { .id = edit.id }; publish(); };
    resetAll.onClick = [this] { if (onResetAll) onResetAll(); };
    sync ({}, {}, {}, false);
}

void ObjectInspector::applySkin (JuceSkinAdapter& skin)
{
    constexpr auto surface = SkinRenderTarget::surface;
    skin.configureListBox (list);
    if (list.getRowHeight() != style.panel.objectRowHeight)
    {
        list.setRowHeight (style.panel.objectRowHeight);
        if (current >= 0) list.scrollToEnsureRowIsOnscreen (current);
    }
    for (auto* button : { &follow, &fixed })
        skin.applySlotStyle (*button, *this, surface, "inspector.button");
    if (auto* mixer = findParentComponentOfClass<ConsoleMixerComponent>())
    {
        constexpr auto target = SkinRenderTarget::channelMixer;
        for (int i = 0; i < getNumRows(); ++i)
            if (auto* row = static_cast<RowControls*> (list.getComponentForRowNumber (i))) row->applySkin();
        const ConsoleActions::Toolbar actions (skin, *mixer, style.ink.getPerceivedBrightness() < .5f);
        actions.apply (reset, "reload", "strip.action", "reset");
        skin.applySlotStyle (resetAll, *mixer, target, "strip.route", "strip.action");
    }
    for (auto* knob : { &x, &y, &z })
    {
        knob->applySkin (*this, surface, "inspector.knob", "inspector.field", "inspector.label");
        knob->setAccent (knob == &z ? style.height : style.bed);
    }
}

void ObjectInspector::clearScene()
{
    highlight ({});
    items.clear();
    current = -1;
    showMix = false;
    list.setSelectedRows ({}, juce::dontSendNotification);
    list.updateContent();
    list.setVerticalPosition (0);
}

void ObjectInspector::highlight (std::optional<uint64_t> id)
{
    if (hovered == id) return;
    hovered = id;
    list.repaint();
    if (onHover) onHover();
}

void ObjectInspector::highlightRowAt (juce::Point<int> point)
{
    const auto row = list.getRowContainingPosition (point.x, point.y);
    if (isEnabled() && list.getLocalBounds().contains (point) && point.x < list.getVisibleRowWidth()
        && juce::isPositiveAndBelow (row, getNumRows()))
        highlight (items[static_cast<size_t> (row)].state.id);
    else
        highlight ({});
}

void ObjectInspector::mouseMove (const juce::MouseEvent& event)
{
    highlightRowAt (event.getEventRelativeTo (&list).getPosition());
}

void ObjectInspector::mouseExit (const juce::MouseEvent&)
{
    highlight ({});
}

void ObjectInspector::listWasScrolled()
{
    if (list.isMouseOver (true)) highlightRowAt (list.getMouseXYRelative());
}

void ObjectInspector::revealSelection (bool focus)
{
    if (current < 0) return;
    list.scrollToEnsureRowIsOnscreen (current);
    SkinScrollViewport::revealInViewports (list);
    if (focus && list.isShowing() && list.getPeer()) list.grabKeyboardFocus();
}

void ObjectInspector::sync (const ObjectAudio::Scene& scene, std::optional<uint64_t> selected,
                            const ObjectAudio::ObjectMix& mix, bool editable)
{
    // Retain row positions across a reader replacement, but never allow edits
    // or show old signal levels while waiting for the requested frame.
    const bool waiting = ! scene.available && ! items.empty();
    setEnabled (! waiting);
    if (waiting)
    {
        highlight ({});
        for (auto& item : items) item.peak = -1;
        list.repaint();
        return;
    }

    const int oldCurrent = current;
    const int oldCount = getNumRows();
    const auto changedSelection = edit.id != selected || oldCurrent < 0;
    current = -1;
    hasPosition = false;
    const bool hadMix = showMix;
    showMix = editable;
    items.clear();
    const auto add = [&] (uint64_t id, uint32_t ordinal, float peak)
    {
        if (id == selected) current = getNumRows();
        const auto* state = mix.find (id);
        items.push_back ({ state ? *state : ObjectAudio::ObjectEdit { .id = id }, ordinal, peak });
    };
    if (scene.signals && ! scene.signals->empty())
        for (const auto& signal : *scene.signals)
            add (signal.id, signal.ordinal, signal.peak);
    else
        for (const auto& point : scene.points)
            add (point.id, point.ordinal, -1);
    for (const auto& point : scene.points)
        if (selected == point.id)
        {
            source = { point.x, point.y, point.z };
            hasPosition = true;
            break;
        }

    if (oldCount != getNumRows() || hadMix != showMix)
    {
        list.updateContent();
        repaint();
    }
    else if (showMix)
        for (int i = 0; i < getNumRows(); ++i)
            if (auto* row = static_cast<RowControls*> (list.getComponentForRowNumber (i)))
                row->sync (items[static_cast<size_t> (i)]);
    if (list.getSelectedRow() != current)
    {
        juce::SparseSet<int> selection;
        if (current >= 0) selection.addRange ({ current, current + 1 });
        list.setSelectedRows (selection, juce::dontSendNotification);
    }
    if (current >= 0 && (changedSelection || current != oldCurrent))
        list.scrollToEnsureRowIsOnscreen (current);
    list.repaint();

    const bool replace = changedSelection || canEdit != (editable && hasPosition);
    canEdit = editable && hasPosition;
    edit = {};
    juce::String label;
    if (current >= 0)
    {
        const auto& item = items[static_cast<size_t> (current)];
        label = item.label();
        edit = item.state;
    }
    setDescription (label);
    for (auto* part : std::array<juce::Component*, 5> { &follow, &fixed, &x, &y, &z })
    {
        part->setEnabled (canEdit);
        part->setVisible (canEdit);
    }
    reset.setVisible (canEdit || edit.active());
    resetAll.setVisible (canEdit || mix.active());
    resetAll.setEnabled (mix.active());
    updateControls (replace);
    if (replace || oldCount != getNumRows() || ! canEdit) repaint();
}

void ObjectInspector::updateControls (bool replaceDraft)
{
    reset.setEnabled (edit.active());
    if (! canEdit) return;
    follow.setToggleState (! edit.position, juce::dontSendNotification);
    fixed.setToggleState (edit.position.has_value(), juce::dontSendNotification);
    const auto set = [replaceDraft] (ConsoleKnob& knob, float value)
    {
        // A moving dial under a focused readout would turn an untouched value into an edit on focus loss.
        if (replaceDraft || (! knob.hasKeyboardFocus (true)
                            && ! juce::exactlyEqual (knob.getValue(), static_cast<double> (value))))
            knob.setValue (value, replaceDraft);
    };
    const auto point = edit.position.value_or (source);
    set (x, point.x);
    set (y, point.y);
    set (z, point.z);
}

void ObjectInspector::publish()
{
    if (! canEdit) return;
    updateControls (false);
    if (onEdit) onEdit (edit);
}

void ObjectInspector::selectedRowsChanged (int row)
{
    if (row != current && juce::isPositiveAndBelow (row, getNumRows()) && onSelect)
        onSelect (items[static_cast<size_t> (row)].state.id);
}

juce::String ObjectInspector::getNameForRow (int row)
{
    if (! juce::isPositiveAndBelow (row, getNumRows())) return {};
    const auto& item = items[static_cast<size_t> (row)];
    return item.label() + (item.state.muted ? I18n::tr ("studio.mutedSuffix") : "") + (item.state.solo ? I18n::tr ("studio.soloSuffix") : "")
                        + (item.state.position ? I18n::tr ("studio.fixedSuffix") : "");
}

juce::String ObjectInspector::getTooltipForRow (int row)
{
    if (! juce::isPositiveAndBelow (row, getNumRows())) return {};
    const auto& item = items[static_cast<size_t> (row)];
    auto text = getNameForRow (row) + juce::String::fromUTF8 ("  ·  ID ") + juce::String (item.state.id);
    if (item.peak >= 0)
        text += item.peak > 0 ? I18n::tr ("studio.sourcePeakBreak") + I18n::decimal (juce::Decibels::gainToDecibels (item.peak), 1) + " dBFS"
                              : I18n::tr ("studio.silentSource");
    return text;
}

void ObjectInspector::paintListBoxItem (int row, juce::Graphics& g, int width, int height, bool selected)
{
    if (! juce::isPositiveAndBelow (row, getNumRows())) return;
    const auto& item = items[static_cast<size_t> (row)];
    const auto colour = SpatialRoom::objectColour (style, item.state.id);
    auto area = juce::Rectangle<int> (0, 0, width, height).reduced (2, 1);
    const bool over = item.state.id == hovered;
    const auto* mixer = findParentComponentOfClass<ConsoleMixerComponent>();
    const bool drawn = mixer && SpatialRoom::drawRegion (g, *mixer, "spatial.objectRow", area, selected,
                                                         isEnabled(), over, juce::String (item.state.id));
    if (! drawn && (selected || over))
    {
        g.setColour (over ? colour.withMultipliedAlpha (selected ? .20f : .12f)
                          : style.ink.withMultipliedAlpha (.10f));
        g.fillRoundedRectangle (area.toFloat(), 4.f);
    }
    area.reduce (7, 0);
    if (showMix) area.removeFromRight (RowControls::controlsWidth + 8);
    auto label = showMix ? area.removeFromTop (area.getHeight() - 13) : area;
    const auto dot = label.removeFromLeft (10).toFloat().withSizeKeepingCentre (7, 7);
    g.setColour (colour);
    if (item.state.muted) style.outlineMarker (g, dot, 1.3f);
    else style.fillMarker (g, dot);
    label.removeFromLeft (6);
    g.setColour (selected || over ? style.ink : style.muted);
    if (item.state.position)
    {
        g.setFont (style.font);
        g.drawText (I18n::tr ("studio.fixed"), label.removeFromRight (35), juce::Justification::centredRight);
    }
    g.setFont (selected ? style.heading : style.font);
    g.drawText (item.label(), label, juce::Justification::centredLeft);
    if (! showMix || item.peak < 0) return;
    const auto rail = area.withTrimmedTop (2).toFloat().withHeight (style.frame.meterThickness * .75f);
    g.setColour (style.frame.meterTrack.value_or (style.ink.withMultipliedAlpha (.12f)));
    g.fillRoundedRectangle (rail, 1.5f);
    const auto fill = juce::jlimit (0.f, 1.f, 1.f + juce::Decibels::gainToDecibels (item.peak, -60.f) / 60.f);
    g.setColour (item.peak > 1.f ? style.clip : colour);
    g.fillRoundedRectangle (rail.withWidth (rail.getWidth() * fill), 1.5f);
}

int ObjectInspector::minimumHeight() const
{
    return style.panel.pitch() + 2 * style.panel.objectRowHeight + 240;
}

void ObjectInspector::resized()
{
    if (getLocalBounds().isEmpty()) return;
    const auto& panel = style.panel;
    const int gap = juce::jlimit (panel.gap, 10, (getHeight() - 260) / 24);
    const int key = juce::jlimit (26, 30, getHeight() / 14);
    auto area = panel.content (getLocalBounds());
    heading = panel.row (area);
    const int rows = juce::jmax (2, (getHeight() - 172 - panel.pitch()) / list.getRowHeight());
    list.setBounds (area.removeFromTop (rows * list.getRowHeight()));
    area.removeFromTop (gap * 2);
    position = area.removeFromTop (key);
    fixed.setBounds (position.removeFromRight (66));
    follow.setBounds (position.removeFromRight (108));
    area.removeFromTop (gap);
    auto actions = area.removeFromBottom (key);
    if (isIconOnlyAction (reset))
    {
        reset.setBounds (position.removeFromRight (32));
        resetAll.setBounds (actions.removeFromRight (92));
    }
    else
    {
        reset.setBounds (actions.removeFromLeft (actions.getWidth() / 2).reduced (2, 0));
        resetAll.setBounds (actions.reduced (2, 0));
    }
    area.removeFromBottom (gap);
    auto axes = area.withSizeKeepingCentre (area.getWidth(), juce::jmin (132, area.getHeight()));
    x.setBounds (axes.removeFromLeft (axes.getWidth() / 3));
    y.setBounds (axes.removeFromLeft (axes.getWidth() / 2));
    z.setBounds (axes);
}

void ObjectInspector::paint (juce::Graphics& g)
{
    g.setFont (style.title);
    g.setColour (style.ink);
    g.drawText (I18n::tr ("studio.objectsWithCount") + juce::String (getNumRows()) + ")", heading, juce::Justification::centredLeft);
    g.setFont (style.font);
    g.setColour (style.muted);
    if (! isEnabled())
        g.drawText (I18n::tr ("studio.seeking"), heading, juce::Justification::centredRight);
    else if (showMix)
    {
        const auto trim = heading.withWidth (list.getVisibleRowWidth()).withTrimmedRight (6).removeFromRight (RowControls::trimWidth);
        g.drawText (I18n::tr ("studio.trim"), trim, juce::Justification::centred);
    }
    else if (! items.empty())
        g.drawText (I18n::tr ("studio.readOnlyLabel"), heading, juce::Justification::centredRight);
    g.setColour (style.frame.objectList.value_or (style.well.withMultipliedAlpha (.65f)));
    g.fillRoundedRectangle (list.getBounds().toFloat(), 5.f);
    if (current < 0 || ! hasPosition)
    {
        g.setColour (style.muted);
        g.drawFittedText (items.empty() ? I18n::tr ("studio.noObjectsAtThisPosition") : current < 0
                            ? I18n::tr ("studio.selectAnObjectInTheListOr") : I18n::tr ("studio.thisObjectHasNoPositionAtThis"),
                          position.getUnion (fixed.getBounds()), juce::Justification::centred, 2);
        return;
    }
    if (! canEdit)
    {
        g.setColour (style.muted);
        g.setFont (style.font);
        g.drawText (items[static_cast<size_t> (current)].label(), position, juce::Justification::centredLeft);
        const auto coordinate = [&] (const ConsoleKnob& axis, float value)
        {
            auto row = axis.getBounds();
            g.setFont (style.heading);
            g.setColour (style.muted);
            g.drawText (axis.getTitle(), row.removeFromTop (row.getHeight() / 2), juce::Justification::centred);
            g.setFont (style.gain);
            g.setColour (style.ink);
            g.drawText (juce::String (value, 3), row, juce::Justification::centredTop);
        };
        coordinate (x, source.x);
        coordinate (y, source.y);
        coordinate (z, source.z);
        return;
    }
    g.setColour (style.frame.divider.value_or (style.ink.withMultipliedAlpha (.10f)));
    g.fillRect (heading.getX(), (list.getBottom() + position.getY()) / 2, getWidth() - 2 * heading.getX(), 1);
    g.setColour (style.ink);
    g.setFont (style.heading);
    g.drawText (items[static_cast<size_t> (current)].label(), position, juce::Justification::centredLeft);
}
