#include "audio/ChannelRouter.h"
#include "audio/ObjectAudioReader.h"
#include "audio/OutputLayout.h"
#include "audio/PlaybackFormats.h"
#include "library/LibraryImportService.h"

#include <array>
#include <cmath>
#include <cstring>
#include <vector>

namespace
{
using Stream = juce::MemoryOutputStream;
using Planes = std::vector<std::vector<uint8_t>>;
constexpr int dsd64 = 2822400;

juce::MemoryBlock tags()
{
    Stream frames;
    const auto frame = [&] (const char* name, const char* text, int bytes)
    {
        frames.write (name, 4);
        frames.writeIntBigEndian (bytes);
        frames.writeShort (0);
        frames.write (text, static_cast<size_t> (bytes));
    };
    frame ("TIT2", "\0Night", 6);
    frame ("TPE1", "\0Nova", 5);
    frame ("APIC", "\0image/png\0\3\0\x89PNG", 17);
    Stream out;
    out.write ("ID3\3\0\0", 6);
    out.writeIntBigEndian (static_cast<int> (frames.getDataSize()));
    out.write (frames.getData(), frames.getDataSize());
    return out.getMemoryBlock();
}

juce::MemoryBlock dsf (const Planes& planes, int rate = dsd64, bool lsb = true, int trimBits = 0)
{
    constexpr size_t block = 4096;
    const auto bytes = planes.front().size();
    const auto size = static_cast<juce::int64> (((bytes + block - 1) / block) * block * planes.size());
    const auto id3 = tags();
    Stream out;
    out.write ("DSD ", 4);
    out.writeInt64 (28);
    out.writeInt64 (92 + size + static_cast<juce::int64> (id3.getSize()));
    out.writeInt64 (92 + size);
    out.write ("fmt ", 4);
    out.writeInt64 (52);
    out.writeInt (1);
    out.writeInt (0);
    out.writeInt (planes.size() == 6 ? 7 : 2);
    out.writeInt (static_cast<int> (planes.size()));
    out.writeInt (rate);
    out.writeInt (lsb ? 1 : 8);
    out.writeInt64 (static_cast<juce::int64> (bytes * 8) - trimBits);
    out.writeInt (block);
    out.writeInt (0);
    out.write ("data", 4);
    out.writeInt64 (size + 12);
    for (size_t pos = 0; pos < bytes; pos += block)
        for (const auto& plane : planes)
        {
            const auto count = std::min (block, bytes - pos);
            for (size_t i = 0; i < count; ++i)
            {
                const auto value = plane[pos + i];
                int reversed = 0;
                for (int bit = 0; bit < 8; ++bit) reversed = reversed * 2 + ((value >> bit) & 1);
                out.writeByte (static_cast<char> (lsb ? reversed : value));
            }
            out.writeRepeatedByte (0, block - count);
        }
    out.write (id3.getData(), id3.getSize());
    return out.getMemoryBlock();
}

juce::MemoryBlock dff (const Planes& planes, bool dst = false)
{
    const auto chunk = [] (Stream& out, const char* name, const auto& write)
    {
        Stream data;
        write (data);
        out.write (name, 4);
        out.writeInt64BigEndian (data.getPosition());
        out.write (data.getData(), data.getDataSize());
        if (data.getDataSize() % 2) out.writeByte (0);
    };
    Stream result;
    chunk (result, "FRM8", [&] (Stream& form)
    {
        form.write ("DSD ", 4);
        chunk (form, "FVER", [] (Stream& s) { s.writeIntBigEndian (0x01050000); });
        chunk (form, "PROP", [&] (Stream& props)
        {
            props.write ("SND ", 4);
            chunk (props, "FS  ", [] (Stream& s) { s.writeIntBigEndian (dsd64); });
            chunk (props, "CHNL", [&] (Stream& s)
            {
                s.writeShortBigEndian (static_cast<short> (planes.size()));
                if (planes.size() == 6) s.write ("MLFTMRGTC   LFE LS  RS  ", 24);
                else s.write ("SLFTSRGT", 8);
            });
            chunk (props, "CMPR", [&] (Stream& s) { s.write (dst ? "DST \0" : "DSD \0", 5); });
        });
        chunk (form, "DSD ", [&] (Stream& audio)
        {
            for (size_t i = 0; i < planes.front().size(); ++i)
                for (const auto& plane : planes) audio.writeByte (static_cast<char> (plane[i]));
        });
        chunk (form, "DIIN", [&] (Stream& info)
        {
            chunk (info, "DIAR", [] (Stream& s) { s.writeIntBigEndian (4); s.write ("Nova", 4); });
            chunk (info, "DITI", [] (Stream& s) { s.writeIntBigEndian (5); s.write ("Night", 5); });
        });
    });
    return result.getMemoryBlock();
}

std::unique_ptr<juce::AudioFormatReader> openDsd (const juce::MemoryBlock& data)
{
    juce::AudioFormatManager formats;
    Dsd::registerFormat (formats);
    return std::unique_ptr<juce::AudioFormatReader> (formats.createReaderFor (
        std::make_unique<juce::MemoryInputStream> (data, true)));
}

class DsdAudioFormatTests final : public juce::UnitTest
{
public:
    DsdAudioFormatTests() : UnitTest ("DsdAudioFormat", "dsd") {}

