#include "TrueHDAudioReader.h"
#include "ObjectAudioInput.h"
#include "SpatialChannels.h"
#include <stdexcept>

namespace ObjectAudio
{
namespace
{
using Set = juce::AudioChannelSet;
using Decoder = std::unique_ptr<ooa_truehd_reader, decltype (ooa_api_v1::truehd_destroy)>;

bool majorSync (std::span<const uint8_t> unit)
{
    return unit.size() > 20 && juce::ByteOrder::bigEndianInt (unit.data() + 4) == 0xf8726fba;
}

class TrueHDReader final : public juce::AudioFormatReader
{
public:
    TrueHDReader (std::unique_ptr<juce::InputStream> stream, std::unique_ptr<Input> source,
                  std::function<void (juce::String)> error)
        : AudioFormatReader (stream.release(), source->codecName()), media (std::move (source)), reportError (std::move (error))
    {
        const auto first = media->losslessUnit (0);
        if (! majorSync (first)) throw std::runtime_error ("Missing TrueHD major sync at the start of the programme.");
        ooa_truehd_config config {};
        config.struct_size = sizeof (config);
        config.layout = OOA_TRUEHD_SIGNALS;
        config.required_flags = OOA_TRUEHD_NATIVE_RATES;
        // For four substreams the fourth presentation contains object signals.
        // Select the channel presentation explicitly, as required by libooa.
        config.presentation = (first[20] >> 4) == 4 ? OOA_TRUEHD_EIGHT : OOA_TRUEHD_AUTO;
        config.epoch = epoch;
        ooa_truehd_reader* reader = nullptr;
        if (api().truehd_create (&config, &reader) != OOA_OK)
            throw std::runtime_error ("Cannot initialise the TrueHD decoder.");
        decoder.reset (reader);
        decode (first);
        frames = block.frames;
        sampleRate = block.sample_rate;
        bitsPerSample = 24;
        usesFloatingPointData = true;
        numChannels = block.channels;
        roles.assign (block.speaker_roles, block.speaker_roles + numChannels);
        Set sourceLayout;
        for (auto role : roles) sourceLayout.addChannel (channelType (role));
        for (auto role : roles) layout.addChannel (Spatial::speakerRole (sourceLayout, channelType (role)));
        if (layout.size() != static_cast<int> (numChannels))
            throw std::runtime_error ("Invalid TrueHD speaker layout.");
        order.resize (numChannels);
        for (size_t i = 0; i < roles.size(); ++i)
        {
            const auto role = Spatial::speakerRole (sourceLayout, channelType (roles[i]));
            order[static_cast<size_t> (layout.getChannelIndexForType (role))] = i;
        }
        lengthInSamples = media->losslessLength (frames, block.sample_rate);
    }

    Set getChannelLayout() override { return layout; }

    bool readSamples (int* const* dest, int channels, int offset, juce::int64 start, int count) override
    {
        try
        {
            clearSamplesBeyondAvailableLength (dest, channels, offset, start, count, lengthInSamples);
            if (count == 0) return true;
            media->checkFile();
            media->checkCancellation();
            while (count > 0)
            {
                const auto target = static_cast<size_t> (start / frames);
                if (! current || target < *current || target - *current > static_cast<size_t> (sampleRate / (2 * frames)))
                    restart (target);
                while (*current < target)
                {
                    decode (media->losslessUnit (*current + 1));
                    ++*current;
                }
                const auto inBlock = static_cast<int> (start % frames);
                const auto n = std::min (count, static_cast<int> (frames) - inBlock);
                for (int ch = 0; ch < channels; ++ch)
                {
                    if (! dest[ch]) continue;
                    auto* samples = reinterpret_cast<float*> (dest[ch]) + offset;
                    if (ch >= layout.size()) juce::FloatVectorOperations::clear (samples, n);
                    else juce::FloatVectorOperations::copy (samples, block.planes[order[static_cast<size_t> (ch)]] + inBlock, n);
                }
                count -= n;
                offset += n;
                start += n;
            }
            return true;
        }
        catch (const std::exception& e)
        {
            current.reset();
            if (reportError) reportError (e.what());
            return false;
        }
    }

private:
    void decode (std::span<const uint8_t> unit)
    {
        if (unit.size() < 4 || (juce::ByteOrder::bigEndianShort (unit.data()) & 0xfffu) * 2 != unit.size())
            throw std::runtime_error ("Expected one complete TrueHD access unit per Matroska lace.");
        block = {};
        block.struct_size = sizeof (block);
        uint32_t consumed = 0;
        if (api().truehd_push (decoder.get(), unit.data(), static_cast<uint32_t> (unit.size()), &consumed, &block) != OOA_OK
            || consumed != unit.size() || ! block.frames || ! block.speaker_roles)
            throw std::runtime_error ("Cannot decode TrueHD channel audio.");
        if (frames && (block.frames != frames || block.sample_rate != static_cast<uint32_t> (sampleRate) || block.channels != numChannels
                       || ! std::equal (roles.begin(), roles.end(), block.speaker_roles)))
            throw std::runtime_error ("The TrueHD presentation changed during playback.");
    }

    void restart (size_t target)
    {
        // The container index counts individual laces, even when multiple units
        // share a millisecond timestamp. Only a major sync can restart decoding.
        while (target && ! majorSync (media->losslessUnit (target))) --target;
        if (api().truehd_reset (decoder.get(), ++epoch) != OOA_OK)
            throw std::runtime_error ("Cannot reset the TrueHD decoder.");
        decode (media->losslessUnit (target));
        current = target;
    }

    std::unique_ptr<Input> media;
    std::function<void (juce::String)> reportError;
    Decoder decoder { nullptr, api().truehd_destroy };
    ooa_truehd_block block {};
    uint64_t epoch = 1;
    uint32_t frames = 0;
    std::optional<size_t> current { 0 };
    Set layout;
    std::vector<uint32_t> roles;
    std::vector<size_t> order;
};
}

std::unique_ptr<juce::AudioFormatReader> openTrueHD (std::unique_ptr<juce::InputStream> stream,
                                                     std::unique_ptr<Input> media,
                                                     std::function<void (juce::String)> reportError)
{
    return std::make_unique<TrueHDReader> (std::move (stream), std::move (media), std::move (reportError));
}
}
