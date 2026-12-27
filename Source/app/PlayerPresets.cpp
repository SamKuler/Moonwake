#include "i18n/TranslationManager.h"
#include "PlayerController.h"
#include "app/ProductPaths.h"
#include "audio/HrtfProfile.h"
#include "plugins/PluginControlScope.h"
#include "state/ConsoleSerialization.h"

#include <algorithm>

namespace
{

juce::Result checkPathName (const std::vector<SpatialPathPreset>& paths, const juce::String& name,
                            const juce::String& exceptId)
{
    if (! SpatialPathPreset::validName (name)) return juce::Result::fail (I18n::tr ("status.enterAPathNameOf1To256"));
    if (std::ranges::any_of (paths, [&] (const auto& path)
            { return path.id != exceptId && path.name.equalsIgnoreCase (name); }))
        return juce::Result::fail (I18n::tr ("status.aPathWithThisNameAlreadyExists"));
    return juce::Result::ok();
}
}

juce::String PlayerController::currentSpatialPathPresetId (Spatial::MotionTarget selected) const
{
    const auto settings = selected.read (getSpatialSettings());
    const SpatialPathPreset* match = nullptr;
    for (const auto& path : spatialPathPresets)
        if (path.matches (settings))
        {
            if (path.id == lastSpatialPathId) return path.id;
            if (match == nullptr) match = &path;
        }
    return match ? match->id : juce::String {};
}

juce::Result PlayerController::saveSpatialPathPreset (const juce::String& name, const juce::String& overwriteId, Spatial::MotionTarget selected)
{
    const auto settings = selected.read (getSpatialSettings());
    if (settings.pathSize < 2) return juce::Result::fail (I18n::tr ("status.drawAPathWithAtLeastTwoPoints"));
    const auto trimmed = name.trim();
    if (auto result = checkPathName (spatialPathPresets, trimmed, overwriteId); result.failed()) return result;
    auto target = std::ranges::find (spatialPathPresets, overwriteId, &SpatialPathPreset::id);
    if (overwriteId.isEmpty())
    {
        if (spatialPathPresets.size() >= SpatialPathPreset::maximumPresets)
            return juce::Result::fail (I18n::tr ("status.thePathLibraryIsFull"));
        spatialPathPresets.emplace_back().id = juce::Uuid().toString();
        target = std::prev (spatialPathPresets.end());
    }
    else if (target == spatialPathPresets.end()) return juce::Result::fail (I18n::tr ("status.thisSavedPathIsNoLongerAvailable"));
    target->name = trimmed;
    target->period = settings.period;
    target->points.assign (settings.path.begin(), settings.path.begin() + settings.pathSize);
    lastSpatialPathId = target->id;
    ++stateRevision;
    return juce::Result::ok();
}

juce::Result PlayerController::renameSpatialPathPreset (const juce::String& id, const juce::String& name)
{
    const auto path = std::ranges::find (spatialPathPresets, id, &SpatialPathPreset::id);
    if (path == spatialPathPresets.end()) return juce::Result::fail (I18n::tr ("status.thisSavedPathIsNoLongerAvailable"));
    const auto trimmed = name.trim();
    if (auto result = checkPathName (spatialPathPresets, trimmed, id); result.failed()) return result;
    path->name = trimmed;
    ++stateRevision;
    return juce::Result::ok();
}

juce::Result PlayerController::deleteSpatialPathPreset (const juce::String& id)
{
    const auto path = std::ranges::find (spatialPathPresets, id, &SpatialPathPreset::id);
    if (path == spatialPathPresets.end()) return juce::Result::fail (I18n::tr ("status.thisSavedPathIsNoLongerAvailable"));
    if (id == lastSpatialPathId) lastSpatialPathId.clear();
    spatialPathPresets.erase (path);
    ++stateRevision;
    return juce::Result::ok();
}

