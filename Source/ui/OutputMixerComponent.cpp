#include "OutputMixerComponent.h"
#include "ConsoleKnob.h"
#include "i18n/NumberFormat.h"
#include "i18n/TranslationManager.h"
#include "JuceSkinAdapter.h"
#include "SkinFader.h"
#include "skin/PlayerComponentCatalog.h"
#include <cmath>

namespace
{
constexpr auto mixerTarget = SkinRenderTarget::channelMixer;
constexpr auto floorDb = -60.0f;
constexpr auto defaultStripWidth = 84;

bool hasStripAction (const SkinResolvedRowLayout& layout)
{
    const auto action = layout.slots.find ("row.editStrip");
    return action != layout.slots.end() && ! action->second.isEmpty();
}
}

class OutputMixerComponent::Row final : public juce::Component
{
    struct Fader final : juce::Slider
    {
        explicit Fader (Row& ownerToUse) : owner (ownerToUse) {}
        void paint (juce::Graphics& g) override
        {
            owner.draw (g, *this, "row.gain", SkinRenderTarget::linearSlider, gesture.context (owner.isMuted()));
        }
        void mouseDown (const juce::MouseEvent& event) override
        {
            gesture.begin();
            juce::Slider::mouseDown (event);
        }
        void mouseDrag (const juce::MouseEvent& event) override
        {
            if (! isEnabled()) return;
            gesture.drag (event);
            juce::Slider::mouseDrag (event);
        }
        void mouseUp (const juce::MouseEvent& event) override
        {
            gesture.end();
            juce::Slider::mouseUp (event);
        }
        void enablementChanged() override
        {
            if (! isEnabled()) gesture.end();
            juce::Slider::enablementChanged();
        }
        void focusGained (FocusChangeType cause) override
        {
            juce::Slider::focusGained (cause);
            owner.reveal (*this);
        }
        Row& owner;
        SkinFaderGesture gesture { *this };
    };
    struct Switch final : juce::ToggleButton
    {
        Switch (Row& ownerToUse, juce::String slotToUse, juce::String label)
            : juce::ToggleButton (std::move (label)), owner (ownerToUse), slot (std::move (slotToUse)) {}
        void paintButton (juce::Graphics& g, bool over, bool down) override
        {
            SkinRenderContext context;
            context.primaryText = getButtonText(); context.state.selected = getToggleState();
            context.state.hover = over; context.state.pressed = down;
            owner.draw (g, *this, slot, SkinRenderTarget::toggleButton, std::move (context));
        }
        void focusGained (FocusChangeType cause) override
        {
            juce::ToggleButton::focusGained (cause);
            owner.reveal (*this);
        }
        Row& owner;
        juce::String slot;
    };
    struct EditButton final : juce::TextButton
    {
        explicit EditButton (Row& ownerToUse) : juce::TextButton ("EQ"), owner (ownerToUse) {}
        void paintButton (juce::Graphics& g, bool over, bool down) override
        {
            SkinRenderContext context;
            context.primaryText = owner.hasActiveProcessing()
                ? juce::String::fromUTF8 ("EQ \xe2\x80\xa2") : getButtonText();
            context.state.selected = owner.isSelected();
            context.state.hover = over;
            context.state.pressed = down;
            owner.draw (g, *this, "row.editStrip", SkinRenderTarget::textButton, std::move (context));
        }
        void focusGained (FocusChangeType cause) override
        {
            juce::TextButton::focusGained (cause);
            owner.reveal (*this);
        }
        Row& owner;
    };
public:
    Row (OutputMixerComponent& ownerToUse, juce::AudioChannelSet::ChannelType speakerToUse, int index)
        : speaker (speakerToUse), owner (ownerToUse), gain (*this), mute (*this, "row.mute", "M"),
          solo (*this, "row.solo", "S"), edit (*this)
    {
        name = juce::AudioChannelSet::getAbbreviatedChannelTypeName (speaker);
        gain.setRange (floorDb, 6.0, 0.1);
        ConsoleKnob::configureInput (gain, "dB");
        gain.textFromValueFunction = [] (double value)
        {
            return value <= floorDb ? juce::String ("-inf dB") : I18n::decimal (value, 1) + " dB";
        };
        gain.setSliderStyle (juce::Slider::LinearHorizontal);
        gain.setTextBoxStyle (juce::Slider::NoTextBox, false, 0, 0);
        gain.setDoubleClickReturnValue (true, 0.0);
        gain.setScrollWheelEnabled (false);
        gain.setViewportIgnoreDragFlag (true);
        gain.setWantsKeyboardFocus (true);
        I18n::bind (*this, [this]
        {
            setTitle (name + I18n::tr ("studio.outputChannelSuffix"));
            gain.setTitle (name + I18n::tr ("studio.gainSuffix")); gain.setTooltip (I18n::tr ("studio.channelGainDoubleClickToResetTo"));
            mute.setTitle (I18n::tr ("studio.mute") + name); mute.setTooltip (I18n::tr ("studio.mute") + name);
            solo.setTitle (I18n::tr ("studio.solo") + name); solo.setTooltip (I18n::tr ("studio.solo") + name + I18n::tr ("studio.multipleChannelsMayBeSoloed"));
            edit.setTitle (I18n::format ("studio.editStripFor", {{ "name", name }}));
            edit.setTooltip (I18n::format ("studio.editEqFor", {{ "name", name }}));
        });
        gain.setExplicitFocusOrder (index * 4 + 1);
        mute.setExplicitFocusOrder (index * 4 + 2);
        solo.setExplicitFocusOrder (index * 4 + 3);
        edit.setExplicitFocusOrder (index * 4 + 4);
        gain.onValueChange = [this]
        {
            current.gain = gain.getValue() <= floorDb ? 0.0f
                : juce::Decibels::decibelsToGain (static_cast<float> (gain.getValue()));
            notifyChange();
        };
        mute.onClick = solo.onClick = [this] { notifyChange(); };
        edit.onClick = [this] { owner.openStripEditor (speaker); };
        for (auto* control : std::array<juce::Component*, 3> { &gain, &mute, &solo }) addAndMakeVisible (control);
        addChildComponent (edit);
    }

