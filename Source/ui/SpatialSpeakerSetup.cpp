#include "SpatialSpeakerSetup.h"
#include "SpatialRoomView.h"
#include "ConsoleMixerComponent.h"
#include "JuceSkinAdapter.h"
#include "audio/SpatialHeadphones.h"

namespace
{
using Channel = juce::AudioChannelSet;
juce::String shortName (Channel::ChannelType channel)
{
    return channel == Channel::LFE ? "LFE" : Channel::getAbbreviatedChannelTypeName (channel);
}

juce::String channelLabel (Channel::ChannelType channel)
{
    const auto abbreviation = shortName (channel);
    const auto name = Channel::getChannelTypeName (channel);
    return abbreviation == name ? name : abbreviation + "   " + name;
}

juce::String portName (const AudioDeviceSettingsView& state, int port)
{
    if (port < 0) return "Disconnected";
    if (static_cast<size_t> (port) >= state.outputChannels.size()) return "Port unavailable";
    const auto number = juce::String (port + 1);
    const auto name = state.outputChannels[static_cast<size_t> (port)].name;
    return number == name || "Output " + number == name ? "Output " + number : number + "   " + name;
}
}

SpatialSpeakerSetup::SpatialSpeakerSetup (ConsoleMixerComponent& owner, PlayerController& player, const SpatialRoom::Style& roomStyle)
    : mixer (owner), style (roomStyle), controller (player)
{
    setComponentID ("spatial.setup");
    setTitle ("Speaker placement and channel mapping");
    setFocusContainerType (FocusContainerType::keyboardFocusContainer);
    int order = 1;
    const auto add = [&] (juce::Component& part, const juce::String& id)
    {
        addChildComponent (part);
        part.setComponentID ("spatial.setup." + id);
        part.setExplicitFocusOrder (order++);
    };
    for (size_t i = 0; i < buttons.size(); ++i)
    {
        auto& button = buttons[i];
        add (button, "speaker." + juce::String (static_cast<int> (i)));
        button.setRadioGroupId (1);
        button.onClick = [this, i] { select (static_cast<int> (i)); };
    }
    add (azimuth, "azimuth");
    add (elevation, "elevation");
    add (routeButton, "route");
    add (reset, "reset");
    add (defaults, "defaults");
    routeButton.setVisible (true);
    routeButton.setTitle ("Channel mapping");
    routeButton.onClick = [this] { chooseRoute(); };
    azimuth.onChange = [this] (double value) { turn (true, value); };
    elevation.onChange = [this] (double value) { turn (false, value); };
    reset.setTitle (reset.getButtonText());
    reset.setTooltip ("Restore this speaker's standard angles");
    reset.onClick = [this]
    {
        auto state = controller.getSpatialSettings();
        auto& edit = state.map (layout, ears).slots[static_cast<size_t> (selected)];
        edit = { 0, 0, false, edit.feed };
        publish (state);
    };
    defaults.setVisible (true);
    defaults.setTitle (defaults.getButtonText());
    defaults.onClick = [this]
    {
        auto state = controller.getSpatialSettings();
        state.map (layout, ears) = {};
        publish (state);
    };
}

void SpatialSpeakerSetup::sync (OutputLayout target, bool headphones, bool fixedPair, bool opening)
{
    const auto revision = controller.getAudioDeviceConfigurationRevision();
    if (! channels.isEmpty() && layout == target && ears == headphones && pair == fixedPair
        && (ears || revision == deviceRevision))
    {
        if (opening) { error.clear(); update(); }
        return;
    }
    layout = target;
    ears = headphones;
    pair = fixedPair;
    deviceRevision = revision;
    channels = toAudioChannelSet (layout).getChannelTypes();
    for (int i = 0; i < maximumOutputChannels; ++i)
    {
        auto& button = buttons[static_cast<size_t> (i)];
        button.setVisible (i < channels.size());
        if (button.isVisible())
        {
            button.setButtonText (shortName (channels[i]));
            button.setTitle (Channel::getChannelTypeName (channels[i]));
            button.setTooltip (button.getTitle());
        }
    }
    defaults.setTooltip (ears ? "Restore the standard angles and input assignments for this layout"
                              : "Restore the standard angles and keep device port assignments");
    defaults.setButtonText (ears ? "Reset layout" : "Reset all angles");
    defaults.setTitle (defaults.getButtonText());
    routeButton.setTooltip (ears ? "Choose the input channel feeding this virtual speaker"
                                : "Choose the hardware port for this speaker");
    select (0);
    resized();
}