juce::Result PlayerController::applySpatialPathPreset (const juce::String& id, Spatial::MotionTarget selected)
{
    const auto path = std::ranges::find (spatialPathPresets, id, &SpatialPathPreset::id);
    if (path == spatialPathPresets.end()) return juce::Result::fail (I18n::tr ("status.thisSavedPathIsNoLongerAvailable"));
    auto settings = getSpatialSettings();
    lastSpatialPathId = id;
    auto track = selected.read (settings);
    if ((Spatial::movable (settings.mode) || settings.mode == Spatial::Mode::soundfield)
        && track.motion == Spatial::Motion::custom && path->matches (track))
        return juce::Result::ok();

    const auto seconds = spatialPositionSeconds();
    Spatial::changeMotion (track, Spatial::Motion::still, seconds);
    if (settings.mode != Spatial::Mode::soundfield)
    {
        if (! Spatial::movable (settings.mode)) settings.mode = Spatial::Mode::point;
        settings.upmix = false;
    }
    track.period = path->period;
    track.pathSize = static_cast<int> (path->points.size());
    std::copy (path->points.begin(), path->points.end(), track.path.begin());
    Spatial::changeMotion (track, Spatial::Motion::custom, seconds);
    selected.write (settings, track);
    setSpatialSettings (std::move (settings));
    return juce::Result::ok();
}

bool PlayerController::isEffectPresetModified() const
{
    return activeEffectPresetId.isNotEmpty()
        && effectPresetBaseline != std::make_pair (effectChainRevision, pluginStateRevision.load (std::memory_order_acquire));
}

bool PlayerController::isListeningPresetModified() const
{
    return activeListeningPresetId.isNotEmpty()
        && listeningPresetBaseline != std::make_tuple (effectChainRevision,
            pluginStateRevision.load (std::memory_order_acquire), outputConfigurationRevision, audioEngine.getDeviceConfigurationRevision());
}

ListeningOutputConfiguration PlayerController::captureListeningOutput() const
{
    const auto device = audioEngine.getDeviceSettings();
    return { device.currentDeviceIdentifier, device.currentDevice, audioEngine.getOutputLayout(),
             device.currentSampleRate, device.currentBufferSize, device.outputRouting,
             getOutputChannelMix(), audioEngine.getOutputCalibration(), device.followsSystemDefault, getMonitorMode() };
}

PlayerController::PresetRevision PlayerController::capturePresetRevision() const
{
    return { effectChainRevision, pluginStateRevision.load (std::memory_order_acquire),
             outputConfigurationRevision, audioEngine.getDeviceConfigurationRevision() };
}

void PlayerController::markPresetActive (PresetKind kind, const juce::String& id,
                                        const PresetRevision& revision)
{
    if (kind == PresetKind::effectChain)
    {
        activeEffectPresetId = id;
        effectPresetBaseline = { revision.effects, revision.parameters };
    }
    else
    {
        activeListeningPresetId = id;
        listeningPresetBaseline = { revision.effects, revision.parameters, revision.output, revision.device };
    }
}

juce::Result PlayerController::persistPresetLibrary (ListeningPresetLibrary candidate)
{
    if (restoringEffects || publishingInserts) return juce::Result::fail (I18n::tr ("status.waitForTheEffectChainOperationToFinish"));
    juce::String error;
    if (! ListeningPresetStore::writeAtomically (candidate, presetFile, error))
    {
        lastStatusMessage = error;
        return juce::Result::fail (error);
    }
    presetLibrary = std::move (candidate);
    return juce::Result::ok();
}

juce::Result PlayerController::savePreset (PresetKind kind, const juce::String& name,
                                          const juce::String& overwriteId)
{
    if (restoringEffects || publishingInserts) return juce::Result::fail (I18n::tr ("status.waitForTheEffectChainOperationToFinish"));
    if (name.trim().isEmpty()) return juce::Result::fail (I18n::tr ("status.enterAPresetName"));
    synchronizeNativeEffectBypass();
    const auto snapshotRevision = capturePresetRevision();
    ConsoleState snapshot;
    juce::String error;
    if (! captureConsoleSnapshot (snapshot, error, true)) return juce::Result::fail (error);
    auto candidate = presetLibrary;
    const auto now = juce::Time::currentTimeMillis();
    juce::String savedId;
    juce::Result result = juce::Result::ok();
    if (kind == PresetKind::effectChain)
    {
        EffectChainPreset preset;
        if (overwriteId.isNotEmpty())
        {
            const auto* existing = candidate.findEffectChain (overwriteId);
            if (existing == nullptr) return juce::Result::fail (I18n::tr ("status.presetWasNotFound"));
            preset = *existing;
        }
        preset.name = name;
        preset.updatedAtMs = juce::jmax (now, preset.createdAtMs);
        preset.chain = snapshot.findChannel (snapshot.selectedChannelId)->inserts;
        savedId = preset.id;
        result = candidate.put (std::move (preset));
    }
    else
    {
        ListeningPreset preset;
        if (overwriteId.isNotEmpty())
        {
            const auto* existing = candidate.findListening (overwriteId);
            if (existing == nullptr) return juce::Result::fail (I18n::tr ("status.presetWasNotFound"));
            preset = *existing;
        }
        preset.name = name;
        preset.updatedAtMs = juce::jmax (now, preset.createdAtMs);
        preset.output = captureListeningOutput();
        preset.context = ListeningContext { getOutputPolicy(), getSpatialSettings(), getSourceEffects() };
        preset.context->spatial.hrtf.reset();
        preset.chain = snapshot.findChannel ("master")->inserts;
        preset.console = std::move (snapshot);
        savedId = preset.id;
        result = candidate.put (std::move (preset));
    }
    if (result.failed()) return result;
    result = persistPresetLibrary (std::move (candidate));
    if (result.wasOk())
    {
        markPresetActive (kind, savedId, snapshotRevision);
        lastStatusMessage = I18n::tr ("status.presetSaved");
    }
    return result;
}

