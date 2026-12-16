#include "DsdAudioFormat.h"
#include <juce_dsp/juce_dsp.h>

#include <algorithm>
#include <array>
#include <limits>
#include <numeric>
#include <optional>

namespace Dsd
{
int pcmSampleRate (int dsdRate) noexcept
{
    for (int factor : { 32, 64, 128, 256 })
        for (int rate : { 88200, 96000 })
            if (dsdRate == factor * rate) return rate;
    return 0;
}

namespace
{
using juce::int64;
using Set = juce::AudioChannelSet;

struct Header
{
    int rate = 0;
    Set layout;
    int64 data = 0, bits = 0, id3 = 0, id3Bytes = 0;
    int block = 0; // DSF stores one block per channel. DSDIFF interleaves bytes.
    bool lsbFirst = false;
    juce::StringPairArray tags;

    int64 bytesPerChannel() const { return bits / 8 + (bits % 8 != 0); }
};

constexpr int code (const char (&s)[5]) noexcept
{
    return (s[0] << 24) | (s[1] << 16) | (s[2] << 8) | s[3];
}

Set dsfLayout (int type)
{
    switch (type)
    {
        case 1: return Set::mono();
        case 2: return Set::stereo();
        case 3: return Set::createLCR();
        case 4: return Set::quadraphonic();
        case 5: { auto layout = Set::createLCR(); layout.addChannel (Set::LFE); return layout; }
        case 6: return Set::create5point0();
        case 7: return Set::create5point1();
        default: return {};
    }
}

bool parseDsf (juce::InputStream& in, Header& h)
{
    const auto length = in.getTotalLength();
    if (length < 92 || in.readInt64() != 28 || in.readInt64() != length) return false;
    const auto id3 = in.readInt64();
    if (in.readIntBigEndian() != code ("fmt ")) return false;
    const auto fmtSize = in.readInt64();
    if (fmtSize < 52 || fmtSize > length - 40 || in.readInt() != 1 || in.readInt() != 0) return false;
    h.layout = dsfLayout (in.readInt());
    if (h.layout.isDisabled() || in.readInt() != h.layout.size()) return false;
    h.rate = in.readInt();
    const int order = in.readInt();
    if (order != 1 && order != 8) return false;
    h.lsbFirst = order == 1;
    h.bits = in.readInt64();
    h.block = in.readInt();
    if (h.bits <= 0 || h.block <= 0 || h.block > 65536 || ! in.setPosition (28 + fmtSize)
        || in.readIntBigEndian() != code ("data")) return false;
    const auto size = in.readInt64();
    h.data = in.getPosition();
    if (size < 12 || size - 12 > length - h.data) return false;
    const auto blocks = 1 + (h.bytesPerChannel() - 1) / h.block;
    if (blocks > (size - 12) / (h.block * h.layout.size())) return false;
    if (id3 >= h.data + (size - 12) && id3 < length)
    {
        h.id3 = id3;
        h.id3Bytes = length - id3;
    }
    return true;
}

template <typename Visitor>
bool chunks (juce::InputStream& in, int64 end, Visitor visit)
{
    auto pos = in.getPosition();
    while (pos < end)
    {
        if (end - pos < 12 || ! in.setPosition (pos)) return false;
        const int id = in.readIntBigEndian();
        const auto size = in.readInt64BigEndian();
        pos += 12;
        if (size < 0 || size > end - pos || ! visit (id, size)) return false;
        pos += size;
        if (size % 2 != 0)
        {
            if (pos == end) return false;
            ++pos;
        }
    }
    return true;
}

bool readChannels (juce::InputStream& in, int64 size, Set& layout)
{
    if (size < 6 || ! layout.isDisabled()) return false;
    const int count = in.readShortBigEndian();
    if (count < 1 || count > 6 || size != 2 + count * 4) return false;
    // JUCE orders speakers by channel type. Reject ambiguous or reordered streams.
    for (int i = 0; i < count; ++i)
    {
        Set::ChannelType role;
        switch (in.readIntBigEndian())
        {
            case code ("MLFT"): case code ("SLFT"): role = Set::left; break;
            case code ("MRGT"): case code ("SRGT"): role = Set::right; break;
            case code ("C   "): role = Set::centre; break;
            case code ("LFE "): role = Set::LFE; break;
            case code ("LS  "): role = Set::leftSurround; break;
            case code ("RS  "): role = Set::rightSurround; break;
            default: return false;
        }
        if (i > 0 && role <= layout.getTypeOfChannel (i - 1)) return false;
        layout.addChannel (role);
    }
    return true;
}

bool parseDff (juce::InputStream& in, Header& h)
{
    const auto formBytes = in.readInt64BigEndian();
    if (formBytes < 4 || formBytes > in.getTotalLength() - 12 || in.readIntBigEndian() != code ("DSD ")) return false;

    bool uncompressed = false;
    const auto readProperty = [&] (int id, int64 size)
    {
        if (id == code ("FS  "))
        {
            if (size != 4 || h.rate != 0) return false;
            h.rate = in.readIntBigEndian();
        }
        if (id == code ("CHNL")) return readChannels (in, size, h.layout);
        if (id == code ("CMPR"))
        {
            if (size < 4 || uncompressed || in.readIntBigEndian() != code ("DSD ")) return false;
            uncompressed = true;
        }
        return true;
    };
    const auto readInfo = [&] (int id, int64 size)
    {
        if ((id == code ("DIAR") || id == code ("DITI")) && size >= 4)
        {
            const int length = in.readIntBigEndian();
            if (length > 0 && length <= 4096 && length <= size - 4)
            {
                std::array<char, 4096> text {};
                if (in.read (text.data(), length) == length)
                    h.tags.set (id == code ("DIAR") ? "artist" : "title", juce::String::createStringFromData (text.data(), length));
            }
        }
        return true;
    };
    return chunks (in, formBytes + 12, [&] (int id, int64 size)
    {
        const auto pos = in.getPosition();
        if (id == code ("PROP"))
            return size >= 4 && in.readIntBigEndian() == code ("SND ") && chunks (in, pos + size, readProperty);
        if (id == code ("DST ")) return false;
        if (id == code ("DSD "))
        {
            const int channels = h.layout.size();
            if (! uncompressed || channels == 0 || h.data != 0 || size == 0 || size % channels != 0
                || size / channels > std::numeric_limits<int64>::max() / 8) return false;
            h.data = pos;
            h.bits = size / channels * 8;
        }
        if (id == code ("DIIN")) return chunks (in, pos + size, readInfo);
        if (id == code ("ID3 ")) { h.id3 = pos; h.id3Bytes = size; }
        return true;
    }) && h.data != 0;
}

std::optional<Header> parse (juce::InputStream& in)
{
    if (! in.setPosition (0)) return {};
    Header h;
    const auto id = in.readIntBigEndian();
    if (id == code ("DSD ") ? parseDsf (in, h) : id == code ("FRM8") && parseDff (in, h))
        if (pcmSampleRate (h.rate) > 0) return h;
    return {};
}

constexpr auto reversed = []
{
    std::array<uint8_t, 256> table {};
    for (size_t n = 0; n < table.size(); ++n)
        for (int bit = 0; bit < 8; ++bit)
            table[n] |= static_cast<uint8_t> (((n >> bit) & 1) << (7 - bit));
    return table;
}();

// Sum eight bipolar one-bit FIR contributions per lookup. Centring the filter
// on the requested sample makes discontinuous reads independent of seek history.
struct Lowpass
{
    explicit Lowpass (int factor)
    {
        const auto order = static_cast<size_t> (32 * factor);
        const auto fir = juce::dsp::FilterDesign<double>::designFIRLowpassWindowMethod (
            0.36, factor, order, juce::dsp::WindowingFunction<double>::kaiser, 12.0);
        const auto* taps = fir->getRawCoefficients();
        const double scale = 1.0 / std::accumulate (taps, taps + order + 1, 0.0);
        rows.resize (order / 8 + 1);
        for (size_t k = 0; k <= order; ++k)
            for (size_t value = 0; value < 256; ++value)
                rows[k / 8][value] += taps[k] * scale * ((value & (128u >> (k % 8))) ? 1.0 : -1.0);
    }
    std::vector<std::array<double, 256>> rows;
};

const Lowpass& filterFor (int factor)
{
    if (factor == 32)  { static const Lowpass f (32); return f; }
    if (factor == 64)  { static const Lowpass f (64); return f; }
    if (factor == 128) { static const Lowpass f (128); return f; }
    static const Lowpass f (256);
    return f;
}

class Reader final : public juce::AudioFormatReader
{
public:
    Reader (juce::InputStream* stream, Header desc)
        : AudioFormatReader (stream, desc.block ? "DSF" : "DFF"), h (std::move (desc))
    {
        sampleRate = pcmSampleRate (h.rate);
        numChannels = static_cast<unsigned> (h.layout.size());
        bitsPerSample = 1;
        usesFloatingPointData = true;
        metadataValues = h.tags;
        stride = h.rate / static_cast<int> (sampleRate) / 8;
        lengthInSamples = 1 + (h.bits - 1) / (stride * 8);
    }

