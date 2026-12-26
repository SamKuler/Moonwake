#include "i18n/TranslationManager.h"
#include "ui/NowPlayingFormatDisplay.h"

#include "audio/AudioFormatName.h"
#include "app/PlayerViewState.h"

namespace
{
juce::String resolveDisplayFormat (const TrackItem& track)
{
    const auto trimmedFormat = track.formatName.trim();
    if (trimmedFormat == "E-AC-3 JOC" || trimmedFormat == "E-AC-3" || trimmedFormat == "AC-3")
        return trimmedFormat;

    if (! isGenericAudioDecoderFormat (trimmedFormat))
    {
        if (const auto normalised = normaliseAudioFormatName (trimmedFormat); normalised.isNotEmpty())
            return normalised;
    }

    if (const auto fromExtension = identifyAudioFormatFromLocation (track.file.getFileName());
        fromExtension.isNotEmpty())
        return fromExtension;

    return track.file.getFileExtension().substring (1).toUpperCase();
}
} // namespace

juce::String playbackSpeedText (double ratio, int decimals)
{
    return juce::String (ratio, decimals).trimCharactersAtEnd ("0").trimCharactersAtEnd (".")
        + juce::String::charToString (0xd7);
}

NowPlayingTechnicalPresentation buildTrackTechnicalPresentation (const TrackItem& track, const PlayerViewState* playback)
{
    if (playback && track.id == playback->selectedTrackId && playback->selectedTrackChannelCount > 0
        && (playback->selectedTrackFormat != track.formatName || playback->selectedTrackChannelCount != track.channelCount
            || ! juce::exactlyEqual (playback->selectedTrackSampleRate, track.sampleRate)))
    {
        TrackItem active;
        active.file = track.file;
        active.formatName = playback->selectedTrackFormat;
        active.sampleRate = playback->selectedTrackSampleRate;
        active.channelCount = playback->selectedTrackChannelCount;
        active.bitDepth = playback->selectedTrackBitDepth;
        return buildTrackTechnicalPresentation (active);
    }
    const auto format = resolveDisplayFormat (track);
    const auto separator = juce::String::fromUTF8 (" \xc2\xb7 ");

    juce::StringArray details;
    if (format.isNotEmpty())
        details.add (format);
    if (track.bitDepth > 0)
        details.add (juce::String (track.bitDepth) + "-bit");
    if (track.sampleRate > 0.0)
        details.add (juce::String (track.sampleRate / 1000.0, 1) + " kHz");
    if (track.channelCount > 0)
        details.add (juce::String (track.channelCount)
                     + (track.channelCount == 1 ? I18n::tr ("player.channelSuffix") : I18n::tr ("player.channelsSuffix")));

    const auto text = details.joinIntoString (separator);
    if (text.isEmpty())
        return {};

    auto tooltip = I18n::tr ("player.sourceAudio") + text;
    if (format == "E-AC-3 JOC")
        tooltip += I18n::tr ("player.objectBasedSpatialAudioBaseChannelLayout");

    if (format == "TrueHD")
        tooltip += I18n::tr ("player.losslessChannelPlaybackAtmosObjectsAreUnavailable");

    return { text, tooltip };
}

NowPlayingTechnicalPresentation buildLiveInputTechnicalPresentation (const LiveInputStatus& input,
                                                                     const SystemNowPlayingSnapshot* systemMedia)
{
    const auto channelLabel = input.channels == 1 ? I18n::tr ("player.channelSuffix") : I18n::tr ("player.channelsSuffix");
    const auto text = input.active
        ? juce::String (input.sampleRate / 1000.0, 1) + " kHz / " + juce::String (input.channels) + channelLabel
        : (input.error.isNotEmpty() ? input.error : I18n::tr ("player.readyToListen"));

    const auto hasSystemMedia = systemMedia != nullptr && systemMedia->hasMedia();
    auto tooltip = (hasSystemMedia ? I18n::tr ("player.sourcePlayerStream") : I18n::tr ("player.liveInputLabel")) + text;
    if (systemMedia != nullptr && systemMedia->error.isNotEmpty())
        tooltip += "\n" + systemMedia->error;

    return { text, tooltip };
}

NowPlayingTechnicalPresentation buildEmptyFormatPresentation()
{
    return {};
}

juce::String combineNowPlayingTooltip (const juce::String& primary, const juce::String& secondary)
{
    const auto trimmedPrimary = primary.trim();
    const auto trimmedSecondary = secondary.trim();
    if (trimmedPrimary.isNotEmpty() && trimmedSecondary.isNotEmpty())
        return trimmedPrimary + "\n" + trimmedSecondary;
    return trimmedPrimary.isNotEmpty() ? trimmedPrimary : trimmedSecondary;
}
