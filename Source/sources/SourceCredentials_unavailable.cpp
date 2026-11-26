#include "SourceCredentials.h"

namespace
{
juce::Result unavailable()
{
    return juce::Result::fail ("Source credentials are unavailable on this platform.");
}
}

juce::Result SourceCredentials::read (const juce::String&, juce::String& password) const
{
    password.clear();
    return unavailable();
}

juce::Result SourceCredentials::write (const juce::String&, const juce::String&) const
{
    return unavailable();
}

juce::Result SourceCredentials::remove (const juce::String&) const
{
    return unavailable();
}
