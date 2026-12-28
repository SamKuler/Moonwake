#include "ConsoleInsertParameters.h"
#include "ConsoleInspectorComponent.h"
#include "ConsoleKnob.h"
#include "i18n/TranslationManager.h"
#include "ConsolePalette.h"
#include "JuceSkinAdapter.h"
#include "app/PlayerController.h"
#include "plugins/PluginControlScope.h"
#include "plugins/IsolatedPluginInstance.h"

namespace
{
using Parameter = juce::AudioProcessorParameter;

// Both the floating editor and the compact controls edit the same hosted processor.
// Keep the node alive until all outstanding gestures for its parameters have ended.
struct ParameterControl
{
    ParameterControl (Parameter& p, bool isolated)
        : parameter (p), knob (p.getName (18), 0, 1, p.getDefaultValue(), ConsoleKnob::Scale::linear, {}, 3, true, ConsoleKnob::NameMode::literal)
    {
        knob.setHelp (p.getName (100));
        auto& slider = knob.slider();
        const auto steps = p.getNumSteps();
        if (p.isDiscrete() && steps > 1)
            slider.setRange (0, 1, 1.0 / (steps - 1));
        slider.textFromValueFunction = [this] (double value)
        {
            const PluginControlScope control;
            auto text = parameter.getText (static_cast<float> (value), 24).trim();
            if (text.isEmpty()) text = juce::String (value, 3);
            const auto unit = parameter.getLabel().trim();
            return unit.isEmpty() || text.endsWithIgnoreCase (unit) ? text : text + " " + unit;
        };
        if (isolated)
            I18n::bind (knob, [this] { knob.makeReadoutReadOnly (I18n::tr ("studio.isolatedDial")); });
        else
            slider.valueFromTextFunction = [this] (const juce::String& text)
            {
                const PluginControlScope control;
                return parameter.getValueForText (text);
            };
        slider.onDragStart = [this] { begin(); };
        slider.onDragEnd = [this] { end(); };
        knob.onChange = [this] (double value)
        {
            const PluginControlScope control;
            const bool discreteEdit = ! changing;
            if (discreteEdit) begin();
            parameter.setValueNotifyingHost (static_cast<float> (value));
            if (discreteEdit) end();
        };
        knob.setValue (p.getValue());
    }

    ~ParameterControl()
    {
        end();
        knob.slider().onDragEnd = nullptr;
    }

    void begin()
    {
        if (changing) return;
        const PluginControlScope control;
        changing = true;
        parameter.beginChangeGesture();
    }

    void end()
    {
        if (! changing) return;
        const PluginControlScope control;
        changing = false;
        parameter.endChangeGesture();
    }

    Parameter& parameter;
    ConsoleKnob knob;
    bool changing = false;
};

class InsertParameters final : public juce::Component, private juce::Timer
{
public:
    InsertParameters (PlayerController& player, ConsoleInspectorComponent& inspector,
                      const ConsoleChannelId& channel, int slot)
        : controller (player), owner (inspector), channelId (channel), slotId (slot)
    {
        I18n::bind (*this, [this] { setTitle (I18n::tr ("studio.consoleInsertParameters")); repaint(); });
        updateProcessor();
        startTimerHz (15);
    }

    ~InsertParameters() override { stopTimer(); }

    void resized() override
    {
        const int count = static_cast<int> (controls.size());
        if (count == 0) return;
        const auto minimumWidth = count * minimumColumnWidth;
        auto area = getLocalBounds().reduced (juce::jlimit (0, inset, (getWidth() - minimumWidth) / 2), 0);
        const int spacing = count > 1 ? juce::jlimit (0, gap, (area.getWidth() - minimumWidth) / (count - 1)) : 0;
        if (columnWidth > 0)
            area = area.withSizeKeepingCentre (juce::jmin (area.getWidth(), columnWidth * count + spacing * (count - 1)),
                                               area.getHeight());
        for (int i = 0; i < count; ++i)
        {
            const auto remaining = count - i;
            const int width = (area.getWidth() - spacing * (remaining - 1)) / remaining;
            controls[static_cast<size_t> (i)]->knob.setBounds (area.removeFromLeft (width));
            area.removeFromLeft (spacing);
        }
    }

