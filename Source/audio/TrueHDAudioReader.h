#pragma once

#include <juce_audio_formats/juce_audio_formats.h>

namespace ObjectAudio
{
class Input;
std::unique_ptr<juce::AudioFormatReader> openTrueHD (std::unique_ptr<juce::InputStream>, std::unique_ptr<Input>,
                                                     std::function<void (juce::String)> reportError);
}
