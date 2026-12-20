#include "AudioSettingsPanel.h"
#include "ui/SkinMenu.h"

#include "SettingsSkinContext.h"
#include "ui/OutputLayoutMenu.h"
#include "ui/OutputStageComponent.h"

#include "audio/OutputLayout.h"

#include <algorithm>
#include <array>

namespace
{
juce::StringArray channelNames (OutputLayout layout)
{
    juce::StringArray names;
    for (const auto channel : toAudioChannelSet (layout).getChannelTypes())
        names.add (juce::AudioChannelSet::getAbbreviatedChannelTypeName (channel));
    return names;
}

constexpr int systemRate = 10001, sourceRate = 10002;
constexpr int firstMonitorAction = 6;

juce::String sampleRateLabel (double rate)
{
    return rate >= 1000.0 ? juce::String (rate / 1000.0, 3).trimCharactersAtEnd ("0").trimCharactersAtEnd (".") + " kHz"
                          : juce::String (rate, 0) + " Hz";
}
} // namespace

class AudioSettingsPanel::ChannelMapView final : public juce::ListBox,
                                                 private juce::ListBoxModel
{
public:
    using RouteChangeCallback = std::function<void (const std::vector<int>&, const juce::String&, OutputLayout)>;

    explicit ChannelMapView (JuceSkinAdapter* adapterToUse)
        : juce::ListBox ("Output channel map", nullptr),
          adapter (adapterToUse)
    {
        setTitle ("Output channel map");
        setInterceptsMouseClicks (true, true);
        setRouteChangeCallback ({});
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

    ~ChannelMapView() override { setModel (nullptr); }

    void setState (OutputLayout layoutToUse, const AudioDeviceSettingsView& settings)
    {
        deviceLayout = layoutToUse;
        names = settings.outputRouting.empty() ? juce::StringArray {} : channelNames (deviceLayout);
        outputs = settings.outputChannels;
        activeOutputs = settings.activeOutputChannels;
        routing = settings.outputRouting;
        deviceIdentifier = settings.currentDeviceIdentifier;
        resized();
        updateContent();
        repaint();
        if (auto* handler = getAccessibilityHandler())
            handler->notifyAccessibilityEvent (
                juce::AccessibilityEvent::structureChanged);
    }

    void setOutputProcessingAvailable (bool available)
    {
        setEnabled (available && ! outputs.empty());
    }

    void setRouteChangeCallback (RouteChangeCallback callback)
    {
        onRouteChange = std::move (callback);
        const auto editable = static_cast<bool> (onRouteChange);
        setName (editable ? "Output routing" : "Read-only output channel map");
        setDescription (editable
            ? "Choose a physical output or disconnect each device channel using its output selector."
            : "Shows how device channels map to CoreAudio outputs.");
        setWantsKeyboardFocus (false);
        setMouseClickGrabsKeyboardFocus (false);
        getViewport()->getViewedComponent()->setInterceptsMouseClicks (editable, editable);
    }

    [[nodiscard]] int displayedCount() const noexcept
    {
        return names.size();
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
                graphics, *this, SkinRenderTarget::channelMap,
                background, onRouteChange ? "settings.audio.routing" : "settings.audio.channelMap"));

        juce::ListBox::paint (graphics);
        if (names.isEmpty())
            if (const auto layout = rowLayout (getWidth()))
                drawTextSlot (graphics, *layout, "empty.message", "No output channels available.", "empty");
    }

    void resized() override
    {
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
        // Changing row metrics can reveal the scrollbar and cross a width breakpoint.
        if (const auto availableWidth = getViewport()->getMaximumVisibleWidth(); availableWidth != width)
        {
            applyRows (availableWidth);
            juce::ListBox::resized();
        }
        if (adapter != nullptr)
            adapter->configureListContentClip (*this, SkinRenderTarget::channelMap);
    }

