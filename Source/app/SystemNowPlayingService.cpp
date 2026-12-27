#include "i18n/TranslationManager.h"
#include "SystemNowPlayingService.h"
#include "ProductIdentity.h"
#include <cmath>
#include <optional>

#if ! JUCE_MAC
std::unique_ptr<SystemPlayerAdapter> SystemPlayers::create() { return {}; }
std::vector<SystemPlayerTarget> SystemPlayers::targets() { return {}; }
void SystemPlayers::requestAccess (juce::String, std::function<void (juce::Result)> done)
{
    done (juce::Result::fail (I18n::tr ("status.systemPlayerControlsAreUnavailable")));
}
#endif

const char* SystemPlayers::statusName (SystemPlayerStatus status) noexcept
{
    switch (status)
    {
        case SystemPlayerStatus::skipped:            return "skipped";
        case SystemPlayerStatus::unavailable:        return "unavailable";
        case SystemPlayerStatus::notRunning:         return "not-running";
        case SystemPlayerStatus::permissionRequired: return "permission-required";
        case SystemPlayerStatus::denied:             return "denied";
        case SystemPlayerStatus::timedOut:           return "timed-out";
        case SystemPlayerStatus::noSession:          return "no-session";
        case SystemPlayerStatus::noMedia:            return "no-media";
        case SystemPlayerStatus::changed:            return "changed";
        case SystemPlayerStatus::failed:             return "failed";
        case SystemPlayerStatus::paused:             return "paused";
        case SystemPlayerStatus::playing:            return "playing";
    }
    return "unknown";
}

bool SystemPlayers::prefer (SystemPlayerStatus candidate, SystemPlayerStatus current) noexcept
{
    const auto priority = [] (SystemPlayerStatus value)
    {
        using Status = SystemPlayerStatus;
        switch (value)
        {
            case Status::playing: return 5;
            case Status::paused: return 4;
            case Status::denied:
            case Status::permissionRequired: return 3;
            case Status::skipped: return 0;
            case Status::notRunning:
            case Status::noSession: return 1;
            case Status::unavailable:
            case Status::timedOut:
            case Status::noMedia:
            case Status::changed:
            case Status::failed: return 2;
        }
        return 0;
    };
    return priority (candidate) > priority (current);
}

namespace
{
double monotonicNow() { return juce::Time::getMillisecondCounterHiRes() / 1000.0; }
double nonNegative (double value) { return std::isfinite (value) ? juce::jmax (0.0, value) : 0.0; }
}

