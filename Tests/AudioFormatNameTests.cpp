#include <juce_core/juce_core.h>

#include "audio/AudioFormatName.h"

#include <array>
#include <cstring>
#include <vector>

namespace
{
void appendBigEndian32 (std::vector<uint8_t>& out, uint32_t value)
{
    out.push_back (static_cast<uint8_t> ((value >> 24) & 0xff));
    out.push_back (static_cast<uint8_t> ((value >> 16) & 0xff));
    out.push_back (static_cast<uint8_t> ((value >> 8) & 0xff));
    out.push_back (static_cast<uint8_t> (value & 0xff));
}

void appendFourCC (std::vector<uint8_t>& out, const char* tag)
{
    out.insert (out.end(), tag, tag + 4);
}

std::vector<uint8_t> makeBox (const char* type, const std::vector<uint8_t>& payload)
{
    std::vector<uint8_t> box;
    appendBigEndian32 (box, static_cast<uint32_t> (8 + payload.size()));
    appendFourCC (box, type);
    box.insert (box.end(), payload.begin(), payload.end());
    return box;
}

std::vector<uint8_t> makeMp4WithCodec (const char* brand, const char* codecFourCC)
{
    std::vector<uint8_t> ftypPayload;
    appendFourCC (ftypPayload, brand);
    appendBigEndian32 (ftypPayload, 0);
    appendFourCC (ftypPayload, "isom");
    auto ftyp = makeBox ("ftyp", ftypPayload);

    if (codecFourCC == nullptr)
        return ftyp;

    std::vector<uint8_t> sampleEntryPayload (28, 0);
    auto sampleEntry = makeBox (codecFourCC, sampleEntryPayload);

    std::vector<uint8_t> stsdPayload;
    appendBigEndian32 (stsdPayload, 0); // version + flags
    appendBigEndian32 (stsdPayload, 1); // entry count
    stsdPayload.insert (stsdPayload.end(), sampleEntry.begin(), sampleEntry.end());

    auto stsd = makeBox ("stsd", stsdPayload);
    auto stbl = makeBox ("stbl", stsd);
    auto minf = makeBox ("minf", stbl);
    auto mdia = makeBox ("mdia", minf);
    auto trak = makeBox ("trak", mdia);
    auto moov = makeBox ("moov", trak);

    ftyp.insert (ftyp.end(), moov.begin(), moov.end());
    return ftyp;
}

std::vector<uint8_t> makeOggPage (const char* magic, size_t magicSize)
{
    std::vector<uint8_t> page (27, 0);
    std::memcpy (page.data(), "OggS", 4);
    page[5] = 0x02; // BOS
    page[26] = 1;   // 1 segment
    page.push_back (static_cast<uint8_t> (magicSize));
    page.insert (page.end(), reinterpret_cast<const uint8_t*> (magic),
                 reinterpret_cast<const uint8_t*> (magic) + magicSize);
    return page;
}

class TrackingMemoryInputStream final : public juce::MemoryInputStream
{
public:
    TrackingMemoryInputStream (const void* data, size_t size)
        : juce::MemoryInputStream (data, size, false)
    {
    }

    int read (void* dest, int maxBytes) override
    {
        const auto readCount = juce::MemoryInputStream::read (dest, maxBytes);
        maxOffsetRead = juce::jmax (maxOffsetRead, getPosition());
        return readCount;
    }

    juce::int64 maxOffsetRead = 0;
};

class AudioFormatNameTests final : public juce::UnitTest
{
public:
    AudioFormatNameTests() : UnitTest ("AudioFormatName", "audio") {}