    Set getChannelLayout() override { return h.layout; }
    int rate() const noexcept { return h.rate; }
    int64 carrierFrames() const noexcept { return h.bits % 16 == 0 ? h.bits / 16 : 0; }

    bool readSamples (int* const* dest, int channels, int offset, int64 first, int count) override
    {
        clearSamplesBeyondAvailableLength (dest, channels, offset, std::min (first, lengthInSamples),
                                           count, lengthInSamples);
        if (count <= 0) return true;
        const auto& rows = filterFor (stride * 8).rows;
        const auto radius = static_cast<int> (rows.size() / 2);
        while (count > 0)
        {
            const int frames = std::min (count, 1024);
            const int64 start = std::max<int64> (0, first * stride - radius);
            const auto end = std::min (h.bytesPerChannel(), (first + frames - 1) * stride + radius + 1);
            const int bytes = static_cast<int> (end - start);
            if (! load (start, bytes)) return false;
            const int centre = static_cast<int> (first * stride - start);
            const int tail = end == h.bytesPerChannel() ? static_cast<int> (h.bits % 8) : 0;
            for (int ch = 0; ch < channels; ++ch)
            {
                if (! dest[ch]) continue;
                auto* out = reinterpret_cast<float*> (dest[ch]) + offset;
                const auto* src = planes.data() + ch * bytes;
                for (int i = 0; i < frames; ++i)
                {
                    const int left = centre + i * stride - radius;
                    const int stop = std::min (bytes, left + radius * 2 + 1);
                    double value = 0;
                    for (int p = std::max (0, left); p < stop; ++p)
                        value += rows[static_cast<size_t> (p - left)][src[p]];
                    if (tail && stop == bytes)
                    {
                        // Averaging complementary padding cancels unused bits of a partial byte.
                        const auto& row = rows[static_cast<size_t> (bytes - 1 - left)];
                        const auto last = src[bytes - 1];
                        value += 0.5 * (row[last ^ (255u >> tail)] - row[last]);
                    }
                    out[i] = static_cast<float> (value);
                }
            }
            first += frames;
            offset += frames;
            count -= frames;
        }
        return true;
    }

