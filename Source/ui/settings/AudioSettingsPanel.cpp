#include "i18n/NumberFormat.h"
#include "AudioSettingsPanel.h"
#include "ui/SkinListBox.h"
#include "i18n/TranslationManager.h"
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
} // namespace

class AudioSettingsPanel::ChannelMapView final : public SkinListBox,
                                                 private juce::ListBoxModel
{
public:
    using RouteChangeCallback = std::function<void (const std::vector<int>&, const juce::String&, OutputLayout)>;

    explicit ChannelMapView (JuceSkinAdapter* adapterToUse)
        : SkinListBox (I18n::tr ("studio.outputChannelMap"), adapterToUse, SkinRenderTarget::channelMap)
    {
        setInterceptsMouseClicks (true, true);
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
        I18n::bind (*this, [this]
        {
            setTitle (I18n::tr ("studio.outputChannelMap"));
            setRouteChangeCallback (onRouteChange);
            const juce::ScopedValueSetter<bool> guard (relabelling, true);
            updateContent();
        });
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
        setName (editable ? I18n::tr ("studio.outputRouting") : I18n::tr ("studio.readOnlyOutputChannelMap"));
        setDescription (editable
            ? I18n::tr ("studio.chooseAPhysicalOutputOrDisconnectEach")
            : I18n::tr ("studio.showsHowDeviceChannelsMapToCoreaudio"));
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
                background));

        juce::ListBox::paint (graphics);
        if (names.isEmpty())
            if (const auto layout = rowLayout (getWidth()))
                drawSlot (graphics, *layout, "empty.message", I18n::tr ("studio.noOutputChannelsAvailable"), "empty");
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
                owner.drawSlot (graphics, *layout, "header.label", I18n::tr ("studio.outputRouting"), "heading");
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
        if (! juce::isPositiveAndBelow (row, names.size())
            || ! juce::isPositiveAndBelow (row, static_cast<int> (routing.size())))
            return {};
        const bool disconnected = routing[static_cast<size_t> (row)] < 0;
        auto summary = disconnected
            ? I18n::format ("studio.unroutedChannel", { { "channel", names[row] } })
            : I18n::format ("studio.routeSummary", { { "channel", names[row] },
                                                     { "destination", destinationLabel (row, static_cast<bool> (onRouteChange)) } });
        if (onRouteChange)
            summary += I18n::tr ("studio.chooseAnOutputUsingTheSelector");
        else if (! disconnected)
            summary += isConnected (row) ? I18n::tr ("studio.connectedNote") : I18n::tr ("studio.unavailableNote");
        return summary;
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
        rowContext.state = readOnlyRowState (rowNumber, onRouteChange || connected);
        rowContext.extraLookup = [rowNumber, sourceLabel,
                                  destination, connected] (std::string_view path)
            -> std::optional<SkinExpressionValue>
        {
            return SettingsSkinContext::channelMapValue (
                path, rowNumber, sourceLabel, destination, connected);
        };
        const auto rowKey = "channel:" + juce::String (rowNumber);
        drawSlot (graphics, *layout, "row.surface", {}, rowKey, &rowContext);
        drawSlot (graphics, *layout, "row.source", sourceLabel, rowKey, &rowContext);
        if (! onRouteChange)
            drawSlot (graphics, *layout, "row.destination", destination, rowKey, &rowContext);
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

    juce::String destinationLabel (int row, bool includeAvailability = true) const
    {
        if (! juce::isPositiveAndBelow (row, static_cast<int> (routing.size()))) return I18n::tr ("studio.unavailableLabel");
        const auto physical = routing[static_cast<size_t> (row)];
        if (physical < 0) return I18n::tr ("studio.disconnected");
        for (const auto& output : outputs)
            if (output.deviceChannelIndex == physical) return portLabel (output);
        auto label = I18n::tr ("studio.outputPrefix") + juce::String (physical + 1);
        if (includeAvailability) label += I18n::tr ("studio.unavailable");
        return label;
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
            const bool changed = row != index || device != owner.deviceIdentifier
                              || layout != owner.deviceLayout || currentRouting != owner.routing;
            if (changed) output.hidePopup();
            row = index;
            currentRouting = owner.routing;
            device = owner.deviceIdentifier;
            layout = owner.deviceLayout;
            output.setTitle (I18n::format ("studio.outputFor", { { "channel", owner.names[row] } }));
            output.setTooltip (I18n::format ("studio.chooseThePhysicalOutputFor", { { "channel", owner.names[row] } }));
            const auto selected = currentRouting[static_cast<size_t> (row)];
            const auto pending = owner.relabelling && ! changed ? output.getSelectedId() : 0;
            output.clear (juce::dontSendNotification);
            output.addItem (I18n::tr ("studio.disconnected"), 1);
            for (const auto& port : owner.outputs)
            {
                const auto id = port.deviceChannelIndex + 2;
                output.addItem (owner.portLabel (port), id);
                output.setItemEnabled (id, port.deviceChannelIndex == selected
                    || std::find (currentRouting.begin(), currentRouting.end(), port.deviceChannelIndex) == currentRouting.end());
            }
            output.setSelectedId (pending != 0 ? pending : selected + 2, juce::dontSendNotification);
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

    RouteChangeCallback onRouteChange;
    juce::StringArray names;
    std::vector<AudioDeviceOutputChannel> outputs;
    std::vector<AudioDeviceOutputChannel> activeOutputs;
    std::vector<int> routing;
    juce::String deviceIdentifier;
    OutputLayout deviceLayout = OutputLayout::stereo;
    bool relabelling = false;
};

