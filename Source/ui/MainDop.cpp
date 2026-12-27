#include "i18n/NumberFormat.h"
#include "i18n/TranslationManager.h"
#include "MainComponent.h"
#include "ui/SkinMenu.h"
#include "SignalPath.h"

void MainComponent::reportDopAction (juce::String error)
{
    if (error.isNotEmpty()) showStatus (error, true);
    updateTransportState();
}

DopOutput::Progress MainComponent::pollDop (PlayerViewState& state)
{
    auto& dop = controller.singleTrackDop();
    if (dopTrackId.isEmpty()) return {};
    const auto changed = state.selectedTrackId != dopTrackId || state.systemPlaybackActive
                      || state.liveInputSelected || state.isPlaying;
    auto error = changed ? dop.stop() : dop.poll();
    auto progress = dop.progress();
    if (progress.finished)
    {
        error = dop.stop();
        progress = {};
        if (error.isEmpty()) showStatus (I18n::tr ("player.dopPlaybackFinished"));
    }
    if (error.isNotEmpty()) showStatus (error, true);
    if (progress.carrierRate == 0)
    {
        dopTrackId.clear();
        dopDeviceName.clear();
        return {};
    }
    state.isPlaying = progress.playing;
    state.transportIntent = progress.playing ? TransportIntent::playing : TransportIntent::paused;
    state.positionSeconds = progress.positionSeconds;
    state.lengthSeconds = progress.lengthSeconds;
    state.seekRatio = progress.positionSeconds / progress.lengthSeconds;
    state.playbackRate = 1.0;
    return progress;
}

void MainComponent::appendDopActions (juce::PopupMenu& menu, juce::Component& anchor,
                                      const PlayerViewState& state, const TrackItem* track)
{
    const auto safe = juce::Component::SafePointer<MainComponent> (this);
    if (const auto status = controller.singleTrackDop().progress(); status.carrierRate > 0)
    {
        menu.addSeparator();
        SkinMenu::add (menu, status.playing ? "pause" : "play", status.playing ? I18n::tr ("player.pauseDoP") : I18n::tr ("player.resumeDoP"), [safe, playing = status.playing]
        {
            if (! safe) return;
            auto& dop = safe->controller.singleTrackDop();
            safe->reportDopAction (playing ? dop.pause() : dop.resume());
        });
        for (const auto seconds : { -10, 10 })
            SkinMenu::add (menu, seconds < 0 ? "back" : "forward", seconds < 0 ? I18n::tr ("player.back10Seconds") : I18n::tr ("player.forward10Seconds"),
                          seconds < 0 ? status.positionSeconds > 0 : status.positionSeconds + seconds < status.lengthSeconds,
                          false, [safe, seconds]
            {
                if (! safe) return;
                auto& dop = safe->controller.singleTrackDop();
                safe->reportDopAction (dop.seek (juce::jmax (0.0, dop.progress().positionSeconds + seconds)));
            });
        SkinMenu::add (menu, "stop", I18n::tr ("player.stopDoP"), [safe] { if (safe) safe->reportDopAction (safe->controller.singleTrackDop().stop()); });
        return;
    }
   #if JUCE_MAC
    if (! SignalPath::canUseDop (state, track)) return;
    const auto current = controller.getAudioDeviceSettings().currentDeviceIdentifier;
    juce::PopupMenu devices;
    devices.setLookAndFeel (&skinAdapter);
    for (const auto& device : DopOutput::availableDevices())
    {
        if (device.uid == current || device.carrierRate != juce::roundToInt (track->sampleRate / 16.0)) continue;
        devices.addItem (device.name, [safe, target = juce::Component::SafePointer<juce::Component> (&anchor),
                                      device, id = track->id]
        {
            if (safe && target) safe->confirmDop (*target, device, id);
        });
    }
    menu.addSeparator();
    if (devices.getNumItems() > 0) SkinMenu::subMenu (menu, "play", I18n::tr ("player.playThisTrackViaDoP"), devices);
    else
    {
        menu.addSectionHeader (I18n::tr ("player.dopRequiresASeparateIdleUSBDAC"));
        menu.addItem (4, I18n::tr ("player.fixedLevelNonMixing24BitStereo")
            + I18n::sampleRateText (track->sampleRate / 16.0), false);
        menu.addItem (5, I18n::tr ("player.useOtherOutputsForMoonwakeSystemAudio"), false);
    }
   #else
    juce::ignoreUnused (anchor, state, track);
   #endif
}

void MainComponent::confirmDop (juce::Component& anchor, const DopOutput::Device& device, const juce::String& id)
{
    juce::PopupMenu menu;
    menu.addSectionHeader ("DSD over PCM  /  " + device.name);
    SkinMenu::add (menu, "close", 1, I18n::tr ("player.cancel"));
    menu.addSeparator();
    menu.addItem (2, I18n::tr ("player.anIncompatibleDACMayPlayLoudNoise"), false);
    menu.addItem (3, I18n::tr ("player.dopBypassesSoftwareVolumeEQAndAll"), false);
    menu.addItem (4, I18n::tr ("player.turnDownTheHardwareVolumeBeforePlayback"), false);
    menu.addSeparator();
    SkinMenu::add (menu, "play", 5, I18n::tr ("player.myDACSupportsDoPAndHardwareVolume"));
    SkinMenu::show (std::move (menu), juce::PopupMenu::Options().withTargetComponent (&anchor).withInitiallySelectedItem (1),
        [safe = juce::Component::SafePointer<MainComponent> (this), device, id] (int action)
        {
            if (! safe || action != 5) return;
            auto& player = safe->controller;
            const auto* selected = player.getPlaylist().getSelectedTrack();
            const auto devices = DopOutput::availableDevices();
            const auto available = std::find_if (devices.begin(), devices.end(), [&] (const auto& candidate)
            {
                return candidate.uid == device.uid && candidate.carrierRate == device.carrierRate;
            });
            if (! SignalPath::canUseDop (player.getViewState(), selected) || selected->id != id
                || available == devices.end() || player.getAudioDeviceSettings().currentDeviceIdentifier == device.uid)
                return safe->showStatus (I18n::tr ("player.theSelectedTrackOrOutputChangedChoose"), true);
            player.stopCalibrationTestSignal();
            if (! player.setPlaying (false)) return safe->showStatus (player.getLastStatusMessage(), true);
            selected = player.getPlaylist().getSelectedTrack();
            if (! selected || selected->id != id || player.isPlaying())
                return safe->showStatus (I18n::tr ("player.thePlaybackSourceChangedChooseTheDoP"), true);
            auto error = player.singleTrackDop().start (selected->file, available->uid, device.uid);
            if (error.isEmpty())
            {
                safe->dopTrackId = id;
                safe->dopDeviceName = device.name;
            }
            safe->reportDopAction (error);
        });
}
