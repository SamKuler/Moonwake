#include "i18n/TranslationManager.h"
#include "PlayerController.h"
#include "audio/DsdAudioFormat.h"

#include <algorithm>
#include <cmath>

namespace
{
auto profileFor (auto& profiles, const juce::String& identifier)
{
    return std::find_if (profiles.begin(), profiles.end(), [&] (const auto& profile)
        { return profile.identifier == identifier; });
}
}

void PlayerController::resetRateAttempt()
{
    attemptedRate = 0;
    lastRateTrack.clear();
    rateFallback.clear();
}

void PlayerController::installPolicy (OutputPolicy policy)
{
    resetRateAttempt();
    audioDevicePreferences.policy = policy;
    audioEngine.setHighQualityResampling (policy.highQuality);
    if (const auto error = audioEngine.setExclusiveOutputEnabled (policy.exclusive); error.isNotEmpty())
        pendingDefaultOutputError = error;
}

juce::String PlayerController::setOutputPolicy (OutputPolicy policy)
{
    if (restoringEffects || layoutPreparation) return I18n::tr ("status.waitForTheCurrentOutputChangeToFinish");
    if (policy.mode == SampleRateMode::fixed)
        audioDevicePreferences.sampleRate = audioEngine.getCurrentAudioSampleRate();
    installPolicy (policy);
    ++stateRevision;
    ++outputConfigurationRevision;
    matchSourceRate();
    return rateFallback;
}

bool PlayerController::matchSourceRate()
{
    if (getOutputPolicy().mode != SampleRateMode::matchSource || pendingRemote || layoutPreparation
        || restoringEffects || isLiveInputSelected() || isSystemPlaybackEnabled() || pendingDefaultTarget)
        return false;
    const auto* track = playlist.getSelectedTrack();
    if (! track || playbackCoordinator.getLoadedTrackId() != track->id) return false;
    const auto actual = observedPresentation (*track, audioEngine.getPlaybackProgress());
    const auto rate = track->bitDepth == 1 ? static_cast<double> (Dsd::pcmSampleRate (juce::roundToInt (track->sampleRate)))
                    : actual.presentation ? actual.sampleRate : track->sampleRate;
    if (rate <= 0 || ! std::isfinite (rate)) return false;

    // A busy interface must not be reopened on each transport tick.
    if (lastRateTrack == track->id && juce::approximatelyEqual (attemptedRate, rate)) return false;
    lastRateTrack = track->id;
    attemptedRate = rate;
    rateFallback.clear();
    const auto device = audioEngine.getDeviceSettings();
    if (std::abs (device.currentSampleRate - rate) < .01) return false;
    const auto failed = [this, id = track->id, rate] (const juce::String& reason)
    {
        if (lastRateTrack != id || ! juce::approximatelyEqual (attemptedRate, rate)) return;
        rateFallback = I18n::tr ("status.couldNotMatch") + juce::String (rate, 0) + I18n::tr ("status.hzMessage") + reason;
        lastStatusMessage = pendingDefaultOutputError = rateFallback;
        ++stateRevision;
    };
    if (! device.sampleRates.contains (rate))
    {
        failed (I18n::tr ("status.theOutputDoesNotOfferThisRateUsing") + juce::String (device.currentSampleRate, 0) + I18n::tr ("status.hz"));
        return true;
    }
    prepareOutputChange (audioEngine.getOutputLayout(), [this, rate, id = track->id, failed] (auto reader)
    {
        if (id != getSelectedTrackId() || getOutputPolicy().mode != SampleRateMode::matchSource)
            return I18n::tr ("status.thePlaybackSourceChanged");
        auto error = audioEngine.automaticRateChangeError();
        if (error.isEmpty()) error = applySampleRate (rate, std::move (reader));
        if (error.isNotEmpty()) failed (error);
        return error;
    }, failed);
    return true;
}

bool PlayerController::hasDeviceProfile() const
{
    const auto& profiles = audioDevicePreferences.profiles;
    return profileFor (profiles, audioEngine.getDeviceSettings().currentDeviceIdentifier) != profiles.end();
}

void PlayerController::rememberDeviceVolume()
{
    auto& profiles = audioDevicePreferences.profiles;
    if (profiles.empty() || isSystemPlaybackActive()) return;
    if (const auto found = profileFor (profiles, audioEngine.getDeviceSettings().currentDeviceIdentifier); found != profiles.end())
        found->volume = audioEngine.getGain();
}