juce::Result PlayerController::renamePreset (PresetKind kind, const juce::String& id, const juce::String& name)
{
    auto candidate = presetLibrary;
    const auto changed = kind == PresetKind::effectChain ? candidate.renameEffectChain (id, name)
                                                       : candidate.renameListening (id, name);
    return changed.failed() ? changed : persistPresetLibrary (std::move (candidate));
}

juce::Result PlayerController::duplicatePreset (PresetKind kind, const juce::String& id, const juce::String& name)
{
    auto candidate = presetLibrary;
    juce::String newId;
    const auto changed = kind == PresetKind::effectChain ? candidate.duplicateEffectChain (id, name, newId)
                                                       : candidate.duplicateListening (id, name, newId);
    return changed.failed() ? changed : persistPresetLibrary (std::move (candidate));
}

juce::Result PlayerController::deletePreset (PresetKind kind, const juce::String& id)
{
    auto candidate = presetLibrary;
    const auto removed = kind == PresetKind::effectChain ? candidate.removeEffectChain (id) : candidate.removeListening (id);
    if (removed.failed()) return removed;
    const auto saved = persistPresetLibrary (std::move (candidate));
    if (saved.wasOk())
    {
        auto& active = kind == PresetKind::effectChain ? activeEffectPresetId : activeListeningPresetId;
        if (active == id) active.clear();
        if (kind == PresetKind::listening && std::erase_if (audioDevicePreferences.profiles,
                [&] (const auto& profile) { return profile.presetId == id; })) ++stateRevision;
    }
    return saved;
}

juce::Result PlayerController::importPreset (const juce::File& file)
{
    ImportedListeningPreset imported;
    juce::String error;
    if (! ListeningPresetStore::importPreset (file, imported, error)) return juce::Result::fail (error);
    auto candidate = presetLibrary;
    const auto result = std::visit ([&] (auto& preset)
    {
        preset.id = juce::Uuid().toString();
        preset.createdAtMs = preset.updatedAtMs = juce::Time::currentTimeMillis();
        return candidate.put (std::move (preset));
    }, imported);
    return result.failed() ? result : persistPresetLibrary (std::move (candidate));
}

juce::Result PlayerController::exportPreset (PresetKind kind, const juce::String& id, const juce::File& file)
{
    juce::String error;
    bool written = false;
    if (kind == PresetKind::effectChain)
    {
        const auto* preset = presetLibrary.findEffectChain (id);
        if (preset == nullptr) return juce::Result::fail (I18n::tr ("status.presetWasNotFound"));
        written = ListeningPresetStore::exportPreset (*preset, file, error);
    }
    else
    {
        const auto* preset = presetLibrary.findListening (id);
        if (preset == nullptr) return juce::Result::fail (I18n::tr ("status.presetWasNotFound"));
        written = ListeningPresetStore::exportPreset (*preset, file, error);
    }
    return written ? juce::Result::ok() : juce::Result::fail (error);
}

struct PlayerController::PendingPresetApply
{
    PresetKind kind = PresetKind::effectChain;
    juce::String id;
    ConsoleChannelId selected;
    ConsoleState candidate;
    std::vector<RestoreSlot> slots;
    std::optional<ListeningOutputConfiguration> output;
    std::optional<ListeningContext> context;
    std::optional<DeviceProfile> profile;
    bool followDefault = false;
    std::vector<juce::PluginDescription> descriptions;
    std::vector<AudioEngine::PreparedEffect> prepared;
    uint64_t generation = 0, effectRevision = 0, parameterRevision = 0, outputRevision = 0, deviceRevision = 0;
    PluginInsertionCallback completed;
    std::function<void()> beforeCommit;
};