void SpatialSpeakerSetup::select (int index)
{
    if (! juce::isPositiveAndBelow (index, channels.size())) return;
    selected = index;
    error.clear();
    buttons[static_cast<size_t> (selected)].setToggleState (true, juce::dontSendNotification);
    update();
    if (onChange) onChange();
}

Spatial::Position SpatialSpeakerSetup::direction (const Spatial::Settings& settings) const
{
    const auto index = static_cast<size_t> (selected);
    return settings.map (layout, ears).slots[index].position (pair ? Spatial::sources (settings, {})[index]
                                                               : Spatial::speakerPosition (channels[selected]));
}

std::array<juce::String, 2> SpatialSpeakerSetup::stereoOutputs() const
{
    const auto current = controller.getAudioDeviceSettings();
    if (current.outputRouting.size() != 2) return {};
    return { portName (current, current.outputRouting[0]), portName (current, current.outputRouting[1]) };
}

void SpatialSpeakerSetup::update()
{
    const auto state = controller.getSpatialSettings();
    const bool positional = channels[selected] != Channel::LFE;
    for (auto* c : std::initializer_list<juce::Component*> { &azimuth, &elevation, &reset })
        c->setVisible (positional);
    const auto p = direction (state);
    azimuth.setValue (p.azimuth);
    elevation.setValue (p.elevation);
    juce::String label;
    if (ears)
    {
        const int input = state.map (layout, true).slots[static_cast<size_t> (selected)].input (selected);
        label = input < 0 ? "Muted" : channelLabel (channels[input]);
    }
    else
    {
        const auto current = controller.getAudioDeviceSettings();
        device = current.currentDeviceIdentifier;
        if (current.outputRouting.size() == static_cast<size_t> (channels.size()))
            label = portName (current, current.outputRouting[static_cast<size_t> (selected)]);
    }
    routeButton.setEnabled (label.isNotEmpty());
    routeButton.setTitle (shortName (channels[selected]) + (ears ? " input channel" : " output port"));
    routeButton.setDescription (label);
    routeButton.setButtonText (label.isEmpty() ? juce::String ("Output unavailable") : label + juce::String::fromUTF8 ("  ▾"));
    repaint();
}

void SpatialSpeakerSetup::publish (Spatial::Settings state)
{
    controller.setSpatialSettings (state);
    update();
    if (onChange) onChange();
}

void SpatialSpeakerSetup::turn (bool horizontal, double value)
{
    auto state = controller.getSpatialSettings();
    auto p = direction (state);
    (horizontal ? p.azimuth : p.elevation) = static_cast<float> (value);
    state.map (layout, ears).slots[static_cast<size_t> (selected)].setPosition (p);
    controller.setSpatialSettings (state);
    if (onChange) onChange();
}

void SpatialSpeakerSetup::chooseRoute()
{
    juce::PopupMenu menu;
    menu.setLookAndFeel (&routeButton.getLookAndFeel());
    if (ears)
    {
        const auto state = controller.getSpatialSettings();
        const auto current = state.map (layout, true).slots[static_cast<size_t> (selected)].input (selected);
        menu.addItem (1, "Mute speaker", true, current < 0);
        for (int i = 0; i < channels.size(); ++i)
            if ((channels[i] == Channel::LFE) == (channels[selected] == Channel::LFE))
                menu.addItem (i + 2, channelLabel (channels[i]), true, current == i);
    }
    else
    {
        const auto current = controller.getAudioDeviceSettings();
        if (current.currentDeviceIdentifier != device || current.outputRouting.size() != static_cast<size_t> (channels.size()))
            return update();
        const int port = current.outputRouting[static_cast<size_t> (selected)];
        menu.addItem (1, "Disconnect", true, port < 0);
        for (int i = 0; i < current.availableOutputChannels; ++i)
            menu.addItem (i + 2, portName (current, i), true, port == i);
    }
    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&routeButton).withMinimumWidth (routeButton.getWidth()),
        [safe = juce::Component::SafePointer<SpatialSpeakerSetup> (this), i = selected, target = layout,
         virtualBus = ears, revision = deviceRevision] (int choice)
    {
        if (choice && safe && safe->isShowing() && safe->layout == target && safe->selected == i
            && safe->ears == virtualBus && safe->deviceRevision == revision)
            safe->route (choice - 2);
    });
}

