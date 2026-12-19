#pragma once

#include <juce_graphics/juce_graphics.h>

namespace MusicAccountQR
{
// One pixel per module including the quiet zone. Display at an integer scale.
[[nodiscard]] juce::Image render (const juce::String& url);
}
