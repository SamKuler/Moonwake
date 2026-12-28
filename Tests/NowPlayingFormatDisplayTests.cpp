#include <juce_core/juce_core.h>

#include "ui/NowPlayingFormatDisplay.h"
#include "i18n/NumberFormat.h"
#include "app/PlayerViewState.h"

namespace
{
class NowPlayingFormatDisplayTests final : public juce::UnitTest
{
public:
    NowPlayingFormatDisplayTests() : UnitTest ("NowPlayingFormatDisplay", "ui") {}

    void runTest() override
    {
        const auto middot = juce::String::fromUTF8 (" \xc2\xb7 ");

        beginTest ("Source and input preserve whole-Hz precision and cache sizes use the display language");
        {
            const auto previous = I18n::currentLanguage();
            juce::ScopeGuard restore { [previous] { I18n::setLanguage (previous); } };
            TrackItem track;
            track.sampleRate = 11025.0;
            LiveInputStatus live;
            live.active = true;
            live.sampleRate = track.sampleRate;
            live.channels = 2;
            using I18n::Language;
            struct Example { Language language; const char* empty; const char* rate; };
            constexpr Example examples[] {
                { Language::english, "0 bytes", "11.025 kHz" },
                { Language::simplifiedChinese, "0 字节", "11.025 kHz" },
                { Language::japanese, "0 バイト", "11.025 kHz" },
                { Language::korean, "0바이트", "11.025 kHz" },
                { Language::spanish, "0 B", "11,025 kHz" },
                { Language::french, "0 o", "11,025 kHz" }
            };
            for (const auto& example : examples)
            {
                I18n::setLanguage (example.language);
                expectEquals (I18n::fileSize (0), juce::String::fromUTF8 (example.empty));
                expect (buildTrackTechnicalPresentation (track).text.contains (example.rate));
                expect (buildLiveInputTechnicalPresentation (live, nullptr).text.startsWith (example.rate));
                expectEquals (I18n::sampleRateText (48000), juce::String ("48 kHz"));
            }
            I18n::setLanguage (Language::english);
            expectEquals (I18n::fileSize (1), juce::String ("1 byte"));
            expectEquals (I18n::fileSize (1023), juce::String ("1023 bytes"));
            I18n::setLanguage (Language::french);
            expectEquals (I18n::fileSize (1536), juce::String ("1,5 Ko"));
            expectEquals (I18n::fileSize (1 << 20), juce::String ("1,0 Mo"));
            expectEquals (I18n::fileSize (1 << 30), juce::String ("1,0 Go"));
            expectEquals (I18n::format ("library.cacheSpaceUsed", {{ "used", I18n::fileSize (1) }, { "limit", I18n::fileSize (1 << 20) }}),
                          juce::String::fromUTF8 ("Espace utilisé : 1 o sur 1,0 Mo"));
            expectEquals (I18n::sampleRateText (22050), juce::String ("22,05 kHz"));
        }

        beginTest ("A library file with no codec rate uses its average payload rate, never the decoded PCM rate");
        {
            TrackItem track;
            track.formatName = "MP3";
            track.fileSizeBytes = 7200000;
            track.durationSeconds = 180.0;
            track.sampleRate = 44100.0;
            track.channelCount = 2;
            const auto summary = buildTrackTechnicalPresentation (track);
            expectEquals (summary.text, "MP3" + middot + juce::String::fromUTF8 ("≈320 kbps") + middot + "44.1 kHz" + middot + "2 ch");
            track.hasVideo = true;
            const auto movie = buildTrackTechnicalPresentation (track);
            track.hasVideo = false;
            track.cueRange = AudioTrackRange { 0, 44100, 44100.0 };
            const auto cue = buildTrackTechnicalPresentation (track);
            track.cueRange.reset();
            track.fileSizeBytes = 0;
            const auto unknown = buildTrackTechnicalPresentation (track);
            expectEquals (movie.text, unknown.text);
            expectEquals (cue.text, unknown.text);
        }

        beginTest ("An audio stream rate wins over file size including artwork");
        {
            TrackItem track;
            track.formatName = "AAC";
            track.bitrateKbps = 256;
            track.fileSizeBytes = 10000000;
            track.durationSeconds = 200;
            expectEquals (buildTrackTechnicalPresentation (track).text, "AAC" + middot + "256 kbps");
        }

        beginTest ("Only the current remote occurrence can supply its measured average");
        {
            TrackItem track;
            track.source.kind = TrackSource::Kind::catalog;
            track.formatName = "MP3";
            PlayerViewState playing;
            playing.selectedTrackEstimatedKbps = 192;
            expectEquals (buildTrackTechnicalPresentation (track, &playing).text, juce::String ("MP3"));
            playing.selectedTrackId = track.id;
            expectEquals (buildTrackTechnicalPresentation (track, &playing).text, "MP3" + middot + juce::String::fromUTF8 ("≈192 kbps"));
        }

        beginTest ("formats local lossless tracks with bit depth, sample rate, channels and source tooltip");
        {
            TrackItem track;
            track.file = juce::File ("/music/after-the-rain.flac");
            track.formatName = "FLAC";
            track.bitDepth = 24;
            track.sampleRate = 96000.0;
            track.channelCount = 2;

            const auto presentation = buildTrackTechnicalPresentation (track);
            const auto expected = "FLAC" + middot + "24-bit" + middot + "96 kHz" + middot + "2 channels";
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
            const auto expected = "E-AC-3 JOC" + middot + "48 kHz" + middot + "6 channels";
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
            expectEquals (livePresentation.text, juce::String ("48 kHz / 2 channels"));
            expectEquals (livePresentation.tooltip, juce::String ("Live input: 48 kHz / 2 channels"));

            SystemNowPlayingSnapshot system;
            system.source = "Music";
            system.title = "Shuniji";
            const auto systemPresentation = buildLiveInputTechnicalPresentation (live, &system);
            expectEquals (systemPresentation.text, juce::String ("48 kHz / 2 channels"));
            expectEquals (systemPresentation.tooltip, juce::String ("Source player stream: 48 kHz / 2 channels"));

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
