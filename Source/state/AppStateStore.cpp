#include "AppStateStore.h"
#include "VisualiserPreferences.h"
#include "EffectChainSerialization.h"
#include "ConsoleSerialization.h"
#include "OutputCalibrationSerialization.h"

#include "app/ProductIdentity.h"
#include "sources/WebDavClient.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <limits>
#include <optional>
#include <unordered_set>

namespace
{

const juce::Identifier appStateType { MoonwakeIdentity::stateRootType };
const juce::Identifier playlistType { "Playlist" };
const juce::Identifier trackType { "Track" };

const juce::Identifier schemaVersionProperty { "schemaVersion" };
constexpr int currentSchemaVersion = 20;
const juce::Identifier playbackPositionProperty { "playbackPositionSeconds" };
const juce::Identifier pathProperty { "path" };
const juce::Identifier idProperty { "id" };
const juce::Identifier titleProperty { "title" };
const juce::Identifier artistProperty { "artist" };
const juce::Identifier albumProperty { "album" };
const juce::Identifier albumArtistProperty { "albumArtist" };
const juce::Identifier genreProperty { "genre" };
const juce::Identifier yearProperty { "year" };
const juce::Identifier trackNumberProperty { "trackNumber" };
const juce::Identifier discNumberProperty { "discNumber" };
const juce::Identifier durationProperty { "duration" };
const juce::Identifier sampleRateProperty { "sampleRate" };
const juce::Identifier channelCountProperty { "channelCount" };
const juce::Identifier bitDepthProperty { "bitDepth" };
const juce::Identifier formatNameProperty { "formatName" };
const juce::Identifier artworkCacheKeyProperty { "artworkCacheKey" };
const juce::Identifier availableProperty { "available" };
const juce::Identifier selectedIndexProperty { "selectedIndex" };
const juce::Identifier selectedTrackIdProperty { "selectedTrackId" };
const juce::Identifier shuffleProperty { "shuffle" };
const juce::Identifier radioProperty { "radio" };
const juce::Identifier repeatProperty { "repeat" };
const juce::Identifier volumeProperty { "volume" };
const juce::Identifier systemPlaybackProperty { "systemPlayback" };
const juce::Identifier outputLayoutProperty { "outputLayout" };
const juce::Identifier workspaceModeProperty { "workspaceMode" };
const juce::Identifier activeSkinIdProperty { "activeSkinId" };
const juce::Identifier activeSkinVersionProperty { "activeSkinVersion" };
const juce::Identifier developerSkinDirectoryProperty { "developerSkinDirectory" };

juce::String toString (RepeatMode mode)
{
    switch (mode)
    {
        case RepeatMode::off: return "off";
        case RepeatMode::all: return "all";
        case RepeatMode::one: return "one";
    }

    return "off";
}

RepeatMode repeatModeFromString (const juce::String& value)
{
    if (value == "all")
        return RepeatMode::all;

    if (value == "one")
        return RepeatMode::one;

    return RepeatMode::off;
}

double finiteNonNegative (double value)
{
    return std::isfinite (value)
               ? juce::jmax (0.0, value)
               : 0.0;
}

juce::String publicArtworkUrl (const juce::String& text)
{
    return SourceHttp::isHttpUrl (juce::URL::createWithoutParsing (text), false) ? text : juce::String();
}

juce::ValueTree trackToTree (const TrackItem& track)
{
    juce::ValueTree tree (trackType);
    if (track.source.isRemote())
    {
        juce::ValueTree source ("Source");
        if (track.source.kind == TrackSource::Kind::webdav)
        {
            source.setProperty ("kind", "webdav", nullptr);
            source.setProperty ("connectionId", track.source.connectionId, nullptr);
            if (const auto path = WebDavClient::normaliseRelativePath (track.source.path))
                source.setProperty ("path", *path, nullptr);
            source.setProperty ("etag", track.source.etag, nullptr);
            source.setProperty ("sizeBytes", track.source.sizeBytes, nullptr);
            source.setProperty ("modifiedAtMs", track.source.modifiedAtMs, nullptr);
        }
        else
        {
            source.setProperty ("kind", "catalog", nullptr);
            source.setProperty ("provider", track.source.provider, nullptr);
            source.setProperty ("itemId", track.source.itemId, nullptr);
        }
        if (const auto artwork = publicArtworkUrl (track.artworkUrl); artwork.isNotEmpty())
            source.setProperty ("artworkUrl", artwork, nullptr);
        if (auto url = publicArtworkUrl (track.externalUrl); url.isNotEmpty()) source.setProperty ("externalUrl", url, nullptr);
        tree.appendChild (source, nullptr);
    }
    else
    {
        tree.setProperty (pathProperty, track.file.getFullPathName(), nullptr);
        tree.setProperty ("fileSizeBytes", track.fileSizeBytes, nullptr);
        tree.setProperty ("fileModifiedAtMs", track.fileModifiedAtMs, nullptr);
        tree.setProperty ("fileIdentity", track.fileIdentity, nullptr);
        if (track.cueRange)
        {
            tree.setProperty ("cueStartSample", track.cueRange->startSample, nullptr);
            tree.setProperty ("cueEndSample", track.cueRange->endSample, nullptr);
        }
    }
    tree.setProperty (idProperty, track.id, nullptr);
    tree.setProperty (titleProperty, track.title, nullptr);
    tree.setProperty (artistProperty, track.artist, nullptr);
    if (! track.artists.isEmpty())
    {
        juce::ValueTree artists ("Artists");
        for (const auto& name : track.artistNames())
        {
            juce::ValueTree artist ("Artist");
            artist.setProperty ("name", name, nullptr);
            artists.addChild (artist, -1, nullptr);
        }
        tree.addChild (artists, -1, nullptr);
    }
    tree.setProperty (albumProperty, track.album, nullptr);
    tree.setProperty (albumArtistProperty, track.albumArtist, nullptr);
    tree.setProperty (genreProperty, track.genre, nullptr);
    tree.setProperty (yearProperty, track.year, nullptr);
    tree.setProperty (trackNumberProperty, track.trackNumber, nullptr);
    tree.setProperty (discNumberProperty, track.discNumber, nullptr);
    tree.setProperty (durationProperty, track.durationSeconds, nullptr);
    tree.setProperty (sampleRateProperty, track.sampleRate, nullptr);
    tree.setProperty (channelCountProperty, track.channelCount, nullptr);
    tree.setProperty (bitDepthProperty, track.bitDepth, nullptr);
    if (track.bitrateKbps > 0) tree.setProperty ("bitrateKbps", track.bitrateKbps, nullptr);
    tree.setProperty (formatNameProperty, track.formatName, nullptr);
    if (track.inspectedPresentation) tree.setProperty ("inspectedPresentation", true, nullptr);
    if (track.hasVideo || (track.inspectedPresentation && ! track.source.isRemote() && track.file.hasFileExtension ("mkv;mp4;mov")))
        tree.setProperty ("hasVideo", track.hasVideo, nullptr);
    tree.setProperty (artworkCacheKeyProperty, track.artworkCacheKey, nullptr);
    tree.setProperty ("artworkAbsent", track.artworkAbsent, nullptr);
    tree.setProperty (availableProperty, track.available, nullptr);
    if (! track.inLibrary) tree.setProperty ("inLibrary", false, nullptr);
    if (track.metadataOverrides != 0) tree.setProperty ("metadataOverrides", track.metadataOverrides, nullptr);
    tree.setProperty ("addedAtMs", track.addedAtMs, nullptr);
    tree.setProperty ("reservedEffectChainState", track.reservedEffectChainState, nullptr);
    tree.appendChild (loudnessToTree (track.loudness), nullptr);
    return tree;
}

TrackItem trackFromTree (const juce::ValueTree& tree)
{
    const auto source = tree.getChildWithName ("Source");
    TrackItem track { source.isValid() ? juce::File() : juce::File (tree.getProperty (pathProperty).toString()),
                      tree.getProperty (titleProperty).toString(),
                      static_cast<double> (tree.getProperty (durationProperty, 0.0)) };
    if (source.isValid())
    {
        const auto kind = source.getProperty ("kind").toString();
        if (kind == "webdav")
        {
            track.source.kind = TrackSource::Kind::webdav;
            track.source.connectionId = source.getProperty ("connectionId").toString();
            if (const auto path = WebDavClient::normaliseRelativePath (source.getProperty ("path").toString()))
                track.source.path = *path;
            track.source.etag = source.getProperty ("etag").toString();
            track.source.sizeBytes = juce::jmax (juce::int64 { 0 },
                static_cast<juce::int64> (source.getProperty ("sizeBytes", 0)));
            track.source.modifiedAtMs = static_cast<juce::int64> (source.getProperty ("modifiedAtMs", 0));
        }
        else if (kind == "catalog")
        {
            track.source.kind = TrackSource::Kind::catalog;
            track.source.provider = source.getProperty ("provider").toString();
            track.source.itemId = source.getProperty ("itemId").toString();
        }
        track.externalUrl = publicArtworkUrl (source.getProperty ("externalUrl").toString());
        track.artworkUrl = publicArtworkUrl (source.getProperty ("artworkUrl").toString());
    }
    const auto id = tree.getProperty (idProperty).toString();
    if (id.isNotEmpty()) track.id = id;
    track.artist = tree.getProperty (artistProperty).toString();
    for (const auto member : tree.getChildWithName ("Artists"))
        if (const auto name = member.getProperty ("name").toString().trim();
            member.hasType ("Artist") && name.isNotEmpty())
            track.artists.addIfNotAlreadyThere (name);
    track.album = tree.getProperty (albumProperty).toString();
    track.albumArtist = tree.getProperty (albumArtistProperty).toString();
    track.genre = tree.getProperty (genreProperty).toString();
    track.year = juce::jmax (0, static_cast<int> (tree.getProperty (yearProperty, 0)));
    track.trackNumber = juce::jmax (0, static_cast<int> (tree.getProperty (trackNumberProperty, 0)));
    track.discNumber = juce::jmax (0, static_cast<int> (tree.getProperty (discNumberProperty, 0)));
    track.sampleRate = static_cast<double> (tree.getProperty (sampleRateProperty, 0.0));
    track.channelCount = static_cast<int> (tree.getProperty (channelCountProperty, 0));
    track.bitDepth = juce::jmax (0, static_cast<int> (tree.getProperty (bitDepthProperty, 0)));
    track.bitrateKbps = juce::jmax (0, static_cast<int> (tree.getProperty ("bitrateKbps", 0)));
    track.formatName = tree.getProperty (formatNameProperty).toString();
    track.inspectedPresentation = static_cast<bool> (tree.getProperty ("inspectedPresentation", false));
    track.hasVideo = static_cast<bool> (tree.getProperty ("hasVideo", false));
    // Re-probe movie containers saved before the stream list distinguished pictures from audio.
    if (! source.isValid() && track.file.hasFileExtension ("mkv;mp4;mov") && ! tree.hasProperty ("hasVideo"))
        track.inspectedPresentation = false;
    track.artworkCacheKey = tree.getProperty (artworkCacheKeyProperty).toString();
    track.artworkAbsent = static_cast<bool> (tree.getProperty ("artworkAbsent", false));
    track.available = static_cast<bool> (tree.getProperty (availableProperty, true));
    track.inLibrary = static_cast<bool> (tree.getProperty ("inLibrary", true));
    track.metadataOverrides = static_cast<int> (tree.getProperty ("metadataOverrides", 0));
    track.addedAtMs = juce::jmax (juce::int64 { 0 }, static_cast<juce::int64> (tree.getProperty ("addedAtMs", 0)));
    if (! source.isValid())
    {
        track.fileSizeBytes = juce::jmax (juce::int64 { 0 }, static_cast<juce::int64> (tree.getProperty ("fileSizeBytes", 0)));
        track.fileModifiedAtMs = static_cast<juce::int64> (tree.getProperty ("fileModifiedAtMs", 0));
        track.fileIdentity = tree.getProperty ("fileIdentity").toString();
        if (tree.hasProperty ("cueStartSample") || tree.hasProperty ("cueEndSample"))
        {
            track.cueRange = AudioTrackRange { static_cast<juce::int64> (tree.getProperty ("cueStartSample", -1)),
                                               static_cast<juce::int64> (tree.getProperty ("cueEndSample", -1)),
                                               track.sampleRate };
            if (track.cueRange->valid()) track.durationSeconds = track.cueRange->durationSeconds();
        }
    }
    track.loudness = loudnessFromTree (tree.getChildWithName ("Loudness"));
    track.reservedEffectChainState = tree.getProperty ("reservedEffectChainState").toString();
    return track;
}

constexpr const char* smartFieldNames[] {
    "title", "artist", "album", "albumArtist", "genre", "format",
    "year", "channelCount", "sampleRate", "addedWithinDays", "favourite", "available"
};
constexpr const char* smartComparisonNames[] {
    "contains", "notContains", "equals", "notEquals", "lessThan", "lessOrEqual",
    "greaterThan", "greaterOrEqual", "withinLastDays"
};

template <typename Enum, size_t Size>
bool parseSmartEnum (const juce::String& name, const char* const (&names)[Size], Enum& value)
{
    for (size_t index = 0; index < Size; ++index)
        if (name == names[index])
        {
            value = static_cast<Enum> (index);
            return true;
        }
    return false;
}

juce::ValueTree smartRulesToTree (const SmartPlaylistRules& rules)
{
    juce::ValueTree tree ("SmartRules");
    tree.setProperty ("match", rules.match == SmartPlaylistMatch::all ? "all" : "any", nullptr);
    for (const auto& rule : rules.rules)
    {
        juce::ValueTree child ("Rule");
        child.setProperty ("field", smartFieldNames[static_cast<size_t> (rule.field)], nullptr);
        child.setProperty ("comparison", smartComparisonNames[static_cast<size_t> (rule.comparison)], nullptr);
        child.setProperty ("textValue", rule.textValue, nullptr);
        child.setProperty ("numberValue", rule.numberValue, nullptr);
        child.setProperty ("boolValue", rule.boolValue, nullptr);
        tree.appendChild (child, nullptr);
    }
    return tree;
}

bool smartRulesFromTree (const juce::ValueTree& tree, SmartPlaylistRules& rules)
{
    const auto match = tree.getProperty ("match").toString();
    if (match != "all" && match != "any") return false;
    rules.match = match == "all" ? SmartPlaylistMatch::all : SmartPlaylistMatch::any;
    for (const auto child : tree)
    {
        SmartPlaylistRule rule;
        if (! child.hasType ("Rule")
            || ! parseSmartEnum (child.getProperty ("field").toString(), smartFieldNames, rule.field)
            || ! parseSmartEnum (child.getProperty ("comparison").toString(), smartComparisonNames, rule.comparison))
            return false;
        rule.textValue = child.getProperty ("textValue").toString();
        rule.numberValue = static_cast<double> (child.getProperty ("numberValue", 0.0));
        rule.boolValue = static_cast<bool> (child.getProperty ("boolValue", true));
        const auto kind = smartPlaylistValueKind (rule.field);
        if (kind == SmartPlaylistValueKind::number)
        {
            const auto value = child.getProperty ("numberValue").toString().trim();
            const auto* start = value.toRawUTF8();
            char* end = nullptr;
            rule.numberValue = std::strtod (start, &end);
            if (start == end || *end != '\0') return false;
        }
        else if (kind == SmartPlaylistValueKind::boolean)
        {
            const auto value = child.getProperty ("boolValue").toString();
            if (value != "0" && value != "1" && value != "true" && value != "false") return false;
            rule.boolValue = value == "1" || value == "true";
        }
        rules.rules.push_back (std::move (rule));
    }
    return validateSmartPlaylistRules (rules).wasOk();
}

bool restoreMusicDirectories (const juce::ValueTree& root, std::vector<MusicDirectory>& directories)
{
    std::unordered_set<std::string> ids, paths;
    std::vector<MusicDirectory> restored;
    for (const auto child : root.getChildWithName ("MusicDirectories"))
    {
        const auto id = child.getProperty (idProperty).toString();
        const auto path = child.getProperty (pathProperty).toString();
        if (! child.hasType ("Directory") || id.trim().isEmpty()
            || ! ids.insert (id.toStdString()).second || ! juce::File::isAbsolutePath (path)) return false;
        const juce::File folder (path);
        const auto canonical = folder.getFullPathName();
        const auto key = juce::File::areFileNamesCaseSensitive() ? canonical : canonical.toUpperCase();
        if (! paths.insert (key.toStdString()).second) return false;
        MusicDirectory directory { id, folder, static_cast<bool> (child.getProperty ("automatic", true)) };
        for (const auto rule : child)
            if (rule.hasType ("Exclude"))
                directory.exclusions.addIfNotAlreadyThere (rule.getProperty ("pattern").toString());
        restored.push_back (std::move (directory));
    }
    directories = std::move (restored);
    return true;
}

bool restoreLibrary (const juce::ValueTree& root, MusicLibrary& library)
{
    const auto libraryTree = root.getChildWithName ("MusicLibrary");
    if (! libraryTree.isValid()
        || ! libraryTree.getChildWithName ("Tracks").isValid()
        || ! libraryTree.getChildWithName ("SavedPlaylists").isValid()
        || ! libraryTree.getChildWithName ("Favourites").isValid()) return false;
    std::vector<TrackItem> tracks;
    std::vector<SavedPlaylist> playlists;
    std::vector<juce::String> favourites;
    for (const auto child : libraryTree.getChildWithName ("Tracks"))
    {
        if (! child.hasType (trackType)) return false;
        const auto hasSource = child.getChildWithName ("Source").isValid();
        if (! hasSource && ! juce::File::isAbsolutePath (child.getProperty (pathProperty).toString())) return false;
        auto track = trackFromTree (child);
        if (track.cueRange && ! track.cueRange->valid()) return false;
        if (hasSource && track.source.identity().isEmpty()) return false;
        track.id = child.getProperty (idProperty).toString();
        tracks.push_back (std::move (track));
    }
    for (const auto child : libraryTree.getChildWithName ("SavedPlaylists"))
    {
        if (! child.hasType ("SavedPlaylist")) return false;
        SavedPlaylist playlist;
        playlist.id = child.getProperty (idProperty).toString();
        playlist.name = child.getProperty ("name").toString();
        playlist.usesImportedQueueName = playlist.name == "Imported queue" && static_cast<bool> (child.getProperty ("usesImportedQueueName", false));
        playlist.catalogSourceId = child.getProperty ("catalogSourceId").toString();
        playlist.catalogProvider = child.getProperty ("catalogProvider").toString();
        playlist.catalogPlaylistId = child.getProperty ("catalogPlaylistId").toString();
        playlist.catalogAccountBinding = child.getProperty ("catalogAccountBinding").toString();
        if (playlist.catalogAccountBinding.isNotEmpty()
            && (playlist.catalogPlaylistId.isEmpty() || playlist.catalogAccountBinding.length() != 32
                || ! playlist.catalogAccountBinding.containsOnly ("0123456789abcdef"))) return false;
        if ((playlist.catalogSourceId.isNotEmpty() || playlist.catalogProvider.isNotEmpty() || playlist.catalogPlaylistId.isNotEmpty())
            && (! TrackSource::isValidIdentifier (playlist.catalogSourceId) || ! TrackSource::isValidIdentifier (playlist.catalogProvider)
                || ! TrackSource::isValidIdentifier (playlist.catalogPlaylistId))) return false;
        playlist.artworkCacheKey = child.getProperty (artworkCacheKeyProperty).toString();
        playlist.createdAtMs = static_cast<juce::int64> (child.getProperty ("createdAtMs", 0));
        playlist.updatedAtMs = static_cast<juce::int64> (child.getProperty ("updatedAtMs", 0));
        for (const auto entry : child)
        {
            if (entry.hasType ("SmartRules"))
            {
                if (playlist.smartRules.has_value()) return false;
                playlist.smartRules.emplace();
                if (! smartRulesFromTree (entry, *playlist.smartRules)) return false;
            }
            else if (entry.hasType ("Entry"))
                playlist.entries.push_back ({ entry.getProperty (idProperty).toString(),
                                              entry.getProperty ("trackId").toString() });
            else return false;
        }
        playlists.push_back (std::move (playlist));
    }
    for (const auto child : libraryTree.getChildWithName ("Favourites"))
    {
        if (! child.hasType ("Favourite")) return false;
        favourites.push_back (child.getProperty ("trackId").toString());
    }
    std::vector<PlayHistoryEntry> history;
    for (const auto child : libraryTree.getChildWithName ("PlayHistory"))
    {
        if (! child.hasType ("Play")) return false;
        history.push_back ({ child.getProperty (idProperty).toString(), child.getProperty ("trackId").toString(),
                             static_cast<juce::int64> (child.getProperty ("playedAtMs")),
                             child.getProperty ("sourcePlaylistId").toString() });
    }
    return library.restore (std::move (tracks), std::move (playlists), std::move (favourites), std::move (history));
}

bool restoreCalibration (const juce::ValueTree& root, std::vector<OutputChannelCalibration>& result,
                         HeadphoneEqualizers& headphones)
{
    auto restored = defaultOutputCalibration();
    std::unordered_set<int> seen;
    for (const auto channel : root.getChildWithName ("OutputCalibration"))
    {
        OutputChannelCalibration value;
        if (! OutputCalibrationSerialization::fromValueTree (channel, value)
            || ! seen.insert (static_cast<int> (value.channel)).second) return false;
        const auto found = std::find_if (restored.begin(), restored.end(), [&] (const auto& existing)
            { return existing.channel == value.channel; });
        if (found == restored.end()) return false;
        *found = value;
    }
    HeadphoneEqualizers curves;
    for (const auto entry : root.getChildWithName ("AudioDevice"))
    {
        if (! entry.hasType ("HeadphoneEQ")) continue;
        const auto id = entry["uid"].toString();
        OutputEqualizer eq;
        if (id.isEmpty() || entry.getNumChildren() != 1
            || ! OutputCalibrationSerialization::readEqualizer (entry.getChild (0), eq)
            || ! isValidOutputEqualizer (eq) || ! curves.emplace (id, eq).second) return false;
    }
    headphones = std::move (curves);
    result = std::move (restored);
    return true;
}

using ListeningContextStore::spatialFromTree;
using ListeningContextStore::spatialToTree;

struct SessionMonitor
{
    OutputLayout layout;
    MonitorMode mode;
    OutputLayout returnLayout;
    MonitorMode returnMonitor;
};

std::optional<SessionMonitor> readSessionMonitor (const juce::ValueTree& tree)
{
    const auto layoutId = tree.getProperty (outputLayoutProperty, "stereo").toString();
    const auto layout = outputLayoutFromString (layoutId);
    const auto mode = ListeningContextStore::readMonitorMode (tree);
    const auto returnId = tree.getProperty ("beforeMixReturnLayout", "stereo").toString();
    const auto returnLayout = outputLayoutFromString (returnId);
    const auto returnMonitor = monitorModeFromId (tree.getProperty ("beforeMixReturnMonitor", "binaural").toString());
    if (toString (layout) != layoutId || ! mode || ! supportsMonitorLayout (layout, *mode) || toString (returnLayout) != returnId
        || ! returnMonitor || ! isPostMonitor (*returnMonitor))
        return std::nullopt;
    return SessionMonitor { layout, *mode, returnLayout, *returnMonitor };
}

std::optional<PlayerAppState> restoreSession (const juce::ValueTree&, ConsoleState, SessionMonitor,
                                              const Spatial::Settings&, std::vector<SpatialPathPreset>);

enum class ReadStatus { loaded, invalid, newerVersion };

bool newerSchema (const juce::XmlElement& xml)
{
    return xml.getTagName() == MoonwakeIdentity::stateRootType
        && (xml.getStringAttribute ("schemaVersion").getLargeIntValue() > currentSchemaVersion
            || xml.getStringAttribute ("consoleSchemaVersion").getLargeIntValue() > ConsoleState {}.schemaVersion);
}

ReadStatus readStateFile (const juce::File& sourceFile, juce::String& errorMessage, PlayerAppState* destination = nullptr)
{
    if (! sourceFile.existsAsFile())
    {
        errorMessage = "Player state file not found: " + sourceFile.getFullPathName();
        return ReadStatus::invalid;
    }

    auto xml = juce::XmlDocument::parse (sourceFile);
    if (xml == nullptr)
    {
        errorMessage = "Player state file is not valid XML: " + sourceFile.getFullPathName();
        return ReadStatus::invalid;
    }

    if (newerSchema (*xml))
    {
        errorMessage = "Player state file was created by a newer version of Moonwake.";
        return ReadStatus::newerVersion;
    }
    const auto tree = juce::ValueTree::fromXml (*xml);
    if (! tree.hasType (appStateType))
    {
        errorMessage = "Player state file has an unsupported root element.";
        return ReadStatus::invalid;
    }
    int schemaVersion = 1;
    if (tree.hasProperty (schemaVersionProperty)
        && (! OutputCalibrationSerialization::integer (tree[schemaVersionProperty], schemaVersion) || schemaVersion < 1))
    {
        errorMessage = "Player state contains an invalid schema version.";
        return ReadStatus::invalid;
    }
    const auto monitor = readSessionMonitor (tree);
    if (! monitor)
    {
        errorMessage = "Player state contains an invalid monitor mode or mix layout.";
        return ReadStatus::invalid;
    }
    const auto spatial = spatialFromTree (tree);
    if (! spatial)
    {
        errorMessage = "Player state contains invalid spatial settings.";
        return ReadStatus::invalid;
    }
    auto paths = ListeningContextStore::pathPresetsFromTree (tree);
    if (! paths)
    {
        errorMessage = "Player state contains invalid or duplicate motion paths.";
        return ReadStatus::invalid;
    }
    ConsoleState console;
    if (tree.hasProperty ("consoleSchemaVersion") || tree.getChildWithName ("Console").isValid())
    {
        const auto result = ConsoleSerialization::read (tree, monitor->layout, console);
        if (result.failed())
        {
            errorMessage = result.getErrorMessage();
            return ReadStatus::invalid;
        }
    }

    std::vector<OutputChannelCalibration> calibration;
    HeadphoneEqualizers headphones;
    if (! restoreCalibration (tree, calibration, headphones))
    {
        errorMessage = "Player state contains invalid output calibration.";
        return ReadStatus::invalid;
    }

    std::vector<MusicDirectory> musicDirectories;
    if (! restoreMusicDirectories (tree, musicDirectories))
    {
        errorMessage = "Player state contains invalid or duplicate music directories.";
        return ReadStatus::invalid;
    }

    if (schemaVersion >= 12 || tree.getChildWithName ("MusicLibrary").isValid())
    {
        MusicLibrary library;
        bool valid = restoreLibrary (tree, library) && tree.getChildWithName (playlistType).isValid();
        std::unordered_set<std::string> queueIds;
        for (const auto entry : tree.getChildWithName (playlistType))
        {
            const auto id = entry.getProperty (idProperty).toString();
            valid = valid && entry.hasType (trackType) && id.isNotEmpty()
                  && queueIds.insert (id.toStdString()).second
                  && library.getTrack (entry.getProperty ("libraryId").toString()) != nullptr;
        }
        if (! valid)
        {
            errorMessage = "Player state contains invalid library identities or playlist references.";
            return ReadStatus::invalid;
        }
    }

    if (destination != nullptr || ! tree.getChildWithName ("MusicLibrary").isValid())
    {
        auto restored = restoreSession (tree, std::move (console), *monitor, *spatial, std::move (*paths));
        if (! restored)
        {
            errorMessage = "Could not migrate the saved session and playlist.";
            return ReadStatus::invalid;
        }
        if (destination != nullptr) *destination = std::move (*restored);
    }
    return ReadStatus::loaded;
}
} // namespace

