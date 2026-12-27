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
        if (error.isEmpty()) showStatus ("DoP playback finished");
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
        SkinMenu::add (menu, status.playing ? "pause" : "play", status.playing ? "Pause DoP" : "Resume DoP", [safe, playing = status.playing]
        {
            if (! safe) return;
            auto& dop = safe->controller.singleTrackDop();
            safe->reportDopAction (playing ? dop.pause() : dop.resume());
        });
        for (const auto seconds : { -10, 10 })
            SkinMenu::add (menu, seconds < 0 ? "back" : "forward", seconds < 0 ? "Back 10 seconds" : "Forward 10 seconds",
                          seconds < 0 ? status.positionSeconds > 0 : status.positionSeconds + seconds < status.lengthSeconds,
                          false, [safe, seconds]
            {
                if (! safe) return;
                auto& dop = safe->controller.singleTrackDop();
                safe->reportDopAction (dop.seek (juce::jmax (0.0, dop.progress().positionSeconds + seconds)));
            });
        SkinMenu::add (menu, "stop", "Stop DoP", [safe] { if (safe) safe->reportDopAction (safe->controller.singleTrackDop().stop()); });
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
    if (devices.getNumItems() > 0) SkinMenu::subMenu (menu, "play", "Play this track via DoP", devices);
    else
    {
        menu.addSectionHeader ("DoP requires a separate, idle USB DAC");
        menu.addItem (4, "Fixed level, non-mixing 24-bit stereo at "
            + juce::String (track->sampleRate / 16000.0, 1) + " kHz", false);
        menu.addItem (5, "Use other outputs for Moonwake, system audio and alerts.", false);
    }
   #else
    juce::ignoreUnused (anchor, state, track);
   #endif
}

void MainComponent::confirmDop (juce::Component& anchor, const DopOutput::Device& device, const juce::String& id)
{
    juce::PopupMenu menu;
    menu.addSectionHeader ("DSD over PCM  /  " + device.name);
    SkinMenu::add (menu, "close", 1, "Cancel");
    menu.addSeparator();
    menu.addItem (2, "An incompatible DAC may play loud noise.", false);
    menu.addItem (3, "DoP bypasses software volume, EQ and all DSP.", false);
    menu.addItem (4, "Turn down the hardware volume before playback.", false);
    menu.addSeparator();
    SkinMenu::add (menu, "play", 5, "My DAC supports DoP and hardware volume is low. Play this track.");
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
                return safe->showStatus ("The selected track or output changed. Choose the DoP device again.", true);
            player.stopCalibrationTestSignal();
            if (! player.setPlaying (false)) return safe->showStatus (player.getLastStatusMessage(), true);
            selected = player.getPlaylist().getSelectedTrack();
            if (! selected || selected->id != id || player.isPlaying())
                return safe->showStatus ("The playback source changed. Choose the DoP device again.", true);
            auto error = player.singleTrackDop().start (selected->file, available->uid, device.uid);
            if (error.isEmpty())
            {
                safe->dopTrackId = id;
                safe->dopDeviceName = device.name;
            }
            safe->reportDopAction (error);
        });
}
