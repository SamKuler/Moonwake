#include "audio/AudioFormatName.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <limits>
#include <optional>
#include <span>
#include <vector>

int estimateAudioBitrateKbps (juce::int64 bytes, double durationSeconds)
{
    if (bytes <= 0 || durationSeconds <= 0) return 0;
    const auto rate = static_cast<double> (bytes) * 8.0 / (1000.0 * durationSeconds);
    return rate > 0 && rate <= std::numeric_limits<int>::max() ? juce::roundToInt (rate) : 0;
}

namespace
{
using Bytes = std::span<const uint8_t>;
constexpr size_t maxSniffBytes = 65536;
constexpr size_t id3HeaderSize = 10;

std::optional<size_t> leadingTagSize (Bytes data)
{
    if (data.size() < 3 || std::memcmp (data.data(), "ID3", 3) != 0)
        return 0;
    if (data.size() < id3HeaderSize || data[3] < 2 || data[3] > 4 || data[4] == 0xff)
        return {};

    size_t body = 0;
    for (const auto byte : data.subspan (6, 4))
    {
        if (byte >= 0x80) return {};
        body = (body << 7) | byte;
    }
    const auto footer = data[3] == 4 && (data[5] & 0x10) != 0 ? id3HeaderSize : 0;
    return id3HeaderSize + body + footer;
}

bool hasBytes (Bytes data, size_t offset, size_t count) noexcept
{
    return offset <= data.size() && count <= data.size() - offset;
}

bool tagEquals (Bytes data, size_t offset, const char* tag) noexcept
{
    return hasBytes (data, offset, 4) && std::memcmp (data.data() + offset, tag, 4) == 0;
}

uint32_t readBE32 (Bytes data, size_t offset) noexcept
{
    return (static_cast<uint32_t> (data[offset]) << 24)
         | (static_cast<uint32_t> (data[offset + 1]) << 16)
         | (static_cast<uint32_t> (data[offset + 2]) << 8)
         | static_cast<uint32_t> (data[offset + 3]);
}

uint64_t readBE64 (Bytes data, size_t offset) noexcept
{
    return (static_cast<uint64_t> (readBE32 (data, offset)) << 32)
         | static_cast<uint64_t> (readBE32 (data, offset + 4));
}

bool isAuthoritativeObjectAudioFormat (const juce::String& trimmed)
{
    return trimmed == "E-AC-3 JOC" || trimmed == "E-AC-3" || trimmed == "AC-3";
}

juce::String mapExtensionToFormat (const juce::String& rawExtension)
{
    const auto ext = rawExtension.trim().trimCharactersAtStart (".").toLowerCase();
    struct Mapping { const char* extension; const char* format; };
    static constexpr Mapping mappings[] {
        { "dsf", "DSF" },
        { "dff", "DFF" },
        { "wav", "WAV" },
        { "bwf", "WAV" },
        { "aif", "AIFF" },
        { "aiff", "AIFF" },
        { "aifc", "AIFF" },
        { "flac", "FLAC" },
        { "mp3", "MP3" },
        { "ogg", "OGG" },
        { "oga", "OGG" },
        { "opus", "OPUS" },
        { "m4a", "M4A" },
        { "m4b", "M4A" },
        { "mp4", "MP4" },
        { "aac", "AAC" },
        { "alac", "ALAC" },
        { "caf", "CAF" },
        { "wma", "WMA" },
        { "ac3", "AC-3" },
        { "ec3", "E-AC-3" },
        { "eac3", "E-AC-3" },
    };
    for (const auto& entry : mappings)
        if (ext == entry.extension)
            return entry.format;
    return {};
}

juce::String identifyOggCodec (Bytes data)
{
    if (! hasBytes (data, 0, 27) || ! tagEquals (data, 0, "OggS") || data[4] != 0)
        return {};

    const size_t segments = data[26];
    if (! hasBytes (data, 27, segments))
        return "OGG";

    size_t packetSize = 0;
    for (size_t i = 0; i < segments; ++i)
    {
        packetSize += data[27 + i];
        if (data[27 + i] < 255)
            break;
    }

    const size_t payloadOffset = 27 + segments;
    if (hasBytes (data, payloadOffset, 8) && packetSize >= 8
        && std::memcmp (data.data() + payloadOffset, "OpusHead", 8) == 0)
        return "OPUS";
    if (hasBytes (data, payloadOffset, 7) && packetSize >= 7
        && std::memcmp (data.data() + payloadOffset, "\x01vorbis", 7) == 0)
        return "OGG";
    if (hasBytes (data, payloadOffset, 5) && packetSize >= 5
        && std::memcmp (data.data() + payloadOffset, "\x7f" "FLAC", 5) == 0)
        return "FLAC";
    return "OGG";
}

juce::String mapMp4CodecFourCC (Bytes data, size_t offset)
{
    if (tagEquals (data, offset, "alac")) return "ALAC";
    if (tagEquals (data, offset, "mp4a")) return "AAC";
    if (tagEquals (data, offset, "ec-3")) return "E-AC-3";
    if (tagEquals (data, offset, "ac-3")) return "AC-3";
    if (tagEquals (data, offset, "fLaC")) return "FLAC";
    if (tagEquals (data, offset, "Opus")) return "OPUS";
    return {};
}

juce::String scanMp4SampleDescriptions (Bytes stsdPayload)
{
    // stsd starts with version/flags (4) and entry_count (4).
    if (! hasBytes (stsdPayload, 0, 8))
        return {};
    const uint32_t count = readBE32 (stsdPayload, 4);
    size_t pos = 8;
    for (uint32_t i = 0; i < count && i < 16 && hasBytes (stsdPayload, pos, 8); ++i)
    {
        const uint32_t entrySize = readBE32 (stsdPayload, pos);
        if (entrySize < 8 || entrySize > stsdPayload.size() - pos)
            break;
        if (auto codec = mapMp4CodecFourCC (stsdPayload, pos + 4); codec.isNotEmpty())
            return codec;
        pos += entrySize;
    }
    return {};
}

juce::String scanMp4BoxTree (Bytes container, int depth)
{
    if (depth > 8)
        return {};

    size_t pos = 0;
    while (hasBytes (container, pos, 8))
    {
        const uint64_t rawSize = readBE32 (container, pos);
        size_t headerSize = 8;
        uint64_t boxSize = rawSize;
        if (rawSize == 1)
        {
            if (! hasBytes (container, pos, 16))
                break;
            boxSize = readBE64 (container, pos + 8);
            headerSize = 16;
        }
        else if (rawSize == 0)
        {
            boxSize = container.size() - pos;
        }

        if (boxSize < headerSize || boxSize > container.size() - pos)
            break;

        const auto payload = container.subspan (pos + headerSize, static_cast<size_t> (boxSize - headerSize));
        if (tagEquals (container, pos + 4, "stsd"))
        {
            if (auto codec = scanMp4SampleDescriptions (payload); codec.isNotEmpty())
                return codec;
        }
        else if (tagEquals (container, pos + 4, "moov")
              || tagEquals (container, pos + 4, "trak")
              || tagEquals (container, pos + 4, "mdia")
              || tagEquals (container, pos + 4, "minf")
              || tagEquals (container, pos + 4, "stbl"))
        {
            if (auto codec = scanMp4BoxTree (payload, depth + 1); codec.isNotEmpty())
                return codec;
        }

        pos += static_cast<size_t> (boxSize);
    }
    return {};
}

juce::String identifyMp4Format (Bytes data)
{
    if (! hasBytes (data, 0, 12) || ! tagEquals (data, 4, "ftyp"))
        return {};
    const uint32_t ftypSize = readBE32 (data, 0);
    if (ftypSize < 12 || ftypSize > data.size())
        return {};

    if (auto codec = scanMp4BoxTree (data, 0); codec.isNotEmpty())
        return codec;

    if (tagEquals (data, 8, "M4A ") || tagEquals (data, 8, "M4B ") || tagEquals (data, 8, "M4P "))
        return "M4A";
    for (size_t pos = 16; pos + 4 <= ftypSize; pos += 4)
        if (tagEquals (data, pos, "M4A "))
            return "M4A";

    return "MP4";
}

bool isValidMpegAudioSync (Bytes data, size_t offset) noexcept
{
    if (! hasBytes (data, offset, 4))
        return false;
    const uint8_t b0 = data[offset];
    const uint8_t b1 = data[offset + 1];
    const uint8_t b2 = data[offset + 2];
    if (b0 != 0xff || (b1 & 0xe0) != 0xe0)
        return false;
    const uint8_t version = (b1 >> 3) & 0x03;
    const uint8_t layer = (b1 >> 1) & 0x03;
    const uint8_t bitrateIndex = (b2 >> 4) & 0x0f;
    const uint8_t sampleRateIndex = (b2 >> 2) & 0x03;
    return version != 1 && layer == 1 && bitrateIndex != 0x0f && sampleRateIndex != 0x03;
}

bool isValidAdtsSync (Bytes data, size_t offset) noexcept
{
    if (! hasBytes (data, offset, 4))
        return false;
    const uint8_t b0 = data[offset];
    const uint8_t b1 = data[offset + 1];
    const uint8_t b2 = data[offset + 2];
    // ADTS sync: 12 bits 0xFFF, layer == 00, valid frequency index (< 13).
    return b0 == 0xff && (b1 & 0xf6) == 0xf0 && ((b2 >> 2) & 0x0f) < 13;
}
} // namespace

