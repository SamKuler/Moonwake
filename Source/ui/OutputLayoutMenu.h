#pragma once

#include "i18n/AudioLabels.h"
#include "audio/AppleSpatialMixer.h"
#include <juce_gui_basics/juce_gui_basics.h>

inline juce::String localisedSpeakerName (juce::AudioChannelSet::ChannelType type)
{
    using Set = juce::AudioChannelSet;
    static constexpr std::pair<Set::ChannelType, const char*> names[] {
        { Set::left,              "studio.speaker.left" },
        { Set::right,             "studio.speaker.right" },
        { Set::centre,            "studio.speaker.centre" },
        { Set::leftSurround,      "studio.speaker.leftSurround" },
        { Set::rightSurround,     "studio.speaker.rightSurround" },
        { Set::leftCentre,        "studio.speaker.leftCentre" },
        { Set::rightCentre,       "studio.speaker.rightCentre" },
        { Set::centreSurround,    "studio.speaker.centreSurround" },
        { Set::leftSurroundRear,  "studio.speaker.leftSurroundRear" },
        { Set::rightSurroundRear, "studio.speaker.rightSurroundRear" },
        { Set::topMiddle,         "studio.speaker.topMiddle" },
        { Set::topFrontLeft,      "studio.speaker.topFrontLeft" },
        { Set::topFrontCentre,    "studio.speaker.topFrontCentre" },
        { Set::topFrontRight,     "studio.speaker.topFrontRight" },
        { Set::topRearLeft,       "studio.speaker.topRearLeft" },
        { Set::topRearCentre,     "studio.speaker.topRearCentre" },
        { Set::topRearRight,      "studio.speaker.topRearRight" },
        { Set::wideLeft,          "studio.speaker.wideLeft" },
        { Set::wideRight,         "studio.speaker.wideRight" },
        { Set::leftSurroundSide,  "studio.speaker.leftSurroundSide" },
        { Set::rightSurroundSide, "studio.speaker.rightSurroundSide" },
        { Set::topSideLeft,       "studio.speaker.topSideLeft" },
        { Set::topSideRight,      "studio.speaker.topSideRight" }
    };
    for (const auto& [channel, key] : names)
        if (type == channel) return I18n::tr (key);
    return Set::getChannelTypeName (type);
}

inline juce::String monitoringDescription (MonitorMode mode)
{
    switch (mode)
    {
        case MonitorMode::speakers: return I18n::tr ("studio.sendTheMixDirectlyToTheBuilt");
        case MonitorMode::before: return I18n::tr ("studio.renderForHeadphonesFirstMixerAndMaster");
        case MonitorMode::binaural: return I18n::tr ("studio.mixTheChannelsFirstMoonwakeHrtfRenders");
        case MonitorMode::apple: return I18n::tr ("studio.mixTheChannelsFirstAppleRendersThe");
    }
    return {};
}

inline juce::String localisedChannelCount (int count)
{
    return juce::String (count) + I18n::tr (count == 1 ? "studio.singleChannelUnit" : "studio.channelUnit");
}

inline void addMonitoringChoices (juce::PopupMenu& menu, OutputLayout mix, MonitorMode selected,
                                  int availableChannels, int firstId, bool bypassed = false,
                                  bool hardwareInput = false)
{
    for (const auto mode : { MonitorMode::speakers, MonitorMode::before, MonitorMode::binaural, MonitorMode::apple })
    {
        if (mode == MonitorMode::speakers) menu.addSectionHeader (I18n::tr ("studio.builtInOrExternalSpeakers"));
        if (mode == MonitorMode::before) menu.addSectionHeader (I18n::tr ("studio.headphones"));
        const int required = getChannelCount (deviceLayoutFor (mix, mode));
        auto label = monitoringChoiceName (mode);
        juce::String reason;
        if (mode == MonitorMode::apple && ! AppleSpatialMixer::available()) reason = I18n::tr ("studio.unavailableReason");
        else if (mode == MonitorMode::before && hardwareInput) reason = I18n::tr ("studio.hardwareInputsMustBeMixedFirst");
        else if (availableChannels < required)
        {
            if (mode == MonitorMode::speakers && availableChannels > 0)
                reason = I18n::format (availableChannels == 1 ? "studio.mixChannelLimitOne" : "studio.mixChannelLimit",
                                       {{ "count", juce::String (availableChannels) }});
            else
                reason = I18n::format (required == 1 ? "studio.requiredOutputOne" : "studio.requiredOutputs",
                                       {{ "count", juce::String (required) }});
        }
        if (reason.isNotEmpty()) label << " (" << reason << ")";
        else if (mode == selected && bypassed && mode != MonitorMode::speakers)
            label << I18n::tr ("studio.offLabel");
        menu.addItem (firstId + static_cast<int> (mode), label, reason.isEmpty(), mode == selected);
    }
}

// Preserve an open menu and its pending selection while the options and labels stay the same.
inline bool updateOutputLayoutMenu (juce::ComboBox& menu, int availableChannels, bool showChannelCount)
{
    int itemIndex = 0;
    static const juce::Identifier languageProperty ("moonwakeLayoutLanguage");
    static const juce::Identifier countProperty ("moonwakeLayoutChannelCount");
    const auto language = I18n::tag (I18n::currentLanguage());
    auto& properties = menu.getProperties();
    bool changed = properties[languageProperty].toString() != language
                || static_cast<bool> (properties[countProperty]) != showChannelCount;
    if (changed)
    {
        properties.set (languageProperty, language);
        properties.set (countProperty, showChannelCount);
    }
    for (const auto& layout : outputLayouts())
        if (layout.channels.size() <= availableChannels)
        {
            changed |= menu.getItemId (itemIndex) != static_cast<int> (layout.layout) + 1;
            ++itemIndex;
        }
    if (! changed && itemIndex == menu.getNumItems()) return false;

    menu.hidePopup();
    menu.clear (juce::dontSendNotification);
    for (const auto& layout : outputLayouts())
        if (layout.channels.size() <= availableChannels)
            menu.addItem (localisedOutputLayoutName (layout.layout)
                              + (showChannelCount ? " / " + localisedChannelCount (layout.channels.size()) : juce::String {}),
                          static_cast<int> (layout.layout) + 1);
    if (availableChannels >= 2 && availableChannels < maximumOutputChannels)
    {
        menu.addSeparator();
        menu.addSectionHeading (I18n::tr ("studio.moreLayoutsWithHeadphoneMonitoring"));
    }
    return true;
}