void SpatialSpeakerSetup::route (int input)
{
    error.clear();
    if (ears)
    {
        auto state = controller.getSpatialSettings();
        state.map (layout, true).assign (selected, input);
        return publish (state);
    }
    auto current = controller.getAudioDeviceSettings();
    auto& ports = current.outputRouting;
    if (current.currentDeviceIdentifier != device || current.outputRouting.size() != static_cast<size_t> (channels.size())
        || deviceRevision != controller.getAudioDeviceConfigurationRevision())
        error = "Output changed. Select the port again.";
    else
    {
        auto& before = ports[static_cast<size_t> (selected)];
        if (const auto used = std::find (ports.begin(), ports.end(), input); input >= 0 && used != ports.end())
            std::swap (*used, before);
        else
            before = input;
        error = controller.setOutputRouting (ports);
        deviceRevision = controller.getAudioDeviceConfigurationRevision();
    }
    update();
    if (onChange) onChange();
}

void SpatialSpeakerSetup::applySkin (JuceSkinAdapter& skin)
{
    constexpr auto target = SkinRenderTarget::channelMixer;
    for (auto& key : buttons)
        skin.applySlotStyle (key, mixer, target, "master.speakers", "strip.action");
    for (auto* key : { &routeButton, &reset, &defaults })
        skin.applySlotStyle (*key, mixer, target, "strip.action");
    constexpr auto surface = SkinRenderTarget::surface;
    for (auto* knob : { &azimuth, &elevation })
    {
        knob->applySkin (*this, surface, "inspector.knob", "inspector.field", "inspector.label");
        knob->setAccent (style.bed);
    }
}

int SpatialSpeakerSetup::minimumHeight() const
{
    return 294 + ((channels.size() + 3) / 4) * 30;
}

void SpatialSpeakerSetup::resized()
{
    if (channels.isEmpty() || getLocalBounds().isEmpty()) return;
    auto area = getLocalBounds().reduced (12, 8);
    heading = area.removeFromTop (28);
    const int columns = juce::jmin (4, channels.size());
    const int height = juce::jlimit (30, 43, getHeight() / 15);
    area.removeFromTop (6);
    for (int i = 0; i < channels.size(); ++i)
    {
        const int start = area.getWidth() * (i % columns) / columns;
        const int end = area.getWidth() * (i % columns + 1) / columns;
        buttons[static_cast<size_t> (i)].setBounds (area.getX() + start + 2, area.getY() + i / columns * height,
                                                   end - start - 4, height - 5);
    }
    area.removeFromTop (height * ((channels.size() + columns - 1) / columns) + 8);
    detail = area.removeFromTop (24);
    footer = area.removeFromBottom (40);
    auto actions = area.removeFromBottom (height);
    reset.setBounds (actions.removeFromLeft (actions.getWidth() / 2).reduced (3, 1));
    defaults.setBounds (actions.reduced (3, 1));
    area.removeFromBottom (8);
    routeButton.setBounds (area.removeFromBottom (height));
    routeHeading = area.removeFromBottom (26);
    speakerArea = area.withSizeKeepingCentre (area.getWidth(), juce::jmin (140, area.getHeight()));
    auto knobs = speakerArea;
    azimuth.setBounds (knobs.removeFromLeft (knobs.getWidth() / 2));
    elevation.setBounds (knobs);
}

void SpatialSpeakerSetup::paint (juce::Graphics& g)
{
    if (channels.isEmpty()) return;
    g.setColour (style.ink);
    g.setFont (style.title);
    g.drawText (ears ? "Virtual speakers" : "Speaker outputs", heading, juce::Justification::centredLeft);
    g.setFont (style.font);
    g.setColour (style.muted);
    g.drawText (outputLayoutDisplayName (layout), heading, juce::Justification::centredRight);
    g.setColour (style.ink);
    g.setFont (style.heading);
    g.drawText (channelLabel (channels[selected]), detail, juce::Justification::centredLeft);
    if (! azimuth.isVisible())
    {
        g.setColour (style.muted);
        g.drawFittedText ("LFE is non-directional.", speakerArea, juce::Justification::centred, 2);
    }
    g.setColour (style.ink);
    const auto channel = shortName (channels[selected]);
    g.drawText (ears ? "Input channel for " + channel : "Output port for " + channel, routeHeading, juce::Justification::centredLeft);
    g.setFont (style.font);
    g.setColour (error.isEmpty() ? style.muted : style.clip);
    g.drawFittedText (error.isNotEmpty() ? error : ears ? "Assigning an input already in use swaps the two speakers."
                    : "Port changes affect all playback. Occupied ports swap assignments.",
                      footer, juce::Justification::centredLeft, 2, 1.0f);
}
