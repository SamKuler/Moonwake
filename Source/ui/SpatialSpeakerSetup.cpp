#include "SpatialSpeakerSetup.h"
#include "i18n/TranslationManager.h"
#include "OutputLayoutMenu.h"
#include "ConsoleActions.h"
#include "ui/SkinMenu.h"
#include "SpatialRoomView.h"
#include "ConsoleMixerComponent.h"
#include "JuceSkinAdapter.h"
#include "SkinScrollViewport.h"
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
    const auto name = localisedSpeakerName (channel);
    return abbreviation == name ? name : abbreviation + "   " + name;
}

juce::String portName (const AudioDeviceSettingsView& state, int port)
{
    if (port < 0) return I18n::tr ("studio.disconnected");
    if (static_cast<size_t> (port) >= state.outputChannels.size()) return I18n::tr ("studio.portUnavailable");
    const auto number = juce::String (port + 1);
    const auto name = state.outputChannels[static_cast<size_t> (port)].name;
    return number == name || "Output " + number == name ? I18n::tr ("studio.outputPrefix") + number : number + "   " + name;
}
}

SpatialSpeakerSetup::SpatialSpeakerSetup (ConsoleMixerComponent& owner, PlayerController& player, const SpatialRoom::Style& roomStyle)
    : mixer (owner), style (roomStyle), controller (player)
{
    setComponentID ("spatial.setup");
    setFocusContainerType (FocusContainerType::focusContainer);
    int order = 1;
    const auto add = [&] (juce::Component& part, const juce::String& id)
    {
        addChildComponent (part);
        part.setComponentID ("spatial.setup." + id);
        part.setExplicitFocusOrder (order++);
    };
    add (angles, "room");
    add (ports, "ports");
    for (auto* page : { &ports, &angles })
    {
        page->setRadioGroupId (2);
        page->onClick = [this, page]
        {
            if (onPageChange) onPageChange (page == &angles ? Page::positions : Page::ports);
        };
    }
    for (size_t i = 0; i < buttons.size(); ++i)
    {
        auto& button = buttons[i];
        add (button, "speaker." + juce::String (static_cast<int> (i)));
        button.setRadioGroupId (1);
        button.onClick = [this, i]
        {
            select (static_cast<int> (i));
            if (ports.getToggleState()) chooseRoute();
        };
    }
    add (azimuth, "azimuth");
    add (elevation, "elevation");
    add (routeButton, "route");
    add (reset, "reset");
    add (defaults, "defaults");
    routeButton.setVisible (true);
    JuceSkinAdapter::setButtonMark (routeButton, JuceSkinAdapter::ButtonMark::menu);
    routeButton.onClick = [this] { chooseRoute(); };
    azimuth.onChange = [this] (double value) { turn (true, value); };
    elevation.onChange = [this] (double value) { turn (false, value); };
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
    I18n::bind (*this, [this]
    {
        ports.setButtonText (I18n::tr ("studio.outputPorts"));
        angles.setButtonText (I18n::tr ("studio.positions"));
        reset.setButtonText (I18n::tr ("studio.resetPosition"));
        ports.setTitle (ports.getButtonText());
        angles.setTitle (angles.getButtonText());
        setTitle (I18n::tr ("studio.speakerPlacementAndChannelMapping"));
        ports.setTooltip (I18n::tr ("studio.assignEachMasterChannelToAHardware"));
        angles.setTooltip (I18n::tr ("studio.matchThePhysicalSpeakerAnglesToThe"));
        routeButton.setTitle (I18n::tr ("studio.channelMapping"));
        reset.setTitle (reset.getButtonText());
        reset.setTooltip (I18n::tr ("studio.restoreThisSpeakerSStandardAngles"));
        if (! channels.isEmpty())
        {
            refreshLabels();
            update();
        }
    });
}

void SpatialSpeakerSetup::sync (OutputLayout target, bool headphones, bool fixedPair, bool panning, Page page, bool opening)
{
    const auto revision = controller.getAudioDeviceConfigurationRevision();
    const bool monitor = controller.getMonitorMode() == MonitorMode::binaural;
    if (! channels.isEmpty() && layout == target && ears == headphones && pair == fixedPair && masterFeed == monitor
        && physicalPan == panning)
    {
        if (opening || ports.getToggleState() != (page == Page::ports)) showPage (page);
        else if (! ears && revision != deviceRevision)
        {
            deviceRevision = revision;
            update();
        }
        return;
    }
    layout = target;
    ears = headphones;
    pair = fixedPair;
    masterFeed = monitor;
    physicalPan = panning;
    deviceRevision = revision;
    channels = toAudioChannelSet (layout).getChannelTypes();
    for (int i = 0; i < maximumOutputChannels; ++i)
    {
        auto& button = buttons[static_cast<size_t> (i)];
        button.setVisible (i < channels.size());
    }
    refreshLabels();
    selected = 0;
    showPage (page);
}