    bool dop (const DopTarget& target, int64 first, std::span<uint32_t> words)
    {
        if (! target.confirmedDopDevice || ! target.exclusive || ! target.bitPerfectInteger24
            || ! target.bypassAllProcessing || ! target.unityGain || target.layout != h.layout
            || target.carrierRate != h.rate / 16 || first < 0 || first >= carrierFrames()
            || words.size() % numChannels != 0 || words.size() / numChannels > static_cast<size_t> (carrierFrames() - first))
            return false;
        while (! words.empty())
        {
            const int frames = static_cast<int> (std::min<size_t> (words.size() / numChannels, 2048));
            if (! load (first * 2, frames * 2)) return false;
            for (int i = 0; i < frames; ++i)
            {
                const uint32_t marker = ((first + i) & 1) ? 0xfa0000u : 0x050000u;
                for (unsigned ch = 0; ch < numChannels; ++ch)
                {
                    const auto* src = planes.data() + ch * static_cast<unsigned> (frames * 2) + i * 2;
                    words[static_cast<size_t> (i) * numChannels + ch] = marker | (uint32_t { src[0] } << 8) | src[1];
                }
            }
            first += frames;
            words = words.subspan (static_cast<size_t> (frames) * numChannels);
        }
        return true;
    }

private:
    // Both consumers see identical MSB-first planes without container padding.
    bool load (int64 start, int count)
    {
        const int channels = h.layout.size();
        const int page = h.block ? h.block : 4096;
        planes.resize (static_cast<size_t> (channels * count));
        for (int written = 0; written < count;)
        {
            const auto origin = start - start % page;
            const int bytes = h.block ? page : static_cast<int> (std::min<int64> (page, h.bytesPerChannel() - origin));
            if (cached != origin)
            {
                cached = -1;
                raw.resize (static_cast<size_t> (bytes * channels));
                if (! input->setPosition (h.data + origin * channels)
                    || input->read (raw.data(), bytes * channels) != bytes * channels) return false;
                cached = origin;
            }
            const int skip = static_cast<int> (start - origin);
            const int n = std::min (count - written, bytes - skip);
            for (int ch = 0; ch < channels; ++ch)
            {
                const auto* source = raw.data() + (h.block ? ch * page + skip : skip * channels + ch);
                auto* out = planes.data() + ch * count + written;
                for (int i = 0; i < n; ++i)
                {
                    const auto b = source[h.block ? i : i * channels];
                    out[i] = h.lsbFirst ? reversed[b] : b;
                }
            }
            start += n;
            written += n;
        }
        return true;
    }

