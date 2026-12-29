#pragma once

#include <juce_core/juce_core.h>

#include <array>
#include <functional>

class StatusFeedback
{
public:
    enum class ErrorSource
    {
        operation,
        queueSkip,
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

    // Format host-owned wrappers when read. Keep the original detail for
    // deduplication, even when the language changes behind another notice.
    using Formatter = std::function<juce::String()>;
    struct Notice
    {
        juce::String details;
        uint64_t sequence = 0;
        Formatter format = nullptr;
    };

    void showSuccess (const juce::String& message, double now = currentTime(), Formatter format = {})
    {
        if (error() != nullptr) return;
        success = message;
        successFormat = std::move (format);
        startReading (now);
    }

    bool setError (ErrorSource source, const juce::String& message, double now = currentTime(), Formatter format = nullptr)
    {
        auto& slot = errors[static_cast<size_t> (source)];
        const bool event = source == ErrorSource::operation || source == ErrorSource::queueSkip;
        if (slot.details == message && bool (slot.format) == bool (format)
            && (! event || (! format && (slot.sequence != 0 || message.isEmpty()))))
        {
            if (format) slot.format = std::move (format);
            return false;
        }

        // A formatter can supply a fallback for a failure with no detail.
        const auto failed = format != nullptr || message.isNotEmpty();
        const auto changesDisplay = failed || &slot == error();
        slot = { message, failed ? ++sequence : 0, std::move (format) };
        if (failed)
        {
            success.clear();
            successFormat = {};
        }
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
        if (const auto* current = error())
            return current->format ? current->format() : current->details;
        return successFormat ? successFormat() : success;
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
        successFormat = {};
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
    Formatter successFormat;
    double expiresAt = 0.0;
    uint64_t sequence = 0;
};
