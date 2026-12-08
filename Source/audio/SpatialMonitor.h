#pragma once

#include "HeadphoneFrame.h"
#include <array>

namespace Spatial
{
struct Monitor
{
    Input input = Input::none;
    OutputLayout layout = OutputLayout::stereo;
    bool native = false, binaural = false;
    ObjectAudio::NativeFallback fallback = ObjectAudio::NativeFallback::none;
    std::array<float, maximumOutputChannels> peaks {};
};
}
