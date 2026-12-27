#include "RecordingVersionDisplay.h"
#include "i18n/TranslationManager.h"

#include "NowPlayingFormatDisplay.h"
#include "library/OnlineMusicCatalog.h"
#include "library/TrackMetadataText.h"

#include <cmath>
#include <limits>

juce::String RecordingVersions::duration (double seconds)
{
    if (! (seconds >= 0.5 && seconds <= std::numeric_limits<int>::max())) return "--";
    const auto total = static_cast<int> (std::round (seconds));
    return juce::String (total / 60) + ":" + juce::String (total % 60).paddedLeft ('0', 2);
}

juce::String RecordingVersions::quality (const TrackItem& track, const MusicSourceConfiguration* config)
{
    const auto measured = buildTrackTechnicalPresentation (track).text;
    if (measured.isNotEmpty() || ! config || track.source.kind != TrackSource::Kind::catalog) return measured;

    // Label the requested tier separately from measured audio metadata.
    const auto& provider = track.source.provider;
    const auto sources = OnlineMusicCatalog::playbackSources (*config, provider);
    if (sources.empty()) return {};
    const auto requested = OnlineMusicCatalog::playbackQuality (*config, provider, *sources.front());
    return requested.isEmpty() ? juce::String {} : I18n::tr ("library.requestedQuality") + requested;
}

juce::String RecordingVersions::qualityOptions (const TrackItem& track, const MusicSourceConfiguration& config)
{
    if (track.source.kind != TrackSource::Kind::catalog) return {};
    const auto& provider = track.source.provider;
    const auto sources = OnlineMusicCatalog::playbackSources (config, provider);
    if (sources.empty()) return {};
    const auto& tiers = sources.front()->providers.at (provider).qualities;
    return tiers.isEmpty() ? juce::String {} : I18n::tr ("library.sourceQuality") + tiers.joinIntoString (", ");
}

juce::String RecordingVersions::description (const TrackItem& track, const juce::String& sourceName,
                                             const MusicSourceConfiguration* config)
{
    juce::StringArray details { sourceName, quality (track, config), duration (track.durationSeconds), track.album };
    if (track.year > 0) details.add (juce::String (track.year));
    if (track.discNumber > 0) details.add (I18n::tr ("library.discPrefix") + juce::String (track.discNumber));
    if (track.trackNumber > 0) details.add (I18n::tr ("studio.trackNumber") + juce::String (track.trackNumber));
    details.removeEmptyStrings();
    return moonwake::compactTrackMetadataWhitespace (details.joinIntoString (juce::String::fromUTF8 (" · ")));
}
