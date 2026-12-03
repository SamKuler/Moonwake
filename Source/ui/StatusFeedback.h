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

    void showSuccess (const juce::String& message, double now)
    {
        if (error() != nullptr) return;
        success = message;
        successExpiresAt = now + 7.0;
    }

    bool setError (ErrorSource source, const juce::String& message)
    {
        auto& slot = errors[static_cast<size_t> (source)];
        if (slot.details == message && (source != ErrorSource::operation || slot.sequence != 0))
            return false;

        slot = { message, message.isNotEmpty() ? ++sequence : 0 };
        if (message.isNotEmpty()) success.clear();
        return true;
    }

    [[nodiscard]] const Notice* error() const
    {
        const Notice* current = nullptr;
        for (const auto& slot : errors)
            if (slot.sequence > 0 && (current == nullptr || current->sequence < slot.sequence))
                current = &slot;
        return current;
    }

    [[nodiscard]] juce::String message() const
    {
        if (const auto* current = error()) return current->details;
        return success;
    }

    bool dismissFromEscape (bool actionsShowing)
    {
        if (const auto* current = error())
            return ! actionsShowing && dismissError (current->sequence);
        return dismissSuccess();
    }

    bool dismissError (uint64_t expectedSequence)
    {
        if (expectedSequence == 0) return false;
        for (auto& slot : errors)
            if (slot.sequence == expectedSequence)
            {
                slot.sequence = 0;
                return true;
            }
        return false;
    }

    bool dismissSuccess()
    {
        if (success.isEmpty()) return false;
        success.clear();
        return true;
    }

    bool expireSuccess (double now)
    {
        return now >= successExpiresAt && dismissSuccess();
    }

private:
    std::array<Notice, static_cast<size_t> (ErrorSource::count)> errors;
    juce::String success;
    double successExpiresAt = 0.0;
    uint64_t sequence = 0;
};
