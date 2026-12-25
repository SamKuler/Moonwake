#pragma once

#include "JuceSkinAdapter.h"
#include "plugins/PluginFormatPreferences.h"
#include "settings/SettingsSkinContext.h"

#include <juce_audio_processors/juce_audio_processors.h>
#include <functional>

class PluginCatalogList final : public juce::ListBox,
                                                  private juce::ListBoxModel
{
public:
    explicit PluginCatalogList (JuceSkinAdapter* adapterToUse, juce::String title = "Known audio plug-ins")
        : juce::ListBox (title, nullptr),
          adapter (adapterToUse)
    {
        setName (title);
        setTitle (title);
        setWantsKeyboardFocus (true);
        setModel (this);
        setOutlineThickness (0);
        setRowHeight (1);
        setColour (juce::ListBox::backgroundColourId,
                   juce::Colour {});
        setColour (juce::ListBox::outlineColourId,
                   juce::Colour {});
        auto header = std::make_unique<Header> (*this);
        header->setSize (1, 0);
        setHeaderComponent (std::move (header));
    }

    ~PluginCatalogList() override { setModel (nullptr); }

    void setPlugins (juce::Array<juce::PluginDescription> pluginsToUse,
                     PluginFormatPreferences preferencesToUse, bool filtered)
    {
        const juce::ScopedValueSetter<bool> guard (suppressSelection, true);
        preferences = preferencesToUse;
        emptyMessage = filtered ? "No matching plug-ins.\nChange the filters or search."
            : preferences.vst3 || preferences.audioUnit ? "No known plug-ins. Scan to find effects."
            : "Enable a plug-in format to scan for effects.";
        plugins = std::move (pluginsToUse);
        setWantsKeyboardFocus (! plugins.isEmpty());
        firstVisibleRow = 0;
        resized();
        updateContent();
        repaint();
        setFirstVisibleRow (0);
        if (auto* handler = getAccessibilityHandler())
            handler->notifyAccessibilityEvent (
                juce::AccessibilityEvent::structureChanged);
    }

    std::function<void (int)> onSelectionChanged;
    std::function<void()> onActivate, onActivateAndContinue;

    void setSelectedPlugin (int row)
    {
        const juce::ScopedValueSetter<bool> guard (suppressSelection, true);
        if (row < 0) deselectAllRows();
        else selectRow (row);
    }

    [[nodiscard]] int count() const noexcept { return plugins.size(); }
    [[nodiscard]] int scrollPosition() const noexcept { return firstVisibleRow; }

    void resized() override
    {
        const auto first = firstVisibleRow;
        const auto applyRows = [this] (int width)
        {
            if (const auto layout = rowLayout (width))
            {
                setRowHeight (juce::jmax (1, juce::roundToInt (layout->rowHeight + layout->rowGap)));
                if (auto* header = getHeaderComponent())
                    header->setSize (getWidth(), juce::roundToInt (layout->headerHeight));
            }
        };
        juce::ListBox::resized();
        const auto width = getViewport()->getMaximumVisibleWidth();
        applyRows (width);
        juce::ListBox::resized();
        if (const auto availableWidth = getViewport()->getMaximumVisibleWidth(); availableWidth != width)
        {
            applyRows (availableWidth);
            juce::ListBox::resized();
        }
        setFirstVisibleRow (first);
        if (adapter != nullptr)
            adapter->configureListContentClip (*this, SkinRenderTarget::pluginList);
    }

    void paint (juce::Graphics& graphics) override
    {
        SkinRenderContext background;
        background.bounds = getLocalBounds().toFloat();
        background.contentBounds = background.bounds;
        background.state.enabled = isEnabled();
        background.state.focused = JuceSkinAdapter::hasVisibleKeyboardFocus (*this, true);
        if (adapter != nullptr)
            static_cast<void> (adapter->drawCustomComponent (
                graphics, *this, SkinRenderTarget::pluginList,
                background, getName()));
        juce::ListBox::paint (graphics);

        if (plugins.isEmpty())
            if (const auto layout = rowLayout (getWidth()))
                drawTextSlot (graphics, *layout, "empty.message",
                    emptyMessage, "empty");
    }

    bool keyPressed (const juce::KeyPress& key) override
    {
        if (onSelectionChanged)
        {
            const auto repeat = key == juce::KeyPress (juce::KeyPress::returnKey, juce::ModifierKeys::shiftModifier, 0);
            if ((key == juce::KeyPress::returnKey || repeat) && getSelectedRow() >= 0)
            {
                if (const auto& action = repeat ? onActivateAndContinue : onActivate)
                {
                    action();
                    return true;
                }
            }
            return juce::ListBox::keyPressed (key);
        }
        if (key == juce::KeyPress::upKey) return setFirstVisibleRow (firstVisibleRow - 1);
        if (key == juce::KeyPress::downKey) return setFirstVisibleRow (firstVisibleRow + 1);
        if (key == juce::KeyPress::pageUpKey)
            return setFirstVisibleRow (firstVisibleRow - visibleRowCount());
        if (key == juce::KeyPress::pageDownKey)
            return setFirstVisibleRow (firstVisibleRow + visibleRowCount());
        if (key == juce::KeyPress::homeKey) return setFirstVisibleRow (0);
        if (key == juce::KeyPress::endKey)
            return setFirstVisibleRow (plugins.size() - visibleRowCount());
        return false;
    }

private:
    class Header final : public juce::Component
    {
    public:
        explicit Header (PluginCatalogList& ownerToUse) : owner (ownerToUse) {}
        void paint (juce::Graphics& graphics) override
        {
            if (const auto layout = owner.rowLayout (owner.getViewport()->getMaximumVisibleWidth()))
                owner.drawTextSlot (graphics, *layout, "header.label", "Known plug-ins", "heading");
        }

        std::unique_ptr<juce::AccessibilityHandler>
            createAccessibilityHandler() override
        {
            return juce::Component::createIgnoredAccessibilityHandler (*this);
        }

    private:
        PluginCatalogList& owner;
    };

    int getNumRows() override { return plugins.size(); }

    juce::String getNameForRow (int row) override
    {
        if (! juce::isPositiveAndBelow (row, plugins.size()))
            return {};
        const auto& plugin = plugins.getReference (row);
        const auto manufacturer = plugin.manufacturerName.isNotEmpty()
                                    ? plugin.manufacturerName : "Unknown";
        return plugin.name + ", " + manufacturer + ", "
             + plugin.pluginFormatName + (preferences.allows (plugin.pluginFormatName) ? "" : ", format disabled");
    }

    void paintListBoxItem (int rowNumber, juce::Graphics& graphics,
                           int width, int height, bool) override
    {
        if (! juce::isPositiveAndBelow (rowNumber, plugins.size()))
            return;
        const auto layout = rowLayout (width);
        if (! layout) return;
        const auto& plugin = plugins.getReference (rowNumber);
        const auto manufacturer = plugin.manufacturerName.isNotEmpty()
                                    ? plugin.manufacturerName
                                    : juce::String ("Unknown");
        SkinRenderContext rowContext;
        rowContext.bounds = { 0.0f, 0.0f, static_cast<float> (width), static_cast<float> (height) };
        rowContext.contentBounds = rowContext.bounds;
        const auto formatEnabled = preferences.allows (plugin.pluginFormatName);
        rowContext.state.enabled = isEnabled() && formatEnabled;
        rowContext.state.selected = isRowSelected (rowNumber);
        rowContext.state.focused = rowContext.state.selected && JuceSkinAdapter::hasVisibleKeyboardFocus (*this, true);
        rowContext.extraLookup = [rowNumber,
                                  name = plugin.name, manufacturer,
                                  format = plugin.pluginFormatName, enabled = formatEnabled]
                                 (std::string_view path)
            -> std::optional<SkinExpressionValue>
        {
            return SettingsSkinContext::pluginListValue (
                path, rowNumber, name, manufacturer, format, enabled);
        };
        const auto rowKey = "plugin:" + juce::String (rowNumber);
        if (const auto surface = layout->slots.find ("row.surface"); surface != layout->slots.end())
        {
            auto surfaceContext = rowContext;
            surfaceContext.bounds = surface->second;
            surfaceContext.contentBounds = surfaceContext.bounds;
            static_cast<void> (adapter->drawCustomSlot (
                graphics, *this, SkinRenderTarget::pluginList,
                "row.surface", SkinRenderTarget::surface, surfaceContext, rowKey));
        }
        drawTextSlot (graphics, *layout, "row.name", plugin.name, rowKey,
                      &rowContext);
        drawTextSlot (graphics, *layout, "row.manufacturer",
                      manufacturer, rowKey, &rowContext);
        drawTextSlot (graphics, *layout, "row.format",
                      (plugin.pluginFormatName == "AudioUnit" ? "AU" : plugin.pluginFormatName)
                          + (formatEnabled ? "" : " (off)"), rowKey, &rowContext);
    }

    void selectedRowsChanged (int row) override
    {
        if (! suppressSelection && onSelectionChanged) onSelectionChanged (row);
        repaint();
    }

    void listBoxItemDoubleClicked (int row, const juce::MouseEvent& event) override
    {
        if (! juce::isPositiveAndBelow (row, plugins.size())) return;
        if (event.mods.isShiftDown() && onActivateAndContinue) onActivateAndContinue();
        else if (onActivate) onActivate();
    }

    void listWasScrolled() override
    {
        if (auto* viewport = getViewport())
        {
            firstVisibleRow = juce::jmax (
                0, viewport->getViewPositionY() / getRowHeight());
        }
    }

    [[nodiscard]] int visibleRowCount() const
    {
        return juce::jmax (1, getViewport()->getMaximumVisibleHeight() / getRowHeight());
    }

    bool setFirstVisibleRow (int requested)
    {
        const auto maximum = juce::jmax (0, plugins.size() - visibleRowCount());
        const auto next = juce::jlimit (0, maximum, requested);
        firstVisibleRow = next;
        if (auto* viewport = getViewport())
            viewport->setViewPosition (
                viewport->getViewPositionX(),
                firstVisibleRow * getRowHeight());
        return true;
    }

    [[nodiscard]] std::optional<SkinResolvedRowLayout> rowLayout (int width) const
    {
        if (adapter == nullptr) return std::nullopt;
        SkinRenderContext context;
        context.bounds = { 0.0f, 0.0f, static_cast<float> (width), static_cast<float> (getHeight()) };
        context.tableRowCount = plugins.size();
        context.tableColumnCount = 3;
        return adapter->rowLayoutFor (*this, SkinRenderTarget::pluginList, context);
    }

    void drawTextSlot (juce::Graphics& graphics, const SkinResolvedRowLayout& layout,
                       juce::StringRef slot, const juce::String& text,
                       const juce::String& key,
                       const SkinRenderContext* ownerContext = nullptr)
    {
        const auto frame = layout.slots.find (juce::String (slot));
        if (frame == layout.slots.end()) return;
        SkinRenderContext context;
        context.bounds = frame->second;
        context.contentBounds = context.bounds;
        context.primaryText = text;
        context.state.enabled = true;
        if (ownerContext != nullptr)
        {
            context.extraLookup = ownerContext->extraLookup;
            context.state = ownerContext->state;
        }
        if (adapter != nullptr)
            static_cast<void> (adapter->drawCustomSlot (
                graphics, *this, SkinRenderTarget::pluginList,
                slot, SkinRenderTarget::label, context,
                key + ":" + juce::String (slot)));
    }

    JuceSkinAdapter* adapter = nullptr;
    PluginFormatPreferences preferences;
    juce::String emptyMessage;
    juce::Array<juce::PluginDescription> plugins;
    int firstVisibleRow = 0;
    bool suppressSelection = false;
};
