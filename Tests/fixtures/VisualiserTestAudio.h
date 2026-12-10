#pragma once

#include "audio/AudioVisualiser.h"

namespace VisualiserTestAudio
{
inline AudioVisualiserSnapshot waitForSamples (AudioVisualiser& source, uint64_t nextSample)
{
    AudioVisualiserSnapshot frame;
    for (int attempt = 0; attempt < 1000; ++attempt)
    {
        frame = source.snapshot();
        if (! frame.raw.empty() && frame.rawEndPosition() >= nextSample) break;
        juce::Thread::sleep (1);
    }
    return frame;
}
}