std::shared_ptr<SystemNowPlayingSnapshot> SystemNowPlayingProjection::apply (const SystemPlayerUpdate& update)
{
    const auto& fields = update.fields;
    const bool diff = update.diff;
    const auto changedSource = fields.contains ("bundleIdentifier")
        && fields["bundleIdentifier"].toString() != data["bundleIdentifier"].toString();
    const auto old = latest;
    const auto previousUniqueId = data["uniqueIdentifier"].toString();
    const auto previousContentId = data["contentItemIdentifier"].toString();
    if (! diff || changedSource) data.clear();
    for (int index = 0; index < fields.size(); ++index)
    {
        const auto name = fields.getName (index);
        const auto& value = fields.getValueAt (index);
        if (value.isVoid() || value.isUndefined()) data.remove (name);
        else data.set (name, value);
    }

    auto next = std::make_shared<SystemNowPlayingSnapshot>();
    next->sampledAtSeconds = monotonicNow();
    next->diagnostics = update.diagnostics;
    next->error = update.error;
    next->source = data["bundleIdentifier"].toString();
    next->title = data["title"].toString();
    if (next->source == MoonwakeIdentity::appBundleId
        || data["parentApplicationBundleIdentifier"].toString() == MoonwakeIdentity::appBundleId
        || ! next->hasMedia())
    {
        next->source.clear();
        next->title.clear();
        latest = next;
        return next;
    }
    next->artist = data["artist"].toString();
    next->album = data["album"].toString();
    const auto uniqueId = data["uniqueIdentifier"].toString();
    const auto contentId = data["contentItemIdentifier"].toString();
    next->identity = next->source + "|" + uniqueId + "|" + contentId + "|"
        + next->title + "|" + next->artist + "|" + next->album;
    const bool identified = uniqueId.isNotEmpty() || contentId.isNotEmpty();
    const bool sameItem = old && old->source == next->source && (identified
        ? uniqueId == previousUniqueId && contentId == previousContentId : old->identity == next->identity);
    // Keep the existing seek/lyrics key when a player corrects the displayed metadata.
    if (sameItem) next->identity = old->identity;
    if (! sameItem && diff && ! fields.contains ("artworkData"))
    {
        data.remove ("artworkData");
        data.remove ("artworkMimeType");
    }
    if (! sameItem && diff && ! fields.contains ("elapsedTimeMicros"))
        data.remove ("elapsedTimeMicros");
    next->hasPosition = data.contains ("elapsedTimeMicros");
    next->playing = static_cast<bool> (data["playing"]);
    next->canPlayPause = ! static_cast<bool> (data["prohibitsPlayPause"]);
    next->canSkip = ! static_cast<bool> (data["prohibitsSkip"]);
    next->durationSeconds = nonNegative (static_cast<double> (data["durationMicros"]) / 1000000.0);
    next->canSeek = next->durationSeconds > 0.0 && ! static_cast<bool> (data["prohibitsSeek"]);
    const auto mode = [&] (const char* key)
    {
        const auto& value = data[key];
        if (! (value.isInt() || value.isInt64() || value.isDouble())) return 0;
        const auto number = static_cast<double> (value);
        return number >= 1.0 && number <= 3.0 && std::floor (number) == number
            ? static_cast<int> (number) : 0;
    };
    next->shuffleMode = mode ("shuffleMode");
    next->repeatMode = mode ("repeatMode");
    next->canShuffle = next->shuffleMode != 0;
    next->canRepeat = next->repeatMode != 0;
    next->playbackRate = next->playing && next->hasPosition
        ? data.contains ("playbackRate") ? nonNegative (static_cast<double> (data["playbackRate"])) : 1.0
        : 0.0;
    const auto hasTimeUpdate = ! diff || fields.contains ("elapsedTimeMicros")
        || fields.contains ("timestampEpochMicros");
    if (sameItem && next->hasPosition && ! hasTimeUpdate)
        next->positionSeconds = old->positionAt (next->sampledAtSeconds);
    else
    {
        next->positionSeconds = nonNegative (static_cast<double> (data["elapsedTimeMicros"]) / 1000000.0);
        if (data.contains ("elapsedTimeMicros") && fields.contains ("timestampEpochMicros") && next->playing)
        {
            const auto epochSeconds = static_cast<double> (data["timestampEpochMicros"]) / 1000000.0;
            const auto age = nonNegative (static_cast<double> (juce::Time::getCurrentTime().toMilliseconds()) / 1000.0 - epochSeconds);
            if (epochSeconds > 0.0) next->positionSeconds += age * next->playbackRate;
        }
    }
    next->positionSeconds = next->positionAt (next->sampledAtSeconds);
    if (sameItem && ! fields.contains ("artworkData")) next->artwork = old->artwork;
    else
    {
        if (const auto* bytes = data["artworkData"].getBinaryData())
            next->artwork = juce::ImageFileFormat::loadFrom (bytes->getData(), bytes->getSize());
    }
    latest = next;
    return next;
}

bool SystemNowPlayingSnapshot::supports (SystemMediaCommand command) const noexcept
{
    if (! hasMedia()) return false;
    switch (command)
    {
        case SystemMediaCommand::previous:
        case SystemMediaCommand::next: return canSkip;
        case SystemMediaCommand::togglePlayback: return canPlayPause;
        case SystemMediaCommand::toggleShuffle: return canShuffle;
        case SystemMediaCommand::cycleRepeat: return canRepeat;
        case SystemMediaCommand::seek: return canSeek;
    }
    return false;
}

double SystemNowPlayingSnapshot::positionAt (double monotonicSeconds) const noexcept
{
    const auto value = nonNegative (positionSeconds
        + (playing ? nonNegative (monotonicSeconds - sampledAtSeconds) * playbackRate : 0.0));
    return durationSeconds > 0.0 ? juce::jmin (durationSeconds, value) : value;
}

SystemNowPlayingService::SystemNowPlayingService (std::unique_ptr<SystemPlayerAdapter> reader)
    : adapter (std::move (reader)), current (std::make_shared<const SystemNowPlayingSnapshot>())
{
    if (adapter)
    {
        adapter->setChangeHandler ([event = std::weak_ptr (wake)]
        {
            if (auto pending = event.lock()) pending->signal();
        });
        worker = std::thread ([this] { run(); });
    }
}

SystemNowPlayingService::~SystemNowPlayingService()
{
    exiting.store (true);
    wake->signal();
    if (worker.joinable()) worker.join();
}

void SystemNowPlayingService::selectPlayer (const juce::String& id)
{
    std::lock_guard lock (commandsMutex);
    preferred = id;
    commandCount = 0;
    generation.fetch_add (2);
    wake->signal();
}