    void lookAndFeelChanged() override
    {
        auto* skin = dynamic_cast<JuceSkinAdapter*> (&owner.getLookAndFeel());
        const auto metric = [&] (const char* key, float fallback, float maximum)
        {
            const auto value = skin ? skin->metricTokenFor (owner, SkinRenderTarget::surface, key, fallback) : fallback;
            return juce::roundToInt (juce::jlimit (0.f, maximum, value));
        };
        inset = metric ("metrics.inspector.parameterInset", 4, 12);
        gap = metric ("metrics.inspector.parameterGap", 0, 48);
        columnWidth = metric ("metrics.inspector.parameterWidth", 0, 480);
        if (columnWidth > 0) columnWidth = juce::jmax (minimumColumnWidth, columnWidth);
        const ConsolePalette palette (owner);
        for (auto& control : controls)
        {
            control->knob.applySkin (owner, SkinRenderTarget::surface, "inspector.knob", "inspector.field", "inspector.label");
            control->knob.setAccent (palette.plugin (pluginIdentifier));
        }
        resized();
    }

    void paint (juce::Graphics& g) override
    {
        if (! controls.empty()) return;
        const auto message = node ? I18n::tr ("studio.consoleNoAutomation") : I18n::tr ("studio.consolePluginUnavailable");
        if (auto* skin = dynamic_cast<JuceSkinAdapter*> (&owner.getLookAndFeel()))
        {
            SkinRenderContext context;
            context.bounds = getLocalBounds().toFloat();
            context.primaryText = message;
            context.textAlignment = "center";
            context.state.enabled = isEnabled() && node != nullptr;
            const auto* slot = skin->hasSlotStyle (owner, SkinRenderTarget::surface, "inspector.empty")
                             ? "inspector.empty" : "inspector.label";
            if (skin->drawCustomSlot (g, owner, SkinRenderTarget::surface, slot, SkinRenderTarget::label,
                                      context, "empty:" + channelId + ":" + juce::String (slotId))) return;
        }
        g.setColour (findColour (juce::Label::textColourId));
        g.drawText (message, getLocalBounds(), juce::Justification::centred);
    }

private:
    void timerCallback() override
    {
        if (PluginControlScope::isActive()) return;
        if (! isShowing())
        {
            if (node && controller.retainChannelPluginForEditor (channelId, slotId) != node)
            {
                const PluginControlScope scope;
                controls.clear();
                node = nullptr;
            }
            return;
        }
        updateProcessor();
        const PluginControlScope scope;
        for (auto& control : controls)
            if (! control->changing)
            {
                const auto value = control->parameter.getValue();
                // The helper can publish native text after the dial reaches its new value.
                if (isolated || ! juce::exactlyEqual (value, static_cast<float> (control->knob.getValue())))
                    control->knob.setValue (value, isolated);
            }
    }

    void updateProcessor()
    {
        const PluginControlScope scope;
        auto current = controller.retainChannelPluginForEditor (channelId, slotId);
        if (current == node) return;
        controls.clear();
        node = std::move (current);
        if (node)
        {
            auto& processor = *node->getProcessor();
           #if JUCE_MAC
            isolated = dynamic_cast<IsolatedPluginInstance*> (&processor) != nullptr;
           #endif
            if (const auto* channel = controller.getConsoleState().findChannel (channelId))
                if (const auto* slot = channel->inserts.getSlotById (slotId))
                    pluginIdentifier = slot->pluginIdentifier;
            const auto* bypass = processor.getBypassParameter();
            for (auto* p : processor.getParameters())
            {
                if (p == bypass || ! p->isAutomatable() || (p->getCategory() >> 16) == 2) continue;
                auto& knob = controls.emplace_back (std::make_unique<ParameterControl> (*p, isolated))->knob;
                knob.setExplicitFocusOrder (static_cast<int> (controls.size()));
                addAndMakeVisible (knob);
                if (controls.size() == 4) break;
            }
        }
        lookAndFeelChanged();
        repaint();
    }

    PlayerController& controller;
    ConsoleInspectorComponent& owner;
    const ConsoleChannelId channelId;
    const int slotId;
    juce::AudioProcessorGraph::Node::Ptr node;
    juce::String pluginIdentifier;
    static constexpr int minimumColumnWidth = 40;
    int inset = 4, gap = 0, columnWidth = 0;
    bool isolated = false;
    std::vector<std::unique_ptr<ParameterControl>> controls;
};
}

std::unique_ptr<juce::Component> makeConsoleInsertParameters (PlayerController& controller,
                                                            ConsoleInspectorComponent& owner,
                                                            const ConsoleChannelId& channel, int slot)
{
    return std::make_unique<InsertParameters> (controller, owner, channel, slot);
}