    Header h;
    int stride = 0;
    int64 cached = -1;
    std::vector<uint8_t> raw, planes;
};

class Format final : public juce::AudioFormat
{
public:
    Format() : AudioFormat ("DSD", ".dsf .dff") {}
    juce::Array<int> getPossibleSampleRates() override { return { 88200, 96000 }; }
    juce::Array<int> getPossibleBitDepths() override { return { 1 }; }
    bool canDoStereo() override { return true; }
    bool canDoMono() override { return true; }
    juce::AudioFormatReader* createReaderFor (juce::InputStream* stream, bool deleteOnFailure) override
    {
        if (stream)
            if (auto h = parse (*stream)) return new Reader (stream, std::move (*h));
        if (deleteOnFailure) delete stream;
        return nullptr;
    }
    using AudioFormat::createWriterFor;
    std::unique_ptr<juce::AudioFormatWriter> createWriterFor (std::unique_ptr<juce::OutputStream>&,
                                                              const juce::AudioFormatWriterOptions&) override { return {}; }
};
}

void registerFormat (juce::AudioFormatManager& formats) { formats.registerFormat (new Format(), false); }

int sourceRate (const juce::AudioFormatReader& reader) noexcept
{
    if (const auto* dsd = dynamic_cast<const Reader*> (&reader)) return dsd->rate();
    return 0;
}

juce::int64 dopFrameCount (const juce::AudioFormatReader& reader) noexcept
{
    if (const auto* dsd = dynamic_cast<const Reader*> (&reader)) return dsd->carrierFrames();
    return 0;
}

std::unique_ptr<juce::InputStream> id3Stream (std::unique_ptr<juce::InputStream> in)
{
    if (in)
        if (const auto h = parse (*in); h && h->id3Bytes >= 10)
            return std::make_unique<juce::SubregionStream> (in.release(), h->id3, h->id3Bytes, true);
    return {};
}

bool readDop24 (juce::AudioFormatReader& reader, const DopTarget& target, juce::int64 first, std::span<uint32_t> words)
{
    auto* dsd = dynamic_cast<Reader*> (&reader);
    return dsd && dsd->dop (target, first, words);
}
}
