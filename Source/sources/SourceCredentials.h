#pragma once

#include <juce_core/juce_core.h>

class SourceCredentials
{
public:
    virtual ~SourceCredentials() = default;
    [[nodiscard]] virtual juce::Result read (const juce::String& id, juce::String& password) const;
    [[nodiscard]] virtual juce::Result write (const juce::String& id, const juce::String& password) const;
    [[nodiscard]] virtual juce::Result remove (const juce::String& id) const;
};
