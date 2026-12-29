#include "audio/SystemPlaybackTransport.h"

#include <cmath>

SystemPlaybackTransport::SystemPlaybackTransport (
    std::function<std::unique_ptr<SystemPlaybackBackend>()> factory)
    : createBackend (std::move (factory))
{
}

SystemPlaybackTransport::~SystemPlaybackTransport()
{
    closeCurrent();
}

bool SystemPlaybackTransport::loadPlan (AudioPlaybackPlan next, SystemPlaybackDevice nextDevice,
                                        double nextGain, double startSeconds)
{
    if (next.items.empty() || next.repeatFrom < -1
        || (next.repeatFrom >= 0 && static_cast<size_t> (next.repeatFrom) >= next.items.size())
        || ! std::isfinite (startSeconds) || startSeconds < 0.0)
        return false;

    clear();
    plan = std::move (next);
    device = std::move (nextDevice);
    gain = nextGain;
    currentProgress.generation = nextAudioPlaybackGeneration();
    beginCurrent (startSeconds);
    return true;
}

bool SystemPlaybackTransport::setUpcoming (std::vector<AudioPlaybackItem> upcoming, int repeatFrom,
                                           std::optional<AudioPlaybackProgress> expected)
{
    if (! isLoaded() || repeatFrom < -1
        || (repeatFrom >= 0 && static_cast<size_t> (repeatFrom) > upcoming.size()))
        return false;

    if (expected && (expected->generation != currentProgress.generation
                     || expected->sequence != currentProgress.sequence
                     || expected->token != currentProgress.token))
        return false;

    upcoming.insert (upcoming.begin(), plan.items[currentIndex]);
    plan = { std::move (upcoming), repeatFrom };
    currentIndex = 0;
    currentProgress.generation = nextAudioPlaybackGeneration();
    currentProgress.sequence = 0;
    return true;
}

void SystemPlaybackTransport::clear()
{
    closeCurrent();
    deviceChangeResult.reset();
    plan = {};
    currentProgress = {};
    playbackError.clear();
    currentIndex = 0;
    wantsPlay = false;
}

void SystemPlaybackTransport::play()
{
    if (! isLoaded() || currentProgress.readError || currentProgress.finished || wantsPlay)
        return;

    wantsPlay = true;
    if (nativeSessionOpen)
        backend->setPlaying (true);
}

void SystemPlaybackTransport::pause()
{
    if (! wantsPlay)
        return;

    wantsPlay = false;
    if (nativeSessionOpen)
        backend->setPlaying (false);
}

bool SystemPlaybackTransport::seek (double seconds)
{
    if (! isLoaded() || currentProgress.readError || ! std::isfinite (seconds))
        return false;

    seconds = juce::jmax (0.0, seconds);
    if (currentProgress.lengthSeconds > 0.0)
        seconds = juce::jmin (seconds, currentProgress.lengthSeconds);

    if (nativeSessionOpen && ! backend->seek (seconds))
        return false;

    currentProgress.positionSeconds = seconds;
    currentProgress.finished = false;
    currentProgress.buffering = true;
    return true;
}

void SystemPlaybackTransport::setGain (double value)
{
    gain = value;
    if (nativeSessionOpen)
        backend->setGain (gain);
}

juce::Result SystemPlaybackTransport::setDevice (const SystemPlaybackDevice& nextDevice)
{
    if (! backend && createBackend) backend = createBackend();
    if (! backend) return juce::Result::fail ("System playback is unavailable.");
    pendingDevice.reset();
    deviceChangeResult.reset();
    if (auto result = backend->setDevice (nextDevice); result.failed()) return result;
    if (backend->isDeviceChangePending()) pendingDevice = nextDevice;
    else device = nextDevice;
    return juce::Result::ok();
}