juce::Result PlayerController::applyPreset (PresetKind kind, const juce::String& id,
                                           PluginInsertionCallback completed, std::function<void()> beforeCommit)
{
    return startPresetApply (kind, id, std::move (completed), std::move (beforeCommit), {}, false);
}

juce::Result PlayerController::startPresetApply (PresetKind kind, const juce::String& id,
    PluginInsertionCallback completed, std::function<void()> beforeCommit, std::optional<DeviceProfile> profile,
    bool followDefault)
{
    if (restoringEffects || publishingInserts) return juce::Result::fail (I18n::tr ("status.waitForTheEffectChainOperationToFinish"));
    auto pending = std::make_shared<PendingPresetApply>();
    pending->profile = std::move (profile);
    pending->followDefault = followDefault;
    pending->kind = kind;
    pending->id = id;
    if (kind == PresetKind::effectChain)
    {
        const auto* preset = presetLibrary.findEffectChain (id);
        if (preset == nullptr) return juce::Result::fail (I18n::tr ("status.presetWasNotFound"));
        pending->selected = console.selectedChannelId;
        pending->candidate = console;
        pending->candidate.findChannel (pending->selected)->inserts = preset->chain;
    }
    else
    {
        const auto* preset = presetLibrary.findListening (id);
        if (preset == nullptr) return juce::Result::fail (I18n::tr ("status.presetWasNotFound"));
        pending->candidate = preset->console.channels.empty()
            ? ConsoleSerialization::migrateLegacy (preset->output.channelMix, preset->chain, preset->output.layout)
            : preset->console;
        pending->output = preset->output;
        pending->context = preset->context;
        if (pending->profile)
        {
            pending->output->followsSystemDefault = false;
            for (const auto& name : audioEngine.getDeviceSettings().devices)
                if (audioEngine.outputIdentifierFor (name) == pending->profile->identifier)
                {
                    pending->output->deviceName = name;
                    break;
                }
        }
        if (pending->context)
        {
            auto& settings = pending->context->spatial;
            if (settings.hrtfId.isNotEmpty() && ! settings.hrtf)
                if (auto result = Spatial::HrtfProfile::restore (ProductPaths::applicationDataRoot(), settings); result.failed())
                    return result;
            if (pending->context->policy.mode != SampleRateMode::fixed)
                pending->output->sampleRate = 0;
        }
        anchorConsoleRoutes (pending->candidate, preset->output.layout);
    }
    const auto layout = toAudioChannelSet (pending->output ? pending->output->layout : audioEngine.getOutputLayout());
    const auto formats = pluginManager.getRegisteredFormatNames();
    for (const auto& channel : pending->candidate.channels)
    {
        if (pending->kind == PresetKind::effectChain && channel.id != pending->selected) continue;
        if (! channelActive (channel, pending->output ? pending->output->layout : audioEngine.getOutputLayout())) continue;
        for (const auto& slot : channel.inserts.getSlots()) pending->slots.push_back ({ channel.id, slot });
    }
    for (const auto& request : pending->slots)
    {
        const auto& slot = request.slot;
        if (request.channelId != "master" && ! slot.scope.empty())
            return juce::Result::fail (I18n::tr ("status.scopedInsertsBelongOnTheMasterBus"));
        juce::String error;
        if (! validateEffectScope (slot.scope, layout, error))
            return juce::Result::fail (I18n::format ("status.plugInRestoreFailure",
                {{ "name", slot.pluginName }, { "error", I18n::diagnostic (error) }}));
        const auto description = pluginManager.findPluginByIdentifier (slot.pluginIdentifier);
        if (description == nullptr)
            return juce::Result::fail (I18n::format ("status.isNotInstalledOrNeedsToBeRescanned", {{ "plugin", slot.pluginName }}));
        if (! formats.contains (description->pluginFormatName)
            || (slot.pluginFormat.isNotEmpty() && slot.pluginFormat != description->pluginFormatName))
            return juce::Result::fail (I18n::format ("status.usesAnUnavailablePlugInFormat", {{ "plugin", slot.pluginName }}));
        pending->descriptions.push_back (*description);
    }
    pending->completed = std::move (completed);
    pending->beforeCommit = std::move (beforeCommit);
    pending->effectRevision = effectChainRevision;
    pending->parameterRevision = pluginStateRevision.load (std::memory_order_acquire);
    pending->outputRevision = outputConfigurationRevision;
    pending->deviceRevision = audioEngine.getDeviceConfigurationRevision();
    pending->generation = ++effectRestoreGeneration;
    restoringEffects = true;
    stopCalibrationTestSignal();
    const auto alive = lifetimeFlag;
    if (! juce::MessageManager::callAsync ([this, alive, pending]
        { if (alive->load()) prepareNextPresetEffect (pending, 0); }))
    {
        restoringEffects = false;
        return juce::Result::fail (I18n::tr ("status.couldNotScheduleThePresetOperation"));
    }
    return juce::Result::ok();
}