juce::String normaliseAudioFormatName (const juce::String& rawFormatName)
{
    const auto trimmed = rawFormatName.trim();
    if (trimmed.isEmpty())
        return {};
    if (isAuthoritativeObjectAudioFormat (trimmed))
        return trimmed;
    if (isGenericAudioDecoderFormat (trimmed))
        return {};

    struct Mapping { const char* source; const char* normalised; };
    static constexpr Mapping mappings[] {
        { "WAV file", "WAV" },
        { "RIFF WAV", "WAV" },
        { "WAVE", "WAV" },
        { "WAV", "WAV" },
        { "AIFF file", "AIFF" },
        { "AIFF", "AIFF" },
        { "FLAC file", "FLAC" },
        { "FLAC", "FLAC" },
        { "MP3 file", "MP3" },
        { "MPEG Layer 3", "MP3" },
        { "MP3", "MP3" },
        { "Ogg-Vorbis file", "OGG" },
        { "Ogg Vorbis", "OGG" },
        { "OGG", "OGG" },
        { "Opus file", "OPUS" },
        { "OPUS", "OPUS" },
        { "AAC", "AAC" },
        { "ALAC", "ALAC" },
        { "M4A", "M4A" },
        { "MP4", "MP4" },
        { "CAF", "CAF" },
        { "Core Audio Format", "CAF" },
        { "WMA", "WMA" },
    };
    for (const auto& entry : mappings)
        if (trimmed.equalsIgnoreCase (entry.source))
            return entry.normalised;

    return trimmed;
}