private:
    class Header final : public juce::Component
    {
    public:
        explicit Header (ChannelMapView& ownerToUse) : owner (ownerToUse) {}
        void paint (juce::Graphics& graphics) override
        {
            if (const auto layout = owner.rowLayout (owner.getViewport()->getMaximumVisibleWidth()))
                owner.drawTextSlot (graphics, *layout, "header.label", "Output routing", "heading");
        }

        std::unique_ptr<juce::AccessibilityHandler>
            createAccessibilityHandler() override
        {
            return juce::Component::createIgnoredAccessibilityHandler (*this);
        }

    private:
        ChannelMapView& owner;
    };

    int getNumRows() override { return names.size(); }

    juce::String getNameForRow (int row) override
    {
        if (! juce::isPositiveAndBelow (row, names.size()))
            return {};
        return names[row] + " to " + destinationLabel (row)
            + (onRouteChange ? ". Choose an output using the selector."
                             : (isConnected (row) ? ", connected" : ", unavailable"));
    }

    void paintListBoxItem (int rowNumber, juce::Graphics& graphics,
                           int width, int height, bool) override
    {
        if (! juce::isPositiveAndBelow (rowNumber, names.size()))
            return;
        const auto layout = rowLayout (width);
        if (! layout) return;
        SkinRenderContext rowContext;
        rowContext.bounds = { 0.0f, 0.0f, static_cast<float> (width), static_cast<float> (height) };
        rowContext.contentBounds = rowContext.bounds;
        const auto connected = isConnected (rowNumber);
        const auto sourceLabel = names[rowNumber];
        const auto destination = destinationLabel (rowNumber);
        rowContext.state.enabled = onRouteChange ? isEnabled() : connected;
        rowContext.extraLookup = [rowNumber, sourceLabel,
                                  destination, connected] (std::string_view path)
            -> std::optional<SkinExpressionValue>
        {
            return SettingsSkinContext::channelMapValue (
                path, rowNumber, sourceLabel, destination, connected);
        };
        const auto rowKey = "channel:" + juce::String (rowNumber);
        if (const auto surface = layout->slots.find ("row.surface"); surface != layout->slots.end())
        {
            auto surfaceContext = rowContext;
            surfaceContext.bounds = surface->second;
            surfaceContext.contentBounds = surfaceContext.bounds;
            static_cast<void> (adapter->drawCustomSlot (
                graphics, *this, SkinRenderTarget::channelMap,
                "row.surface", SkinRenderTarget::surface, surfaceContext, rowKey));
        }
        drawTextSlot (graphics, *layout, "row.source", sourceLabel,
                      rowKey, &rowContext);
        if (! onRouteChange)
            drawTextSlot (graphics, *layout, "row.destination", destination,
                          rowKey, &rowContext);
    }

    bool isConnected (int row) const
    {
        const auto physical = routing[static_cast<size_t> (row)];
        return std::any_of (activeOutputs.begin(), activeOutputs.end(),
            [physical] (const auto& output) { return output.deviceChannelIndex == physical; });
    }

    juce::String portLabel (const AudioDeviceOutputChannel& output) const
    {
        return onRouteChange ? juce::String (output.deviceChannelIndex + 1) + " - " + output.name
                             : output.name;
    }

    juce::String destinationLabel (int row) const
    {
        if (! juce::isPositiveAndBelow (row, static_cast<int> (routing.size()))) return "Unavailable";
        const auto physical = routing[static_cast<size_t> (row)];
        if (physical < 0) return "Disconnected";
        for (const auto& output : outputs)
            if (output.deviceChannelIndex == physical) return portLabel (output);
        return "Output " + juce::String (physical + 1) + " (unavailable)";
    }

    class RoutingRow final : public juce::Component
    {
    public:
        explicit RoutingRow (ChannelMapView& ownerToUse) : owner (ownerToUse)
        {
            addAndMakeVisible (output);
            output.onChange = [this]
            {
                if (output.getSelectedId() == 0 || ! owner.onRouteChange) return;
                auto requested = currentRouting;
                requested[static_cast<size_t> (row)] = output.getSelectedId() - 2;
                owner.onRouteChange (requested, device, layout);
            };
        }

        void update (int index)
        {
            if (row != index || device != owner.deviceIdentifier
                || layout != owner.deviceLayout || currentRouting != owner.routing)
                output.hidePopup();
            row = index;
            currentRouting = owner.routing;
            device = owner.deviceIdentifier;
            layout = owner.deviceLayout;
            output.setTitle ("Output for " + owner.names[row]);
            output.setTooltip ("Choose the physical output for " + owner.names[row]);
            output.clear (juce::dontSendNotification);
            const auto selected = currentRouting[static_cast<size_t> (row)];
            output.addItem ("Disconnected", 1);
            for (const auto& port : owner.outputs)
            {
                const auto id = port.deviceChannelIndex + 2;
                output.addItem (owner.portLabel (port), id);
                output.setItemEnabled (id, port.deviceChannelIndex == selected
                    || std::find (currentRouting.begin(), currentRouting.end(), port.deviceChannelIndex) == currentRouting.end());
            }
            output.setSelectedId (selected + 2, juce::dontSendNotification);
            if (output.getSelectedId() == 0)
                output.setText (owner.destinationLabel (row), juce::dontSendNotification);
            resized();
        }

        void resized() override
        {
            if (const auto geometry = owner.rowLayout (getWidth()))
            {
                auto slot = geometry->slots.find ("row.output");
                if (slot == geometry->slots.end()) slot = geometry->slots.find ("row.destination");
                if (slot != geometry->slots.end()) output.setBounds (slot->second.toNearestInt());
            }
            if (owner.adapter != nullptr)
                owner.adapter->applySlotStyle (output, owner, SkinRenderTarget::channelMap, "row.output");
        }

        void focusOfChildComponentChanged (FocusChangeType) override
        {
            if (hasKeyboardFocus (true)) owner.scrollToEnsureRowIsOnscreen (row);
        }

    private:
        ChannelMapView& owner;
        juce::ComboBox output;
        std::vector<int> currentRouting;
        juce::String device;
        OutputLayout layout = OutputLayout::stereo;
        int row = 0;
    };

    juce::Component* refreshComponentForRow (int row, bool, juce::Component* existing) override
    {
        if (! onRouteChange || ! juce::isPositiveAndBelow (row, static_cast<int> (routing.size())))
        {
            delete existing;
            return nullptr;
        }
        auto* control = dynamic_cast<RoutingRow*> (existing);
        if (control == nullptr) control = new RoutingRow (*this);
        control->update (row);
        return control;
    }

    [[nodiscard]] std::optional<SkinResolvedRowLayout> rowLayout (int width) const
    {
        if (adapter == nullptr) return std::nullopt;
        SkinRenderContext context;
        context.bounds = { 0.0f, 0.0f, static_cast<float> (width), static_cast<float> (getHeight()) };
        context.tableRowCount = names.size();
        context.tableColumnCount = 2;
        return adapter->rowLayoutFor (*this, SkinRenderTarget::channelMap, context);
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
        context.state.enabled = isEnabled();
        if (ownerContext != nullptr)
            context.extraLookup = ownerContext->extraLookup;
        if (adapter != nullptr)
            static_cast<void> (adapter->drawCustomSlot (
                graphics, *this, SkinRenderTarget::channelMap,
                slot, SkinRenderTarget::label, context,
                key + ":" + juce::String (slot)));
    }

    JuceSkinAdapter* adapter = nullptr;
    RouteChangeCallback onRouteChange;
    juce::StringArray names;
    std::vector<AudioDeviceOutputChannel> outputs;
    std::vector<AudioDeviceOutputChannel> activeOutputs;
    std::vector<int> routing;
    juce::String deviceIdentifier;
    OutputLayout deviceLayout = OutputLayout::stereo;
};