    void runTest() override
    {
        beginTest ("PCM recovers a sigma-delta tone, rejects out-of-band energy and seeks across DSF blocks");
        constexpr int frames = 4410;
        Planes signals (2, std::vector<uint8_t> (frames * 4));
        double error = 0;
        for (size_t i = 0; i < frames * 32; ++i)
        {
            error += 0.4 * std::sin (juce::MathConstants<double>::twoPi * 1000 * static_cast<double> (i) / dsd64);
            const bool bit = error >= 0;
            error += bit ? -1 : 1;
            if (bit) signals[0][i / 8] |= static_cast<uint8_t> (128u >> (i % 8));
            // 58.8 kHz folds to 29.4 kHz if decimated without filtering.
            if (i % 48 < 24) signals[1][i / 8] |= static_cast<uint8_t> (128u >> (i % 8));
        }
        auto reader = openDsd (dsf (signals));
        expect (reader != nullptr);
        if (! reader) return;
        expectEquals (reader->lengthInSamples, juce::int64 { frames });
        expectEquals (juce::roundToInt (reader->sampleRate), 88200);
        juce::AudioBuffer<float> audio (2, frames);
        expect (reader->read (&audio, 0, frames, 0, true, true));
        double sum = 0;
        for (int i = 20; i < frames - 20; ++i)
        {
            const auto expected = 0.4 * std::sin (juce::MathConstants<double>::twoPi * 1000 * i / 88200.);
            const auto diff = audio.getSample (0, i) - expected;
            sum += diff * diff;
        }
        expect (std::sqrt (sum / (frames - 40)) < 0.005);
        expect (audio.getMagnitude (1, 20, frames - 40) < 0.00001f);
        juce::AudioBuffer<float> pastEnd (2, 32);
        std::fill_n (pastEnd.getWritePointer (0), 32, 1.f);
        expect (reader->read (&pastEnd, 0, 32, reader->lengthInSamples + 0xffffffffLL, true, true));
        expect (pastEnd.getMagnitude (0, 32) < 1.0e-9f);
        for (const auto& data : { dsf (signals), dsf (signals, dsd64, false), dff (signals) })
        {
            auto input = openDsd (data);
            expect (input != nullptr);
            if (! input) return;
            juce::AudioBuffer<float> window (2, 137);
            for (int start : { 4070, 993, 0, 2011, frames - 65 })
            {
                expect (input->read (&window, 0, 137, start, true, true));
                const int n = std::min (frames - start, 137);
                for (int ch = 0; ch < 2; ++ch)
                {
                    expect (std::memcmp (window.getReadPointer (ch), audio.getReadPointer (ch, start),
                                         static_cast<size_t> (n) * sizeof (float)) == 0);
                    if (n < 137) expect (window.getMagnitude (ch, n, 137 - n) < 1.0e-9f);
                }
            }
        }

        beginTest ("MPEG sync words within a stream cannot override the DSD container");
        Planes ambiguous (2, std::vector<uint8_t> (4096));
        for (size_t offset = 0; offset + 417 < ambiguous.front().size(); offset += 417)
        {
            ambiguous[0][offset] = 0xff;
            ambiguous[0][offset + 1] = 0xfb;
            ambiguous[0][offset + 2] = 0x90;
        }
        juce::AudioFormatManager formats;
        registerPlaybackFormats (formats);
        const auto valid = dsf (ambiguous, dsd64, false);
        std::unique_ptr<juce::AudioFormatReader> direct (formats.createReaderFor (
            std::make_unique<juce::MemoryInputStream> (valid, false)));
        expect (direct && Dsd::sourceRate (*direct) == dsd64);
        auto opened = ObjectAudio::open (formats, std::make_unique<juce::MemoryInputStream> (valid, false),
                                         juce::AudioChannelSet::stereo());
        expect (opened.reader && Dsd::sourceRate (*opened.reader) == dsd64, opened.error);
        const auto invalid = dsf (ambiguous, 44100, false);
        auto failed = ObjectAudio::open (formats, std::make_unique<juce::MemoryInputStream> (invalid, false),
                                         juce::AudioChannelSet::stereo());
        expect (! failed.reader && failed.error.isNotEmpty());
        juce::MemoryBlock wave;
        std::unique_ptr<juce::OutputStream> outStream = std::make_unique<Stream> (wave, false);
        auto writer = juce::WavAudioFormat().createWriterFor (outStream, juce::AudioFormatWriterOptions()
            .withSampleRate (88200).withNumChannels (2).withBitsPerSample (24));
        expect (writer && writer->writeFromAudioSampleBuffer (audio, 0, frames));
        writer.reset();
        auto ordinary = ObjectAudio::open (formats, std::make_unique<juce::MemoryInputStream> (wave, false),
                                           juce::AudioChannelSet::stereo());
        juce::AudioBuffer<float> wavPcm (2, 64);
        expect (ordinary.reader && ordinary.reader->read (&wavPcm, 0, 64, 100, true, true), ordinary.error);
        if (ordinary.reader)
        {
            expectEquals (Dsd::dopFrameCount (*ordinary.reader), juce::int64 {});
            expectWithinAbsoluteError (wavPcm.getSample (0, 0), audio.getSample (0, 100), 0.000001f);
        }

        beginTest ("Import retains one-bit source rate, title, artist and DSF artwork");
        for (bool isDsf : { false, true })
        {
            const juce::TemporaryFile tmp (juce::String (isDsf ? ".DSF" : ".dff"));
            const auto& file = tmp.getFile();
            const auto data = isDsf ? dsf (signals) : dff (signals);
            expect (file.replaceWithData (data.getData(), data.getSize()));
            expect (LibraryImportService::isSupportedAudioFile (file));
            const auto metadata = TrackMetadataReader().read (file);
            expect (metadata.ok, metadata.error);
            expectEquals (metadata.track.title, juce::String ("Night"));
            expectEquals (metadata.track.artist, juce::String ("Nova"));
            expectEquals (metadata.track.bitDepth, 1);
            expectEquals (juce::roundToInt (metadata.track.sampleRate), dsd64);
            expectWithinAbsoluteError (metadata.track.durationSeconds, 0.05, 1.0e-9);
            if (isDsf) expect (metadata.artworkData == juce::MemoryBlock ("\x89PNG", 4));
        }

        beginTest ("5.1 DSD routes decoded channels to 2, 6, 8 and 10 speaker buffers");
        Planes surround;
        for (int i = 1; i <= 6; ++i) surround.emplace_back (4096, static_cast<uint8_t> ((1 << i) - 1));
        for (const auto& data : { dsf (surround), dff (surround) })
        {
            auto input = openDsd (data);
            expect (input != nullptr);
            if (! input) return;
            expect (input->getChannelLayout() == juce::AudioChannelSet::create5point1());
            juce::AudioBuffer<float> decoded (6, 64);
            expect (input->read (&decoded, 0, 64, 100, true, true));
            for (int ch = 0; ch < 6; ++ch)
                expectWithinAbsoluteError (decoded.getSample (ch, 0), static_cast<float> (ch - 3) * 0.25f, 1.0e-5f);
            for (auto layout : { OutputLayout::stereo, OutputLayout::fiveOne, OutputLayout::fiveOneTwo, OutputLayout::sevenOneTwo })
            {
                const auto target = toAudioChannelSet (layout);
                juce::AudioBuffer<float> out (target.size(), 64);
                ChannelRouter::route (decoded, input->getChannelLayout(), out, target, 0, 64);
                for (int ch = 0; ch < target.size(); ++ch)
                {
                    const auto expected = target.size() == 2
                        ? (-0.75f + 0.25f * static_cast<float> (ch) * (1.f + 0.7071068f)) / (1.5f + 1.4142136f)
                        : (ch < 6 ? static_cast<float> (ch - 3) * 0.25f : 0.f);
                    expectWithinAbsoluteError (out.getSample (ch, 0), expected, 1.0e-5f);
                }
            }
        }

        beginTest ("DoP words keep time order, aligned markers and exact bytes across seeks");
        const Planes bytes { { 0x12, 0x34, 0x56, 0x78, 0x91, 0x35 }, { 0xab, 0xcd, 0xef, 0x01, 0x11, 0x22 } };
        const Dsd::DopTarget dac { juce::AudioChannelSet::stereo(), 176400, true, true, true, true, true };
        for (const auto& data : { dsf (bytes), dff (bytes) })
        {
            auto input = openDsd (data);
            expect (input != nullptr);
            if (! input) return;
            std::array<uint32_t, 4> words {};
            expectEquals (Dsd::dopFrameCount (*input), juce::int64 { 3 });
            expect (Dsd::readDop24 (*input, dac, 0, words));
            expect (words == std::array<uint32_t, 4> { 0x051234, 0x05abcd, 0xfa5678, 0xfaef01 });
            expect (Dsd::readDop24 (*input, dac, 1, words));
            expect (words == std::array<uint32_t, 4> { 0xfa5678, 0xfaef01, 0x059135, 0x051122 });
            expect (! Dsd::readDop24 (*input, dac, 2, words));
        }

        beginTest ("DoP refuses ordinary outputs, processing, gain changes and incompatible carriers");
        std::array<uint32_t, 2> words {};
        for (auto field : { &Dsd::DopTarget::confirmedDopDevice, &Dsd::DopTarget::exclusive,
                            &Dsd::DopTarget::bitPerfectInteger24, &Dsd::DopTarget::bypassAllProcessing,
                            &Dsd::DopTarget::unityGain })
        {
            auto target = dac;
            target.*field = false;
            expect (! Dsd::readDop24 (*reader, target, 0, words));
        }
        auto wrong = dac;
        wrong.carrierRate = 192000;
        expect (! Dsd::readDop24 (*reader, wrong, 0, words));
        wrong = dac;
        wrong.layout = juce::AudioChannelSet::mono();
        expect (! Dsd::readDop24 (*reader, wrong, 0, words));
        expect (words == std::array<uint32_t, 2> {});

        beginTest ("Unsupported, incomplete and partial streams");
        expect (! openDsd (dff (bytes, true)));
        expect (! openDsd (dsf (bytes, 44100)));
        auto truncated = dsf (bytes);
        truncated.setSize (100);
        expect (! openDsd (truncated));
        truncated = dff (bytes);
        truncated.setSize (truncated.getSize() - 15);
        expect (! openDsd (truncated));
        auto partial = openDsd (dsf (bytes, dsd64, true, 3));
        expect (partial != nullptr);
        if (! partial) return;
        expectEquals (Dsd::dopFrameCount (*partial), juce::int64 {});
        expect (! Dsd::readDop24 (*partial, dac, 0, words));
        expectEquals (partial->lengthInSamples, juce::int64 { 2 });
        for (int rate : { 88200, 96000 })
            for (int divisor : { 32, 64, 128, 256 })
            {
                const Planes constant (2, std::vector<uint8_t> (4096, 0xfc));
                auto input = openDsd (dsf (constant, rate * divisor));
                expect (input != nullptr);
                if (! input) return;
                expectEquals (juce::roundToInt (input->sampleRate), rate);
                juce::AudioBuffer<float> pcm (2, 64);
                expect (input->read (&pcm, 0, 64, 16, true, true));
                expectWithinAbsoluteError (pcm.getSample (0, 32), 0.5f, 0.00001f);
            }
    }
};

static DsdAudioFormatTests dsdTests;
}
