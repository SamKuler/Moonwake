#pragma once

#include <juce_core/juce_core.h>

#include <array>

class StatusFeedback
{
public:
    enum class ErrorSource
    {
        operation,
        autoSave,
        remotePlayback,
        nowPlaying,
        systemNowPlaying,
        skinLibrary,
        lyricsPreferences,
        desktopPreferences,
        searchHistory,
        skinLayout,
        count
    };

    struct Notice
    {
        juce::String details;
        uint64_t sequence = 0;
    };

    void showSuccess (const juce::String& message, double now = currentTime())
    {
        if (error() != nullptr) return;
        success = message;
        startReading (now);
    }

    bool setError (ErrorSource source, const juce::String& message, double now = currentTime())
    {
        auto& slot = errors[static_cast<size_t> (source)];
        if (slot.details == message && (source != ErrorSource::operation || slot.sequence != 0))
            return false;

        const auto changesDisplay = message.isNotEmpty() || &slot == error();
        slot = { message, message.isNotEmpty() ? ++sequence : 0 };
        if (message.isNotEmpty()) success.clear();
        if (changesDisplay) startReading (now);
        return true;
    }

    [[nodiscard]] const Notice* error() const
    {
        const auto& current = errors[latestIndex()];
        return current.sequence != 0 ? &current : nullptr;
    }

    [[nodiscard]] juce::String message() const
    {
        if (const auto* current = error()) return current->details;
        return success;
    }

    bool dismissCurrent (double now = currentTime())
    {
        auto& current = errors[latestIndex()];
        if (current.sequence != 0)
        {
            // Keep the diagnostic for deduplication. The next pending error gets its own reading time.
            current.sequence = 0;
            startReading (now);
            return true;
        }
        if (success.isEmpty()) return false;
        success.clear();
        return true;
    }

    void startReading (double now = currentTime())
    {
        expiresAt = now + (error() != nullptr ? 6.0 : 3.0);
    }

    bool expire (double now = currentTime(), int lines = 1, bool entering = false)
    {
        if (entering) return false;
        const auto extraSeconds = juce::jlimit (0, 5, lines - 1);
        return now >= expiresAt + extraSeconds && dismissCurrent (now);
    }

    static double currentTime() { return juce::Time::getMillisecondCounterHiRes() / 1000.0; }

private:
    [[nodiscard]] size_t latestIndex() const
    {
        size_t latest = 0;
        for (size_t i = 1; i < errors.size(); ++i)
            if (errors[i].sequence > errors[latest].sequence)
                latest = i;
        return latest;
    }

    std::array<Notice, static_cast<size_t> (ErrorSource::count)> errors;
    juce::String success;
    double expiresAt = 0.0;
    uint64_t sequence = 0;
};