    void runTest() override
    {
        beginTest ("normalises JUCE codec names and suppresses generic platform decoder labels");
        {
            expectEquals (normaliseAudioFormatName ("WAV file"), juce::String ("WAV"));
            expectEquals (normaliseAudioFormatName ("AIFF file"), juce::String ("AIFF"));
            expectEquals (normaliseAudioFormatName ("FLAC file"), juce::String ("FLAC"));
            expectEquals (normaliseAudioFormatName ("MP3 file"), juce::String ("MP3"));
            expectEquals (normaliseAudioFormatName ("Ogg-Vorbis file"), juce::String ("OGG"));
            expectEquals (normaliseAudioFormatName ("Opus file"), juce::String ("OPUS"));
            expectEquals (normaliseAudioFormatName ("CoreAudio supported file"), juce::String {});
            expectEquals (normaliseAudioFormatName ("Windows Media"), juce::String {});
            expectEquals (normaliseAudioFormatName ("Windows Media Audio file"), juce::String {});
            expectEquals (normaliseAudioFormatName ("E-AC-3 JOC"), juce::String ("E-AC-3 JOC"));
            expectEquals (normaliseAudioFormatName ("E-AC-3"), juce::String ("E-AC-3"));
            expectEquals (normaliseAudioFormatName ("AC-3"), juce::String ("AC-3"));
            expectEquals (normaliseAudioFormatName ("Thread probe"), juce::String ("Thread probe"));

            expect (isGenericAudioDecoderFormat ({}));
            expect (isGenericAudioDecoderFormat ("CoreAudio supported file"));
            expect (isGenericAudioDecoderFormat ("Windows Media"));
            expect (isGenericAudioDecoderFormat ("Windows Media Audio file"));
            expect (isGenericAudioDecoderFormat ("Audio"));
            expect (! isGenericAudioDecoderFormat ("MP3"));
            expect (! isGenericAudioDecoderFormat ("AAC"));
            expect (! isGenericAudioDecoderFormat ("ALAC"));
            expect (! isGenericAudioDecoderFormat ("E-AC-3 JOC"));
            expect (! isGenericAudioDecoderFormat ("Thread probe"));
        }

        beginTest ("identifies containers and codecs from magic bytes and MP4 boxes");
        {
            const std::vector<uint8_t> wav { 'R', 'I', 'F', 'F', 36, 0, 0, 0, 'W', 'A', 'V', 'E' };
            expectEquals (identifyAudioFormatFromBytes (wav.data(), wav.size()), juce::String ("WAV"));

            const std::vector<uint8_t> aiff { 'F', 'O', 'R', 'M', 0, 0, 0, 16, 'A', 'I', 'F', 'F' };
            expectEquals (identifyAudioFormatFromBytes (aiff.data(), aiff.size()), juce::String ("AIFF"));

            const std::vector<uint8_t> flac { 'f', 'L', 'a', 'C', 0, 0, 0, 34 };
            expectEquals (identifyAudioFormatFromBytes (flac.data(), flac.size()), juce::String ("FLAC"));

            const auto vorbis = makeOggPage ("\1vorbis", 7);
            expectEquals (identifyAudioFormatFromBytes (vorbis.data(), vorbis.size()), juce::String ("OGG"));

            const auto opus = makeOggPage ("OpusHead", 8);
            expectEquals (identifyAudioFormatFromBytes (opus.data(), opus.size()), juce::String ("OPUS"));

            const std::vector<uint8_t> syncMp3 { 0xFF, 0xFB, 0x90, 0x00 };
            expectEquals (identifyAudioFormatFromBytes (syncMp3.data(), syncMp3.size()), juce::String ("MP3"));

            const std::vector<uint8_t> adtsAac { 0xFF, 0xF1, 0x50, 0x80 };
            expectEquals (identifyAudioFormatFromBytes (adtsAac.data(), adtsAac.size()), juce::String ("AAC"));

            const std::vector<uint8_t> caf { 'c', 'a', 'f', 'f', 0, 1, 0, 0 };
            expectEquals (identifyAudioFormatFromBytes (caf.data(), caf.size()), juce::String ("CAF"));

            const auto m4aAac = makeMp4WithCodec ("M4A ", "mp4a");
            expectEquals (identifyAudioFormatFromBytes (m4aAac.data(), m4aAac.size()), juce::String ("AAC"));

            const auto m4aAlac = makeMp4WithCodec ("M4A ", "alac");
            expectEquals (identifyAudioFormatFromBytes (m4aAlac.data(), m4aAlac.size()), juce::String ("ALAC"));

            const auto mp4Eac3 = makeMp4WithCodec ("mp42", "ec-3");
            expectEquals (identifyAudioFormatFromBytes (mp4Eac3.data(), mp4Eac3.size()), juce::String ("E-AC-3"));

            const auto mp4Ac3 = makeMp4WithCodec ("mp42", "ac-3");
            expectEquals (identifyAudioFormatFromBytes (mp4Ac3.data(), mp4Ac3.size()), juce::String ("AC-3"));

            const auto m4aNoMoov = makeMp4WithCodec ("M4A ", nullptr);
            expectEquals (identifyAudioFormatFromBytes (m4aNoMoov.data(), m4aNoMoov.size()), juce::String ("M4A"));

            const auto mp4NoMoov = makeMp4WithCodec ("isom", nullptr);
            expectEquals (identifyAudioFormatFromBytes (mp4NoMoov.data(), mp4NoMoov.size()), juce::String ("MP4"));

            const std::vector<uint8_t> unknown { 1, 2, 3, 4, 5, 6, 7, 8 };
            expectEquals (identifyAudioFormatFromBytes (unknown.data(), unknown.size()), juce::String {});
        }

        beginTest ("identifies codec signatures after ID3 metadata");
        {
            std::vector<uint8_t> tagged { 'I', 'D', '3', 3, 0, 0, 0, 0, 0, 4, 0xff, 0xfb, 0x90, 0 };
            expect (identifyAudioFormatFromBytes (tagged.data(), tagged.size()).isEmpty());

            tagged.insert (tagged.end(), { 0xff, 0xfb, 0x90, 0 });
            expectEquals (identifyAudioFormatFromBytes (tagged.data(), tagged.size()), juce::String ("MP3"));

            tagged[6] = 0x80;
            expect (identifyAudioFormatFromBytes (tagged.data(), tagged.size()).isEmpty());

            const std::vector<uint8_t> id3AdtsWithFooter {
                'I', 'D', '3', 4, 0, 0x10, 0, 0, 0, 0,
                '3', 'D', 'I', 4, 0, 0x10, 0, 0, 0, 0,
                0xff, 0xf1, 0x50, 0x80
            };
            expectEquals (identifyAudioFormatFromBytes (id3AdtsWithFooter.data(), id3AdtsWithFooter.size()),
                          juce::String ("AAC"));
        }

        beginTest ("A decoder can seek relative to non-MP3 audio after an ID3v2.4 footer");
        {
            const uint8_t bytes[] {
                'I', 'D', '3', 4, 0, 0x10, 0, 0, 0, 0,
                '3', 'D', 'I', 4, 0, 0x10, 0, 0, 0, 0,
                0xff, 0xf1, 0x50, 0x80, 0x01, 0x5f, 0xfc, 0, 0, 1
            };
            std::unique_ptr<juce::InputStream> audio = std::make_unique<juce::MemoryInputStream> (bytes, sizeof (bytes), false);
            expect (skipLeadingID3Tags (audio).wasOk());
            expectEquals (audio->getTotalLength(), juce::int64 (10));
            expect (audio->setPosition (9));
            expectEquals (static_cast<int> (audio->readByte()), 1);
            expect (audio->setPosition (0));
            expectEquals (identifyAudioFormatFromStream (audio.get(), "audio/mpeg", "item.mp3", {}), juce::String ("AAC"));
        }

        beginTest ("A truncated or malformed tag cannot reach a decoder as a partial header");
        {
            for (const uint8_t size : std::array<uint8_t, 3> { 0, 127, 128 })
            {
                const uint8_t header[] { 'I', 'D', '3', 3, 0, 0, 0, 0, 0, size };
                std::unique_ptr<juce::InputStream> stream = std::make_unique<juce::MemoryInputStream> (header, sizeof (header), false);
                expect (skipLeadingID3Tags (stream).failed());
            }
        }

        beginTest ("maps MIME types and locations and reads streams within a bounded prefix");
        {
            expectEquals (identifyAudioFormatFromMimeType ("audio/mpeg; charset=binary"), juce::String ("MP3"));
            expectEquals (identifyAudioFormatFromMimeType ("audio/mp4"), juce::String ("M4A"));
            expectEquals (identifyAudioFormatFromMimeType ("audio/x-m4a"), juce::String ("M4A"));
            expectEquals (identifyAudioFormatFromMimeType ("audio/aac"), juce::String ("AAC"));
            expectEquals (identifyAudioFormatFromMimeType ("audio/alac"), juce::String ("ALAC"));
            expectEquals (identifyAudioFormatFromMimeType ("audio/flac"), juce::String ("FLAC"));
            expectEquals (identifyAudioFormatFromMimeType ("audio/wav"), juce::String ("WAV"));
            expectEquals (identifyAudioFormatFromMimeType ("audio/ogg"), juce::String ("OGG"));
            expectEquals (identifyAudioFormatFromMimeType ("audio/opus"), juce::String ("OPUS"));
            expectEquals (identifyAudioFormatFromMimeType ("application/octet-stream"), juce::String {});

            expectEquals (identifyAudioFormatFromLocation ("https://cdn.example/tracks/song.m4a?token=abc#frag"), juce::String ("M4A"));
            expectEquals (identifyAudioFormatFromLocation ("https://cdn.example/stream?id=42"), juce::String {});
            expectEquals (identifyAudioFormatFromLocation ("https://audio.mp3"), juce::String {});

            const auto m4aHeader = makeMp4WithCodec ("M4A ", nullptr);
            std::vector<uint8_t> oversized (128 * 1024, 0);
            std::memcpy (oversized.data(), m4aHeader.data(), m4aHeader.size());
            // Place a large 'mdat' box after ftyp so any scanner trying to reach EOF would cross 64 KB.
            std::vector<uint8_t> mdatHeader;
            appendBigEndian32 (mdatHeader, static_cast<uint32_t> (oversized.size() - m4aHeader.size()));
            appendFourCC (mdatHeader, "mdat");
            std::memcpy (oversized.data() + m4aHeader.size(), mdatHeader.data(), mdatHeader.size());

            TrackingMemoryInputStream stream (oversized.data(), oversized.size());
            stream.setPosition (17);
            const auto detected = identifyAudioFormatFromStream (&stream, "application/octet-stream",
                                                                 "https://cdn.example/stream?id=1", {});
            expectEquals (detected, juce::String ("M4A"));
            expectEquals (stream.getPosition(), juce::int64 (17));
            expect (stream.maxOffsetRead <= 65536);

            const std::vector<uint8_t> opaque { 0, 1, 2, 3, 4, 5, 6, 7 };
            juce::MemoryInputStream opaqueStream (opaque.data(), opaque.size(), false);
            expectEquals (identifyAudioFormatFromStream (&opaqueStream, "audio/mpeg", "https://cdn.example/stream", {}),
                          juce::String ("MP3"));
            expectEquals (identifyAudioFormatFromStream (nullptr, {}, "https://cdn.example/file.flac?x=1", {}),
                          juce::String ("FLAC"));

            const std::array<uint8_t, 10> id3Header { 'I', 'D', '3', 3, 0, 0, 0, 0x08, 0, 0 };
            std::vector<uint8_t> largeId3 (id3Header.begin(), id3Header.end());
            largeId3.resize (id3Header.size() + 128 * 1024, 0);
            largeId3.insert (largeId3.end(), { 0xff, 0xf1, 0x50, 0x80 });
            expectEquals (identifyAudioFormatFromBytes (largeId3.data(), largeId3.size()), juce::String ("AAC"));

            TrackingMemoryInputStream largeId3Stream (largeId3.data(), largeId3.size());
            largeId3Stream.setPosition (17);
            expect (identifyAudioFormatFromStream (&largeId3Stream, "application/octet-stream",
                                                    "https://cdn.example/stream", {}).isEmpty());
            expectEquals (identifyAudioFormatFromStream (&largeId3Stream, "audio/aac", "https://cdn.example/stream", {}),
                          juce::String ("AAC"));
            expectEquals (identifyAudioFormatFromStream (&largeId3Stream, "application/octet-stream",
                                                         "https://cdn.example/file.aac?x=1", {}),
                          juce::String ("AAC"));
            expectEquals (largeId3Stream.getPosition(), juce::int64 (17));
            expect (largeId3Stream.maxOffsetRead <= 65536);
        }

        beginTest ("preserves authoritative decoder formats and falls back cleanly for generic decoders");
        {
            expectEquals (resolvePlaybackFormatName ("E-AC-3 JOC", "M4A"), juce::String ("E-AC-3 JOC"));
            expectEquals (resolvePlaybackFormatName ("E-AC-3", "M4A"), juce::String ("E-AC-3"));
            expectEquals (resolvePlaybackFormatName ("AC-3", "MP4"), juce::String ("AC-3"));
            expectEquals (resolvePlaybackFormatName ("CoreAudio supported file", "AAC"), juce::String ("AAC"));
            expectEquals (resolvePlaybackFormatName ("Windows Media", "MP3"), juce::String ("MP3"));
            expectEquals (resolvePlaybackFormatName ("CoreAudio supported file", {}), juce::String ("Audio"));
            expectEquals (resolvePlaybackFormatName ("WAV file", "MP3"), juce::String ("WAV"));
            expectEquals (resolvePlaybackFormatName ("Thread probe", {}), juce::String ("Thread probe"));
        }
    }
};

static AudioFormatNameTests audioFormatNameTests;
} // namespace