void SystemPlaybackTransport::poll()
{
    if (pendingDevice)
        if (auto result = backend->pollDeviceChange())
        {
            if (result->wasOk()) device = *pendingDevice;
            pendingDevice.reset();
            deviceChangeResult = std::move (result);
        }
    if (! isLoaded() || currentProgress.readError || currentProgress.finished)
        return;

    if (! nativeSessionOpen)
    {
        if (pendingDevice) return;
        const auto status = preparedMedia->poll();
        if (status.error.isNotEmpty())
            return fail (status.error);
        if (! status.ready)
            return;

        openCurrent (status.media);
        if (! nativeSessionOpen)
            return;
    }

    const auto status = backend->poll();
    if (status.error.isNotEmpty())
        return fail (status.error);

    currentProgress.buffering = ! status.ready || status.buffering;
    if (status.ready)
    {
        currentProgress.positionSeconds = status.positionSeconds;
        currentProgress.lengthSeconds = status.durationSeconds;
    }
    if (status.ended)
        advance();
}

void SystemPlaybackTransport::beginCurrent (double startSeconds)
{
    const auto& item = plan.items[currentIndex];
    currentProgress.token = item.token;
    currentProgress.errorSource = AudioPlaybackProgress::ErrorSource::transport;
    currentProgress.positionSeconds = startSeconds;
    currentProgress.lengthSeconds = std::isfinite (item.knownDurationSeconds)
        ? juce::jmax (0.0, item.knownDurationSeconds) : 0.0;
    currentProgress.buffering = true;

    if (item.cueRange)
        return fail ("CUE tracks require Moonwake decoding. Switch off System Playback to play this track.");
    if (item.openSystemMedia)
    {
        currentProgress.errorSource = AudioPlaybackProgress::ErrorSource::mediaPreparation;
        preparedMedia = item.openSystemMedia();
        if (! preparedMedia)
            fail ("Could not prepare the original audio for system playback.");
    }
    else
    {
        openCurrent ({ item.file, {} });
    }
}

void SystemPlaybackTransport::openCurrent (const SystemPlaybackMedia& media)
{
    // A failed native open can request another source. Exhausting that retry still reports
    // the backend failure that triggered it, even when the lease returns the final error.
    currentProgress.errorSource = AudioPlaybackProgress::ErrorSource::transport;
    if (! backend && createBackend)
        backend = createBackend();
    if (! backend)
        return fail ("System playback is unavailable.");

    nativeSessionOpen = true;
    if (auto result = backend->open (media, device, currentProgress.positionSeconds); result.failed())
        return fail (result.getErrorMessage());

    backend->setGain (gain);
    backend->setPlaying (wantsPlay);
}

void SystemPlaybackTransport::closeCurrent()
{
    if (nativeSessionOpen || pendingDevice)
    {
        backend->close();
        nativeSessionOpen = false;
    }
    if (pendingDevice)
    {
        pendingDevice.reset();
        deviceChangeResult = juce::Result::fail ("Output selection was cancelled when playback changed.");
    }
    preparedMedia.reset();
}

void SystemPlaybackTransport::advance()
{
    auto nextIndex = currentIndex + 1;
    if (nextIndex == plan.items.size())
    {
        if (plan.repeatFrom < 0)
        {
            pause();
            currentProgress.finished = true;
            currentProgress.buffering = false;
            return;
        }
        nextIndex = static_cast<size_t> (plan.repeatFrom);
    }

    closeCurrent();
    currentIndex = nextIndex;
    ++currentProgress.sequence;
    beginCurrent (0.0);
}

void SystemPlaybackTransport::fail (juce::String reason)
{
    const bool hadSession = nativeSessionOpen;
    auto media = std::move (preparedMedia);
    closeCurrent();
    if (hadSession && media && media->retry (reason))
    {
        preparedMedia = std::move (media);
        currentProgress.buffering = true;
        return;
    }
    playbackError = std::move (reason);
    currentProgress.readError = true;
    currentProgress.buffering = false;
    wantsPlay = false;
}
