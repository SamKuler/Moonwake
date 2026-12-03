#include "MusicSourceStore.h"
#include "TrackSource.h"
#include "app/ProductPaths.h"

#include <unordered_set>
#if JUCE_MAC
 #include <fcntl.h>
 #include <unistd.h>
#endif

namespace
{
constexpr int schemaVersion = 3;
constexpr int maxConfigBytes = 2 * 1024 * 1024;

juce::Result validate (const MusicSourceConfiguration& configuration)
{
    if (configuration.audioCacheBudget <= 0) return juce::Result::fail ("Choose a positive audio cache budget.");
    if (configuration.preloadTracks < 0 || configuration.preloadTracks > 5 || configuration.preloadTracks == 4)
        return juce::Result::fail ("Choose 0, 1, 2, 3 or 5 tracks to preload.");
    std::unordered_set<std::string> ids;
    for (const auto& connection : configuration.webDavConnections)
    {
        if (! TrackSource::isValidIdentifier (connection.id) || ! ids.insert (connection.id.toStdString()).second
            || connection.name.trim().isEmpty() || WebDavClient::resourceUrl (connection, {}).isEmpty()
            || connection.username.containsChar (':')
            || (connection.username.isEmpty() != connection.credentialId.isEmpty()))
            return juce::Result::fail ("Invalid or duplicate WebDAV connection.");
    }

    ids.clear();
    for (const auto& source : configuration.importedSources)
    {
        if (source.id.isEmpty() || ! ids.insert (source.id.toStdString()).second
            || source.name.trim().isEmpty() || source.scriptFile == juce::File {} || source.digest.isEmpty())
            return juce::Result::fail ("Invalid or duplicate imported music source.");
        for (const auto& [provider, descriptor] : source.providers)
        {
            if (! TrackSource::isValidIdentifier (provider) || descriptor.name.trim().isEmpty()
                || descriptor.actions.isEmpty() || descriptor.actions.contains ({}) || descriptor.qualities.contains ({}))
                return juce::Result::fail ("Invalid imported music source capabilities.");
        }
    }
    return juce::Result::ok();
}
}

MusicSourceStore::MusicSourceStore()
    : MusicSourceStore (ProductPaths::musicSourcesRoot().getChildFile ("sources.xml"))
{
}

MusicSourceStore::MusicSourceStore (juce::File configFile) : file (std::move (configFile)) {}

juce::Result MusicSourceStore::load (MusicSourceConfiguration& configuration) const
{
    if (! file.exists())
    {
        configuration = {};
        return juce::Result::ok();
    }
    if (! file.existsAsFile() || file.getSize() > maxConfigBytes)
        return juce::Result::fail ("Could not read music source configuration.");
    const auto content = file.loadFileAsString();
    const auto root = content.contains ("<!DOCTYPE") ? nullptr : juce::XmlDocument::parse (content);
    if (root == nullptr || ! root->hasTagName ("MusicSources")
        || (root->getIntAttribute ("version") < 1 || root->getIntAttribute ("version") > schemaVersion))
        return juce::Result::fail ("Unsupported music source configuration.");

    MusicSourceConfiguration restored;
    if (root->hasAttribute ("audioCacheBytes")) restored.audioCacheBudget = root->getStringAttribute ("audioCacheBytes").getLargeIntValue();
    restored.cacheCurrentTrack = root->getBoolAttribute ("cacheCurrentTrack", true);
    restored.preloadTracks = root->getIntAttribute ("preloadTracks", 2);
    for (const auto* entry : root->getChildIterator())
    {
        if (entry->hasTagName ("Preference"))
        {
            const auto provider = entry->getStringAttribute ("provider");
            if (! TrackSource::isValidIdentifier (provider) || ! restored.preferences.emplace (provider,
                    MusicSourcePreference { entry->getStringAttribute ("catalog"), entry->getStringAttribute ("playback"),
                                            entry->getStringAttribute ("quality"), entry->getStringAttribute ("lyrics") }).second)
                return juce::Result::fail ("Invalid source preference.");
        }
        else if (entry->hasTagName ("WebDav"))
        {
            restored.webDavConnections.push_back ({
                entry->getStringAttribute ("id"), entry->getStringAttribute ("name"),
                entry->getStringAttribute ("baseUrl"), entry->getStringAttribute ("rootPath"),
                entry->getStringAttribute ("username"), entry->getStringAttribute ("credentialId")
            });
        }
        else if (entry->hasTagName ("ImportedSource"))
        {
            const auto scriptPath = entry->getStringAttribute ("scriptPath");
            if (! juce::File::isAbsolutePath (scriptPath))
                return juce::Result::fail ("Invalid imported source script path.");
            ImportedMusicSource source;
            source.id = entry->getStringAttribute ("id");
            source.name = entry->getStringAttribute ("name");
            source.author = entry->getStringAttribute ("author");
            source.version = entry->getStringAttribute ("version");
            source.scriptFile = juce::File (scriptPath);
            source.digest = entry->getStringAttribute ("digest");
            source.rollbackDigest = entry->getStringAttribute ("rollbackDigest");
            source.enabled = entry->getBoolAttribute ("enabled");
            source.allowInsecureHttp = entry->getBoolAttribute ("allowInsecureHttp", false);
            const bool legacy = root->getIntAttribute ("version") == 1;
            const auto protocol = entry->getStringAttribute ("protocol");
            if (! legacy && protocol != "moonwake1" && protocol != "lxDesktop")
                return juce::Result::fail ("Unsupported music source protocol.");
            source.protocol = legacy || protocol == "lxDesktop" ? MusicSourceProtocol::lxDesktop : MusicSourceProtocol::moonwake1;
            source.homepage = entry->getStringAttribute ("homepage");
            source.updateLog = entry->getStringAttribute ("updateLog").substring (0, 1024);
            source.updateUrl = entry->getStringAttribute ("updateUrl").substring (0, 1024);
            source.description = entry->getStringAttribute ("description");
            for (const auto* provider : entry->getChildIterator())
            {
                auto [position, inserted] = source.providers.try_emplace (provider->getStringAttribute ("id"));
                if (! provider->hasTagName ("Provider") || ! inserted)
                    return juce::Result::fail ("Invalid imported music source provider.");
                auto& descriptor = position->second;
                descriptor.name = legacy ? position->first : provider->getStringAttribute ("name");
                if (legacy) descriptor.actions.add ("resolve");
                for (const auto* quality : provider->getChildIterator())
                {
                    if (! legacy && quality->hasTagName ("Action"))
                        descriptor.actions.addIfNotAlreadyThere (quality->getStringAttribute ("id"));
                    else if (quality->hasTagName ("Quality"))
                        descriptor.qualities.addIfNotAlreadyThere (quality->getStringAttribute ("id"));
                    else
                        return juce::Result::fail ("Invalid imported music source quality.");
                }
            }
            restored.importedSources.push_back (std::move (source));
        }
        else
        {
            return juce::Result::fail ("Unsupported music source configuration entry.");
        }
    }
    if (const auto valid = validate (restored); valid.failed()) return valid;
    configuration = std::move (restored);
    return juce::Result::ok();
}