void SpatialSpeakerSetup::refreshLabels()
{
    for (int i = 0; i < channels.size(); ++i)
        buttons[static_cast<size_t> (i)].setTitle (localisedSpeakerName (channels[i]));
    defaults.setTooltip (ears ? I18n::tr ("studio.restoreTheStandardAnglesAndInputAssignments")
                              : I18n::tr ("studio.restoreTheStandardAnglesAndKeepDevice"));
    defaults.setButtonText (ears ? I18n::tr ("studio.resetLayout") : I18n::tr ("studio.resetAllAngles"));
    defaults.setTitle (defaults.getButtonText());
    routeButton.setTooltip (masterFeed ? I18n::tr ("studio.chooseTheMasterChannelFeedingThisVirtual")
                          : ears ? I18n::tr ("studio.chooseTheInputChannelFeedingThisVirtual")
                                : I18n::tr ("studio.chooseTheHardwarePortForThisSpeaker"));
}

void SpatialSpeakerSetup::showPage (Page page)
{
    const bool positions = page == Page::positions;
    ports.setVisible (! ears);
    angles.setVisible (! ears);
    ports.setToggleState (! ears && ! positions, juce::dontSendNotification);
    angles.setToggleState (! ears && positions, juce::dontSendNotification);
    if (auto* skin = dynamic_cast<JuceSkinAdapter*> (&getLookAndFeel()))
        applyChannelStyles (*skin);
    routeButton.setVisible (ears);
    defaults.setVisible (ears || positions);
    select (selected);
    resized();
    repaint();
}

void SpatialSpeakerSetup::select (int index, bool focus)
{
    if (! juce::isPositiveAndBelow (index, channels.size())) return;
    selected = index;
    error.clear();
    auto& button = buttons[static_cast<size_t> (selected)];
    button.setToggleState (true, juce::dontSendNotification);
    if (focus)
    {
        SkinScrollViewport::revealInViewports (button);
        if (button.isShowing() && button.getPeer()) button.grabKeyboardFocus();
    }
    update();
    if (onChange) onChange();
}

Spatial::Position SpatialSpeakerSetup::referencePosition (Channel::ChannelType channel, std::optional<float> pairAngle)
{
    if (pairAngle) return { channel == Channel::left ? -*pairAngle : *pairAngle, 0 };
    return Spatial::speakerPosition (channel);
}

Spatial::Position SpatialSpeakerSetup::direction (const Spatial::Settings& settings) const
{
    const auto index = static_cast<size_t> (selected);
    const auto standard = referencePosition (channels[selected], pair ? std::optional (settings.speakerAngle) : std::nullopt);
    return settings.map (layout, ears).slots[index].position (standard);
}

juce::StringArray SpatialSpeakerSetup::outputPorts() const
{
    const auto current = controller.getAudioDeviceSettings();
    juce::StringArray result;
    for (const int port : current.outputRouting) result.add (portName (current, port));
    return result;
}