void PlayerController::finishPresetApply (const std::shared_ptr<PendingPresetApply>& pending, juce::String error)
{
    const auto current = pending->generation == effectRestoreGeneration;
    if (current) restoringEffects = false;
    const auto success = error.isEmpty();
    const auto message = success ? I18n::tr ("status.presetApplied") : std::move (error);
    if (current) lastStatusMessage = message;
    if (pending->completed) pending->completed (success, message);
}

void PlayerController::prepareNextPresetEffect (std::shared_ptr<PendingPresetApply> pending, size_t index)
{
    const auto current = [this, pending]
    {
        if (pending->generation != effectRestoreGeneration)
        {
            finishPresetApply (pending, I18n::tr ("status.theSessionChangedBeforeThePresetWasReady"));
            return false;
        }
        if (pending->effectRevision != effectChainRevision
            || pending->parameterRevision != pluginStateRevision.load (std::memory_order_acquire)
            || pending->outputRevision != outputConfigurationRevision
            || pending->deviceRevision != audioEngine.getDeviceConfigurationRevision())
        {
            finishPresetApply (pending, I18n::tr ("status.effectOrOutputSettingsChangedBeforeThePreset"));
            return false;
        }
        return true;
    };
    if (! current()) return;
    if (index == pending->descriptions.size())
    {
        const auto commit = [this, pending, current] (std::shared_ptr<PreparedAudioReader> reader) -> juce::String
        {
            if (! current()) return I18n::tr ("status.thePresetPreparationWasSuperseded");
            juce::String failure;
            try
            {
                if (pending->beforeCommit) pending->beforeCommit();
                if (! current()) return I18n::tr ("status.thePresetPreparationWasSuperseded");
                const juce::ScopedValueSetter<bool> publication (publishingInserts, true);
                std::optional<AudioEngine::ScopedPlaybackEdit> effectEdit;
                if (! pending->output) effectEdit.emplace (audioEngine);
                failure = pending->output
                    ? audioEngine.applyListeningConfiguration (*pending->output, std::move (pending->prepared), std::move (reader), &pending->candidate)
                    : audioEngine.replaceChannelEffectPlugins (pending->selected, std::move (pending->prepared));
                if (failure.isEmpty())
                {
                    if (pending->output)
                    {
                        console = std::move (pending->candidate);
                        activeEffectPresetId.clear();
                    }
                    else console.findChannel (pending->selected)->inserts =
                        std::move (pending->candidate.findChannel (pending->selected)->inserts);
                    for (const auto& request : pending->slots)
                    {
                        auto& inserts = console.findChannel (request.channelId)->inserts;
                        inserts.setAvailability (request.slot.id, true);
                    }
                    ++effectChainRevision;
                    const auto revision = pluginStateRevision.fetch_add (1, std::memory_order_acq_rel) + 1;
                    if (pending->output) capturedPluginStateRevision = revision;
                    if (pending->output)
                    {
                        if (pending->profile)
                        {
                            audioEngine.restoreOutputDevicePreference (pending->followDefault);
                            setVolume (pending->profile->volume);
                        }
                        if (pending->context)
                        {
                            installPolicy (pending->context->policy);
                            setSpatialSettings (pending->context->spatial);
                            setSourceEffects (pending->context->source);
                        }
                        if (pending->profile) setHeadTrackingEnabled (pending->profile->trackHead);
                        preferredOutputLayout = audioEngine.getOutputLayout();
                        rememberAudioDeviceSettings();
                        rememberOutputRouting();
                        ++outputConfigurationRevision;
                    }
                    ++stateRevision;
                    markPresetActive (pending->kind, pending->id, capturePresetRevision());
                }
            }
            catch (...)
            {
                failure = I18n::tr ("status.aPlugInFailedWhileApplyingThePreset");
            }
            finishPresetApply (pending, failure);
            return failure;
        };
        if (pending->output)
            prepareOutputChange (pending->output->layout, commit, [this, pending] (juce::String error)
            { finishPresetApply (pending, std::move (error)); });
        else
            commit ({});
        return;
    }
    const auto alive = lifetimeFlag;
    const auto currentRate = audioEngine.getCurrentAudioSampleRate();
    const auto currentSize = audioEngine.getCurrentAudioBufferSize();
    const auto rate = pending->output && pending->output->sampleRate > 0.0
        ? pending->output->sampleRate : currentRate > 0.0 ? currentRate : 44100.0;
    const auto size = pending->output && pending->output->bufferSize > 0
        ? pending->output->bufferSize : currentSize > 0 ? currentSize : 512;
    pluginManager.createPluginInstanceAsync (pending->descriptions[index], rate, size,
        [this, alive, pending, index] (std::unique_ptr<juce::AudioPluginInstance> plugin,
                                                          const juce::String& creationError) mutable
        {
            const PluginControlScope controlScope;
            if (! alive->load()) return;
            if (pending->generation != effectRestoreGeneration)
            { finishPresetApply (pending, I18n::tr ("status.theSessionChangedBeforeThePresetWasReady")); return; }
            if (plugin == nullptr)
            { finishPresetApply (pending, creationError.isNotEmpty() ? creationError : I18n::tr ("status.aPresetPlugInCouldNotBeCreated")); return; }
            const auto& request = pending->slots[index];
            const auto* slot = &request.slot;
            try
            {
                if (slot->serializedState.getSize() > 0)
                    plugin->setStateInformation (slot->serializedState.getData(), static_cast<int> (slot->serializedState.getSize()));
                pending->prepared.push_back ({ slot->id, std::move (plugin), slot->scope, slot->bypassed, request.channelId });
            }
            catch (...)
            { finishPresetApply (pending, I18n::tr ("status.aPlugInFailedWhileRestoringPresetState")); return; }
            prepareNextPresetEffect (std::move (pending), index + 1);
        });
}