juce::String SystemNowPlayingService::selectedPlayer() const
{
    std::lock_guard lock (commandsMutex);
    return preferred;
}

void SystemNowPlayingService::setEnabled (bool value)
{
    if (((generation.load() & 1u) != 0) == value) return;
    std::lock_guard lock (commandsMutex);
    const auto previous = generation.load();
    commandCount = 0;
    auto initial = std::make_shared<SystemNowPlayingSnapshot>();
    initial->selectionGeneration = previous + 1;
    initial->availabilityResolved = ! adapter;
    std::atomic_store (&current, std::shared_ptr<const SystemNowPlayingSnapshot> (std::move (initial)));
    generation.store (previous + 1);
    wake->signal();
}

bool SystemNowPlayingService::sendCommand (SystemMediaCommand command)
{
    const auto media = snapshot();
    if (! media->supports (command) || command == SystemMediaCommand::seek) return false;
    return queueCommand ({ command, 0, media->selectionGeneration, media->source, media->identity });
}

bool SystemNowPlayingService::seekTo (double seconds, const juce::String& expectedIdentity)
{
    const auto media = snapshot();
    if (! media->hasMedia() || ! media->canSeek || media->identity != expectedIdentity
        || ! std::isfinite (seconds)) return false;
    return queueCommand ({ SystemMediaCommand::seek, juce::jlimit (0.0, media->durationSeconds, seconds),
                           media->selectionGeneration, media->source, media->identity });
}

bool SystemNowPlayingService::queueCommand (PendingCommand queued)
{
    std::unique_lock lock (commandsMutex, std::try_to_lock);
    if (! lock.owns_lock() || generation.load() != queued.selectionGeneration) return false;
    if (queued.operation == SystemMediaCommand::seek && commandCount > 0)
    {
        auto& tail = commands[(commandRead + commandCount - 1) % commands.size()];
        if (tail.operation == SystemMediaCommand::seek && tail.selectionGeneration == queued.selectionGeneration
            && tail.source == queued.source && tail.identity == queued.identity)
        {
            tail = std::move (queued);
            wake->signal();
            return true;
        }
    }
    if (commandCount == commands.size()) return false;
    commands[(commandRead + commandCount) % commands.size()] = std::move (queued);
    ++commandCount;
    wake->signal();
    return true;
}

std::shared_ptr<const SystemNowPlayingSnapshot> SystemNowPlayingService::snapshot() const noexcept
{
    const auto value = std::atomic_load (&current);
    const auto selection = generation.load();
    if ((selection & 1u) != 0 && value->selectionGeneration == selection) return value;
    static const auto empty = std::make_shared<const SystemNowPlayingSnapshot>();
    return empty;
}

void SystemNowPlayingService::run()
{
    SystemNowPlayingProjection projection;
    uint64_t active = 0;
    while (! exiting.load())
    {
        const auto selection = generation.load();
        if ((selection & 1u) == 0)
        {
            if (active != 0) adapter->reset();
            active = 0;
            projection = {};
            wake->wait();
            continue;
        }
        if (selection != active)
        {
            adapter->reset();
            active = selection;
            projection = {};
        }
        // A command queued during read() or send() must not be validated against
        // an earlier track. Pair each dispatch with a fresh player snapshot.
        juce::String player;
        std::optional<PendingCommand> command;
        bool morePending = false;
        {
            std::lock_guard lock (commandsMutex);
            if (generation.load() != selection) continue;
            player = preferred;
            if (commandCount > 0)
            {
                command.emplace (std::move (commands[commandRead]));
                commandRead = (commandRead + 1) % commands.size();
                --commandCount;
                morePending = commandCount > 0;
            }
        }
        auto update = adapter->read (player);
        if (exiting || generation.load() != selection) continue;
        auto next = projection.apply (update);
        next->availabilityResolved = true;
        next->selectionGeneration = selection;
        if (exiting || generation.load() != selection) continue;
        const bool dispatched = command && command->selectionGeneration == selection && command->source == next->source
            && command->identity == next->identity && next->supports (command->operation);
        if (dispatched && ! adapter->send (*next, command->operation, command->position))
            next->error = I18n::tr ("status.theSourcePlayerCouldNotPerformThisAction");
        if (generation.load() != selection) continue;
        std::atomic_store (&current, std::shared_ptr<const SystemNowPlayingSnapshot> (std::move (next)));
        if (! morePending) wake->wait (dispatched ? 100 : 850);
    }
}