void SpatialSpeakerSetup::update()
{
    const auto state = controller.getSpatialSettings();
    const bool patching = ports.getToggleState();
    const bool positional = ! patching && channels[selected] != Channel::LFE;
    for (auto* c : std::initializer_list<juce::Component*> { &azimuth, &elevation, &reset })
        c->setVisible (positional);
    const auto p = direction (state);
    azimuth.setValue (p.azimuth);
    elevation.setValue (p.elevation);
    for (int i = 0; i < channels.size(); ++i)
    {
        auto& button = buttons[static_cast<size_t> (i)];
        button.setEnabled (true);
        JuceSkinAdapter::setButtonMark (button, patching ? JuceSkinAdapter::ButtonMark::menu
                                                        : JuceSkinAdapter::ButtonMark::none);
        button.setButtonText (shortName (channels[i]));
        button.setTooltip (button.getTitle());
    }
    juce::String label;
    if (ears)
    {
        const int input = state.map (layout, true).slots[static_cast<size_t> (selected)].input (selected);
        label = input < 0 ? I18n::tr ("studio.muted") : channelLabel (channels[input]);
    }
    else if (patching)
    {
        const auto current = controller.getAudioDeviceSettings();
        device = current.currentDeviceIdentifier;
        const bool available = current.outputRouting.size() == static_cast<size_t> (channels.size());
        for (int i = 0; i < channels.size(); ++i)
        {
            const auto index = static_cast<size_t> (i);
            auto& button = buttons[index];
            const auto port = available ? portName (current, current.outputRouting[index]) : I18n::tr ("studio.unavailableLabel");
            button.setButtonText (port);
            button.setTooltip (button.getTitle() + juce::String::fromUTF8 (" → ") + port);
            button.setEnabled (available);
        }
    }
    routeButton.setEnabled (label.isNotEmpty());
    routeButton.setTitle (shortName (channels[selected]) + (masterFeed ? I18n::tr ("studio.masterChannel") : ears ? I18n::tr ("studio.inputChannel") : I18n::tr ("studio.outputPort")));
    routeButton.setDescription (label);
    routeButton.setButtonText (label.isEmpty() ? I18n::tr ("studio.outputUnavailable") : label);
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
    if (ears)
    {
        const auto state = controller.getSpatialSettings();
        const auto current = state.map (layout, true).slots[static_cast<size_t> (selected)].input (selected);
        menu.addItem (1, I18n::tr ("studio.muteSpeaker"), true, current < 0);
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
        menu.addItem (1, I18n::tr ("studio.disconnect"), true, port < 0);
        for (int i = 0; i < current.availableOutputChannels; ++i)
            menu.addItem (i + 2, portName (current, i), true, port == i);
    }
    auto& anchor = ears ? routeButton : buttons[static_cast<size_t> (selected)];
    SkinMenu::show (std::move (menu), juce::PopupMenu::Options().withTargetComponent (&anchor).withMinimumWidth (anchor.getWidth()),
        [safe = juce::Component::SafePointer<SpatialSpeakerSetup> (this), i = selected, target = layout,
         virtualBus = ears, revision = deviceRevision] (int choice)
    {
        if (choice && safe && safe->isShowing() && safe->layout == target && safe->selected == i
            && safe->ears == virtualBus && (virtualBus || safe->ports.getToggleState()) && safe->deviceRevision == revision)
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
    auto& assignments = current.outputRouting;
    if (current.currentDeviceIdentifier != device || current.outputRouting.size() != static_cast<size_t> (channels.size())
        || deviceRevision != controller.getAudioDeviceConfigurationRevision())
        error = I18n::tr ("studio.outputChangedSelectThePortAgain");
    else
    {
        auto& before = assignments[static_cast<size_t> (selected)];
        if (const auto used = std::find (assignments.begin(), assignments.end(), input); input >= 0 && used != assignments.end())
            std::swap (*used, before);
        else
            before = input;
        error = controller.setOutputRouting (assignments);
        deviceRevision = controller.getAudioDeviceConfigurationRevision();
    }
    update();
    if (onChange) onChange();
}

void SpatialSpeakerSetup::applyChannelStyles (JuceSkinAdapter& skin)
{
    constexpr auto target = SkinRenderTarget::channelMixer;
    const bool patching = ports.getToggleState() && skin.hasSlotStyle (mixer, target, "spatial.port");
    for (auto& key : buttons)
        skin.applySlotStyle (key, mixer, target, patching ? "spatial.port" : "master.speakers", "strip.action");
}

void SpatialSpeakerSetup::applySkin (JuceSkinAdapter& skin)
{
    constexpr auto target = SkinRenderTarget::channelMixer;
    for (auto* page : { &ports, &angles })
        skin.applySlotStyle (*page, mixer, target, "master.speakers", "strip.action");
    applyChannelStyles (skin);
    skin.applySlotStyle (routeButton, mixer, target, "spatial.port", "strip.action");
    skin.applySlotStyle (defaults, mixer, target, "strip.route", "strip.action");
    const ConsoleActions::Toolbar actions (skin, mixer, style.ink.getPerceivedBrightness() < .5f);
    actions.apply (reset, "reload", "strip.action", "reset");
    constexpr auto surface = SkinRenderTarget::surface;
    for (auto* knob : { &azimuth, &elevation })
    {
        knob->applySkin (*this, surface, "inspector.knob", "inspector.field", "inspector.label");
        knob->setAccent (style.bed);
    }
}

int SpatialSpeakerSetup::minimumHeight() const
{
    const auto& panel = style.panel;
    if (ports.getToggleState()) return 2 * panel.pitch() + 92 + channels.size() * panel.portRowHeight;
    return 2 * panel.pitch() + 230 + ((channels.size() + 3) / 4) * 30;
}

void SpatialSpeakerSetup::resized()
{
    if (channels.isEmpty() || getLocalBounds().isEmpty()) return;
    const auto& panel = style.panel;
    auto area = panel.content (getLocalBounds());
    heading = panel.row (area);
    if (! ears)
    {
        auto pages = panel.row (area);
        angles.setBounds (pages.removeFromLeft (pages.getWidth() / 2));
        ports.setBounds (pages);
    }
    if (ports.getToggleState())
    {
        area.removeFromTop (10);
        for (int i = 0; i < channels.size(); ++i)
            buttons[static_cast<size_t> (i)].setBounds (area.removeFromTop (panel.portRowHeight)
                                                        .withTrimmedLeft (heading.getWidth() / 3).reduced (0, 3));
        area.removeFromTop (6);
        footer = area.removeFromTop (46);
        return;
    }
    const int columns = juce::jmin (4, channels.size());
    const int height = juce::jlimit (30, 43, getHeight() / 15);
    area.removeFromTop (6);
    for (int i = 0; i < channels.size(); ++i)
    {
        const int pitch = area.getWidth() + panel.gap;
        const int start = pitch * (i % columns) / columns;
        const int end = pitch * (i % columns + 1) / columns;
        buttons[static_cast<size_t> (i)].setBounds (area.getX() + start, area.getY() + i / columns * height,
                                                   end - start - panel.gap, height - 5);
    }
    area.removeFromTop (height * ((channels.size() + columns - 1) / columns) + 8);
    detail = area.removeFromTop (28);
    footer = area.removeFromBottom (40);
    auto actions = area.removeFromBottom (height);
    if (isIconOnlyAction (reset))
    {
        reset.setBounds (detail.removeFromRight (32));
        defaults.setBounds (actions.removeFromRight (128).reduced (0, 1));
    }
    else
    {
        reset.setBounds (actions.removeFromLeft (actions.getWidth() / 2).reduced (3, 1));
        defaults.setBounds (actions.reduced (3, 1));
    }
    area.removeFromBottom (8);
    if (ears)
    {
        routeButton.setBounds (area.removeFromBottom (height));
        routeHeading = area.removeFromBottom (26);
    }
    speakerArea = area.withSizeKeepingCentre (area.getWidth(), juce::jmin (140, area.getHeight()));
    auto knobs = speakerArea;
    azimuth.setBounds (knobs.removeFromLeft (knobs.getWidth() / 2));
    elevation.setBounds (knobs);
}

void SpatialSpeakerSetup::paint (juce::Graphics& g)
{
    SpatialRoom::drawRegion (g, mixer, "spatial.setup", getLocalBounds(), ports.getToggleState(), isEnabled());
    if (channels.isEmpty()) return;
    g.setColour (style.ink);
    g.setFont (style.title);
    g.drawText (ears ? I18n::tr ("studio.virtualSpeakers") : I18n::tr ("studio.physicalSpeakers"), heading, juce::Justification::centredLeft);
    g.setFont (style.font);
    g.setColour (style.muted);
    g.drawText (localisedOutputLayoutName (layout), heading, juce::Justification::centredRight);
    g.setColour (style.ink);
    g.setFont (style.heading);
    if (ports.getToggleState())
    {
        for (int i = 0; i < channels.size(); ++i)
        {
            const auto row = buttons[static_cast<size_t> (i)].getBounds();
            const auto name = Channel::getChannelTypeName (channels[i]);
            const auto label = row.withLeft (heading.getX()).withRight (row.getX() - style.panel.gap);
            g.drawText (juce::GlyphArrangement::getStringWidthInt (style.heading, name) <= label.getWidth() ? name : shortName (channels[i]),
                        label, juce::Justification::centredLeft);
        }
        g.setFont (style.font);
        g.setColour (error.isEmpty() ? style.muted : style.clip);
        g.drawFittedText (error.isNotEmpty() ? error : I18n::tr ("studio.occupiedPortsSwapChannels"),
                          footer, juce::Justification::centredLeft, 2, 1.0f);
        return;
    }
    g.drawText (channelLabel (channels[selected]), detail, juce::Justification::centredLeft);
    if (! azimuth.isVisible())
    {
        g.setColour (style.muted);
        g.drawFittedText (I18n::tr ("studio.lfeIsNonDirectional"), speakerArea, juce::Justification::centred, 2);
    }
    g.setColour (style.ink);
    const auto channel = shortName (channels[selected]);
    if (ears)
        g.drawText ((masterFeed ? I18n::tr ("studio.masterChannelFor") : I18n::tr ("studio.inputChannelFor")) + channel,
                    routeHeading, juce::Justification::centredLeft);
    g.setFont (style.font);
    g.setColour (error.isEmpty() ? style.muted : style.clip);
    g.drawFittedText (ears ? I18n::tr ("studio.headphoneRenderingOnly")
                    : physicalPan ? I18n::tr ("studio.matchTheAnglesToYourPhysicalSpeakers")
                                  : I18n::tr ("studio.anglesAffectPanningOnlyPortsStayFixed"),
                      footer, juce::Justification::centredLeft, 2, 1.0f);
}