AudioSettingsPanel::AudioSettingsPanel (PlayerController& controllerToUse,
                                        JuceSkinAdapter* adapter)
    : controller (controllerToUse),
      channelMap (std::make_unique<ChannelMapView> (adapter)),
      routing (std::make_unique<ChannelMapView> (adapter))
{
    headingLabel.setText ("Audio", juce::dontSendNotification);
    headingLabel.setName ("Audio settings");
    headingLabel.setTitle ("Audio and CoreAudio settings");
    headingLabel.setJustificationType (juce::Justification::centredLeft);
    playbackHeading.setText ("Playback", juce::dontSendNotification);

    inputLabel.setText ("Audio source", juce::dontSendNotification);
    inputStatusLabel.setName ("Live input status");
    inputStatusLabel.setJustificationType (juce::Justification::centredLeft);
    inputBox.setTitle ("Audio source");
    inputBox.setTooltip ("Choose the music player for local and online music, system audio, or an input device. Live input uses Moonwake's effects and output settings.");
    inputToggleButton.setTitle ("Start or stop live input");
    inputToggleButton.setTooltip ("Start or stop the selected live audio source.");
    inputBox.onChange = [this] { applyInputSelection(); };
    inputToggleButton.onClick = [this]
    {
        const auto succeeded = controller.setPlaying (! controller.isPlaying());
        refreshLiveInputStatus();
        reportStatus (controller.getLastStatusMessage(), ! succeeded);
    };

    systemPlaybackToggle.setTitle ("Use system playback for music");
    systemPlaybackDescription.setTitle ("System playback details");
    systemPlaybackDescription.setJustificationType (juce::Justification::centredLeft);
    systemPlaybackToggle.onClick = [this]
    {
        if (controller.isLiveInputSelected())
        {
            refreshSystemPlaybackStatus();
            return;
        }
        const auto succeeded = controller.setSystemPlaybackEnabled (systemPlaybackToggle.getToggleState());
        refresh();
        reportStatus (controller.getLastStatusMessage(), ! succeeded);
    };

    deviceLabel.setText ("Output device", juce::dontSendNotification);
    sampleRateFieldLabel.setText ("Sample rate", juce::dontSendNotification);
    bufferSizeLabel.setText ("Buffer size", juce::dontSendNotification);
    channelLayoutLabel.setText ("Mix layout", juce::dontSendNotification);

    deviceBox.setTextWhenNothingSelected ("Output device");
    sampleRateBox.setTextWhenNothingSelected ("Sample rate");
    bufferSizeBox.setTextWhenNothingSelected ("Buffer size");
    channelLayoutBox.setTextWhenNothingSelected ("Mix layout");

    deviceBox.setTitle ("CoreAudio output device");
    deviceConfigurationButton.setButtonText ("Output options");
    deviceConfigurationButton.setTitle ("Output options");
    deviceConfigurationButton.setTooltip ("Speaker and headphone monitoring, device profile, resampling, exclusive output and device settings.");
    sampleRateBox.setTitle ("Audio sample rate");
    bufferSizeBox.setTitle ("Audio buffer size");
    channelLayoutBox.setTitle ("Mix layout");

    deviceBox.onChange = [this] { applyDeviceSelection(); };
    sampleRateBox.onChange = [this] { applySampleRateSelection(); };
    bufferSizeBox.onChange = [this] { applyBufferSizeSelection(); };
    channelLayoutBox.onChange = [this] { applyChannelLayoutSelection(); };
    deviceConfigurationButton.onClick = [this]
    {
        const auto device = controller.getAudioDeviceSettings();
        const auto policy = controller.getOutputPolicy();
        const auto saved = controller.hasDeviceProfile();
        juce::PopupMenu menu;
        menu.addSectionHeader (device.currentDevice + " · " + sampleRateLabel (device.currentSampleRate));
        juce::PopupMenu monitoring;
        monitoring.setLookAndFeel (&deviceConfigurationButton.getLookAndFeel());
        addMonitoringChoices (monitoring, controller.getOutputLayout(), controller.getMonitorMode(),
                              device.availableOutputChannels, firstMonitorAction, controller.getSpatialSettings().monitorBypassed,
                              controller.isLiveInputSelected() && ! controller.isSpatialSourceAvailable());
        menu.addSubMenu ("Speakers and headphones", std::move (monitoring));
        menu.addSeparator();
        menu.addItem (1, saved ? "Update device profile" : "Save as device profile", device.currentDeviceIdentifier.isNotEmpty());
        if (saved) menu.addItem (2, "Stop restoring this profile");
        menu.addSeparator();
        menu.addItem (3, "High-quality resampling", true, policy.highQuality);
       #if JUCE_MAC
        menu.addItem (4, "Exclusive output during playback", ! controller.isLiveInputSelected(), policy.exclusive);
       #endif
        menu.addSeparator();
        menu.addItem (5, juce::String::fromUTF8 ("Configure audio device…"));
        SkinMenu::show (std::move (menu), juce::PopupMenu::Options().withTargetComponent (&deviceConfigurationButton),
            [this, owner = juce::Component::SafePointer<juce::TextButton> (&deviceConfigurationButton),
             uid = device.currentDeviceIdentifier] (int action)
        {
            if (! owner || ! owner->isEnabled() || action == 0) return;
            if (uid != controller.getAudioDeviceSettings().currentDeviceIdentifier)
                return reportStatus ("The output device changed. Open its options again.", true);
            juce::String message, error;
            if (action == 1)
            {
                error = controller.rememberDeviceProfile().getErrorMessage();
                message = "Output, mix and playback settings will be restored when you switch to this device.";
            }
            else if (action == 2)
            {
                controller.forgetDeviceProfile();
                message = "Automatic restore turned off. The listening preset is still available.";
            }
            else if (action == 5) error = controller.openAudioDeviceConfiguration();
            else if (action >= firstMonitorAction)
            {
                const auto mode = static_cast<MonitorMode> (action - firstMonitorAction);
                if (onMixChange) return onMixChange (controller.mixForMonitor (mode), mode);
                error = controller.setMonitorMode (mode);
                message = controller.getLastStatusMessage();
            }
            else
            {
                auto next = controller.getOutputPolicy();
                if (action == 3) next.highQuality = ! next.highQuality;
                if (action == 4) next.exclusive = ! next.exclusive;
                error = controller.setOutputPolicy (next);
            }
            refresh();
            if (error.isNotEmpty() || message.isNotEmpty()) reportStatus (error.isNotEmpty() ? error : message, error.isNotEmpty());
        });
    };
    routing->setRouteChangeCallback ([this] (const std::vector<int>& requestedRouting,
                                           const juce::String& device, OutputLayout layout)
    {
        if (controller.getAudioDeviceSettings().currentDeviceIdentifier != device
            || controller.getDeviceOutputLayout() != layout)
        {
            refresh();
            reportStatus ("The output device or port layout changed. Choose the output again.", true);
            return;
        }
        const auto error = controller.setOutputRouting (requestedRouting);
        refresh();
        reportStatus (error.isNotEmpty() ? error : "Output routing updated.", error.isNotEmpty());
    });
    refresh();
}

