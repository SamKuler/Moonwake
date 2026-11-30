#include <juce_core/juce_core.h>

#include "ui/NowPlayingFormatDisplay.h"

namespace
{
class NowPlayingFormatDisplayTests final : public juce::UnitTest
{
public:
    NowPlayingFormatDisplayTests() : UnitTest ("NowPlayingFormatDisplay", "ui") {}

    void runTest() override
    {
        const auto middot = juce::String::fromUTF8 (" \xc2\xb7 ");

        beginTest ("formats local lossless tracks with bit depth, sample rate, channels and source tooltip");
        {
            TrackItem track;
            track.file = juce::File ("/music/after-the-rain.flac");
            track.formatName = "FLAC";
            track.bitDepth = 24;
            track.sampleRate = 96000.0;
            track.channelCount = 2;

            const auto presentation = buildTrackTechnicalPresentation (track);
            const auto expected = "FLAC" + middot + "24-bit" + middot + "96.0 kHz" + middot + "2 channels";
            expectEquals (presentation.text, expected);
            expectEquals (presentation.tooltip, "Source audio: " + expected);
        }

        beginTest ("formats remote tracks with resolved codec name and omits zero bit depth");
        {
            TrackItem track;
            track.source.kind = TrackSource::Kind::catalog;
            track.formatName = "AAC";
            track.sampleRate = 44100.0;
            track.channelCount = 2;

            const auto presentation = buildTrackTechnicalPresentation (track);
            const auto expected = "AAC" + middot + "44.1 kHz" + middot + "2 channels";
            expectEquals (presentation.text, expected);
            expectEquals (presentation.tooltip, "Source audio: " + expected);
        }

        beginTest ("omits opaque legacy decoder labels on remote tracks and falls back to file extension locally");
        {
            TrackItem legacyRemote;
            legacyRemote.source.kind = TrackSource::Kind::catalog;
            legacyRemote.formatName = "CoreAudio supported file";
            legacyRemote.sampleRate = 44100.0;
            legacyRemote.channelCount = 2;

            const auto remotePresentation = buildTrackTechnicalPresentation (legacyRemote);
            const auto expectedRemote = "44.1 kHz" + middot + "2 channels";
            expectEquals (remotePresentation.text, expectedRemote);
            expectEquals (remotePresentation.tooltip, "Source audio: " + expectedRemote);

            legacyRemote.formatName = "Audio";
            expectEquals (buildTrackTechnicalPresentation (legacyRemote).text, expectedRemote);

            TrackItem legacyLocal;
            legacyLocal.file = juce::File ("/music/shuniji.m4a");
            legacyLocal.formatName = "CoreAudio supported file";
            legacyLocal.sampleRate = 44100.0;
            legacyLocal.channelCount = 1;

            const auto localPresentation = buildTrackTechnicalPresentation (legacyLocal);
            const auto expectedLocal = "M4A" + middot + "44.1 kHz" + middot + "1 channel";
            expectEquals (localPresentation.text, expectedLocal);
            expectEquals (localPresentation.tooltip, "Source audio: " + expectedLocal);

            TrackItem legacyAif;
            legacyAif.file = juce::File ("/music/shuniji.aif");
            legacyAif.formatName = "CoreAudio supported file";
            legacyAif.sampleRate = 44100.0;
            legacyAif.channelCount = 2;
            expectEquals (buildTrackTechnicalPresentation (legacyAif).text,
                          "AIFF" + middot + "44.1 kHz" + middot + "2 channels");
        }

        beginTest ("preserves E-AC-3 JOC over container extension and explains object audio in tooltip");
        {
            TrackItem atmosTrack;
            atmosTrack.file = juce::File ("/music/immersive.m4a");
            atmosTrack.formatName = "E-AC-3 JOC";
            atmosTrack.sampleRate = 48000.0;
            atmosTrack.channelCount = 6;

            const auto presentation = buildTrackTechnicalPresentation (atmosTrack);
            const auto expected = "E-AC-3 JOC" + middot + "48.0 kHz" + middot + "6 channels";
            expectEquals (presentation.text, expected);
            expect (presentation.tooltip.startsWith ("Source audio: " + expected));
            expect (presentation.tooltip.contains ("Object-based spatial audio"));
        }

        beginTest ("builds live input, system audio and empty state presentations with clear tooltips");
        {
            LiveInputStatus live;
            live.active = true;
            live.sampleRate = 48000.0;
            live.channels = 2;

            const auto livePresentation = buildLiveInputTechnicalPresentation (live, nullptr);
            expectEquals (livePresentation.text, juce::String ("48.0 kHz / 2 channels"));
            expectEquals (livePresentation.tooltip, juce::String ("Live input: 48.0 kHz / 2 channels"));

            SystemNowPlayingSnapshot system;
            system.source = "Music";
            system.title = "Shuniji";
            const auto systemPresentation = buildLiveInputTechnicalPresentation (live, &system);
            expectEquals (systemPresentation.text, juce::String ("48.0 kHz / 2 channels"));
            expectEquals (systemPresentation.tooltip, juce::String ("Source player stream: 48.0 kHz / 2 channels"));

            LiveInputStatus idle;
            expectEquals (buildLiveInputTechnicalPresentation (idle, nullptr).text, juce::String ("Ready to listen"));
            expectEquals (buildLiveInputTechnicalPresentation (idle, nullptr).tooltip,
                          juce::String ("Live input: Ready to listen"));

            const auto empty = buildEmptyFormatPresentation();
            expect (empty.text.isEmpty());
            expect (empty.tooltip.isEmpty());

            expectEquals (combineNowPlayingTooltip ({}, "Source audio: 44.1 kHz"), juce::String ("Source audio: 44.1 kHz"));
            expectEquals (combineNowPlayingTooltip ("Artist", {}), juce::String ("Artist"));
            expectEquals (combineNowPlayingTooltip ("Artist", "Source audio: 44.1 kHz"),
                          juce::String ("Artist\nSource audio: 44.1 kHz"));
        }
    }
};

static NowPlayingFormatDisplayTests nowPlayingFormatDisplayTests;
} // namespace
