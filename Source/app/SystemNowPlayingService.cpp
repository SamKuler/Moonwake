#include "SystemNowPlayingService.h"
#include "ProductIdentity.h"

#ifndef MOONWAKE_ENABLE_MEDIAREMOTE_ADAPTER
 #define MOONWAKE_ENABLE_MEDIAREMOTE_ADAPTER 1
#endif

#include <cerrno>
#include <cmath>
#include <limits>
#include <string>

#if JUCE_MAC && MOONWAKE_ENABLE_MEDIAREMOTE_ADAPTER
 #include <fcntl.h>
 #include <poll.h>
 #include <signal.h>
 #include <spawn.h>
 #include <sys/wait.h>
 #include <unistd.h>
 extern char** environ;
#endif

namespace
{
double monotonicNow() { return juce::Time::getMillisecondCounterHiRes() / 1000.0; }
double nonNegative (double value) { return std::isfinite (value) ? juce::jmax (0.0, value) : 0.0; }

#if JUCE_MAC && MOONWAKE_ENABLE_MEDIAREMOTE_ADAPTER
// The system Perl executable supplies the MediaRemote entitlement used by the adapter.
// The private framework is loaded exclusively in this child process.
class AdapterProcess final
{
public:
    ~AdapterProcess()
    {
        if (pid > 0)
        {
            kill (pid, SIGTERM);
            for (int attempt = 0; attempt < 10; ++attempt)
            {
                if (waitpid (pid, nullptr, WNOHANG) != 0) { pid = -1; break; }
                juce::Thread::sleep (10);
            }
            if (pid > 0) { kill (pid, SIGKILL); waitpid (pid, nullptr, 0); }
        }
        if (output >= 0) close (output);
    }

    bool start (const juce::File& script, const juce::File& framework,
                const char* operation = nullptr, const char* argument = nullptr)
    {
        int descriptors[2];
        if (pipe (descriptors) != 0) return false;
        fcntl (descriptors[0], F_SETFD, FD_CLOEXEC);
        fcntl (descriptors[1], F_SETFD, FD_CLOEXEC);
        posix_spawn_file_actions_t actions;
        posix_spawn_file_actions_init (&actions);
        posix_spawn_file_actions_adddup2 (&actions, descriptors[1], STDOUT_FILENO);
        posix_spawn_file_actions_addclose (&actions, descriptors[0]);
        posix_spawn_file_actions_addclose (&actions, descriptors[1]);
        if (operation != nullptr)
            posix_spawn_file_actions_adddup2 (&actions, STDOUT_FILENO, STDERR_FILENO);
        else
            posix_spawn_file_actions_addopen (&actions, STDERR_FILENO, "/dev/null", O_WRONLY, 0);
        const auto scriptPath = script.getFullPathName().toStdString();
        const auto frameworkPath = framework.getFullPathName().toStdString();
        const char* streamArguments[] { "/usr/bin/perl", scriptPath.c_str(), frameworkPath.c_str(),
                                        "stream", "--micros", "--debounce=80", nullptr };
        const char* commandArguments[] { "/usr/bin/perl", scriptPath.c_str(), frameworkPath.c_str(),
                                         operation, argument, nullptr };
        const auto arguments = operation != nullptr ? commandArguments : streamArguments;
        posix_spawnattr_t attributes;
        posix_spawnattr_init (&attributes);
        posix_spawnattr_setflags (&attributes, POSIX_SPAWN_CLOEXEC_DEFAULT);
        const auto result = posix_spawn (&pid, "/usr/bin/perl", &actions, &attributes,
                                        const_cast<char**> (arguments), environ);
        posix_spawnattr_destroy (&attributes);
        posix_spawn_file_actions_destroy (&actions);
        close (descriptors[1]);
        if (result != 0) { close (descriptors[0]); pid = -1; return false; }
        output = descriptors[0];
        return true;
    }

    // poll bounds cancellation latency even when the player emits no updates.
    int read (char* destination, size_t size, int timeoutMilliseconds = 40)
    {
        pollfd descriptor { output, POLLIN, 0 };
        if (poll (&descriptor, 1, timeoutMilliseconds) <= 0) return 0;
        const auto count = ::read (output, destination, size);
        return count > 0 ? static_cast<int> (count) : -1;
    }

    bool finished (int& status)
    {
        const auto result = waitpid (pid, &status, WNOHANG);
        if (result == pid) { pid = -1; return true; }
        if (result < 0 && errno != EINTR) { pid = -1; status = -1; return true; }
        return false;
    }

private:
    pid_t pid = -1;
    int output = -1;
};

#endif
}

