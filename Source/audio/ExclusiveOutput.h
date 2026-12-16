#pragma once

#include <juce_core/juce_core.h>

// Control-thread ownership of the selected output, keyed by its persistent device UID.
class ExclusiveOutput final
{
public:
    enum class Owner { shared, thisProcess, otherProcess, disconnected, unknown };
    enum class Usage { idle, alone, busy, unknown };
    struct HAL
    {
        virtual ~HAL() = default;
        virtual Owner owner (const juce::String& uid) const = 0;
        virtual Usage usage (const juce::String& uid) const = 0;
        virtual bool toggle (const juce::String& uid, Owner expected) = 0;
    };

    explicit ExclusiveOutput (std::unique_ptr<HAL> backend) : hal (std::move (backend)) {}
    ~ExclusiveOutput();
    [[nodiscard]] bool hasLease() const noexcept { return acquired.isNotEmpty(); }
    [[nodiscard]] bool activeFor (const juce::String& uid) const;
    [[nodiscard]] juce::String automaticRateChangeError (const juce::String& uid) const;
    juce::String acquire (const juce::String& uid, bool requireIdle = false);
    juce::String release();

#if JUCE_MAC
    static std::unique_ptr<HAL> makeCoreAudioHAL();
#endif

private:
    [[nodiscard]] Usage usageFor (const juce::String& uid) const;
    std::unique_ptr<HAL> hal;
    juce::String acquired;
};