    void update (const OutputChannelMix& state, float peakToUse)
    {
        if (current == state && juce::exactlyEqual (peak, peakToUse)) return;
        current = state;
        peak = peakToUse;
        gain.setValue (juce::Decibels::gainToDecibels (state.gain, floorDb), juce::dontSendNotification);
        mute.setToggleState (state.muted, juce::dontSendNotification);
        solo.setToggleState (state.solo, juce::dontSendNotification);
        repaint();
    }

    void setPeak (float next)
    {
        if (! juce::exactlyEqual (peak, next)) { peak = next; repaint(); }
    }

    void reveal (const juce::Component& control)
    {
        const auto view = owner.viewport.getViewArea();
        const auto bounds = control.getBounds().translated (getX(), getY());
        const auto revealAxis = [] (int start, int end, int origin, int extent)
        {
            if (start < origin || end - start > extent) return start;
            return juce::jmax (origin, end - extent);
        };
        owner.viewport.setViewPosition (
            revealAxis (bounds.getX(), bounds.getRight(), view.getX(), view.getWidth()),
            revealAxis (bounds.getY(), bounds.getBottom(), view.getY(), view.getHeight()));
    }

    void revealEditButton (bool takeKeyboardFocus)
    {
        reveal (edit);
        if (takeKeyboardFocus) edit.grabKeyboardFocus();
    }

    bool isSelected() const noexcept
    {
        return owner.activeSpeaker == speaker;
    }

    bool isMuted() const noexcept
    {
        return current.muted;
    }

    bool hasActiveProcessing() const
    {
        return owner.stripEditor.hasActiveProcessing (speaker);
    }

    void syncProcessingIndicator()
    {
        const auto next = hasActiveProcessing();
        if (next != processingActive)
        {
            processingActive = next;
            edit.repaint();
        }
    }