AudioSettingsPanel::AudioSettingsPanel (PlayerController& controllerToUse,
                                        JuceSkinAdapter* adapter)
    : controller (controllerToUse),
      channelMap (std::make_unique<ChannelMapView> (adapter)),
      routing (std::make_unique<ChannelMapView> (adapter))
{
    inputBox.onChange = [this] { applyInputSelection(); };
    inputToggleButton.onClick = [this]
    {
        const auto succeeded = controller.setPlaying (! controller.isPlaying());
        refreshLiveInputStatus();
        reportStatus (controller.getLastStatusMessage(), ! succeeded);
    };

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
        menu.addSectionHeader (device.currentDevice + " · " + I18n::sampleRateText (device.currentSampleRate));
        juce::PopupMenu monitoring;
        monitoring.setLookAndFeel (&deviceConfigurationButton.getLookAndFeel());
        addMonitoringChoices (monitoring, controller.getOutputLayout(), controller.getMonitorMode(),
                              device.availableOutputChannels, firstMonitorAction, controller.getSpatialSettings().monitorBypassed,
                              controller.isLiveInputSelected() && ! controller.isSpatialSourceAvailable());
        SkinMenu::subMenu (menu, "headphones", I18n::tr ("studio.speakersAndHeadphones"), std::move (monitoring));
        menu.addSeparator();
        SkinMenu::add (menu, "save", 1, saved ? I18n::tr ("studio.updateDeviceProfile") : I18n::tr ("studio.saveAsDeviceProfile"), device.currentDeviceIdentifier.isNotEmpty());
        if (saved) SkinMenu::add (menu, "unlink", 2, I18n::tr ("studio.stopRestore"));
        menu.addSeparator();
        menu.addItem (3, I18n::tr ("studio.highQualityResampling"), true, policy.highQuality);
       #if JUCE_MAC
        menu.addItem (4, I18n::tr ("studio.exclusiveOutputDuringPlayback"), ! controller.isLiveInputSelected(), policy.exclusive);
       #endif
        menu.addSeparator();
        SkinMenu::add (menu, "settings", 5, I18n::tr ("studio.configureAudioDevice"));
        SkinMenu::show (std::move (menu), juce::PopupMenu::Options().withTargetComponent (&deviceConfigurationButton),
            [this, owner = juce::Component::SafePointer<juce::TextButton> (&deviceConfigurationButton),
             uid = device.currentDeviceIdentifier] (int action)
        {
            if (! owner || ! owner->isEnabled() || action == 0) return;
            if (uid != controller.getAudioDeviceSettings().currentDeviceIdentifier)
                return reportStatus (I18n::tr ("studio.theOutputDeviceChangedOpenItsOptions"), true);
            juce::String message, error;
            if (action == 1)
            {
                error = controller.rememberDeviceProfile().getErrorMessage();
                message = I18n::tr ("studio.outputMixAndPlaybackSettingsWillBe");
            }
            else if (action == 2)
            {
                controller.forgetDeviceProfile();
                message = I18n::tr ("studio.automaticRestoreTurnedOffTheListeningPreset");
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
            reportStatus (I18n::tr ("studio.theOutputDeviceOrPortLayoutChanged"), true);
            return;
        }
        const auto error = controller.setOutputRouting (requestedRouting);
        refresh();
        reportStatus (error.isNotEmpty() ? error : I18n::tr ("studio.outputRoutingUpdated"), error.isNotEmpty());
    });
    I18n::bind (headingLabel, [this]
    {
        systemPlaybackToggle.setButtonText (I18n::tr ("studio.useSystemPlayback"));
        headingLabel.setText (I18n::tr ("studio.audio"), juce::dontSendNotification);
        headingLabel.setName (I18n::tr ("studio.audioSettings"));
        headingLabel.setTitle (I18n::tr ("studio.audioAndCoreaudioSettings"));
        headingLabel.setJustificationType (juce::Justification::centredLeft);
        playbackHeading.setText (I18n::tr ("studio.playback"), juce::dontSendNotification);

        inputLabel.setText (I18n::tr ("studio.audioSource"), juce::dontSendNotification);
        inputStatusLabel.setName (I18n::tr ("studio.liveInputStatus"));
        inputStatusLabel.setJustificationType (juce::Justification::centredLeft);
        inputBox.setTitle (I18n::tr ("studio.audioSource"));
        inputBox.setTooltip (I18n::tr ("studio.chooseTheMusicPlayerForLocalAnd"));
        inputToggleButton.setTitle (I18n::tr ("studio.startOrStopLiveInput"));
        inputToggleButton.setTooltip (I18n::tr ("studio.startOrStopTheSelectedLiveAudio"));
        systemPlaybackToggle.setTitle (I18n::tr ("studio.useSystemPlaybackForMusic"));
        systemPlaybackDescription.setTitle (I18n::tr ("studio.systemPlaybackDetails"));
        systemPlaybackDescription.setJustificationType (juce::Justification::centredLeft);
        deviceLabel.setText (I18n::tr ("studio.outputDevice"), juce::dontSendNotification);
        sampleRateFieldLabel.setText (I18n::tr ("studio.sampleRate"), juce::dontSendNotification);
        bufferSizeLabel.setText (I18n::tr ("studio.bufferSize"), juce::dontSendNotification);
        channelLayoutLabel.setText (I18n::tr ("studio.mixLayout"), juce::dontSendNotification);

        deviceBox.setTextWhenNothingSelected (I18n::tr ("studio.outputDevice"));
        sampleRateBox.setTextWhenNothingSelected (I18n::tr ("studio.sampleRate"));
        bufferSizeBox.setTextWhenNothingSelected (I18n::tr ("studio.bufferSize"));
        channelLayoutBox.setTextWhenNothingSelected (I18n::tr ("studio.mixLayout"));
        for (auto* box : { &inputBox, &deviceBox, &sampleRateBox, &bufferSizeBox, &channelLayoutBox })
            box->setTextWhenNoChoicesAvailable (I18n::tr ("native.noChoices"));

        deviceBox.setTitle (I18n::tr ("studio.coreaudioOutputDevice"));
        deviceConfigurationButton.setButtonText (I18n::tr ("studio.outputOptions"));
        deviceConfigurationButton.setTitle (I18n::tr ("studio.outputOptions"));
        deviceConfigurationButton.setTooltip (I18n::tr ("studio.speakerAndHeadphoneMonitoringDeviceProfileResampling"));
        sampleRateBox.setTitle (I18n::tr ("studio.audioSampleRate"));
        bufferSizeBox.setTitle (I18n::tr ("studio.audioBufferSize"));
        channelLayoutBox.setTitle (I18n::tr ("studio.mixLayout"));
        if (! inputIds.isEmpty()) refreshMenus (true);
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
    deviceSettings = controller.getAudioDeviceSettings();
    availableInputs = controller.getAudioInputDevices();
    refreshMenus (false);
}

void AudioSettingsPanel::refreshMenus (bool languageOnly)
{
    // Reuse the current device list and preserve pending asynchronous selections when relabelling.
    const juce::ScopedValueSetter<bool> guard (refreshing, true);
    const auto& settings = deviceSettings;
    const auto viewState = controller.getViewState();
    const auto inputSelection = inputBox.getSelectedItemIndex();
    inputIds.clear();
    inputIds.add (juce::String {});
    inputBox.clear (juce::dontSendNotification);
    inputBox.addItem (I18n::tr ("studio.musicPlayer"), 1);
    for (const auto& input : availableInputs)
    {
        inputIds.add (input.id);
        const auto channels = input.channels > 0 ? " / " + localisedChannelCount (input.channels) : juce::String {};
        const auto name = input.isSystemAudio ? I18n::tr ("studio.systemAudio") : input.name;
        inputBox.addItem (name + channels, inputIds.size());
    }
    auto inputIndex = inputIds.indexOf (controller.getSelectedAudioInputId());
    if (inputIndex < 0)
    {
        inputIds.add (controller.getSelectedAudioInputId());
        inputBox.addItem (viewState.selectedTrackTitle + I18n::tr ("studio.unavailable"), inputIds.size());
        inputIndex = inputIds.size() - 1;
    }
    inputBox.setSelectedItemIndex (languageOnly ? inputSelection : inputIndex, juce::dontSendNotification);
    if (! languageOnly) lastSyncedInputId = controller.getSelectedAudioInputId();

    const int deviceSelection = deviceBox.getSelectedId();
    deviceBox.clear (juce::dontSendNotification);
    if (settings.supportsSystemDefault)
        deviceBox.addItem (I18n::tr ("studio.systemDefault") + (settings.currentDevice.isNotEmpty() && settings.followsSystemDefault
            ? settings.currentDevice : I18n::tr ("studio.followOutput")), 1);
    for (int index = 0; index < settings.devices.size(); ++index)
        deviceBox.addItem (settings.devices[index], index + 2);
    const auto deviceIndex = settings.devices.indexOf (settings.currentDevice);
    const auto currentDevice = settings.followsSystemDefault && settings.supportsSystemDefault ? 1
        : deviceIndex >= 0 ? deviceIndex + 2 : 0;
    deviceBox.setSelectedId (languageOnly ? deviceSelection : currentDevice, juce::dontSendNotification);

    const int rateSelection = sampleRateBox.getSelectedId();
    sampleRateBox.clear (juce::dontSendNotification);
    for (int index = 0; index < settings.sampleRates.size(); ++index)
        sampleRateBox.addItem (I18n::sampleRateText (settings.sampleRates[index]), index + 1);
    sampleRateBox.addSeparator();
    sampleRateBox.addItem (I18n::tr ("studio.system"), systemRate);
    sampleRateBox.addItem (I18n::tr ("studio.matchSource"), sourceRate);
    const auto mode = controller.getOutputPolicy().mode;
    const auto selectedRate = mode == SampleRateMode::system ? systemRate
        : mode == SampleRateMode::matchSource ? sourceRate : settings.sampleRates.indexOf (settings.currentSampleRate) + 1;
    sampleRateBox.setSelectedId (languageOnly ? rateSelection : selectedRate, juce::dontSendNotification);
    sampleRateBox.setTooltip (viewState.sampleRatePolicyStatus + " · " + I18n::sampleRateText (settings.currentSampleRate)
        + I18n::tr ("studio.selectARateToKeepItFixed"));

    const auto bufferSelection = bufferSizeBox.getSelectedItemIndex();
    bufferSizeBox.clear (juce::dontSendNotification);
    for (int index = 0; index < settings.bufferSizes.size(); ++index)
        bufferSizeBox.addItem (juce::String (settings.bufferSizes[index]) + I18n::tr ("studio.samples"),
                               index + 1);
    bufferSizeBox.setSelectedItemIndex (
        languageOnly ? bufferSelection : settings.bufferSizes.indexOf (settings.currentBufferSize),
        juce::dontSendNotification);

    const int layoutSelection = channelLayoutBox.getSelectedId();
    if (! languageOnly)
    {
        lastMixLayout = viewState.outputLayout;
        lastMonitorMode = viewState.monitorMode;
        lastMonitorBypass = lastMonitorMode != MonitorMode::speakers && controller.getSpatialSettings().monitorBypassed;
        channelMap->setState (viewState.deviceOutputLayout, settings);
        routing->setState (viewState.deviceOutputLayout, settings);
    }
    updateOutputLayoutMenu (channelLayoutBox, mixLayoutCapacity (settings.availableOutputChannels, lastMonitorMode), true);
    channelLayoutBox.setSelectedId (languageOnly ? layoutSelection : static_cast<int> (lastMixLayout) + 1, juce::dontSendNotification);
    const auto headphones = lastMonitorMode != MonitorMode::speakers;
    const auto route = OutputStageComponent::monitorDescription (viewState, lastMonitorBypass);
    const auto heading = viewState.systemPlaybackActive ? I18n::tr ("studio.output") : I18n::tr ("studio.outputGroup") + route;
    outputHeading.setText (heading, juce::dontSendNotification);
    outputHeading.setTooltip (heading);
    channelLayoutBox.setTooltip (viewState.systemPlaybackActive ? I18n::tr ("studio.systemPlaybackControlsTheOutputFormat")
        : lastMonitorBypass ? route + I18n::tr ("studio.resumeHeadphoneRenderingInSpatialMonitor")
        : lastMonitorMode == MonitorMode::before ? I18n::tr ("studio.hrtfFeedsAStereoMixerChooseA")
        : headphones ? route + I18n::tr ("studio.chooseDirectOutputForSpeakerCalibration")
        : I18n::format ("studio.mixLayoutForDeviceHint", {
            { "count", juce::String (settings.availableOutputChannels) },
            { "options", I18n::tr ("studio.outputOptions") },
            { "monitoring", I18n::tr ("studio.speakersAndHeadphones") } }));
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
    inputToggleButton.setButtonText (status.active && selected ? I18n::tr ("studio.stopInput") : I18n::tr ("studio.startInput"));
    juce::String text = I18n::tr ("studio.musicPlayer");
    if (selected)
    {
        if (status.error.isNotEmpty()) text = I18n::diagnostic (status.error);
        else if (status.waitingForInput) text = I18n::tr ("studio.waitingForMicrophoneAccessLabel");
        else if (status.active)
            text = I18n::tr ("studio.listening") + I18n::sampleRateText (status.sampleRate) + " / "
                + localisedChannelCount (status.channels);
        else text = I18n::tr ("studio.readyStartInputToListen");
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
    const juce::String description = ! supported ? I18n::tr ("studio.systemPlaybackIsUnavailableOnThisPlatform")
        : liveInput && lastMonitorBypass ? I18n::tr ("studio.liveInputUsesMoonwakeSEffectsHeadphone")
        : liveInput && lastMonitorMode != MonitorMode::speakers ? I18n::tr ("studio.liveInputUsesMoonwakeSEffectsAnd")
        : liveInput ? I18n::tr ("studio.liveInputUsesMoonwakeSEffectsSpeaker")
        : active ? I18n::tr ("studio.theSystemManagesAudioFormatEffectsMonitoring")
        : I18n::tr ("studio.playMusicThroughTheSystemBypassingEffects");
    systemPlaybackToggle.getToggleStateValue() = controller.isSystemPlaybackEnabled();
    systemPlaybackToggle.setEnabled (supported && ! liveInput);
    systemPlaybackToggle.setToggleState (controller.isSystemPlaybackEnabled(), juce::dontSendNotification);
    systemPlaybackToggle.setDescription (description);
    systemPlaybackToggle.setTooltip (description);
    systemPlaybackDescription.setText (description, juce::dontSendNotification);
    systemPlaybackDescription.setTooltip (description);
    deviceBox.setTitle (active ? I18n::tr ("studio.systemPlaybackOutputDevice") : I18n::tr ("studio.audioOutputDevice"));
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
    if (deviceBox.getSelectedId() != 1 && ! juce::isPositiveAndBelow (index, deviceSettings.devices.size())) return;
    const auto error = deviceBox.getSelectedId() == 1 ? controller.selectSystemDefaultOutput()
        : controller.selectOutputDevice (deviceSettings.devices[index]);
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
    if (! juce::isPositiveAndBelow (index, deviceSettings.sampleRates.size()))
        return;
    const auto error = controller.setAudioSampleRate (deviceSettings.sampleRates[index]);
    refresh();
    reportStatus (error.isNotEmpty() ? error : controller.getLastStatusMessage(),
                  error.isNotEmpty());
}

void AudioSettingsPanel::applyBufferSizeSelection()
{
    if (refreshing)
        return;
    const auto index = bufferSizeBox.getSelectedItemIndex();
    if (! juce::isPositiveAndBelow (index, deviceSettings.bufferSizes.size()))
        return;
    const auto error = controller.setAudioBufferSize (deviceSettings.bufferSizes[index]);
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