AudioSettingsPanel::~AudioSettingsPanel() = default;

void AudioSettingsPanel::setStatusCallback (StatusCallback callback)
{
    statusCallback = std::move (callback);
}

void AudioSettingsPanel::addTo (juce::Component& parent)
{
    for (auto* component : std::array<juce::Component*, 20> {
             &inputLabel, &inputBox, &inputToggleButton, &inputStatusLabel, &headingLabel, &playbackHeading, &outputHeading,
             &systemPlaybackToggle, &systemPlaybackDescription, &deviceLabel, &sampleRateFieldLabel, &bufferSizeLabel,
             &channelLayoutLabel, &deviceBox, &deviceConfigurationButton, &sampleRateBox, &bufferSizeBox, &channelLayoutBox,
             channelMap.get(), routing.get() })
        parent.addAndMakeVisible (component);
}

void AudioSettingsPanel::bind (SkinComponentBindings& bindings,
                               SkinValidationReport& report)
{
    static_cast<void> (bindings.bind ("settings.audio.heading", headingLabel, report));
    static_cast<void> (bindings.bind ("settings.audio.playbackHeading", playbackHeading, report));
    static_cast<void> (bindings.bind ("settings.audio.outputHeading", outputHeading, report));
    static_cast<void> (bindings.bind ("settings.audio.inputLabel", inputLabel, report));
    static_cast<void> (bindings.bind ("settings.audio.input", inputBox, report));
    static_cast<void> (bindings.bind ("settings.audio.inputToggle", inputToggleButton, report));
    static_cast<void> (bindings.bind ("settings.audio.inputStatus", inputStatusLabel, report));
    static_cast<void> (bindings.bind ("settings.audio.systemPlayback", systemPlaybackToggle, report));
    static_cast<void> (bindings.bind ("settings.audio.systemPlaybackDescription", systemPlaybackDescription, report));
    static_cast<void> (bindings.bind ("settings.audio.deviceLabel", deviceLabel, report));
    static_cast<void> (bindings.bind ("settings.audio.sampleRateLabel", sampleRateFieldLabel, report));
    static_cast<void> (bindings.bind ("settings.audio.bufferSizeLabel", bufferSizeLabel, report));
    static_cast<void> (bindings.bind ("settings.audio.channelLayoutLabel", channelLayoutLabel, report));
    static_cast<void> (bindings.bind ("settings.audio.device", deviceBox, report));
    static_cast<void> (bindings.bind ("settings.audio.deviceConfiguration", deviceConfigurationButton, report));
    static_cast<void> (bindings.bind ("settings.audio.sampleRate", sampleRateBox, report));
    static_cast<void> (bindings.bind ("settings.audio.bufferSize", bufferSizeBox, report));
    static_cast<void> (bindings.bind ("settings.audio.channelLayout", channelLayoutBox, report));
    static_cast<void> (bindings.bind ("settings.audio.channelMap", *channelMap, report));
    static_cast<void> (bindings.bind ("settings.audio.routing", *routing, report));
}

