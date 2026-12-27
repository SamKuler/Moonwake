#include "ListeningProfileMenu.h"
#include "OutputLayoutMenu.h"
#include "PresetControls.h"
#include "SkinMenu.h"
#include "app/PlayerController.h"

namespace ListeningProfileMenu
{
juce::String label (const PlayerController& player)
{
    if (player.isSystemPlaybackActive()) return "System Playback";
    if (const auto* preset = player.getPresetLibrary().findListening (player.getActiveListeningPresetId()))
        return preset->name + (player.isListeningPresetModified() ? " (modified)" : "");
    return player.getMonitorMode() == MonitorMode::speakers ? "Speakers" : monitoringChoiceName (player.getMonitorMode());
}

std::function<void (int)> append (juce::PopupMenu& menu, juce::Component& anchor, PlayerController& player,
                                  PresetControls& listening, PresetControls& effects)
{
    const auto ready = [&player]
    {
        return ! player.isPresetApplyRunning() && ! player.isSystemPlaybackEnabled()
            && ! player.isLiveInputSelected() && player.singleTrackDop().progress().carrierRate <= 0;
    };
    if (! ready()) return {};
    const bool standalone = &anchor != &listening.actions && &anchor != &effects.actions;
    const auto device = player.getAudioDeviceSettings();
    const auto& presets = player.getPresetLibrary();
    juce::PopupMenu outputs, monitoring, listeningChoices, chains, bindings;
    constexpr int firstMonitor = PresetControls::firstOutputOption;
    constexpr int firstAction = firstMonitor + 4;
    std::vector<std::function<juce::String()>> actions;
    const auto add = [&] (juce::PopupMenu& section, juce::StringRef glyph, const juce::String& text, bool selected, auto action)
    {
        SkinMenu::add (section, glyph, firstAction + static_cast<int> (actions.size()), text, true, selected);
        actions.emplace_back (std::move (action));
    };

    if (! standalone) menu.addSeparator();
    menu.addSectionHeader (device.currentDevice + juce::String::fromUTF8 (" · ") + label (player));
    if (device.supportsSystemDefault)
        add (outputs, "", "System default", device.followsSystemDefault, [&player] { return player.selectSystemDefaultOutput(); });
    for (const auto& name : device.devices)
        add (outputs, "", name, ! device.followsSystemDefault && device.currentDevice == name,
             [&player, name] { return player.selectOutputDevice (name); });
    SkinMenu::subMenu (menu, "speaker", "Output device", std::move (outputs), ! device.devices.isEmpty());
    addMonitoringChoices (monitoring, player.getOutputLayout(), player.getMonitorMode(),
                          device.availableOutputChannels, firstMonitor, player.getSpatialSettings().monitorBypassed);
    SkinMenu::subMenu (menu, "headphones", "Speakers and headphones", std::move (monitoring));

    for (const auto& preset : presets.getListeningPresets())
    {
        const bool active = preset.id == player.getActiveListeningPresetId();
        add (listeningChoices, "", preset.name, active, [&listening, &player, id = preset.id]
        {
            if (id == player.getActiveListeningPresetId() && ! player.isListeningPresetModified()) return juce::String {};
            return listening.onApply (id).getErrorMessage();
        });
    }
    if (&anchor != &listening.actions)
        SkinMenu::subMenu (menu, "bookmark", "Listening presets", std::move (listeningChoices), ! presets.getListeningPresets().empty());
    if (standalone && listening.selector.isShowing())
        add (menu, "save", juce::String::fromUTF8 ("Save listening preset…"), false, [&listening]
        {
            listening.beginAction (PresetControls::Action::saveAs);
            return juce::String {};
        });
    add (menu, "save", player.hasDeviceProfile() ? "Update preset for this output" : "Remember setup for this output",
         false, [&player] { return player.rememberDeviceProfile().getErrorMessage(); });
    if (standalone)
        add (menu, "import", juce::String::fromUTF8 ("Import listening preset…"), false, [&listening]
        {
            listening.beginAction (PresetControls::Action::importFile);
            return juce::String {};
        });
    const auto& console = player.getConsoleState();
    const auto* selected = console.findChannel (console.selectedChannelId);
    for (const auto& preset : presets.getEffectChainPresets())
        add (chains, "", preset.name, preset.id == player.getActiveEffectPresetId(),
            [&effects, &player, channel = console.selectedChannelId, id = preset.id]
            {
                if (player.getConsoleState().selectedChannelId != channel) return juce::String ("The mixer channel changed.");
                if (id == player.getActiveEffectPresetId() && ! player.isEffectPresetModified()) return juce::String {};
                return effects.onApply (id).getErrorMessage();
            });
    if (&anchor != &effects.actions)
        SkinMenu::subMenu (menu, "effects", juce::String::fromUTF8 ("Effect presets · ") + (selected ? selected->name : juce::String ("Master")),
                     std::move (chains), ! presets.getEffectChainPresets().empty());

    const auto targets = player.listeningProfileTargets();
    for (const auto& target : targets)
    {
        using Kind = PlayerController::ListeningProfileTarget::Kind;
        juce::PopupMenu choices;
        const auto assign = [&] (juce::String name, juce::String presetId)
        {
            add (choices, "", name, target.presetId == presetId,
                [&player, key = target.key, presetId] { return player.setListeningProfile (key, presetId).getErrorMessage(); });
        };
        assign ("No assignment", {});
        for (const auto& preset : presets.getListeningPresets()) assign (preset.name, preset.id);
        juce::String text = target.kind == Kind::playlist ? "Playlist" : target.kind == Kind::album ? "Album" : "Genre";
        text << juce::String::fromUTF8 (" · ") << target.name;
        if (target.presetId.isNotEmpty())
        {
            const auto* preset = presets.findListening (target.presetId);
            text << juce::String::fromUTF8 (" → ") << (preset ? preset->name : juce::String ("Unavailable"));
        }
        bindings.addSubMenu (text, std::move (choices), target.presetId.isNotEmpty() || ! presets.getListeningPresets().empty());
    }
    menu.addSeparator();
    SkinMenu::subMenu (menu, "song", "Auto-select for this song", std::move (bindings), ! targets.empty());
    return [safe = juce::Component::SafePointer<juce::Component> (&anchor), ready, &player, &listening,
            choices = std::move (actions)] (int action)
    {
        if (! safe || ! safe->isEnabled() || action < firstMonitor || ! ready()) return;
        const auto error = action < firstAction
            ? player.setMonitorMode (static_cast<MonitorMode> (action - firstMonitor))
            : choices[static_cast<size_t> (action - firstAction)]();
        if (error.isNotEmpty() && listening.onError) listening.onError (error);
    };
}

void show (juce::Component& anchor, PlayerController& player, PresetControls& listening, PresetControls& effects)
{
    juce::PopupMenu menu;
    if (auto handle = append (menu, anchor, player, listening, effects))
        SkinMenu::show (std::move (menu), juce::PopupMenu::Options().withTargetComponent (&anchor), std::move (handle));
    else if (listening.onError) listening.onError ("Listening presets are available during PCM music playback.");
}
}
