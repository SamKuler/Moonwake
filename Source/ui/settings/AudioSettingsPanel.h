#pragma once

#include "i18n/TranslationManager.h"
#include "app/PlayerController.h"
#include "audio/MonitorMode.h"
#include "skin/SkinComponentBindings.h"
#include "ui/JuceSkinAdapter.h"

#include <juce_gui_basics/juce_gui_basics.h>

#include <functional>
#include <memory>

class AudioSettingsPanel final
{
public:
    using StatusCallback = std::function<void (const juce::String&, bool isError)>;

    AudioSettingsPanel (PlayerController&, JuceSkinAdapter* = nullptr);
    ~AudioSettingsPanel();

    void refresh();
    void refreshLiveInputStatus();
    std::function<void (OutputLayout, MonitorMode)> onMixChange;
    void setStatusCallback (StatusCallback);
    void addTo (juce::Component&);
    void bind (SkinComponentBindings&, SkinValidationReport&);
    void setVisible (bool);

    [[nodiscard]] juce::ComboBox& inputControl() noexcept;
    [[nodiscard]] juce::TextButton& inputToggleControl() noexcept;
    [[nodiscard]] juce::Label& inputStatusControl() noexcept;
    [[nodiscard]] juce::ToggleButton& systemPlaybackControl() noexcept;
    [[nodiscard]] juce::ComboBox& deviceControl() noexcept;
    [[nodiscard]] juce::TextButton& deviceConfigurationControl() noexcept;
    [[nodiscard]] juce::ComboBox& sampleRateControl() noexcept;
    [[nodiscard]] juce::ComboBox& bufferSizeControl() noexcept;
    [[nodiscard]] juce::ComboBox& channelLayoutControl() noexcept;
    [[nodiscard]] juce::Label& headingControl() noexcept;
    [[nodiscard]] juce::Component& channelMapControl() noexcept;
    [[nodiscard]] juce::Component& routingControl() noexcept;
    [[nodiscard]] int displayedChannelCount() const noexcept;

private:
    class ChannelMapView;

    void refreshMenus (bool languageOnly);
    void applyInputSelection();
    void updateInputStatus();
    void refreshSystemPlaybackStatus();
    uint64_t lastDeviceRevision = 0;
    OutputLayout lastMixLayout = OutputLayout::stereo;
    MonitorMode lastMonitorMode = MonitorMode::speakers;
    bool lastMonitorBypass = false;
    void applyDeviceSelection();
    void applySampleRateSelection();
    void applyBufferSizeSelection();
    void applyChannelLayoutSelection();
    void reportStatus (const juce::String&, bool isError);

    PlayerController& controller;
    StatusCallback statusCallback;
    juce::Label headingLabel, playbackHeading, outputHeading;
    juce::Label inputLabel, inputStatusLabel;
    juce::ComboBox inputBox;
    juce::TextButton inputToggleButton { I18n::tr ("studio.startInput") };
    juce::StringArray inputIds;
    juce::String lastSyncedInputId;
    juce::ToggleButton systemPlaybackToggle;
    juce::Label systemPlaybackDescription;
    juce::Label deviceLabel, sampleRateFieldLabel, bufferSizeLabel, channelLayoutLabel;
    juce::ComboBox deviceBox;
    juce::TextButton deviceConfigurationButton { I18n::tr ("studio.configureDeviceButton") };
    juce::ComboBox sampleRateBox;
    juce::ComboBox bufferSizeBox;
    juce::ComboBox channelLayoutBox;
    std::unique_ptr<ChannelMapView> channelMap;
    std::unique_ptr<ChannelMapView> routing;
    AudioDeviceSettingsView deviceSettings;
    std::vector<LiveInputDevice> availableInputs;
    bool refreshing = false;
};