std::shared_ptr<SystemNowPlayingSnapshot> SystemNowPlayingProjection::apply (const juce::String& line)
{
    const auto event = juce::JSON::parse (line);
    if (event["type"].toString() != "data") return {};
    const auto* payload = event["payload"].getDynamicObject();
    if (payload == nullptr) return {};
    const auto& fields = payload->getProperties();
    const auto diff = static_cast<bool> (event["diff"]);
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
    next->source = data["bundleIdentifier"].toString();
    next->title = data["title"].toString();
    if (next->source == MoonwakeIdentity::appBundleId
        || data["parentApplicationBundleIdentifier"].toString() == MoonwakeIdentity::appBundleId
        || ! next->hasMedia())
    {
        next = std::make_shared<SystemNowPlayingSnapshot>();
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
    next->playing = static_cast<bool> (data["playing"]);
    next->canSkip = ! static_cast<bool> (data["prohibitsSkip"]);
    next->durationSeconds = nonNegative (static_cast<double> (data["durationMicros"]) / 1000000.0);
    // Duration and skip metadata imply seek availability; the player can reject it.
    next->canSeek = next->durationSeconds > 0.0 && next->canSkip;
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
    next->playbackRate = next->playing
        ? data.contains ("playbackRate") ? nonNegative (static_cast<double> (data["playbackRate"])) : 1.0
        : 0.0;
    next->sampledAtSeconds = monotonicNow();
    const auto hasTimeUpdate = ! diff || fields.contains ("elapsedTimeMicros")
        || fields.contains ("timestampEpochMicros");
    if (sameItem && ! hasTimeUpdate)
        next->positionSeconds = old->positionAt (next->sampledAtSeconds);
    else
    {
        next->positionSeconds = nonNegative (static_cast<double> (data["elapsedTimeMicros"]) / 1000000.0);
        if (data.contains ("timestampEpochMicros") && next->playing)
        {
            const auto epochSeconds = static_cast<double> (data["timestampEpochMicros"]) / 1000000.0;
            const auto age = nonNegative (static_cast<double> (juce::Time::getCurrentTime().toMilliseconds()) / 1000.0 - epochSeconds);
            next->positionSeconds += age * next->playbackRate;
        }
    }
    next->positionSeconds = next->positionAt (next->sampledAtSeconds);
    if (sameItem && diff && ! fields.contains ("artworkData")) next->artwork = old->artwork;
    else
    {
        juce::MemoryOutputStream bytes;
        if (juce::Base64::convertFromBase64 (bytes, data["artworkData"].toString()))
            next->artwork = juce::ImageFileFormat::loadFrom (bytes.getData(), bytes.getDataSize());
    }
    latest = next;
    return next;
}

double SystemNowPlayingSnapshot::positionAt (double monotonicSeconds) const noexcept
{
    const auto value = nonNegative (positionSeconds
        + (playing ? nonNegative (monotonicSeconds - sampledAtSeconds) * playbackRate : 0.0));
    return durationSeconds > 0.0 ? juce::jmin (durationSeconds, value) : value;
}

SystemNowPlayingService::SystemNowPlayingService()
    : current (std::make_shared<const SystemNowPlayingSnapshot>()), worker ([this] { run(); }) {}

SystemNowPlayingService::~SystemNowPlayingService()
{
    exiting.store (true);
    wake.signal();
    if (worker.joinable()) worker.join();
}

void SystemNowPlayingService::setEnabled (bool value)
{
    const auto previous = generation.load();
    if (((previous & 1u) != 0) == value) return;
    // Clear before publishing the new generation: its first event must survive.
    auto initial = std::make_shared<SystemNowPlayingSnapshot>();
    initial->selectionGeneration = previous + 1;
   #if ! (JUCE_MAC && MOONWAKE_ENABLE_MEDIAREMOTE_ADAPTER)
    initial->availabilityResolved = true;
   #endif
    std::atomic_store (&current, std::shared_ptr<const SystemNowPlayingSnapshot> (std::move (initial)));
    generation.store (previous + 1);
    wake.signal();
}

bool SystemNowPlayingService::sendCommand (SystemMediaCommand command)
{
   #if JUCE_MAC && MOONWAKE_ENABLE_MEDIAREMOTE_ADAPTER
    const auto media = snapshot();
    if (! media->hasMedia()) return false;
    PendingCommand queued;
    queued.selectionGeneration = media->selectionGeneration;
    queued.source = media->source;
    // Numeric values follow the vendored MediaRemoteAdapter.h enums.
    switch (command)
    {
        case SystemMediaCommand::previous:
        case SystemMediaCommand::next:
            if (! media->canSkip) return false;
            queued.operation = Operation::skip;
            queued.argument = command == SystemMediaCommand::previous ? "5" : "4";
            break;
        case SystemMediaCommand::togglePlayback:
            queued.argument = "2";
            break;
        case SystemMediaCommand::toggleShuffle:
            if (! media->canShuffle) return false;
            queued.operation = Operation::shuffle;
            queued.argument = "6";
            break;
        case SystemMediaCommand::cycleRepeat:
            if (! media->canRepeat) return false;
            queued.operation = Operation::repeat;
            queued.argument = "7";
            break;
    }
    return queueCommand (std::move (queued));
   #else
    juce::ignoreUnused (command);
    return false;
   #endif
}

bool SystemNowPlayingService::seekTo (double seconds, const juce::String& expectedIdentity)
{
   #if JUCE_MAC && MOONWAKE_ENABLE_MEDIAREMOTE_ADAPTER
    const auto media = snapshot();
    if (! media->hasMedia() || ! media->canSeek || media->identity != expectedIdentity
        || ! std::isfinite (seconds)) return false;
    const auto position = juce::jlimit (0.0, media->durationSeconds, seconds);
    const auto micros = static_cast<long double> (position) * 1000000.0L;
    if (micros >= static_cast<long double> (std::numeric_limits<juce::int64>::max())) return false;
    return queueCommand ({ Operation::seek, juce::String (static_cast<juce::int64> (micros)),
                           media->selectionGeneration, media->source, media->identity });
   #else
    juce::ignoreUnused (seconds, expectedIdentity);
    return false;
   #endif
}

bool SystemNowPlayingService::queueCommand (PendingCommand queued)
{
    std::unique_lock lock (commandsMutex, std::try_to_lock);
    if (! lock.owns_lock() || generation.load() != queued.selectionGeneration) return false;
    while (commandCount > 0 && commands[commandRead].selectionGeneration != queued.selectionGeneration)
    {
        commandRead = (commandRead + 1) % commands.size();
        --commandCount;
    }
    if (queued.operation == Operation::seek && commandCount > 0)
    {
        auto& tail = commands[(commandRead + commandCount - 1) % commands.size()];
        if (tail.operation == Operation::seek && tail.selectionGeneration == queued.selectionGeneration
            && tail.source == queued.source && tail.identity == queued.identity)
        {
            tail = std::move (queued);
            wake.signal();
            return true;
        }
    }
    if (commandCount == commands.size()) return false;
    commands[(commandRead + commandCount) % commands.size()] = std::move (queued);
    ++commandCount;
    wake.signal();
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
   #if JUCE_MAC && MOONWAKE_ENABLE_MEDIAREMOTE_ADAPTER
    const auto bundle = juce::File::getSpecialLocation (juce::File::currentApplicationFile);
    const auto script = bundle.getChildFile ("Contents/Resources/mediaremote-adapter.pl");
    const auto framework = bundle.getChildFile ("Contents/Frameworks/MediaRemoteAdapter.framework");
    while (! exiting.load())
    {
        const auto session = generation.load();
        if ((session & 1u) == 0) { wake.wait (1000); continue; }
        juce::String commandError;
        auto publish = [this, session] (std::shared_ptr<SystemNowPlayingSnapshot> value)
        {
            value->selectionGeneration = session;
            if (session == generation.load() && ! exiting.load())
                std::atomic_store (&current, std::shared_ptr<const SystemNowPlayingSnapshot> (std::move (value)));
        };
        AdapterProcess process;
        const auto started = script.existsAsFile() && framework.isDirectory() && process.start (script, framework);
        if (started)
        {
            SystemNowPlayingProjection projection;
            // Confirm an empty session after a short handoff window. A source
            // with media resolves immediately; a silent adapter has a deadline.
            auto pendingAvailability = std::make_shared<SystemNowPlayingSnapshot>();
            auto availabilityDeadline = monotonicNow() + 2.0;
            bool receivedFrame = false;
            std::string pending;
            char buffer[16384];
            while (! exiting.load() && generation.load() == session)
            {
                bool disconnected = false, drained = false;
                // Consume buffered session changes before checking queued commands.
                // Bound each pass and keep commands queued while a frame is incomplete.
                for (int batch = 0; batch < 8; ++batch)
                {
                    const auto count = process.read (buffer, sizeof (buffer), batch == 0 ? 40 : 0);
                    if (count < 0) { disconnected = true; break; }
                    if (count == 0) { drained = true; break; }
                    pending.append (buffer, static_cast<size_t> (count));
                    size_t newline;
                    while ((newline = pending.find ('\n')) != std::string::npos)
                    {
                        auto next = projection.apply (juce::String::fromUTF8 (pending.data(), static_cast<int> (newline)));
                        if (next)
                        {
                            next->error = commandError;
                            if (next->hasMedia())
                            {
                                next->availabilityResolved = true;
                                pendingAvailability.reset();
                            }
                            else
                            {
                                const auto previous = snapshot();
                                next->availabilityResolved = previous->availabilityResolved && ! previous->hasMedia();
                                if (! next->availabilityResolved)
                                {
                                    if (! receivedFrame || ! pendingAvailability)
                                        availabilityDeadline = monotonicNow() + 0.2;
                                    pendingAvailability = next;
                                }
                                else pendingAvailability.reset();
                            }
                            receivedFrame = true;
                            publish (std::move (next));
                        }
                        pending.erase (0, newline + 1);
                    }
                }
                if (disconnected) break;
                if (pendingAvailability && monotonicNow() >= availabilityDeadline)
                {
                    auto resolved = std::make_shared<SystemNowPlayingSnapshot> (*pendingAvailability);
                    resolved->availabilityResolved = true;
                    if (! receivedFrame) resolved->error = "System media information did not respond.";
                    publish (std::move (resolved));
                    pendingAvailability.reset();
                }
                if (! drained || ! pending.empty()) continue;
                PendingCommand queued;
                bool hasCommand = false;
                {
                    std::lock_guard lock (commandsMutex);
                    if (commandCount > 0)
                    {
                        queued = commands[commandRead];
                        commandRead = (commandRead + 1) % commands.size();
                        --commandCount;
                        hasCommand = true;
                    }
                }
                const auto media = snapshot();
                bool available = false;
                const char* operation = "send";
                switch (queued.operation)
                {
                    case Operation::playback: available = true; break;
                    case Operation::skip: available = media->canSkip; break;
                    case Operation::seek:
                        operation = "seek";
                        available = media->canSeek && media->identity == queued.identity;
                        break;
                    case Operation::shuffle: available = media->canShuffle; break;
                    case Operation::repeat: available = media->canRepeat; break;
                }
                if (hasCommand && queued.selectionGeneration == session && media->hasMedia()
                    && media->source == queued.source && available
                    && generation.load() == session && ! exiting.load())
                {
                    AdapterProcess commandProcess;
                    commandError = "System media command could not start.";
                    if (commandProcess.start (script, framework, operation, queued.argument.toRawUTF8()))
                    {
                        commandError = "System media command timed out.";
                        const auto deadline = monotonicNow() + 2.0;
                        std::string output;
                        while (! exiting.load() && generation.load() == session && monotonicNow() < deadline)
                        {
                            const auto bytes = commandProcess.read (buffer, sizeof (buffer));
                            if (bytes > 0) output.append (buffer, static_cast<size_t> (bytes));
                            int status = 0;
                            if (commandProcess.finished (status))
                            {
                                if (status >= 0 && WIFEXITED (status) && WEXITSTATUS (status) == 0)
                                    commandError.clear();
                                else
                                {
                                    const auto detail = juce::String::fromUTF8 (output.data(), static_cast<int> (output.size())).trim();
                                    commandError = "System media command failed."
                                        + (detail.isNotEmpty() ? " " + detail : juce::String());
                                }
                                break;
                            }
                        }
                    }
                    auto updated = std::make_shared<SystemNowPlayingSnapshot> (*media);
                    updated->error = commandError;
                    publish (std::move (updated));
                }
            }
        }
        auto unavailable = std::make_shared<SystemNowPlayingSnapshot>();
        unavailable->availabilityResolved = true;
        unavailable->error = started ? "System media information disconnected. Reconnecting…"
                                    : "System media information is unavailable.";
        publish (unavailable);
        // Retry a failed child without starting a polling loop against MediaRemote.
        if (! exiting.load() && generation.load() == session) wake.wait (5000);
    }
   #else
    while (! exiting.load()) wake.wait (1000);
   #endif
}
