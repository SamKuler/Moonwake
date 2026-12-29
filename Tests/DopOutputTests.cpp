#include "audio/DopTransport.h"

namespace
{
using Transport = Dsd::DopTransport;
using State = Transport::State;
using Packing = Dsd::Packing;

bool generateWords (juce::int64 first, std::span<uint32_t> words)
{
    for (size_t i = 0; i < words.size(); i += 2)
    {
        const auto frame = static_cast<uint32_t> (first++);
        const auto marker = (frame & 1) ? 0xfa0000u : 0x050000u;
        words[i] = marker | (frame & 0xffffu);
        words[i + 1] = marker | (~frame & 0xffffu);
    }
    return true;
}

class DopOutputTests final : public juce::UnitTest
{
public:
    DopOutputTests() : UnitTest ("DopOutput", "audio") {}

    void runTest() override
    {
#if JUCE_MAC
        beginTest ("Only native little-endian interleaved 24-bit stereo at the source carrier rate qualifies");
        {
            const auto packed = kAudioFormatFlagIsSignedInteger | kAudioFormatFlagIsPacked | kAudioFormatFlagIsNonMixable;
            AudioStreamBasicDescription format { 176400, kAudioFormatLinearPCM, packed, 6, 1, 6, 2, 24, 0 };
            expect (Dsd::dopPacking (format, 176400) == Packing::packed24);
            expect (! Dsd::dopPacking (format, 352800));
            for (const auto extra : { kAudioFormatFlagIsFloat, kAudioFormatFlagIsBigEndian, kAudioFormatFlagIsNonInterleaved })
            {
                auto modified = format;
                modified.mFormatFlags |= extra;
                expect (! Dsd::dopPacking (modified, 176400));
            }
            format.mBytesPerPacket = format.mBytesPerFrame = 8;
            expect (! Dsd::dopPacking (format, 176400));
            format.mFormatFlags = kAudioFormatFlagIsSignedInteger | kAudioFormatFlagIsAlignedHigh;
            expect (Dsd::dopPacking (format, 176400) == Packing::high24);
            format.mChannelsPerFrame = 1;
            expect (! Dsd::dopPacking (format, 176400));
        }
#endif
        beginTest ("Both integer layouts preserve stereo data and alternating markers through FIFO wrap and file end");
        for (const auto packing : { Packing::packed24, Packing::high24 })
        {
            constexpr juce::int64 first = 101, end = first + 300001;
            Transport stream (packing, first, end);
            std::vector<uint8_t> bytes (stream.bytesPerFrame * 503);
            bool exact = true;
            juce::int64 expected = first;
            while (expected < end && stream.state.load() == State::running)
            {
                while (stream.fill (generateWords)) {}
                stream.render (bytes.data(), bytes.size());
                for (size_t index = 0; index < bytes.size(); index += stream.bytesPerFrame, ++expected)
                {
                    const auto marker = expected % 2 ? 0xfau : 0x05u;
                    for (size_t channel = 0; channel < 2; ++channel)
                    {
                        const auto offset = index + channel * stream.bytesPerFrame / 2;
                        const auto pad = stream.bytesPerFrame == 8 ? 1u : 0u;
                        if (pad) exact &= bytes[offset] == 0;
                        const auto value = static_cast<uint16_t> (channel ? ~expected : expected);
                        exact &= bytes[offset + pad] == (expected < end ? value & 255 : 0);
                        exact &= bytes[offset + pad + 1] == (expected < end ? value >> 8 : 0);
                        exact &= bytes[offset + pad + 2] == (expected < end ? marker : 0);
                    }
                }
            }
            expect (exact);
            expect (stream.state.load() == State::finished && stream.position.load() == end);
        }

        beginTest ("Loss of format, data or device stops output before another frame is sent");
        for (const auto issue : { State::underrun, State::readFailed, State::changed,
                                  State::systemRouteChanged, State::exclusiveLost, State::stopped })
        {
            Transport stream (Packing::packed24, 0, 50000);
            if (issue == State::readFailed)
                stream.fill ([] (auto offset, auto words) { generateWords (offset, words); return false; });
            else if (issue != State::underrun)
            {
                stream.fill (generateWords);
                stream.fail (issue);
            }
            std::array<uint8_t, 60> bytes;
            bytes.fill (0xff);
            stream.render (bytes.data(), bytes.size());
            expect (stream.state.load() == issue);
            expect (stream.position.load() == 0 && std::all_of (bytes.begin(), bytes.end(), [] (auto b) { return b == 0; }));
        }
    }
} dopOutputTests;
}