void AudioSettingsPanel::setVisible (bool shouldBeVisible)
{
    headingLabel.setVisible (shouldBeVisible);
    playbackHeading.setVisible (shouldBeVisible);
    outputHeading.setVisible (shouldBeVisible);
    inputLabel.setVisible (shouldBeVisible);
    inputBox.setVisible (shouldBeVisible);
    inputToggleButton.setVisible (shouldBeVisible);
    inputStatusLabel.setVisible (shouldBeVisible);
    systemPlaybackToggle.setVisible (shouldBeVisible);
    systemPlaybackDescription.setVisible (shouldBeVisible);
    deviceLabel.setVisible (shouldBeVisible);
    sampleRateFieldLabel.setVisible (shouldBeVisible);
    bufferSizeLabel.setVisible (shouldBeVisible);
    channelLayoutLabel.setVisible (shouldBeVisible);
    deviceBox.setVisible (shouldBeVisible);
    deviceConfigurationButton.setVisible (shouldBeVisible);
    sampleRateBox.setVisible (shouldBeVisible);
    bufferSizeBox.setVisible (shouldBeVisible);
    channelLayoutBox.setVisible (shouldBeVisible);
    channelMap->setVisible (shouldBeVisible);
    routing->setVisible (shouldBeVisible);
}

