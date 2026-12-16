#include "TrueHDAudioReader.h"
#include "ObjectAudioInput.h"
#include "SpatialChannels.h"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavutil/intreadwrite.h>
}

#include <stdexcept>

namespace ObjectAudio
{
namespace
{
using Set = juce::AudioChannelSet;

// Matroska stores one TrueHD access unit per lace. Only a major sync can
// initialise a decoder after a cue seek.
bool majorSync (const AVPacket& packet)
{
    return packet.size >= 8 && AV_RB32 (packet.data + 4) == 0xf8726fba;
}

class TrueHDReader final : public juce::AudioFormatReader
{
public:
    TrueHDReader (std::unique_ptr<juce::InputStream> stream, std::unique_ptr<Input> source,
                  std::function<void (juce::String)> error)
        : AudioFormatReader (stream.release(), source->codecName()), media (std::move (source)), reportError (std::move (error))
    {
        const auto* decoder = avcodec_find_decoder (AV_CODEC_ID_TRUEHD);
        if (! decoder) throw std::runtime_error ("This build lacks the FFmpeg TrueHD decoder.");
        context.reset (avcodec_alloc_context3 (decoder));
        if (! context || ! frame) throw std::bad_alloc();
        if (avcodec_open2 (context.get(), decoder, nullptr) < 0)
            throw std::runtime_error ("Cannot initialise the TrueHD decoder.");

        const auto* first = nextUnit();
        if (! first || ! majorSync (*first) || first->pts == AV_NOPTS_VALUE)
            throw std::runtime_error ("Missing timed TrueHD major sync at the start of the programme.");
        origin = first->pts;
        decode (*first);
        const auto& channels = frame->ch_layout;
        if (channels.order != AV_CHANNEL_ORDER_NATIVE || frame->format != AV_SAMPLE_FMT_S32)
            throw std::runtime_error ("Unsupported TrueHD PCM format.");
        mask = channels.u.mask;
        // Native FFmpeg order uses the WAVE mask. Canonicalise side and rear
        // speaker identities before sorting into JUCE's channel order.
        const auto wave = Set::fromWaveChannelMask (static_cast<int32_t> (mask));
        if (wave.size() != channels.nb_channels)
            throw std::runtime_error ("Unsupported TrueHD loudspeaker layout.");
        for (const auto role : wave.getChannelTypes()) layout.addChannel (Spatial::speakerRole (wave, role));
        order.resize (static_cast<size_t> (layout.size()));
        for (int i = 0; i < wave.size(); ++i)
        {
            const auto role = Spatial::speakerRole (wave, wave.getTypeOfChannel (i));
            order[static_cast<size_t> (layout.getChannelIndexForType (role))] = i;
        }

        numChannels = static_cast<unsigned> (layout.size());
        usesFloatingPointData = true;
        bitsPerSample = static_cast<unsigned> (context->bits_per_raw_sample);
        sampleRate = frame->sample_rate;
        unit = { frame->nb_samples, frame->sample_rate };
        clock = media->timeBase();
        lengthInSamples = measure();
        restart (0);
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
            if (start < position || start - position > unit.den / 2) restart (start);
            while (count > 0)
            {
                if (consumed == unit.num)
                {
                    const auto* packet = nextUnit();
                    if (! packet) throw std::runtime_error ("Unexpected end of TrueHD audio.");
                    checkTime (*packet, position / unit.num);
                    decode (*packet);
                    consumed = 0;
                }
                if (start > position)
                {
                    const auto skip = static_cast<int> (std::min<int64_t> (start - position, unit.num - consumed));
                    consumed += skip;
                    position += skip;
                    continue;
                }

                const int n = std::min (count, unit.num - consumed);
                const auto* pcm = reinterpret_cast<const int32_t*> (frame->data[0]) + consumed * layout.size();
                for (int ch = 0; ch < channels; ++ch)
                {
                    if (! dest[ch]) continue;
                    auto* samples = reinterpret_cast<float*> (dest[ch]) + offset;
                    if (ch >= layout.size()) { juce::FloatVectorOperations::clear (samples, n); continue; }
                    const auto* src = pcm + order[static_cast<size_t> (ch)];
                    for (int j = 0; j < n; ++j)
                        samples[j] = static_cast<float> (src[j * layout.size()]) * 0x1p-31f;
                }
                count -= n;
                consumed += n;
                offset += n;
                position += n;
                start += n;
            }
            return true;
        }
        catch (const std::exception& e)
        {
            position = INT64_MAX;
            if (reportError) reportError (e.what());
            return false;
        }
    }

private:
    const AVPacket* nextUnit()
    {
        const auto* packet = media->nextPacket();
        if (packet && (packet->size < 4 || (AV_RB16 (packet->data) & 0xfff) * 2 != packet->size))
            throw std::runtime_error ("Expected one complete TrueHD access unit per Matroska lace.");
        return packet;
    }

