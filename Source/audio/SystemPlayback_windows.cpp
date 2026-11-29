#include "SystemPlaybackBackend.h"
#include "LiveAudioRoute_windows.h"

#include <roapi.h>
#include <winrt/Windows.Devices.Enumeration.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Media.Core.h>
#include <winrt/Windows.Media.Devices.h>
#include <winrt/Windows.Media.Playback.h>
#include <winrt/Windows.Storage.h>

#include <atomic>
#include <chrono>
#include <cmath>
#include <optional>
#include <utility>

namespace
{
using namespace winrt::Windows::Devices::Enumeration;
using namespace winrt::Windows::Foundation;
using namespace winrt::Windows::Media::Playback;
using winrt::Windows::Media::Core::MediaSource;
using winrt::Windows::Media::Devices::MediaDevice;
using winrt::Windows::Storage::StorageFile;

struct PlayerEvents
{
    std::atomic<bool> opened { false }, ended { false }, seekCompleted { false };
    std::atomic<std::shared_ptr<juce::String>> failure;
};

juce::String describe (const winrt::hresult_error& error)
{
    return "Windows system playback: " + juce::String (error.message().c_str())
         + " (0x" + juce::String::toHexString (static_cast<uint32_t> (error.code().value)) + ")";
}

class WindowsSystemPlayback final : public SystemPlaybackBackend
{
public:
    ~WindowsSystemPlayback() override
    {
        close();
        if (SUCCEEDED (apartment)) RoUninitialize();
    }

    juce::Result open (const SystemPlaybackMedia& media, const SystemPlaybackDevice& device,
                       double startSeconds) override
    {
        close();
        if (media.stream)
            return juce::Result::fail ("Remote system playback is currently available on macOS.");
        try
        {
            if (apartment != RPC_E_CHANGED_MODE) winrt::check_hresult (apartment);
            player = MediaPlayer();
            player.AutoPlay (false);
            player.CommandManager().IsEnabled (false);
            player.Volume (gain);
            session = player.PlaybackSession();
            events = std::make_shared<PlayerEvents>();
            player.MediaOpened ([state = events] (auto&&, auto&&) { state->opened.store (true); });
            player.MediaEnded ([state = events] (auto&&, auto&&) { state->ended.store (true); });
            session.SeekCompleted ([state = events] (auto&&, auto&&) { state->seekCompleted.store (true); });
            player.MediaFailed ([state = events] (auto&&, const MediaPlayerFailedEventArgs& args) {
                auto message = juce::String (args.ErrorMessage().c_str());
                if (message.isEmpty()) message = "Windows could not play this track.";
                state->failure.store (std::make_shared<juce::String> (std::move (message)));
            });
            if (startSeconds > 0.0) requestedPosition = startSeconds;
            if (auto result = setDevice (device); result.failed())
            {
                close();
                return result;
            }
            initialDeviceSelection = pendingDevices != nullptr;
            pendingFile = StorageFile::GetFileFromPathAsync (media.file.getFullPathName().toWideCharPointer());
            return juce::Result::ok();
        }
        catch (const winrt::hresult_error& error)
        {
            close();
            return juce::Result::fail (describe (error));
        }
    }

    void close() override
    {
        try { if (pendingFile) pendingFile.Cancel(); } catch (const winrt::hresult_error&) {}
        try { if (pendingDevices) pendingDevices.Cancel(); } catch (const winrt::hresult_error&) {}
        pendingFile = nullptr;
        pendingDevices = nullptr;
        if (player)
        {
            try { player.Close(); } catch (const winrt::hresult_error&) {}
        }
        if (source)
        {
            try { source.Close(); } catch (const winrt::hresult_error&) {}
        }
        session = nullptr;
        player = nullptr;
        source = nullptr;
        events.reset();
        requestedPosition.reset();
        inFlightPosition.reset();
        wantsPlay = ready = initialDeviceSelection = false;
        failure.clear();
    }

    void setPlaying (bool play) override
    {
        wantsPlay = play;
        if (! player) return;
        try
        {
            if (! play && ready) player.Pause();
            else if (play && ready && failure.isEmpty() && ! events->ended.load()) player.Play();
        }
        catch (const winrt::hresult_error& error) { fail (describe (error)); }
    }

    bool seek (double seconds) override
    {
        if (! player || ! std::isfinite (seconds) || failure.isNotEmpty()) return false;
        try
        {
            if (ready) player.Pause();
            ready = false;
            events->ended.store (false);
            requestedPosition = juce::jmax (0.0, seconds);
            return true;
        }
        catch (const winrt::hresult_error& error) { fail (describe (error)); return false; }
    }

    void setGain (double value) override
    {
        gain = juce::jlimit (0.0, 1.0, value);
        try { if (player) player.Volume (gain); }
        catch (const winrt::hresult_error& error) { fail (describe (error)); }
    }

    juce::Result setDevice (const SystemPlaybackDevice& device) override
    {
        // Preserve the initial fixed route until it has bound; the player has no prior endpoint yet.
        if (initialDeviceSelection)
            return juce::Result::fail ("Wait for the selected system output to finish opening before changing it.");
        try
        {
            if (apartment != RPC_E_CHANGED_MODE) winrt::check_hresult (apartment);
            if (pendingDevices) pendingDevices.Cancel();
            pendingDevices = nullptr;
            initialDeviceSelection = false;
            requestedDevice = device;
            if (! device.followsSystemDefault)
                pendingDevices = DeviceInformation::FindAllAsync (MediaDevice::GetAudioRenderSelector());
            else if (player && player.AudioDevice())
                player.AudioDevice (nullptr);
            return juce::Result::ok();
        }
        catch (const winrt::hresult_error& error)
        {
            return juce::Result::fail (describe (error));
        }
    }