juce::Result PlayerController::setOutputCalibration (const OutputChannelCalibration& calibration)
{
    if (restoringEffects || publishingInserts) return juce::Result::fail (I18n::tr ("status.waitForTheEffectChainOperationToFinish"));
    const auto current = audioEngine.getOutputCalibration();
    if (std::find (current.begin(), current.end(), calibration) != current.end()) return juce::Result::ok();
    const auto error = audioEngine.setOutputCalibration (calibration);
    if (error.isNotEmpty()) return juce::Result::fail (error);
    ++outputConfigurationRevision;
    ++stateRevision;
    return juce::Result::ok();
}

void PlayerController::resetOutputCalibration()
{
    if (restoringEffects) { lastStatusMessage = I18n::tr ("status.waitForTheEffectChainOperationToFinish"); return; }
    const auto current = audioEngine.getOutputCalibration();
    if (std::none_of (current.begin(), current.end(), [] (const auto& value)
        { return value != OutputChannelCalibration { value.channel }; })) return;
    audioEngine.resetOutputCalibration();
    ++outputConfigurationRevision;
    ++stateRevision;
}

juce::Result PlayerController::setCalibrationTestSignal (CalibrationTestSignal signal)
{
    if (signal.kind == CalibrationTestSignal::Kind::off) { stopCalibrationTestSignal(); return juce::Result::ok(); }
    if (restoringEffects || publishingInserts) return juce::Result::fail (I18n::tr ("status.waitForTheEffectChainOperationToFinish"));
    const auto validation = audioEngine.validateCalibrationTestSignal (signal);
    if (validation.isNotEmpty()) return juce::Result::fail (validation);
    if (! setPlaying (false)) return juce::Result::fail (lastStatusMessage);
    const auto error = audioEngine.setCalibrationTestSignal (signal);
    return error.isEmpty() ? juce::Result::ok() : juce::Result::fail (error);
}

void PlayerController::stopCalibrationTestSignal()
{
    audioEngine.stopCalibrationTestSignal();
}
