#pragma once

#include <juce_core/juce_core.h>

struct TrackItem;

namespace SystemTrackLyrics
{
enum class Status
{
    found, unavailable, permissionRequired, denied, noLyrics, changed, timedOut, tooLarge, failed, cancelled, granted
};

struct Result
{
    Status status = Status::unavailable;
    juce::String text {};
    juce::String description() const;
};

using Cancelled = std::function<bool()>;

// Called on the lyrics worker. This path never requests consent.
[[nodiscard]] Result read (const juce::String& source, const TrackItem&, const Cancelled& = {});

// Only for an explicit user action. Completion runs on the message thread.
void requestPermission (const juce::String& source, std::function<void(Status)> completion);

#if JUCE_MAC
// One player instance binds one lookup to the running process that supplied the dictionary.
struct Player
{
    virtual ~Player() = default;
    virtual juce::MemoryBlock open (const juce::String& bundleId) = 0;
    virtual Status permission (bool ask) = 0;
    virtual Result get (const juce::String& trackCode, const juce::String& propertyCode, int timeoutMs) = 0;
};

constexpr size_t maximumBytes = 1024 * 1024;
[[nodiscard]] Result read (const juce::String& source, const TrackItem&, const Cancelled&, Player&);
[[nodiscard]] Status requestPermission (const juce::String& source, Player&);
#endif
}