void AudioDevicePreferences::rememberOutputRoute (AudioOutputRoute route)
{
    const auto found = std::find_if (outputRoutes.begin(), outputRoutes.end(), [&] (const auto& entry)
        { return entry.deviceIdentifier == route.deviceIdentifier && entry.layout == route.layout; });
    if (found == outputRoutes.end()) outputRoutes.push_back (std::move (route));
    else *found = std::move (route);
}

juce::ValueTree AppStateStore::toValueTree (const PlayerAppState& state)
{
    juce::ValueTree root (appStateType);
    root.setProperty (schemaVersionProperty, currentSchemaVersion, nullptr);
    juce::ValueTree directories ("PluginDirectories");
    for (const auto& path : state.customVst3Directories)
    {
        juce::ValueTree directory ("Directory");
        directory.setProperty (pathProperty, path, nullptr);
        directories.appendChild (directory, nullptr);
    }
    root.appendChild (directories, nullptr);
    juce::ValueTree musicDirectories ("MusicDirectories");
    for (const auto& rootDirectory : state.musicDirectories)
    {
        juce::ValueTree directory ("Directory");
        directory.setProperty (idProperty, rootDirectory.id, nullptr);
        directory.setProperty (pathProperty, rootDirectory.folder.getFullPathName(), nullptr);
        directory.setProperty ("automatic", rootDirectory.automatic, nullptr);
        for (const auto& pattern : rootDirectory.exclusions)
        {
            juce::ValueTree rule ("Exclude");
            rule.setProperty ("pattern", pattern, nullptr);
            directory.appendChild (rule, nullptr);
        }
        musicDirectories.appendChild (directory, nullptr);
    }
    root.appendChild (musicDirectories, nullptr);
    juce::ValueTree routes ("OutputRoutes");
    for (const auto& route : state.audioDevice.outputRoutes)
    {
        juce::ValueTree entry ("Route");
        entry.setProperty ("device", route.deviceIdentifier, nullptr);
        entry.setProperty ("layout", toString (route.layout), nullptr);
        for (const auto port : route.channels)
        {
            juce::ValueTree channel ("Channel");
            channel.setProperty ("port", port, nullptr);
            entry.appendChild (channel, nullptr);
        }
        routes.appendChild (entry, nullptr);
    }
    root.appendChild (routes, nullptr);
    juce::ValueTree formats ("PluginFormats");
    formats.setProperty ("vst3", state.pluginFormats.vst3, nullptr);
    formats.setProperty ("audioUnit", state.pluginFormats.audioUnit, nullptr);
    root.appendChild (formats, nullptr);
    root.setProperty ("pluginIsolationEnabled", state.pluginIsolationEnabled, nullptr);
    root.setProperty ("pluginReconfigurationMode",
                      state.pluginReconfigurationMode == PluginReconfigurationMode::temporaryDry
                          ? "temporaryDry" : "fadeToSilence", nullptr);
    root.setProperty (volumeProperty, state.volume, nullptr);
    root.setProperty (systemPlaybackProperty, state.systemPlaybackEnabled, nullptr);
    root.setProperty ("loudnessMode", static_cast<int> (state.loudness.mode), nullptr);
    root.setProperty ("loudnessTarget", state.loudness.targetLufs, nullptr);
    root.setProperty ("loudnessPreventClipping", state.loudness.preventClipping, nullptr);
    root.setProperty (playbackPositionProperty,
                      finiteNonNegative (state.playbackPositionSeconds), nullptr);
    root.setProperty (outputLayoutProperty, toString (state.outputLayout), nullptr);
    root.setProperty ("monitorMode", monitorModeId (state.monitorMode), nullptr);
    root.setProperty ("beforeMixReturnLayout", toString (state.beforeMixReturnLayout), nullptr);
    root.setProperty ("beforeMixReturnMonitor", monitorModeId (state.beforeMixReturnMonitor), nullptr);
    root.appendChild (spatialToTree (state.spatial), nullptr);
    ListeningContextStore::appendPathPresets (root, state.spatialPathPresets);
    juce::ValueTree channelMix ("OutputChannelMix");
    for (const auto& mix : state.outputChannelMix)
    {
        juce::ValueTree channel ("Channel");
        channel.setProperty ("type", static_cast<int> (mix.channel), nullptr);
        channel.setProperty ("gain", mix.gain, nullptr);
        channel.setProperty ("muted", mix.muted, nullptr);
        channel.setProperty ("solo", mix.solo, nullptr);
        channelMix.appendChild (channel, nullptr);
    }
    root.appendChild (channelMix, nullptr);
    juce::ValueTree calibration ("OutputCalibration");
    for (const auto& value : state.outputCalibration)
        calibration.appendChild (OutputCalibrationSerialization::toValueTree (value), nullptr);
    root.appendChild (calibration, nullptr);
    juce::ValueTree device ("AudioDevice");
    ListeningContextStore::writePolicy (device, state.audioDevice.policy);
    for (const auto& [id, eq] : state.headphoneEqualizers)
    {
        juce::ValueTree entry ("HeadphoneEQ", { { "uid", id } });
        entry.appendChild (OutputCalibrationSerialization::equalizerToValueTree (eq), nullptr);
        device.appendChild (entry, nullptr);
    }
    for (const auto& profile : state.audioDevice.profiles)
        device.appendChild ({ "Profile", { { "uid", profile.identifier }, { "preset", profile.presetId },
            { "volume", profile.volume }, { "trackHead", profile.trackHead } } }, nullptr);
    device.setProperty ("name", state.audioDevice.outputDeviceName, nullptr);
    device.setProperty ("followsSystemDefault", state.audioDevice.followsSystemDefault, nullptr);
    device.setProperty (sampleRateProperty,
                        finiteNonNegative (state.audioDevice.sampleRate), nullptr);
    device.setProperty ("bufferSize", juce::jmax (0, state.audioDevice.bufferSize), nullptr);
    root.appendChild (device, nullptr);
    for (const auto& [target, presetId] : state.listeningProfiles)
        root.appendChild ({ "ListeningProfile", { { "target", target }, { "preset", presetId } } }, nullptr);
    root.setProperty (workspaceModeProperty, toString (state.workspaceMode), nullptr);
    root.setProperty ("preferredListeningView", juce::String (listeningViewName (state.preferredListeningView).data()), nullptr);
    root.setProperty ("darkAppearance", state.darkAppearance, nullptr);
    root.setProperty ("compactCollection", state.compactCollection, nullptr);
    root.setProperty ("appearanceMode", state.appearanceMode == AppearanceMode::system ? "system"
        : state.darkAppearance ? "dark" : "light", nullptr);
    root.appendChild (storeVisualiserWorkspace (state.visualiserWorkspace), nullptr);
    root.appendChild (state.desktopLyrics.toTree(), nullptr);
    juce::ValueTree transition ("SongTransition");
    const auto transitionSettings = state.songTransition.sanitised();
    transition.setProperty ("mode", static_cast<int> (transitionSettings.mode), nullptr);
    transition.setProperty ("overlapSeconds", transitionSettings.overlapSeconds, nullptr);
    transition.setProperty ("maximumTempoChangePercent", transitionSettings.maximumTempoChangePercent, nullptr);
    root.appendChild (transition, nullptr);
    root.setProperty ("themeAccent", state.themeAccent.toDisplayString (false), nullptr);
    root.setProperty ("artworkCover3D", state.artworkPreferences.cover3D, nullptr);
    root.setProperty ("artworkVinyl3D", state.artworkPreferences.vinyl.threeDimensional, nullptr);
    root.setProperty ("artworkVinylShowCover", state.artworkPreferences.vinyl.showCover, nullptr);
    root.setProperty ("artworkTape3D", state.artworkPreferences.tape.threeDimensional, nullptr);
    root.setProperty ("artworkTapeShowCover", state.artworkPreferences.tape.showCover, nullptr);
    juce::ValueTree source ("SourceEffects");
    source.setProperty ("deck", state.sourceEffects.selected == SourceDeck::tape ? "tape" : "vinyl", nullptr);
    source.setProperty ("enabled", state.sourceEffects.enabled, nullptr);
    source.setProperty ("used", state.sourceEffectsUsed || state.sourceEffects.enabled, nullptr);
    source.setProperty ("vinyl45", state.sourceEffects.vinyl.fast, nullptr);
    source.setProperty ("vinylLock", state.sourceEffects.vinyl.locked, nullptr);
    source.setProperty ("vinylPitch", state.sourceEffects.vinyl.pitch, nullptr);
    source.setProperty ("tapeSpeed", state.sourceEffects.tape.speed, nullptr);
    root.appendChild (source, nullptr);
    root.setProperty ("artworkStyle", state.artworkStyle == ArtworkStyle::tapeMachine ? "tapeMachine"
        : state.artworkStyle == ArtworkStyle::vinyl ? "vinyl" : "cover", nullptr);
    root.setProperty ("vuReferenceDb", normaliseVuReferenceDb (state.vuReferenceDb), nullptr);
    root.setProperty ("consoleVuTap", state.consoleVuTap == ConsoleVuTap::preFx ? "preFx"
                                      : state.consoleVuTap == ConsoleVuTap::preFader ? "preFader" : "postFader", nullptr);
    root.setProperty (activeSkinIdProperty, state.activeSkinId, nullptr);
    root.setProperty (activeSkinVersionProperty, state.activeSkinVersion, nullptr);
    if (state.developerSkinDirectory.isNotEmpty())
        root.setProperty (developerSkinDirectoryProperty,
                          state.developerSkinDirectory, nullptr);

    juce::ValueTree playlistTree (playlistType);
    playlistTree.setProperty (selectedIndexProperty, state.playlist.getSelectedIndex(), nullptr);
    if (const auto* selectedTrack = state.playlist.getSelectedTrack())
        playlistTree.setProperty (selectedTrackIdProperty, selectedTrack->id, nullptr);
    playlistTree.setProperty (shuffleProperty, state.playlist.isShuffleEnabled(), nullptr);
    playlistTree.setProperty (radioProperty, state.radioEnabled, nullptr);
    playlistTree.setProperty (repeatProperty, toString (state.playlist.getRepeatMode()), nullptr);

    auto library = state.library;
    std::unordered_set<std::string> retainedTracks;
    for (const auto& track : state.playlist.getTracks())
    {
        auto libraryId = track.libraryId;
        if (library.getTrack (libraryId) == nullptr)
            libraryId = library.upsertTrack (track);
        retainedTracks.insert (libraryId.toStdString());
        juce::ValueTree entry (trackType);
        entry.setProperty (idProperty, track.id, nullptr);
        entry.setProperty ("libraryId", libraryId, nullptr);
        if (track.sourcePlaylistId.isNotEmpty())
            entry.setProperty ("sourcePlaylistId", track.sourcePlaylistId, nullptr);
        playlistTree.appendChild (entry, nullptr);
    }
    juce::ValueTree libraryTree ("MusicLibrary");
    library.discardUnusedTracks (std::move (retainedTracks));
    juce::ValueTree history ("PlayHistory");
    for (const auto& entry : library.getPlayHistory())
    {
        juce::ValueTree play ("Play");
        play.setProperty (idProperty, entry.id, nullptr);
        play.setProperty ("trackId", entry.trackId, nullptr);
        play.setProperty ("playedAtMs", entry.playedAtMs, nullptr);
        if (entry.sourcePlaylistId.isNotEmpty())
            play.setProperty ("sourcePlaylistId", entry.sourcePlaylistId, nullptr);
        history.appendChild (play, nullptr);
    }
    libraryTree.appendChild (history, nullptr);
    juce::ValueTree tracksTree ("Tracks");
    for (const auto& track : library.getTracks())
        tracksTree.appendChild (trackToTree (track), nullptr);
    libraryTree.appendChild (tracksTree, nullptr);
    juce::ValueTree savedPlaylists ("SavedPlaylists");
    for (const auto& playlist : library.getPlaylists())
    {
        juce::ValueTree saved ("SavedPlaylist");
        saved.setProperty (idProperty, playlist.id, nullptr);
        saved.setProperty ("name", playlist.name, nullptr);
        if (playlist.usesImportedQueueName) saved.setProperty ("usesImportedQueueName", true, nullptr);
        saved.setProperty (artworkCacheKeyProperty, playlist.artworkCacheKey, nullptr);
        saved.setProperty ("createdAtMs", playlist.createdAtMs, nullptr);
        saved.setProperty ("updatedAtMs", playlist.updatedAtMs, nullptr);
        if (playlist.catalogSourceId.isNotEmpty())
        {
            saved.setProperty ("catalogSourceId", playlist.catalogSourceId, nullptr);
            saved.setProperty ("catalogProvider", playlist.catalogProvider, nullptr);
            saved.setProperty ("catalogPlaylistId", playlist.catalogPlaylistId, nullptr);
            if (playlist.catalogAccountBinding.isNotEmpty())
                saved.setProperty ("catalogAccountBinding", playlist.catalogAccountBinding, nullptr);
        }
        if (playlist.smartRules.has_value()) saved.appendChild (smartRulesToTree (*playlist.smartRules), nullptr);
        for (const auto& entry : playlist.entries)
        {
            juce::ValueTree child ("Entry");
            child.setProperty (idProperty, entry.id, nullptr);
            child.setProperty ("trackId", entry.trackId, nullptr);
            saved.appendChild (child, nullptr);
        }
        savedPlaylists.appendChild (saved, nullptr);
    }
    libraryTree.appendChild (savedPlaylists, nullptr);
    juce::ValueTree favourites ("Favourites");
    for (const auto& id : library.getFavouriteTrackIds())
    {
        juce::ValueTree favourite ("Favourite");
        favourite.setProperty ("trackId", id, nullptr);
        favourites.appendChild (favourite, nullptr);
    }
    libraryTree.appendChild (favourites, nullptr);
    root.appendChild (libraryTree, nullptr);
    root.setProperty ("libraryCollectionId", state.libraryCollectionId, nullptr);
    root.setProperty ("librarySearchQuery", state.librarySearchQuery, nullptr);

    root.appendChild (playlistTree, nullptr);

    if (state.console.channels.empty())
    {
        root.appendChild (EffectChainSerialization::toValueTree (state.effectChain), nullptr);
        ConsoleSerialization::appendTo (root, ConsoleSerialization::migrateLegacy (state.outputChannelMix,
                                                                                    state.effectChain, state.outputLayout));
    }
    else ConsoleSerialization::appendTo (root, state.console);
    return root;
}

