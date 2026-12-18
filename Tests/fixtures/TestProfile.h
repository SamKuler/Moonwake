#pragma once

#include <juce_core/juce_core.h>

namespace ProductPaths
{
// Switch profiles only around the complete lifetime of a test application and its workers.
juce::File& testProfileRoot();

inline auto isolatedProfile()
{
    auto& root = testProfileRoot();
    return juce::ScopedValueSetter<juce::File> (root, root.getChildFile (juce::Uuid().toString()));
}
}