    void decode (const AVPacket& packet)
    {
        if (avcodec_send_packet (context.get(), &packet) < 0 || avcodec_receive_frame (context.get(), frame.get()) < 0)
            throw std::runtime_error ("Cannot decode a TrueHD access unit.");
        if (unit.num && (frame->nb_samples != unit.num || frame->sample_rate != unit.den
                          || frame->ch_layout.order != AV_CHANNEL_ORDER_NATIVE || frame->ch_layout.u.mask != mask
                          || frame->format != AV_SAMPLE_FMT_S32))
            throw std::runtime_error ("The TrueHD presentation changed during playback.");
    }

    void checkTime (const AVPacket& packet, int64_t number) const
    {
        if (packet.pts == AV_NOPTS_VALUE) return; // Additional laces inherit the Block clock.
        const auto ticks = av_sat_sub64 (packet.pts, origin);
        const auto expected = av_rescale_q (number, unit, clock);
        if (ticks < expected - 1 || ticks > expected + 1)
            throw std::runtime_error ("Discontinuous TrueHD presentation clock.");
    }

    // An access unit can be shorter than one timestamp tick. Ignore ambiguous
    // timestamps until exactly one unit rounds to this tick, then count laces.
    std::optional<int64_t> locate (int64_t pts)
    {
        if (pts <= origin || ! media->seekToPTS (pts)) return {};
        while (const auto* p = nextUnit())
        {
            if (p->pts == AV_NOPTS_VALUE || p->pts < origin) continue;
            const auto ticks = av_sat_sub64 (p->pts, origin);
            const auto number = av_rescale_q (ticks, clock, unit);
            if (number < 0 || number >= INT64_MAX / unit.num) return {};
            if (av_rescale_q (number, unit, clock) == ticks
                && av_rescale_q (number + 1, unit, clock) != ticks
                && av_rescale_q (number - 1, unit, clock) != ticks)
                return number + 1;
        }
        return {};
    }

    int64_t measure()
    {
        // Container duration can include video after the last audio packet.
        const auto end = media->durationTicks();
        int64_t number = 0;
        for (auto lead = std::max<int64_t> (1, av_rescale_q (1, { 1, 1 }, clock));
             lead < av_sat_sub64 (end, origin); lead = av_sat_add64 (lead, lead))
        {
            if (auto next = locate (end - lead)) { number = *next; break; }
        }
        if (! number) media->rewind();
        while (const auto* p = nextUnit())
        {
            if (number >= INT64_MAX / unit.num) throw std::runtime_error ("TrueHD duration exceeds the sample clock.");
            checkTime (*p, number++);
        }
        media->checkFile();
        return number * unit.num;
    }

    void restart (int64_t target)
    {
        avcodec_flush_buffers (context.get());
        const auto earliest = target - unit.den / 4;
        if (earliest > 0)
        {
            const auto pts = av_sat_add64 (origin, av_rescale_q (earliest, { 1, unit.den }, clock));
            if (auto next = locate (pts))
            {
                while (const auto* p = nextUnit())
                {
                    const auto number = (*next)++;
                    checkTime (*p, number);
                    if (number > target / unit.num) break;
                    if (number < earliest / unit.num || ! majorSync (*p)) continue;
                    decode (*p);
                    position = number * unit.num;
                    consumed = 0;
                    return;
                }
            }
        }
        media->rewind();
        position = 0;
        consumed = unit.num;
    }

    std::unique_ptr<Input> media;
    std::function<void (juce::String)> reportError;
    static void freeContext (AVCodecContext* c) { avcodec_free_context (&c); }
    static void freeFrame (AVFrame* f) { av_frame_free (&f); }
    std::unique_ptr<AVCodecContext, decltype (&freeContext)> context { nullptr, freeContext };
    std::unique_ptr<AVFrame, decltype (&freeFrame)> frame { av_frame_alloc(), freeFrame };
    Set layout;
    std::vector<int> order;
    uint64_t mask = 0;
    AVRational unit {}, clock {};
    int64_t origin = 0, position = 0;
    int consumed = 0;
};
}

std::unique_ptr<juce::AudioFormatReader> openTrueHD (std::unique_ptr<juce::InputStream> stream,
                                                     std::unique_ptr<Input> media,
                                                     std::function<void (juce::String)> reportError)
{
    return std::make_unique<TrueHDReader> (std::move (stream), std::move (media), std::move (reportError));
}
}