namespace
{
std::optional<PlayerAppState> restoreSession (const juce::ValueTree& tree, ConsoleState console, SessionMonitor monitor,
                                              const Spatial::Settings& spatial, std::vector<SpatialPathPreset> paths)
{
    PlayerAppState state;
    if (! tree.hasType (appStateType))
        return {};

    if (! restoreMusicDirectories (tree, state.musicDirectories)) return {};

    for (const auto directory : tree.getChildWithName ("PluginDirectories"))
    {
        const auto path = directory.getProperty (pathProperty).toString();
        if (directory.hasType ("Directory") && juce::File::isAbsolutePath (path))
            state.customVst3Directories.addIfNotAlreadyThere (path);
    }
    for (const auto entry : tree.getChildWithName ("OutputRoutes"))
    {
        if (! entry.hasType ("Route")) continue;
        AudioOutputRoute route;
        route.deviceIdentifier = entry.getProperty ("device").toString();
        const auto layoutName = entry.getProperty ("layout").toString();
        route.layout = outputLayoutFromString (layoutName);
        if (route.deviceIdentifier.isEmpty() || toString (route.layout) != layoutName) continue;
        for (const auto channel : entry)
            if (channel.hasType ("Channel"))
                route.channels.push_back (static_cast<int> (channel.getProperty ("port", -1)));
        state.audioDevice.outputRoutes.push_back (std::move (route));
    }
    state.loudness.mode = static_cast<LoudnessMode> (juce::jlimit (0, 2, static_cast<int> (tree.getProperty ("loudnessMode", 0))));
    const auto target = static_cast<double> (tree.getProperty ("loudnessTarget", -18.0));
    state.loudness.targetLufs = std::isfinite (target) ? juce::jlimit (-30.0, -9.0, target) : -18.0;
    state.loudness.preventClipping = static_cast<bool> (tree.getProperty ("loudnessPreventClipping", true));
    state.volume = static_cast<double> (tree.getProperty (volumeProperty, state.volume));
    state.systemPlaybackEnabled = static_cast<bool> (tree.getProperty (systemPlaybackProperty, false));
    const auto formats = tree.getChildWithName ("PluginFormats");
    state.pluginFormats.vst3 = static_cast<bool> (formats.getProperty ("vst3", state.pluginFormats.vst3));
    state.pluginFormats.audioUnit = static_cast<bool> (formats.getProperty ("audioUnit", state.pluginFormats.audioUnit));
    state.pluginIsolationEnabled = static_cast<bool> (tree.getProperty ("pluginIsolationEnabled", false));
    const auto reconfigurationMode = tree.getProperty ("pluginReconfigurationMode");
    if (reconfigurationMode.isString() && reconfigurationMode.toString() == "temporaryDry")
        state.pluginReconfigurationMode = PluginReconfigurationMode::temporaryDry;
    state.playbackPositionSeconds = finiteNonNegative (static_cast<double> (
        tree.getProperty (playbackPositionProperty,
                          state.playbackPositionSeconds)));
    state.outputLayout = monitor.layout;
    state.monitorMode = ListeningContextStore::restoreMonitorMode (tree, monitor.layout, monitor.mode, spatial);
    state.beforeMixReturnLayout = monitor.returnLayout;
    state.beforeMixReturnMonitor = monitor.returnMonitor;
    state.spatial = spatial;
    state.spatialPathPresets = std::move (paths);
    restoreCalibration (tree, state.outputCalibration, state.headphoneEqualizers);
    for (const auto channel : tree.getChildWithName ("OutputChannelMix"))
    {
        if (! channel.hasType ("Channel")) continue;
        const OutputChannelMix mix {
            static_cast<juce::AudioChannelSet::ChannelType> (static_cast<int> (channel.getProperty ("type", 0))),
            static_cast<float> (channel.getProperty ("gain", 1.0)),
            static_cast<bool> (channel.getProperty ("muted", false)),
            static_cast<bool> (channel.getProperty ("solo", false)) };
        if (! isValidOutputChannelMix (mix)) continue;
        const auto found = std::find_if (state.outputChannelMix.begin(), state.outputChannelMix.end(),
            [&] (const auto& existing) { return existing.channel == mix.channel; });
        *found = mix;
    }
    const auto device = tree.getChildWithName ("AudioDevice");
    state.audioDevice.outputDeviceName = device.getProperty ("name").toString();
    state.audioDevice.followsSystemDefault = static_cast<bool> (device.getProperty (
        "followsSystemDefault", state.audioDevice.outputDeviceName.isEmpty()));
    state.audioDevice.sampleRate = finiteNonNegative (
        static_cast<double> (device.getProperty (sampleRateProperty, 0.0)));
    state.audioDevice.bufferSize = juce::jmax (0,
        static_cast<int> (device.getProperty ("bufferSize", 0)));
    if (device.hasProperty ("rateMode"))
        state.audioDevice.policy = ListeningContextStore::readPolicy (device).value_or (OutputPolicy {});
    else if (state.audioDevice.sampleRate > 0)
        state.audioDevice.policy.mode = SampleRateMode::fixed;
    for (const auto item : device)
    {
        if (! item.hasType ("Profile")) continue;
        DeviceProfile profile { item["uid"].toString(), item["preset"].toString() };
        if (profile.identifier.isNotEmpty() && profile.presetId.isNotEmpty()
            && OutputCalibrationSerialization::number (item["volume"], profile.volume)
            && profile.volume >= 0 && profile.volume <= 1
            && OutputCalibrationSerialization::boolean (item["trackHead"], profile.trackHead))
            state.audioDevice.profiles.push_back (std::move (profile));
    }
    for (const auto item : tree)
        if (item.hasType ("ListeningProfile"))
        {
            auto profileTarget = item["target"].toString(), preset = item["preset"].toString();
            if (profileTarget.isNotEmpty() && preset.isNotEmpty())
                state.listeningProfiles.emplace (std::move (profileTarget), std::move (preset));
        }
    state.darkAppearance = static_cast<bool> (tree.getProperty ("darkAppearance", false));
    state.compactCollection = static_cast<bool> (tree.getProperty ("compactCollection", false));
    const auto appearance = tree.getProperty ("appearanceMode", state.darkAppearance ? "dark" : "light").toString();
    state.appearanceMode = appearance == "system" ? AppearanceMode::system
        : appearance == "dark" ? AppearanceMode::dark : AppearanceMode::light;
    if (state.appearanceMode != AppearanceMode::system) state.darkAppearance = state.appearanceMode == AppearanceMode::dark;
    state.visualiserWorkspace = readVisualiserWorkspace (tree);
    state.desktopLyrics = DesktopLyricsPreferences::fromTree (tree.getChildWithName ("DesktopLyrics"));
    const auto transition = tree.getChildWithName ("SongTransition");
    state.songTransition.mode = static_cast<SongTransitionMode> (static_cast<int> (transition.getProperty ("mode", 0)));
    state.songTransition.overlapSeconds = transition.getProperty ("overlapSeconds", 5.0);
    state.songTransition.maximumTempoChangePercent = transition.getProperty ("maximumTempoChangePercent", 6.0);
    state.songTransition = state.songTransition.sanitised();
    const auto preferredView = tree.getProperty ("preferredListeningView").toString();
    for (size_t index = 0; index < listeningViewNames.size(); ++index)
        if (preferredView == listeningViewNames[index].data())
            state.preferredListeningView = static_cast<ListeningView> (index);
    state.artworkPreferences.cover3D = tree.getProperty ("artworkCover3D", state.artworkPreferences.cover3D);
    state.artworkPreferences.vinyl.threeDimensional = tree.getProperty ("artworkVinyl3D", state.artworkPreferences.vinyl.threeDimensional);
    state.artworkPreferences.vinyl.showCover = tree.getProperty ("artworkVinylShowCover", state.artworkPreferences.vinyl.showCover);
    state.artworkPreferences.tape.threeDimensional = tree.getProperty ("artworkTape3D", state.artworkPreferences.tape.threeDimensional);
    state.artworkPreferences.tape.showCover = tree.getProperty ("artworkTapeShowCover", state.artworkPreferences.tape.showCover);
    const auto artworkStyle = tree.getProperty ("artworkStyle").toString();
    state.artworkStyle = artworkStyle == "tapeMachine" ? ArtworkStyle::tapeMachine
        : artworkStyle == "vinyl" ? ArtworkStyle::vinyl : ArtworkStyle::cover;
    auto& effects = state.sourceEffects;
    if (const auto source = tree.getChildWithName ("SourceEffects"); source.isValid())
    {
        const auto deck = source.getProperty ("deck").toString();
        effects.selected = deck == "tape" ? SourceDeck::tape : SourceDeck::vinyl;
        effects.enabled = (deck == "vinyl" || deck == "tape") && static_cast<bool> (source.getProperty ("enabled", false));
        state.sourceEffectsUsed = source.getProperty ("used", false);
        effects.vinyl.fast = source.getProperty ("vinyl45", false);
        effects.vinyl.locked = source.getProperty ("vinylLock", false);
        effects.setTrim (SourceDeck::vinyl, source.getProperty ("vinylPitch", 0.));
        effects.setTrim (SourceDeck::tape, source.getProperty ("tapeSpeed", 0.));
    }
    else
    {
        // Older sessions stored only the speed-link switches, not the two speed values.
        const bool vinyl = tree.getProperty ("artworkVinylApplySpeed", false);
        const bool tape = tree.getProperty ("artworkTapeApplySpeed", false);
        effects.selected = tape && (! vinyl || state.artworkStyle == ArtworkStyle::tapeMachine)
            ? SourceDeck::tape : SourceDeck::vinyl;
        effects.enabled = vinyl || tape;
    }
    state.sourceEffectsUsed |= effects.enabled;
    state.vuReferenceDb = normaliseVuReferenceDb (static_cast<int> (tree.getProperty ("vuReferenceDb", defaultVuReferenceDb)));
    const auto vuTap = tree.getProperty ("consoleVuTap").toString();
    state.consoleVuTap = vuTap == "preFx" ? ConsoleVuTap::preFx
                       : vuTap == "preFader" ? ConsoleVuTap::preFader : ConsoleVuTap::postFader;
    const auto accent = tree.getProperty ("themeAccent").toString();
    if (accent.length() == 6 && accent.containsOnly ("0123456789abcdefABCDEF"))
        state.themeAccent = juce::Colour::fromString ("ff" + accent);
    state.workspaceMode = workspaceModeFromString (
        tree.getProperty (workspaceModeProperty, "listening").toString());
    state.activeSkinId = tree.getProperty (
        activeSkinIdProperty, "builtin.default").toString();
    if (state.activeSkinId.isEmpty()) state.activeSkinId = "builtin.default";
    state.activeSkinVersion = tree.getProperty (
        activeSkinVersionProperty, {}).toString();
    state.developerSkinDirectory = tree.getProperty (
        developerSkinDirectoryProperty, {}).toString();

    const auto hasLibrary = tree.getChildWithName ("MusicLibrary").isValid();
    if (hasLibrary && ! restoreLibrary (tree, state.library))
        return {};
    state.libraryCollectionId = tree.getProperty ("libraryCollectionId", "all").toString();
    state.librarySearchQuery = tree.getProperty ("librarySearchQuery").toString();
    const auto playlistTree = tree.getChildWithName (playlistType);
    std::vector<juce::String> migratedIds;
    if (playlistTree.isValid())
    {
        std::vector<TrackItem> queue;
        queue.reserve (static_cast<size_t> (playlistTree.getNumChildren()));
        for (const auto trackTree : playlistTree)
        {
            if (! trackTree.hasType (trackType)) return {};
            TrackItem track;
            if (hasLibrary)
            {
                const auto libraryId = trackTree.getProperty ("libraryId").toString();
                const auto* record = state.library.getTrack (libraryId);
                if (record == nullptr) return {};
                track = *record;
                track.id = trackTree.getProperty (idProperty).toString();
                track.libraryId = libraryId;
                track.sourcePlaylistId = trackTree.getProperty ("sourcePlaylistId").toString();
            }
            else
            {
                const bool remote = trackTree.getChildWithName ("Source").isValid();
                if (! remote && ! juce::File::isAbsolutePath (trackTree[pathProperty].toString())) return {};
                track = trackFromTree (trackTree);
                if (remote && track.source.identity().isEmpty()) return {};
                track.libraryId = state.library.upsertTrack (track);
                migratedIds.push_back (track.libraryId);
            }
            queue.push_back (std::move (track));
        }
        state.playlist.insertTracks (0, std::move (queue));

        const auto selectedTrackId = playlistTree.getProperty (selectedTrackIdProperty).toString();
        const auto selectedIndex = selectedTrackId.isNotEmpty()
                                       ? state.playlist.indexOfId (selectedTrackId)
                                       : static_cast<int> (playlistTree.getProperty (selectedIndexProperty, -1));
        state.playlist.selectTrack (selectedIndex);
        state.playlist.setRepeatMode (repeatModeFromString (
            playlistTree.getProperty (repeatProperty, "off").toString()));
        state.playlist.setShuffleEnabled (static_cast<bool> (
            playlistTree.getProperty (shuffleProperty, false)));
        state.radioEnabled = static_cast<bool> (playlistTree.getProperty (radioProperty, false));
    }

    if (! migratedIds.empty())
    {
        SavedPlaylist imported;
        imported.name = "Imported queue";
        imported.usesImportedQueueName = true;
        for (const auto& id : migratedIds) imported.entries.push_back ({ juce::Uuid().toString(), id });
        // Legacy queue files contain no playlist creation or modification timestamps.
        auto migratedTracks = state.library.getTracks();
        for (auto& track : migratedTracks) track.addedAtMs = 0;
        if (! state.library.restore (std::move (migratedTracks), { std::move (imported) },
                                     state.library.getFavouriteTrackIds())) return {};
    }

    state.effectChain = EffectChainSerialization::fromValueTree (tree.getChildWithName ("EffectChain"));
    if (tree.hasProperty ("consoleSchemaVersion") || tree.getChildWithName ("Console").isValid())
    {
        if (console.channels.empty() && ConsoleSerialization::read (tree, state.outputLayout, console).failed()) return {};
        state.console = std::move (console);
        if (! tree.getChildWithName ("EffectChain").isValid())
            state.effectChain = state.console.findChannel ("master")->inserts;
    }
    else state.console = ConsoleSerialization::migrateLegacy (state.outputChannelMix, state.effectChain, state.outputLayout);
    for (const auto& slot : state.effectChain.getSlots())
    {
        juce::String scopeError;
        if (! validateEffectScope (slot.scope, toAudioChannelSet (state.outputLayout), scopeError))
            state.effectChain.setAvailability (slot.id, false, scopeError);
    }

    return state;
}

}