bool isGenericAudioDecoderFormat (const juce::String& formatName)
{
    const auto trimmed = formatName.trim();
    return trimmed.isEmpty()
        || trimmed.equalsIgnoreCase ("CoreAudio supported file")
        || trimmed.equalsIgnoreCase ("Windows Media")
        || trimmed.equalsIgnoreCase ("Windows Media Audio file")
        || trimmed.equalsIgnoreCase ("QuickTime")
        || trimmed.equalsIgnoreCase ("MediaFoundation")
        || trimmed.equalsIgnoreCase (unresolvedAudioFormatName);
}

juce::Result skipLeadingID3Tags (std::unique_ptr<juce::InputStream>& stream)
{
    const auto length = stream->getTotalLength();
    juce::int64 offset = 0;
    for (;;)
    {
        std::array<uint8_t, id3HeaderSize> header {};
        constexpr auto request = static_cast<int> (id3HeaderSize);
        if (! stream->setPosition (offset) || stream->read (header.data(), request) != request)
            return juce::Result::fail ("Could not read the remote audio header.");
        const auto tag = leadingTagSize (header);
        if (! tag || static_cast<juce::int64> (*tag) >= length - offset)
            return juce::Result::fail ("Invalid or truncated ID3 metadata.");
        if (*tag == 0) break;
        offset += static_cast<juce::int64> (*tag);
    }
    if (offset > 0)
        stream = std::make_unique<juce::SubregionStream> (stream.release(), offset, length - offset, true);
    else
        stream->setPosition (0);
    return juce::Result::ok();
}

