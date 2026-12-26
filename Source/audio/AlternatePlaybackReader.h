#pragma once

#include "ChannelMappedAudioSource.h"

// A queued PCM reader already has a frame clock and a channel layout. Decode the
// replacement on the read-ahead thread, keeping seeks in that original clock.
class AlternatePlaybackReader final : public juce::AudioFormatReader
{
public:
    AlternatePlaybackReader (std::unique_ptr<juce::AudioFormatReader> reader, const PreparedAudioFormat& output)
        : AudioFormatReader (nullptr, reader->getFormatName()),
          ratio (reader->sampleRate / output.sampleRate),
          mapped (std::move (reader), output.layout),
          converted (&mapped, false, output.layout.size())
    {
        sampleRate = output.sampleRate;
        lengthInSamples = output.frames;
        numChannels = static_cast<unsigned int> (output.layout.size());
        bitsPerSample = 32;
        usesFloatingPointData = true;
        converted.setResamplingRatio (ratio);
        converted.prepareToPlay (32768, sampleRate);
    }

    bool readSamples (int* const* destination, int channels, int offset, juce::int64 start, int count) override
    {
        const auto position = std::llround (static_cast<double> (start) * ratio);
        if (position >= mapped.getTotalLength()) return false;
        if (start != nextFrame)
        {
            mapped.setNextReadPosition (position);
            converted.flushBuffers();
        }
        buffer.setSize (static_cast<int> (numChannels), count, false, false, true);
        converted.getNextAudioBlock ({ &buffer, 0, count });
        if (mapped.hasReadError()) return false;
        for (int ch = 0; ch < juce::jmin (channels, buffer.getNumChannels()); ++ch)
            if (destination[ch])
                juce::FloatVectorOperations::copy (reinterpret_cast<float*> (destination[ch]) + offset, buffer.getReadPointer (ch), count);
        nextFrame = start + count;
        return true;
    }

private:
    const double ratio;
    ChannelMappedAudioSource mapped;
    juce::ResamplingAudioSource converted;
    juce::AudioBuffer<float> buffer;
    juce::int64 nextFrame = 0;
};