    void resized() override
    {
        if (auto* adapter = dynamic_cast<JuceSkinAdapter*> (&owner.getLookAndFeel()))
            adapter->applySlotStyle (gain, owner, mixerTarget, "row.gain");
        const auto editBounds = slotBounds ("row.editStrip").getSmallestIntegerContainer();
        const auto style = editBounds.isEmpty() ? juce::Slider::LinearHorizontal : juce::Slider::LinearVertical;
        if (gain.getSliderStyle() != style)
        {
            gain.setSliderStyle (style);
            if (style == juce::Slider::LinearVertical) gain.setSkewFactorFromMidPoint (-12.0);
            else gain.setSkewFactor (1.0);
        }
        gain.setBounds (slotBounds ("row.gain").getSmallestIntegerContainer());
        gain.resized();
        mute.setBounds (slotBounds ("row.mute").getSmallestIntegerContainer());
        solo.setBounds (slotBounds ("row.solo").getSmallestIntegerContainer());
        edit.setBounds (editBounds);
        edit.setVisible (! editBounds.isEmpty());
    }

    void paint (juce::Graphics& graphics) override
    {
        SkinRenderContext surface;
        surface.bounds = surface.contentBounds = slotBounds ("row.surface");
        surface.state.selected = isSelected();
        if (! surface.bounds.isEmpty()) draw (graphics, *this, "row.surface", SkinRenderTarget::surface, surface);
        const auto label = [&] (juce::StringRef slot, const juce::String& value, juce::Rectangle<float> bounds)
        {
            if (bounds.isEmpty()) return;
            SkinRenderContext context;
            context.bounds = bounds; context.contentBounds = bounds; context.primaryText = value;
            draw (graphics, *this, slot, SkinRenderTarget::label, std::move (context));
        };
        const auto verticalStrip = edit.isVisible();
        const auto peakText = verticalStrip
            ? (peak > 0.0f ? I18n::decimal (juce::Decibels::gainToDecibels (peak), 1) + " dB" : juce::String ("--"))
            : (peak > 0.0f ? I18n::decimal (juce::Decibels::gainToDecibels (peak), 1) + " dBFS" : juce::String ("-- dBFS"));
        label ("row.source", name, slotBounds ("row.source"));
        label ("row.peak", peakText, slotBounds ("row.peak"));
        label ("row.destination", gain.getTextFromValue (gain.getValue()), slotBounds ("row.destination"));
        SkinRenderContext meter;
        meter.bounds = meter.contentBounds = slotBounds ("row.meter");
        if (! meter.bounds.isEmpty())
        {
            meter.state.selected = isMuted();
            const auto peakDb = juce::Decibels::gainToDecibels (peak, floorDb);
            meter.minimum = floorDb;
            meter.maximum = 0.0;
            meter.normalisedValue = juce::jlimit (0.0f, 1.0f, (peakDb - floorDb) / -floorDb);
            meter.displayValue = peakText;
            draw (graphics, *this, "row.meter", SkinRenderTarget::progressBar, std::move (meter));
        }
    }

    void draw (juce::Graphics& graphics, const juce::Component& control, juce::StringRef slot,
               SkinRenderTarget target, SkinRenderContext context)
    {
        auto* adapter = dynamic_cast<JuceSkinAdapter*> (&owner.getLookAndFeel());
        if (! adapter) return;
        if (context.bounds.isEmpty()) context.bounds = control.getLocalBounds().toFloat();
        if (context.contentBounds.isEmpty()) context.contentBounds = context.bounds;
        context.state.enabled = control.isEnabled();
        context.state.focused = JuceSkinAdapter::hasVisibleKeyboardFocus (control);
        context.state.hover = context.state.hover || control.isMouseOver();
        context.state.pressed = context.state.enabled && (context.state.pressed || control.isMouseButtonDown());
        static_cast<void> (adapter->drawCustomSlot (graphics, owner, mixerTarget, slot, target,
            std::move (context), "mixer:" + name + ":" + juce::String (slot)));
    }

    juce::AudioChannelSet::ChannelType speaker;
private:
    juce::Rectangle<float> slotBounds (const juce::String& slot) const
    {
        const auto found = owner.rowLayout.slots.find (slot);
        return found != owner.rowLayout.slots.end() ? found->second : juce::Rectangle<float>{};
    }

    void notifyChange()
    {
        if (owner.onChange)
            owner.onChange (speaker, current.gain, mute.getToggleState(), solo.getToggleState());
        repaint();
    }