juce::String identifyAudioFormatFromBytes (const void* rawData, size_t size)
{
    if (rawData == nullptr || size == 0)
        return {};

    Bytes data (static_cast<const uint8_t*> (rawData), size);
    for (;;)
    {
        const auto tag = leadingTagSize (data);
        if (! tag || *tag >= data.size()) return {};
        if (*tag == 0) break;
        data = data.subspan (*tag);
    }

    if (hasBytes (data, 0, 12) && tagEquals (data, 0, "RIFF") && tagEquals (data, 8, "WAVE"))
        return "WAV";
    if (hasBytes (data, 0, 12) && tagEquals (data, 0, "FORM")
        && (tagEquals (data, 8, "AIFF") || tagEquals (data, 8, "AIFC")))
        return "AIFF";
    if (tagEquals (data, 0, "DSD ") && tagEquals (data, 28, "fmt "))
        return "DSF";
    if (tagEquals (data, 0, "FRM8") && tagEquals (data, 12, "DSD "))
        return "DFF";
    if (tagEquals (data, 0, "fLaC"))
        return "FLAC";
    if (tagEquals (data, 0, "caff"))
        return "CAF";
    if (tagEquals (data, 0, "OggS"))
        return identifyOggCodec (data);

    static constexpr std::array<uint8_t, 16> asfGuid {
        0x30, 0x26, 0xb2, 0x75, 0x8e, 0x66, 0xcf, 0x11,
        0xa6, 0xd9, 0x00, 0xaa, 0x00, 0x62, 0xce, 0x6c
    };
    if (hasBytes (data, 0, asfGuid.size()) && std::memcmp (data.data(), asfGuid.data(), asfGuid.size()) == 0)
        return "WMA";

    if (auto mp4 = identifyMp4Format (data); mp4.isNotEmpty())
        return mp4;

    if (isValidAdtsSync (data, 0))
        return "AAC";
    if (isValidMpegAudioSync (data, 0))
        return "MP3";

    return {};
}

juce::String identifyAudioFormatFromMimeType (const juce::String& mimeType)
{
    const auto normalised = mimeType.upToFirstOccurrenceOf (";", false, false).trim().toLowerCase();
    if (normalised.isEmpty())
        return {};

    struct Mapping { const char* mime; const char* format; };
    static constexpr Mapping mappings[] {
        { "audio/mpeg", "MP3" },
        { "audio/mp3", "MP3" },
        { "audio/mp4", "M4A" },
        { "audio/x-m4a", "M4A" },
        { "audio/m4a", "M4A" },
        { "audio/aac", "AAC" },
        { "audio/aacp", "AAC" },
        { "audio/x-aac", "AAC" },
        { "audio/alac", "ALAC" },
        { "audio/x-alac", "ALAC" },
        { "audio/dsf", "DSF" },
        { "audio/x-dsf", "DSF" },
        { "audio/dff", "DFF" },
        { "audio/x-dff", "DFF" },
        { "audio/flac", "FLAC" },
        { "audio/x-flac", "FLAC" },
        { "audio/wav", "WAV" },
        { "audio/x-wav", "WAV" },
        { "audio/wave", "WAV" },
        { "audio/vnd.wave", "WAV" },
        { "audio/aiff", "AIFF" },
        { "audio/x-aiff", "AIFF" },
        { "audio/ogg", "OGG" },
        { "application/ogg", "OGG" },
        { "audio/vorbis", "OGG" },
        { "audio/opus", "OPUS" },
        { "audio/x-caf", "CAF" },
        { "audio/ac3", "AC-3" },
        { "audio/eac3", "E-AC-3" },
        { "audio/x-ms-wma", "WMA" },
    };
    for (const auto& entry : mappings)
        if (normalised == entry.mime)
            return entry.format;
    return {};
}

