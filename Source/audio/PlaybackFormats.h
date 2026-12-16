#pragma once

#include "DsdAudioFormat.h"

inline void registerPlaybackFormats (juce::AudioFormatManager& formats)
{
    // DSD data can contain incidental MPEG sync words. Probe the container first.
    Dsd::registerFormat (formats);
    formats.registerBasicFormats();
}