    OutputMixerComponent& owner;
    OutputChannelMix current;
    juce::String name;
    float peak = 0.0f;
    bool processingActive = false;
    Fader gain;
    Switch mute, solo;
    EditButton edit;
};

OutputMixerComponent::OutputMixerComponent()
{
    I18n::bind (*this, [this]
    {
        setTitle (I18n::tr ("studio.outputChannelMixer"));
        closeStrip.setTitle (I18n::tr ("studio.closeChannelStripEditor"));
        if (isStripEditorShowing())
            closeStrip.setButtonText (viewport.isVisible() ? I18n::tr ("studio.close") : I18n::tr ("studio.back"));
    });
    viewport.setViewedComponent (&content, false);
    viewport.setScrollBarsShown (true, false);
    viewport.setExplicitFocusOrder (1);
    closeStrip.setExplicitFocusOrder (2);
    stripEditor.setExplicitFocusOrder (3);
    addAndMakeVisible (viewport);
    addChildComponent (closeStrip);
    addChildComponent (stripEditor);

    closeStrip.onClick = [this]
    {
        const auto speaker = activeSpeaker;
        closeStripEditor();
        const auto index = channels.getChannelIndexForType (speaker);
        if (index >= 0 && isShowing())
            rows[static_cast<size_t> (index)]->revealEditButton (true);
    };
    stripEditor.onSpeakerChanged = [this] (auto speaker)
    {
        if (! isStripEditorShowing() || activeSpeaker == speaker) return;
        activeSpeaker = speaker;
        repaintStripSelection();
    };
}

OutputMixerComponent::~OutputMixerComponent() { viewport.setViewedComponent (nullptr, false); }

bool OutputMixerComponent::isStripEditorShowing() const noexcept
{
    return activeSpeaker != juce::AudioChannelSet::unknown;
}

void OutputMixerComponent::openStripEditor (juce::AudioChannelSet::ChannelType speaker)
{
    const auto wasShowing = isStripEditorShowing();
    if (! stripEditor.selectSpeaker (speaker)) return;
    if (! wasShowing)
    {
        activeSpeaker = speaker;
        resized();
        repaintStripSelection();
        if (onStripEditorVisibilityChanged) onStripEditorVisibilityChanged (true);
    }
    if (isShowing()) closeStrip.grabKeyboardFocus();
}

void OutputMixerComponent::closeStripEditor()
{
    if (! isStripEditorShowing()) return;
    activeSpeaker = juce::AudioChannelSet::unknown;
    stripEditor.discardEdits();
    resized();
    repaintStripSelection();
    if (onStripEditorVisibilityChanged) onStripEditorVisibilityChanged (false);
}

void OutputMixerComponent::refreshStripIndicators()
{
    for (auto& row : rows) row->syncProcessingIndicator();
}

void OutputMixerComponent::repaintStripSelection()
{
    for (auto& row : rows)
    {
        row->syncProcessingIndicator();
        row->repaint();
        if (row->isSelected() && viewport.isVisible())
            row->revealEditButton (false);
    }
    repaint();
}