juce::Result PlayerController::rememberDeviceProfile()
{
    const auto device = audioEngine.getDeviceSettings();
    if (device.currentDeviceIdentifier.isEmpty() || device.currentDevice.isEmpty() || isSystemPlaybackActive())
        return juce::Result::fail (I18n::tr ("status.chooseAnActivePCMOutputFirst"));
    auto& profiles = audioDevicePreferences.profiles;
    const auto found = profileFor (profiles, device.currentDeviceIdentifier);
    const auto* existing = found != profiles.end() ? presetLibrary.findListening (found->presetId) : nullptr;
    const auto result = savePreset (PresetKind::listening,
        existing ? existing->name : device.currentDevice + I18n::tr ("status.output"), existing ? existing->id : juce::String {});
    if (result.failed()) return result;
    const auto tracking = audioEngine.headTracking().read().state;
    DeviceProfile profile { device.currentDeviceIdentifier, activeListeningPresetId, audioEngine.getGain(),
        tracking == Spatial::TrackingState::tracking || tracking == Spatial::TrackingState::waiting
            || tracking == Spatial::TrackingState::noSensor };
    if (found == profiles.end()) profiles.push_back (profile);
    else *found = profile;
    ++stateRevision;
    return juce::Result::ok();
}

void PlayerController::forgetDeviceProfile()
{
    const auto id = audioEngine.getDeviceSettings().currentDeviceIdentifier;
    if (std::erase_if (audioDevicePreferences.profiles, [&] (const auto& profile) { return profile.identifier == id; }))
        ++stateRevision;
}

std::optional<juce::String> PlayerController::selectDeviceProfile (const juce::String& name, bool followDefault)
{
    if (name.isEmpty() || isSystemPlaybackActive() || isLiveInputSelected() || audioDevicePreferences.profiles.empty()) return {};
    const auto uid = audioEngine.outputIdentifierFor (name);
    for (const auto& profile : audioDevicePreferences.profiles)
    {
        const auto* preset = presetLibrary.findListening (profile.presetId);
        if (! preset || preset->output.deviceIdentifier != profile.identifier || (uid.isNotEmpty() ? profile.identifier != uid : preset->output.deviceName != name))
            continue;
        // Apply device, routing and mix as one transaction. The engine checks the hardware UID before publishing.
        auto result = startPresetApply (PresetKind::listening, profile.presetId, [this] (bool ok, const juce::String& message)
        {
            if (! ok) pendingDefaultOutputError = message;
        }, {}, profile, followDefault);
        if (result.failed()) return lastStatusMessage = result.getErrorMessage();
        lastStatusMessage = I18n::tr ("status.restoringOutputFor") + name + ".";
        return juce::String {};
    }
    return {};
}

void PlayerController::resolveStartupProfile (PlayerAppState& state)
{
    auto& device = state.audioDevice;
    if (state.systemPlaybackEnabled || ! device.followsSystemDefault || device.profiles.empty()) return;
    const auto target = audioEngine.systemDefaultDeviceName();
    if (target.isEmpty() || target == device.outputDeviceName) return;
    auto uid = audioEngine.outputIdentifierFor (target);
    if (uid.isEmpty()) uid = target;
    const auto profile = profileFor (device.profiles, uid);
    if (profile == device.profiles.end()) return;
    const auto* preset = presetLibrary.findListening (profile->presetId);
    if (! preset || preset->output.deviceIdentifier != uid) return;

    device.outputDeviceName = target;
    device.sampleRate = preset->output.sampleRate;
    device.bufferSize = preset->output.bufferSize;
    state.volume = profile->volume;
    state.outputLayout = preset->output.layout;
    state.monitorMode = preset->output.monitorMode;
    if (! preset->output.routing.empty())
        device.rememberOutputRoute ({ uid, deviceLayoutFor (state.outputLayout, state.monitorMode), preset->output.routing });
    state.outputChannelMix = preset->output.channelMix;
    state.outputCalibration = preset->output.calibration;
    state.effectChain = preset->chain;
    state.console = preset->console;
    if (preset->context)
    {
        device.policy = preset->context->policy;
        state.spatial = preset->context->spatial;
        state.sourceEffects = preset->context->source;
    }
}