    bool isDeviceChangePending() const override { return pendingDevices != nullptr; }

    std::optional<juce::Result> pollDeviceChange() override
    {
        if (initialDeviceSelection) return {};
        return finishDeviceSelection();
    }

    SystemPlaybackStatus poll() override
    {
        SystemPlaybackStatus status;
        if (! player) return status;
        try
        {
            if (const auto nativeError = events->failure.load(); nativeError && failure.isEmpty()) fail (*nativeError);
            if (failure.isEmpty()) update (status);
        }
        catch (const winrt::hresult_error& error) { fail (describe (error)); }
        if (failure.isNotEmpty())
        {
            status = {};
            status.error = failure;
        }
        return status;
    }

private:
    void update (SystemPlaybackStatus& status)
    {
        status.buffering = true;
        status.positionSeconds = requestedPosition.value_or (inFlightPosition.value_or (0.0));
        if (initialDeviceSelection)
        {
            const auto result = finishDeviceSelection();
            if (! result) return;
            initialDeviceSelection = false;
            if (result->failed()) { fail (result->getErrorMessage()); return; }
        }
        if (pendingFile)
        {
            if (pendingFile.Status() == AsyncStatus::Started) return;
            source = MediaSource::CreateFromStorageFile (pendingFile.GetResults());
            pendingFile = nullptr;
            player.Source (source);
        }
        if (! events->opened.load()) return;

        const auto duration = session.NaturalDuration();
        status.durationSeconds = std::chrono::duration<double> (duration).count();
        if (inFlightPosition)
        {
            if (! events->seekCompleted.exchange (false)) return;
            inFlightPosition.reset();
        }
        if (requestedPosition)
        {
            const double seconds = *requestedPosition;
            requestedPosition.reset();
            // TimeSpan has 100 ns ticks. A known track duration bounds the conversion.
            const auto maximum = duration.count() > 0 ? status.durationSeconds : 1.0e11;
            const auto position = std::chrono::duration_cast<TimeSpan> (
                std::chrono::duration<double> (juce::jmin (seconds, maximum)));
            if (session.Position() != position)
            {
                if (! session.CanSeek()) { fail ("Windows could not seek in this track."); return; }
                events->seekCompleted.store (false);
                inFlightPosition = std::chrono::duration<double> (position).count();
                session.Position (position);
                return;
            }
        }
        if (! ready)
        {
            ready = true;
            if (wantsPlay && ! events->ended.load()) player.Play();
        }
        const auto state = session.PlaybackState();
        status.ready = true;
        status.ended = events->ended.load();
        status.buffering = ! status.ended && state == MediaPlaybackState::Buffering;
        status.positionSeconds = std::chrono::duration<double> (session.Position()).count();
    }

    std::optional<juce::Result> finishDeviceSelection()
    {
        if (! pendingDevices) return {};
        try
        {
            if (pendingDevices.Status() == AsyncStatus::Started) return {};
            const auto candidates = pendingDevices.GetResults();
            pendingDevices = nullptr;
            return applySelectedDevice (candidates);
        }
        catch (const winrt::hresult_error& error)
        {
            pendingDevices = nullptr;
            return juce::Result::fail (describe (error));
        }
    }

    juce::Result applySelectedDevice (const DeviceInformationCollection& candidates)
    {
        DeviceInformation selected { nullptr };
        juce::StringArray names;
        // Windows settings currently persist JUCE's output name. Accept a native
        // interface ID when supplied, otherwise require an unambiguous endpoint.
        const bool hasId = requestedDevice.identifier.isNotEmpty()
                           && requestedDevice.identifier != requestedDevice.name;
        for (const auto& candidate : candidates)
        {
            if (! candidate.IsEnabled()) continue;
            const juce::String name (candidate.Name().c_str());
            names.add (name);
            const bool match = hasId ? juce::String (candidate.Id().c_str()) == requestedDevice.identifier
                                     : name == requestedDevice.name;
            if (match)
            {
                if (selected) return juce::Result::fail ("The selected system playback output name is ambiguous.");
                selected = candidate;
            }
        }
        if (! hasId && moonwake::live::couldBeNumberedWindowsEndpoint (requestedDevice.name, names))
            return juce::Result::fail ("The selected system playback output name is ambiguous.");
        if (! selected) return juce::Result::fail ("The selected system playback output is unavailable.");
        if (player) player.AudioDevice (selected);
        return juce::Result::ok();
    }

    void fail (const juce::String& error)
    {
        failure = error;
        ready = false;
        try { if (player && events && events->opened.load()) player.Pause(); }
        catch (const winrt::hresult_error&) {}
    }

    HRESULT apartment = RoInitialize (RO_INIT_SINGLETHREADED);
    MediaPlayer player { nullptr };
    MediaPlaybackSession session { nullptr };
    MediaSource source { nullptr };
    IAsyncOperation<StorageFile> pendingFile { nullptr };
    IAsyncOperation<DeviceInformationCollection> pendingDevices { nullptr };
    std::shared_ptr<PlayerEvents> events;
    SystemPlaybackDevice requestedDevice;
    std::optional<double> requestedPosition, inFlightPosition;
    juce::String failure;
    double gain = 1.0;
    bool wantsPlay = false, ready = false, initialDeviceSelection = false;
};
} // namespace

std::unique_ptr<SystemPlaybackBackend> createSystemPlaybackBackend()
{
    return std::make_unique<WindowsSystemPlayback>();
}