void AudioSettingsPanel::refresh()
{
    const juce::ScopedValueSetter<bool> guard (refreshing, true);
    lastDeviceRevision = controller.getAudioDeviceConfigurationRevision();
    const auto settings = controller.getAudioDeviceSettings();
    const auto viewState = controller.getViewState();

    inputIds.clear();
    inputIds.add (juce::String {});
    inputBox.clear (juce::dontSendNotification);
    inputBox.addItem ("Music player", 1);
    for (const auto& input : controller.getAudioInputDevices())
    {
        inputIds.add (input.id);
        const auto channels = input.channels > 0 ? " / " + juce::String (input.channels) + " channels" : juce::String {};
        inputBox.addItem (input.name + channels, inputIds.size());
    }
    auto inputIndex = inputIds.indexOf (controller.getSelectedAudioInputId());
    if (inputIndex < 0)
    {
        inputIds.add (controller.getSelectedAudioInputId());
        inputBox.addItem (viewState.selectedTrackTitle + " (unavailable)", inputIds.size());
        inputIndex = inputIds.size() - 1;
    }
    inputBox.setSelectedItemIndex (inputIndex, juce::dontSendNotification);
    lastSyncedInputId = controller.getSelectedAudioInputId();

    availableDevices = settings.devices;
    deviceBox.clear (juce::dontSendNotification);
    if (settings.supportsSystemDefault)
        deviceBox.addItem (juce::String::fromUTF8 ("System default — ") + (settings.currentDevice.isNotEmpty() && settings.followsSystemDefault
            ? settings.currentDevice : juce::String ("follow output")), 1);
    for (int index = 0; index < availableDevices.size(); ++index)
        deviceBox.addItem (availableDevices[index], index + 2);
    const auto deviceIndex = availableDevices.indexOf (settings.currentDevice);
    deviceBox.setSelectedId (settings.followsSystemDefault && settings.supportsSystemDefault ? 1
        : deviceIndex >= 0 ? deviceIndex + 2 : 0, juce::dontSendNotification);

    availableSampleRates = settings.sampleRates;
    sampleRateBox.clear (juce::dontSendNotification);
    for (int index = 0; index < availableSampleRates.size(); ++index)
        sampleRateBox.addItem (sampleRateLabel (availableSampleRates[index]), index + 1);
    sampleRateBox.addSeparator();
    sampleRateBox.addItem ("System", systemRate);
    sampleRateBox.addItem ("Match source", sourceRate);
    const auto mode = controller.getOutputPolicy().mode;
    const auto selectedRate = mode == SampleRateMode::system ? systemRate
        : mode == SampleRateMode::matchSource ? sourceRate : availableSampleRates.indexOf (settings.currentSampleRate) + 1;
    sampleRateBox.setSelectedId (selectedRate, juce::dontSendNotification);
    sampleRateBox.setTooltip (viewState.sampleRatePolicyStatus + " · " + sampleRateLabel (settings.currentSampleRate)
        + ". Select a rate to keep it fixed.");

    availableBufferSizes = settings.bufferSizes;
    bufferSizeBox.clear (juce::dontSendNotification);
    for (int index = 0; index < availableBufferSizes.size(); ++index)
        bufferSizeBox.addItem (juce::String (availableBufferSizes[index]) + " samples",
                               index + 1);
    bufferSizeBox.setSelectedItemIndex (
        availableBufferSizes.indexOf (settings.currentBufferSize),
        juce::dontSendNotification);

    lastMixLayout = viewState.outputLayout;
    lastMonitorMode = viewState.monitorMode;
    updateOutputLayoutMenu (channelLayoutBox, mixLayoutCapacity (settings.availableOutputChannels, lastMonitorMode), "channels");
    channelLayoutBox.setSelectedId (static_cast<int> (lastMixLayout) + 1, juce::dontSendNotification);
    const auto headphones = lastMonitorMode != MonitorMode::speakers;
    lastMonitorBypass = headphones && controller.getSpatialSettings().monitorBypassed;
    const auto route = OutputStageComponent::monitorDescription (viewState, lastMonitorBypass);
    const auto heading = viewState.systemPlaybackActive ? juce::String ("Output") : juce::String::fromUTF8 ("Output · ") + route;
    outputHeading.setText (heading, juce::dontSendNotification);
    outputHeading.setTooltip (heading);
    channelLayoutBox.setTooltip (viewState.systemPlaybackActive ? "System playback controls the output format."
        : lastMonitorBypass ? route + "\nResume headphone rendering in Spatial > Monitor."
        : lastMonitorMode == MonitorMode::before ? "HRTF feeds a stereo mixer. Choose a mix-first headphone mode for more channels."
        : headphones ? route + "\nChoose Direct output for speaker calibration."
        : "Choose a mix for the device's " + juce::String (settings.availableOutputChannels)
            + " outputs. For headphones, choose Monitoring in Output options.");
    channelMap->setState (viewState.deviceOutputLayout, settings);
    routing->setState (viewState.deviceOutputLayout, settings);
    // Device discovery can change the output revision. Reconcile it on the next poll.
    updateInputStatus();
}