juce::String identifyAudioFormatFromLocation (const juce::String& pathOrUrl)
{
    const auto clean = pathOrUrl.upToFirstOccurrenceOf ("#", false, false)
                                .upToFirstOccurrenceOf ("?", false, false)
                                .trim();
    if (clean.isEmpty())
        return {};
    auto pathPortion = clean;
    if (const auto scheme = clean.indexOf ("://"); scheme >= 0)
    {
        const auto afterScheme = clean.substring (scheme + 3);
        const auto firstSlash = afterScheme.indexOfChar ('/');
        if (firstSlash < 0)
            return {};
        pathPortion = afterScheme.substring (firstSlash + 1);
    }
    const auto leaf = pathPortion.fromLastOccurrenceOf ("/", false, false)
                                 .fromLastOccurrenceOf ("\\", false, false);
    if (! leaf.containsChar ('.'))
        return {};
    return mapExtensionToFormat (leaf.fromLastOccurrenceOf (".", false, false));
}

juce::String identifyAudioFormatFromStream (juce::InputStream* stream,
                                            const juce::String& mimeType,
                                            const juce::String& locationHint,
                                            const juce::String& readerFormatName)
{
    if (const auto normalised = normaliseAudioFormatName (readerFormatName); normalised.isNotEmpty())
        return normalised;

    if (stream != nullptr)
    {
        const auto previousPosition = stream->getPosition();
        const juce::ScopeGuard restorePosition { [&] { static_cast<void> (stream->setPosition (previousPosition)); } };
        if (stream->setPosition (0))
        {
            std::vector<uint8_t> buffer (maxSniffBytes, 0);
            const auto bytesRead = stream->read (buffer.data(), static_cast<int> (buffer.size()));
            if (bytesRead > 0)
                if (const auto sniffed = identifyAudioFormatFromBytes (buffer.data(), static_cast<size_t> (bytesRead));
                    sniffed.isNotEmpty())
                    return sniffed;
        }
    }

    if (const auto fromMime = identifyAudioFormatFromMimeType (mimeType); fromMime.isNotEmpty())
        return fromMime;

    return identifyAudioFormatFromLocation (locationHint);
}

juce::String identifyAudioFormatFromFile (const juce::File& file, const juce::String& readerFormatName)
{
    if (const auto normalised = normaliseAudioFormatName (readerFormatName); normalised.isNotEmpty())
        return normalised;

    if (file.existsAsFile())
    {
        juce::FileInputStream input (file);
        if (input.openedOk())
            return identifyAudioFormatFromStream (&input, {}, file.getFullPathName(), {});
    }

    return identifyAudioFormatFromLocation (file.getFullPathName());
}

juce::String resolvePlaybackFormatName (const juce::String& readerFormatName,
                                        const juce::String& sniffedFormatName)
{
    const auto trimmedReader = readerFormatName.trim();
    if (isAuthoritativeObjectAudioFormat (trimmedReader))
        return trimmedReader;

    if (const auto normalised = normaliseAudioFormatName (trimmedReader); normalised.isNotEmpty())
        return normalised;

    if (const auto cleanedSniffed = normaliseAudioFormatName (sniffedFormatName); cleanedSniffed.isNotEmpty())
        return cleanedSniffed;

    return unresolvedAudioFormatName;
}