juce::Result MusicSourceStore::save (const MusicSourceConfiguration& configuration) const
{
    if (const auto valid = validate (configuration); valid.failed()) return valid;
    if (file.exists())
    {
        MusicSourceConfiguration previous;
        if (const auto current = load (previous); current.failed())
            return juce::Result::fail ("Existing music source configuration was preserved. " + current.getErrorMessage());
    }

    juce::XmlElement root ("MusicSources");
    root.setAttribute ("version", schemaVersion);
    root.setAttribute ("audioCacheBytes", juce::String (configuration.audioCacheBudget));
    root.setAttribute ("cacheCurrentTrack", configuration.cacheCurrentTrack);
    root.setAttribute ("preloadTracks", configuration.preloadTracks);
    for (const auto& [provider, preference] : configuration.preferences)
    {
        auto* entry = root.createNewChildElement ("Preference");
        entry->setAttribute ("provider", provider);
        entry->setAttribute ("catalog", preference.catalog);
        entry->setAttribute ("playback", preference.playback);
        entry->setAttribute ("quality", preference.quality);
        entry->setAttribute ("lyrics", preference.lyrics);
    }
    for (const auto& connection : configuration.webDavConnections)
    {
        auto* entry = root.createNewChildElement ("WebDav");
        entry->setAttribute ("id", connection.id);
        entry->setAttribute ("name", connection.name);
        entry->setAttribute ("baseUrl", connection.baseUrl);
        entry->setAttribute ("rootPath", connection.rootPath);
        entry->setAttribute ("username", connection.username);
        entry->setAttribute ("credentialId", connection.credentialId);
    }
    for (const auto& source : configuration.importedSources)
    {
        auto* entry = root.createNewChildElement ("ImportedSource");
        entry->setAttribute ("id", source.id);
        entry->setAttribute ("name", source.name);
        entry->setAttribute ("author", source.author);
        entry->setAttribute ("version", source.version);
        entry->setAttribute ("scriptPath", source.scriptFile.getFullPathName());
        entry->setAttribute ("digest", source.digest);
        entry->setAttribute ("rollbackDigest", source.rollbackDigest);
        entry->setAttribute ("enabled", source.enabled);
        entry->setAttribute ("allowInsecureHttp", source.allowInsecureHttp);
        entry->setAttribute ("protocol", source.protocol == MusicSourceProtocol::lxDesktop ? "lxDesktop" : "moonwake1");
        entry->setAttribute ("description", source.description);
        entry->setAttribute ("homepage", source.homepage);
        if (source.updateLog.isNotEmpty()) entry->setAttribute ("updateLog", source.updateLog);
        if (source.updateUrl.isNotEmpty()) entry->setAttribute ("updateUrl", source.updateUrl);
        for (const auto& [provider, descriptor] : source.providers)
        {
            auto* node = entry->createNewChildElement ("Provider");
            node->setAttribute ("id", provider);
            node->setAttribute ("name", descriptor.name);
            for (const auto& action : descriptor.actions)
                node->createNewChildElement ("Action")->setAttribute ("id", action);
            for (const auto& format : descriptor.qualities)
                node->createNewChildElement ("Quality")->setAttribute ("id", format);
        }
    }

    if (const auto directory = file.getParentDirectory().createDirectory(); directory.failed()) return directory;
    juce::TemporaryFile temporary (file);
   #if JUCE_MAC
    const auto descriptor = ::open (temporary.getFile().getFullPathName().toRawUTF8(), O_CREAT | O_EXCL | O_WRONLY | O_CLOEXEC, 0600);
    if (descriptor < 0) return juce::Result::fail ("Could not create a private source configuration file.");
    ::close (descriptor);
   #endif
    {
        juce::FileOutputStream stream (temporary.getFile());
        if (! stream.openedOk()) return juce::Result::fail ("Could not open the source configuration.");
        root.writeTo (stream);
        stream.flush();
        if (stream.getStatus().failed() || stream.getPosition() > maxConfigBytes)
            return juce::Result::fail ("Could not write music source configuration.");
    }
    if (! temporary.overwriteTargetFileWithTemporary())
        return juce::Result::fail ("Could not write music source configuration.");
    return juce::Result::ok();
}
