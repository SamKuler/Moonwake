#include "i18n/NumberFormat.h"
#include "i18n/TranslationManager.h"
#include "ui/NowPlayingFormatDisplay.h"

#include "audio/AudioFormatName.h"
#include "app/PlayerViewState.h"

namespace
{
juce::String resolveDisplayFormat (const TrackItem& track, const juce::String& formatName)
{
    const auto trimmedFormat = formatName.trim();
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
    const bool selected = playback && track.id == playback->selectedTrackId;
    const bool active = selected && playback->selectedTrackChannelCount > 0;
    const auto format = resolveDisplayFormat (track, active ? playback->selectedTrackFormat : track.formatName);
    const auto depth = active ? playback->selectedTrackBitDepth : track.bitDepth;
    const auto sampleRate = active ? playback->selectedTrackSampleRate : track.sampleRate;
    const auto channels = active ? playback->selectedTrackChannelCount : track.channelCount;
    int kbps = 0;
    if (! track.hasVideo && ! track.cueRange)
    {
        if (track.source.isRemote())
            kbps = selected ? playback->selectedTrackEstimatedKbps : 0;
        else if (track.bitrateKbps > 0)
            kbps = track.bitrateKbps;
        else
            kbps = estimateAudioBitrateKbps (track.fileSizeBytes, track.durationSeconds);
    }
    const bool approximate = kbps > 0 && (track.source.isRemote() || ! track.bitrateKbps);
    const auto separator = juce::String::fromUTF8 (" \xc2\xb7 ");

    juce::StringArray details;
    if (format.isNotEmpty())
        details.add (format);
    if (kbps > 0)
        details.add ((approximate ? juce::String::fromUTF8 ("≈") : juce::String {})
                     + juce::String (kbps) + " kbps");
    if (depth > 0)
        details.add (juce::String (depth) + "-bit");
    if (sampleRate > 0.0)
        details.add (I18n::sampleRateText (sampleRate));
    if (channels > 0)
        details.add (juce::String (channels) + (kbps > 0 ? I18n::tr ("studio.channelAbbr") : channels == 1 ? I18n::tr ("player.channelSuffix") : I18n::tr ("player.channelsSuffix")));

    const auto text = details.joinIntoString (separator);
    if (text.isEmpty())
        return {};

    auto tooltip = I18n::tr ("player.sourceAudio") + text;
    if (approximate)
        tooltip += "\n" + I18n::tr ("player.estimateBitrate");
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
        ? I18n::sampleRateText (input.sampleRate) + " / " + juce::String (input.channels) + channelLabel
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
