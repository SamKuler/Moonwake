#pragma once

#include <juce_core/juce_core.h>

namespace WebsiteSession
{
void remove (const juce::String& profileID, std::function<void (juce::Result)> completion);
}