PlayerAppState AppStateStore::fromValueTree (const juce::ValueTree& tree)
{
    const auto monitor = readSessionMonitor (tree);
    if (! monitor) return {};
    return restoreSession (tree, {}, *monitor,
                           spatialFromTree (tree).value_or (Spatial::Settings {}),
                           ListeningContextStore::pathPresetsFromTree (tree).value_or (std::vector<SpatialPathPreset> {}))
        .value_or (PlayerAppState {});
}

juce::File AppStateStore::backupFileFor (const juce::File& file)
{
    return file.getSiblingFile (file.getFileName() + ".bak");
}

bool AppStateStore::writeAtomically (const PlayerAppState& state,
                                     const juce::File& targetFile,
                                     juce::String& errorMessage)
{
    errorMessage.clear();

    const auto backup = backupFileFor (targetFile);
    juce::File preserve;
    if (targetFile.exists() || backup.exists())
    {
        const auto status = readStateFile (targetFile, errorMessage);
        if (status == ReadStatus::newerVersion) return false;
        if (status == ReadStatus::loaded)
        {
            if (backup.existsAsFile())
                if (const auto header = juce::XmlDocument (backup).getDocumentElement (true);
                    header && newerSchema (*header))
                {
                    errorMessage = "The session backup was created by a newer version of Moonwake.";
                    return false;
                }
            preserve = backup;
        }
        else
        {
            juce::String backupError;
            if (! backup.existsAsFile() || readStateFile (backup, backupError) != ReadStatus::loaded)
            {
                errorMessage = "Existing state was preserved. " + errorMessage;
                if (backupError.isNotEmpty()) errorMessage += " Backup recovery failed: " + backupError;
                return false;
            }
            if (targetFile.exists())
                preserve = targetFile.getParentDirectory().getNonexistentChildFile (targetFile.getFileName(), ".corrupt");
            errorMessage.clear();
        }
    }

    const auto parentDirectory = targetFile.getParentDirectory();
    if (! parentDirectory.isDirectory() && ! parentDirectory.createDirectory())
    {
        errorMessage = "Could not create state directory: " + parentDirectory.getFullPathName();
        return false;
    }

    if (! state.console.channels.empty())
    {
        const auto result = validateConsoleState (state.console, state.outputLayout);
        if (result.failed())
        {
            errorMessage = result.getErrorMessage();
            return false;
        }
    }
    if (state.spatial != Spatial::sanitise (state.spatial))
    {
        errorMessage = "Cannot save invalid spatial settings.";
        return false;
    }
    juce::TemporaryFile temporaryFile (targetFile);
    {
        const auto xml = toValueTree (state).createXml();
        if (! xml || ! xml->writeTo (temporaryFile.getFile()))
        {
            errorMessage = "Could not write temporary state file: " + temporaryFile.getFile().getFullPathName();
            return false;
        }
    }
    // Run the same migration and reference checks before committing the replacement.
    if (readStateFile (temporaryFile.getFile(), errorMessage) != ReadStatus::loaded) return false;
    if (preserve != juce::File {})
    {
        juce::TemporaryFile copy (preserve);
        if (! targetFile.copyFileTo (copy.getFile()) || ! copy.overwriteTargetFileWithTemporary())
        {
            errorMessage = "Could not preserve the previous session: " + preserve.getFullPathName();
            return false;
        }
    }

    if (! temporaryFile.overwriteTargetFileWithTemporary())
    {
        errorMessage = "Could not replace player state file: " + targetFile.getFullPathName();
        return false;
    }

    return true;
}

bool AppStateStore::readFromFile (const juce::File& sourceFile,
                                  PlayerAppState& state,
                                  juce::String& errorMessage)
{
    errorMessage.clear();
    return readStateFile (sourceFile, errorMessage, &state) == ReadStatus::loaded;
}

bool AppStateStore::readWithRecovery (const juce::File& file, PlayerAppState& state, juce::String& message)
{
    message.clear();
    const auto status = readStateFile (file, message, &state);
    if (status == ReadStatus::loaded) return true;
    const auto backup = backupFileFor (file);
    if (status == ReadStatus::newerVersion || ! backup.existsAsFile()) return false;

    juce::String backupError;
    if (! readFromFile (backup, state, backupError))
    {
        message += " Backup recovery failed: " + backupError;
        return false;
    }
    message = "Recovered the previous session from " + backup.getFullPathName() + ".\n" + message;
    return true;
}