void AudioSettingsPanel::refreshLiveInputStatus()
{
    if (lastDeviceRevision != controller.getAudioDeviceConfigurationRevision()
        || lastMixLayout != controller.getOutputLayout() || lastMonitorMode != controller.getMonitorMode()
        || (lastMonitorMode != MonitorMode::speakers && lastMonitorBypass != controller.getSpatialSettings().monitorBypassed))
    {
        refresh();
        return;
    }
    const juce::ScopedValueSetter<bool> guard (refreshing, true);
    updateInputStatus();
}

void AudioSettingsPanel::updateInputStatus()
{
    const auto& inputId = controller.getSelectedAudioInputId();
    // Preserve the widget's pending asynchronous choice until the controller handles it.
    if (lastSyncedInputId != inputId)
    {
        const auto index = inputIds.indexOf (inputId);
        if (index >= 0) inputBox.setSelectedItemIndex (index, juce::dontSendNotification);
        lastSyncedInputId = inputId;
    }
    const auto selected = controller.isLiveInputSelected();
    const auto status = controller.getLiveInputStatus();
    inputToggleButton.setEnabled (selected);
    inputToggleButton.setButtonText (status.active && selected ? "Stop input" : "Start input");
    juce::String text = "Music player";
    if (selected)
    {
        if (status.error.isNotEmpty()) text = status.error;
        else if (status.waitingForInput) text = juce::String::fromUTF8 ("Waiting for microphone access…");
        else if (status.active)
            text = "Listening / " + sampleRateLabel (status.sampleRate) + " / "
                + juce::String (status.channels) + " channels";
        else text = "Ready. Start input to listen.";
    }
    inputStatusLabel.setText (text, juce::dontSendNotification);
    inputStatusLabel.setTooltip (text);
    refreshSystemPlaybackStatus();
}

void AudioSettingsPanel::refreshSystemPlaybackStatus()
{
    const auto supported = PlayerController::supportsSystemPlayback();
    const auto liveInput = controller.isLiveInputSelected();
    const auto active = controller.isSystemPlaybackActive();
    const juce::String description = ! supported ? "System playback is unavailable on this platform."
        : liveInput && lastMonitorBypass ? "Live input uses Moonwake's effects. Headphone rendering is bypassed."
        : liveInput && lastMonitorMode != MonitorMode::speakers ? "Live input uses Moonwake's effects and headphone monitoring."
        : liveInput ? "Live input uses Moonwake's effects, speaker routing and calibration."
        : active ? "The system manages audio format. Effects, monitoring, routing and calibration are bypassed."
        : "Play music through the system, bypassing effects, monitoring, routing and calibration.";
    systemPlaybackToggle.getToggleStateValue() = controller.isSystemPlaybackEnabled();
    systemPlaybackToggle.setEnabled (supported && ! liveInput);
    systemPlaybackToggle.setToggleState (controller.isSystemPlaybackEnabled(), juce::dontSendNotification);
    systemPlaybackToggle.setDescription (description);
    systemPlaybackToggle.setTooltip (description);
    systemPlaybackDescription.setText (description, juce::dontSendNotification);
    systemPlaybackDescription.setTooltip (description);
    deviceBox.setTitle (active ? "System playback output device" : "Audio output device");
    for (auto* control : std::array<juce::Component*, 4> {
             &deviceConfigurationButton, &sampleRateBox, &bufferSizeBox, &channelLayoutBox })
        control->setEnabled (! active);
    channelMap->setOutputProcessingAvailable (! active);
    routing->setOutputProcessingAvailable (! active);
}

