#include "ChannelMappedAudioSource.h"
#include "SpatialChannels.h"

ChannelMappedAudioSource::ChannelMappedAudioSource (std::unique_ptr<juce::AudioFormatReader> readerToUse,
                                                    juce::AudioChannelSet destinationLayoutToUse)
    : length (readerToUse->lengthInSamples), sourceLayout (getUsableSourceLayout (*readerToUse)),
      destinationLayout (std::move (destinationLayoutToUse)),
      reader (std::move (readerToUse))
{
}

ChannelMappedAudioSource::ChannelMappedAudioSource (std::shared_ptr<PreparedAudioReader> input, juce::AudioChannelSet output)
    : prepared (std::move (input)), length (prepared->format().frames), sourceLayout (prepared->format().layout),
      destinationLayout (std::move (output)) {}

juce::String ChannelMappedAudioSource::error() const
{
    return prepared ? prepared->error() : "Audio read failed while preparing playback.";
}

ChannelMappedAudioSource::ChannelMappedAudioSource (const ChannelMappedAudioSource& original,
                                                    juce::AudioChannelSet layout)
    : prepared (original.prepared), length (original.length), sourceLayout (original.sourceLayout), destinationLayout (std::move (layout)),
      reader (original.reader), nextReadPosition (original.nextReadPosition), looping (original.looping)
{
    prepareToPlay (original.scratchBuffer.getNumSamples(), 0);
}

void ChannelMappedAudioSource::prepareToPlay (int samplesPerBlockExpected, double)
{
    const auto* speakers = Spatial::speakerLayout (sourceLayout);
    for (int ch = 0; ch < inputPlaneCount(); ++ch)
    {
        const auto role = Spatial::speakerRole (sourceLayout, sourceLayout.getTypeOfChannel (ch));
        inputOrder[static_cast<size_t> (ch)] = speakers ? speakers->channels.getChannelIndexForType (role) : ch;
    }
    scratchBuffer.setSize (sourceLayout.size(),
                           juce::jmax (1, samplesPerBlockExpected),
                           false,
                           true,
                           false);
}

void ChannelMappedAudioSource::releaseResources()
{
}

void ChannelMappedAudioSource::getNextAudioBlock (const juce::AudioSourceChannelInfo& bufferToFill)
{
    static_cast<void> (readBlock (bufferToFill));
}

PreparedRead ChannelMappedAudioSource::readBlock (const juce::AudioSourceChannelInfo& bufferToFill, bool retainInput)
{
    if (bufferToFill.buffer == nullptr || bufferToFill.numSamples <= 0)
        return PreparedRead::ready;

    bufferToFill.clearActiveBufferRegion();
    if (readFailed)
        return PreparedRead::failed;
    auto samplesRemaining = bufferToFill.numSamples;
    auto destinationOffset = bufferToFill.startSample;
    while (samplesRemaining > 0)
    {
        if (looping && nextReadPosition >= getTotalLength())
            nextReadPosition = 0;
        const auto remaining = juce::jmax (juce::int64{}, getTotalLength() - nextReadPosition);
        const auto chunkSize = static_cast<int> (juce::jmin (remaining,
            static_cast<juce::int64> (juce::jmin (samplesRemaining, scratchBuffer.getNumSamples()))));
        if (chunkSize == 0)
            return PreparedRead::ready;
        if (prepared)
        {
            const auto result = prepared->read (scratchBuffer, nextReadPosition, chunkSize);
            if (result != PreparedRead::ready) { readFailed = result == PreparedRead::failed; return result; }
        }
        else if (! reader->read (&scratchBuffer, 0, chunkSize, nextReadPosition, true, true))
        {
            readFailed = true;
            return PreparedRead::failed;
        }
        ChannelRouter::route (scratchBuffer,
                              sourceLayout,
                              *bufferToFill.buffer,
                              destinationLayout,
                              destinationOffset,
                              chunkSize);
        if (retainInput)
            for (int ch = 0; ch < inputPlaneCount(); ++ch)
                bufferToFill.buffer->copyFrom (destinationLayout.size() + inputOrder[static_cast<size_t> (ch)], destinationOffset,
                                                scratchBuffer, ch, 0, chunkSize);
        nextReadPosition += chunkSize;
        destinationOffset += chunkSize;
        samplesRemaining -= chunkSize;
    }
    return PreparedRead::ready;
}

void ChannelMappedAudioSource::setNextReadPosition (juce::int64 newPosition)
{
    nextReadPosition = juce::jmax (juce::int64{}, newPosition);
    readFailed = false;
}

juce::int64 ChannelMappedAudioSource::getNextReadPosition() const
{
    return looping && getTotalLength() > 0 ? nextReadPosition % getTotalLength() : nextReadPosition;
}

juce::int64 ChannelMappedAudioSource::getTotalLength() const
{
    return length;
}

bool ChannelMappedAudioSource::isLooping() const
{
    return looping;
}

void ChannelMappedAudioSource::setLooping (bool shouldLoop)
{
    looping = shouldLoop;
}

void ChannelMappedAudioSource::setDestinationLayout (juce::AudioChannelSet layout)
{
    destinationLayout = std::move (layout);
}

std::unique_ptr<ChannelMappedAudioSource> ChannelMappedAudioSource::forkForLayout (juce::AudioChannelSet layout) const
{
    return std::unique_ptr<ChannelMappedAudioSource> (new ChannelMappedAudioSource (*this, std::move (layout)));
}

const juce::AudioChannelSet& ChannelMappedAudioSource::getSourceLayout() const
{
    return sourceLayout;
}

bool ChannelMappedAudioSource::hasReadError() const noexcept
{
    return readFailed;
}

juce::AudioChannelSet ChannelMappedAudioSource::getUsableSourceLayout (juce::AudioFormatReader& reader)
{
    auto layout = reader.getChannelLayout();
    const auto channelCount = static_cast<int> (reader.numChannels);
    if (layout.size() == channelCount && ! layout.isDisabled())
        return layout;

    if (channelCount == 1)
        return juce::AudioChannelSet::mono();

    if (channelCount == 2)
        return juce::AudioChannelSet::stereo();

    return juce::AudioChannelSet::discreteChannels (channelCount);
}