void OutputMixerComponent::setState (OutputLayout layout, const std::vector<OutputChannelMix>& settings,
                                    const std::array<float, maximumOutputChannels>& peaks)
{
    const auto next = toAudioChannelSet (layout);
    if (channels != next)
    {
        rows.clear(); channels = next;
        for (const auto channel : channels.getChannelTypes())
        {
            auto row = std::make_unique<Row> (*this, channel, static_cast<int> (rows.size()));
            content.addAndMakeVisible (*row);
            rows.push_back (std::move (row));
        }
        if (isStripEditorShowing() && channels.getChannelIndexForType (activeSpeaker) < 0)
            closeStripEditor();
        else
            resized();
    }
    for (size_t index = 0; index < rows.size(); ++index)
    {
        auto found = std::find_if (settings.begin(), settings.end(), [&] (const auto& setting) { return setting.channel == rows[index]->speaker; });
        if (found != settings.end()) rows[index]->update (*found, peaks[index]);
        else rows[index]->setPeak (peaks[index]);
    }
}
void OutputMixerComponent::resized()
{
    if (getLocalBounds().isEmpty()) return;
    auto* adapter = dynamic_cast<JuceSkinAdapter*> (&getLookAndFeel());
    if (! adapter) return;

    SkinRenderContext context;
    context.bounds = getLocalBounds().toFloat();
    context.tableRowCount = static_cast<int> (rows.size());
    const auto controls = adapter->controlStyleFor (*this, mixerTarget, context);
    const auto gap = controls ? juce::roundToInt (controls->itemGap.value_or (0.0f)) : 0;
    const auto minItemWidth = controls ? controls->minItemWidth : std::nullopt;
    const auto columnsFor = [&] (int width)
    {
        return minItemWidth
            ? juce::jmax (1, static_cast<int> (std::floor (static_cast<float> (width + gap)
                / (*minItemWidth + static_cast<float> (gap)))))
            : 1;
    };
    const auto cellWidthFor = [gap] (int width, int columns) { return (width - gap * (columns - 1)) / columns; };
    const auto resolveRows = [&] (int width, int height)
    {
        auto rowContext = context;
        rowContext.bounds = { static_cast<float> (width), static_cast<float> (height) };
        return adapter->rowLayoutFor (*this, mixerTarget, rowContext);
    };
    const auto gridColumns = columnsFor (getWidth());
    const auto gridCellWidth = cellWidthFor (getWidth(), gridColumns);
    const auto stripWidth = minItemWidth ? juce::jmax (gridCellWidth, static_cast<int> (std::ceil (*minItemWidth)))
                                         : defaultStripWidth;
    const auto probeWidth = minItemWidth ? stripWidth : gridCellWidth;
    const auto initialLayout = resolveRows (probeWidth, getHeight());
    if (! initialLayout) return;
    const auto stripRail = hasStripAction (*initialLayout);
    if (! stripRail && isStripEditorShowing())
    {
        closeStripEditor();
        return;
    }

    auto viewportBounds = getLocalBounds();
    const auto editing = isStripEditorShowing();
    bool docked = false;
    if (editing)
    {
        const auto metric = [&] (const char* name, float fallback)
        {
            return adapter->metricTokenFor (*this, mixerTarget, "metrics.outputMixer." + juce::String (name), fallback);
        };
        const auto pixels = [&] (const char* name, float fallback, float minimum = 0.f)
        {
            return juce::roundToInt (juce::jlimit (minimum, 100000.f, metric (name, fallback)));
        };
        const auto button = PlayerComponentCatalog::dimensionsForTarget ("textButton");
        const auto editor = PlayerComponentCatalog::dimensionsForTarget ("outputCalibration");
        const auto inspectorMinWidth = pixels ("stripMinWidth", 320, editor.minimumWidth);
        const auto inspectorGap = pixels ("stripGap", 12);
        const auto ratio = juce::jlimit (0.f, 1.f, metric ("stripWidthRatio", .5f));
        const auto inspectorWidth = juce::jmax (inspectorMinWidth, static_cast<int> (static_cast<float> (getWidth()) * ratio));
        const auto visibleStrips = juce::roundToInt (juce::jlimit (1.f, static_cast<float> (maximumOutputChannels),
                                                                    metric ("dockMinStrips", 2)));
        docked = getWidth() - inspectorWidth - inspectorGap >= stripWidth * visibleStrips + gap * (visibleStrips - 1);
        auto inspectorBounds = docked ? viewportBounds.removeFromRight (inspectorWidth) : viewportBounds;
        if (docked) viewportBounds.removeFromRight (inspectorGap);
        const auto headerHeight = pixels ("stripHeaderHeight", 28, button.minimumHeight);
        auto header = inspectorBounds.removeFromTop (juce::jmin (headerHeight, inspectorBounds.getHeight() / 2));
        closeStrip.setButtonText (docked ? I18n::tr ("studio.close") : I18n::tr ("studio.back"));
        closeStrip.setBounds (header.removeFromRight (pixels ("closeStripWidth", 80, button.minimumWidth)));
        header.removeFromRight (pixels ("stripHeaderGap", 8));
        stripHeading = header;
        adapter->applySlotStyle (closeStrip, *this, mixerTarget, "panel.closeStrip");
        adapter->applySlotStyle (stripEditor, *this, mixerTarget, "panel.strip");
        const auto sameSize = stripEditor.getWidth() == inspectorBounds.getWidth()
            && stripEditor.getHeight() == inspectorBounds.getHeight();
        stripEditor.setBounds (inspectorBounds);
        if (sameSize) stripEditor.resized();
    }
    closeStrip.setVisible (editing);
    stripEditor.setVisible (editing);
    viewport.setVisible (! editing || docked);
    if (! viewport.isVisible()) return;

    viewport.setScrollBarsShown (true, stripRail);
    viewport.setBounds (viewportBounds);

    const auto itemCount = static_cast<int> (rows.size());
    const auto scrollThickness = viewport.getScrollBarThickness();
    int columns = 1, cellWidth = stripWidth, rowHeight = 0, rowGap = 0;
    if (stripRail)
    {
        columns = juce::jmax (1, itemCount);
        const auto width = itemCount * stripWidth + juce::jmax (0, itemCount - 1) * gap;
        const auto verticalScroll = initialLayout->rowHeight > static_cast<float> (viewportBounds.getHeight());
        const auto availableWidth = viewportBounds.getWidth() - (verticalScroll ? scrollThickness : 0);
        const auto availableHeight = viewportBounds.getHeight() - (width > availableWidth ? scrollThickness : 0);
        const auto layout = stripWidth == probeWidth && availableHeight == getHeight()
            ? initialLayout : resolveRows (stripWidth, juce::jmax (1, availableHeight));
        if (! layout) return;
        rowLayout = *layout;
        rowHeight = juce::roundToInt (rowLayout.rowHeight);
        content.setSize (width, itemCount == 0 ? 0 : rowHeight);
    }
    else
    {
        auto width = viewportBounds.getWidth();
        for (int pass = 0; pass < 2; ++pass)
        {
            columns = pass == 0 ? gridColumns : columnsFor (width);
            cellWidth = pass == 0 ? gridCellWidth : cellWidthFor (width, columns);
            const auto layout = pass == 0 && cellWidth == probeWidth
                ? initialLayout : resolveRows (cellWidth, viewportBounds.getHeight());
            if (! layout) return;
            rowLayout = *layout;
            rowHeight = juce::roundToInt (rowLayout.rowHeight);
            rowGap = juce::roundToInt (rowLayout.rowGap);
            const auto rowCount = (itemCount + columns - 1) / columns;
            const auto height = rowCount * rowHeight + juce::jmax (0, rowCount - 1) * rowGap;
            if (pass == 1 || height <= viewportBounds.getHeight())
            {
                content.setSize (width, height);
                break;
            }
            width = juce::jmax (0, width - scrollThickness);
        }
    }

    for (size_t index = 0; index < rows.size(); ++index)
    {
        const auto position = static_cast<int> (index);
        auto& row = *rows[index];
        const auto sameSize = row.getWidth() == cellWidth && row.getHeight() == rowHeight;
        row.setBounds ((position % columns) * (cellWidth + gap),
                       (position / columns) * (rowHeight + rowGap), cellWidth, rowHeight);
        if (sameSize) row.resized();
    }
}

void OutputMixerComponent::paint (juce::Graphics& graphics)
{
    if (auto* adapter = dynamic_cast<JuceSkinAdapter*> (&getLookAndFeel()))
    {
        static_cast<void> (adapter->drawCustomComponent (
            graphics, *this, mixerTarget, {}));
        if (isStripEditorShowing() && ! stripHeading.isEmpty())
        {
            SkinRenderContext heading;
            heading.bounds = heading.contentBounds = stripHeading.toFloat();
            heading.primaryText = I18n::tr ("studio.channelStripPrefix")
                + juce::AudioChannelSet::getAbbreviatedChannelTypeName (activeSpeaker);
            heading.state.enabled = isEnabled();
            const auto* slot = adapter->hasSlotStyle (*this, mixerTarget, "panel.heading") ? "panel.heading" : "row.source";
            static_cast<void> (adapter->drawCustomSlot (
                graphics, *this, mixerTarget, slot, SkinRenderTarget::label, std::move (heading)));
        }
    }
}

void OutputMixerComponent::setPeaks (const std::array<float, maximumOutputChannels>& peaks)
{
    for (size_t index = 0; index < rows.size(); ++index) rows[index]->setPeak (peaks[index]);
}