void AudioSettingsPanel::applyInputSelection()
{
    if (refreshing) return;
    const auto index = inputBox.getSelectedItemIndex();
    if (! juce::isPositiveAndBelow (index, inputIds.size())) return;
    const auto error = controller.selectAudioInput (inputIds[index]);
    refresh();
    reportStatus (error.isNotEmpty() ? error : controller.getLastStatusMessage(), error.isNotEmpty());
}

void AudioSettingsPanel::applyDeviceSelection()
{
    if (refreshing || deviceBox.getSelectedId() <= 0)
        return;
    const auto index = deviceBox.getSelectedId() - 2;
    if (deviceBox.getSelectedId() != 1 && ! juce::isPositiveAndBelow (index, availableDevices.size())) return;
    const auto error = deviceBox.getSelectedId() == 1 ? controller.selectSystemDefaultOutput()
        : controller.selectOutputDevice (availableDevices[index]);
    refresh();
    reportStatus (error.isNotEmpty() ? error : controller.getLastStatusMessage(),
                  error.isNotEmpty());
}

void AudioSettingsPanel::applySampleRateSelection()
{
    if (refreshing)
        return;
    const auto selected = sampleRateBox.getSelectedId();
    if (selected == systemRate || selected == sourceRate)
    {
        auto policy = controller.getOutputPolicy();
        policy.mode = selected == sourceRate ? SampleRateMode::matchSource : SampleRateMode::system;
        const auto result = controller.setOutputPolicy (policy);
        refresh();
        if (result.isNotEmpty()) reportStatus (result, true);
        return;
    }
    const auto index = sampleRateBox.getSelectedItemIndex();
    if (! juce::isPositiveAndBelow (index, availableSampleRates.size()))
        return;
    const auto error = controller.setAudioSampleRate (availableSampleRates[index]);
    refresh();
    reportStatus (error.isNotEmpty() ? error : controller.getLastStatusMessage(),
                  error.isNotEmpty());
}

void AudioSettingsPanel::applyBufferSizeSelection()
{
    if (refreshing)
        return;
    const auto index = bufferSizeBox.getSelectedItemIndex();
    if (! juce::isPositiveAndBelow (index, availableBufferSizes.size()))
        return;
    const auto error = controller.setAudioBufferSize (availableBufferSizes[index]);
    refresh();
    reportStatus (error.isNotEmpty() ? error : controller.getLastStatusMessage(),
                  error.isNotEmpty());
}

void AudioSettingsPanel::applyChannelLayoutSelection()
{
    if (refreshing)
        return;
    const auto selectedId = channelLayoutBox.getSelectedId();
    if (selectedId == 0)
    {
        refresh();
        return;
    }
    const auto layout = static_cast<OutputLayout> (selectedId - 1);
    if (onMixChange) return onMixChange (layout, controller.getMonitorMode());
    const auto error = controller.setOutputLayout (layout);
    refresh();
    reportStatus (error.isNotEmpty() ? error : controller.getLastStatusMessage(),
                  error.isNotEmpty());
}

void AudioSettingsPanel::reportStatus (const juce::String& message, bool isError)
{
    if (statusCallback)
        statusCallback (message, isError);
}

juce::ComboBox& AudioSettingsPanel::inputControl() noexcept { return inputBox; }
juce::TextButton& AudioSettingsPanel::inputToggleControl() noexcept { return inputToggleButton; }
juce::Label& AudioSettingsPanel::inputStatusControl() noexcept { return inputStatusLabel; }
juce::ToggleButton& AudioSettingsPanel::systemPlaybackControl() noexcept { return systemPlaybackToggle; }
juce::ComboBox& AudioSettingsPanel::deviceControl() noexcept { return deviceBox; }
juce::TextButton& AudioSettingsPanel::deviceConfigurationControl() noexcept { return deviceConfigurationButton; }
juce::ComboBox& AudioSettingsPanel::sampleRateControl() noexcept { return sampleRateBox; }
juce::ComboBox& AudioSettingsPanel::bufferSizeControl() noexcept { return bufferSizeBox; }
juce::ComboBox& AudioSettingsPanel::channelLayoutControl() noexcept { return channelLayoutBox; }
juce::Label& AudioSettingsPanel::headingControl() noexcept { return headingLabel; }
juce::Component& AudioSettingsPanel::channelMapControl() noexcept { return *channelMap; }
juce::Component& AudioSettingsPanel::routingControl() noexcept { return *routing; }
int AudioSettingsPanel::displayedChannelCount() const noexcept { return channelMap->displayedCount(); }
