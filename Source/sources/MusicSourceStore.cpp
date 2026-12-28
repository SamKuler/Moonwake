#include "MusicSourceStore.h"
#include "SourceHttp.h"
#include "TrackSource.h"
#include "app/ProductPaths.h"

#include <juce_cryptography/juce_cryptography.h>
#include <unordered_set>
#if JUCE_MAC
 #include <fcntl.h>
 #include <unistd.h>
#endif

bool ImportedMusicSource::canRememberScriptUrl (const juce::String& url)
{
    return url.startsWithIgnoreCase ("https://") && SourceHttp::isHttpUrl (juce::URL::createWithoutParsing (url), false);
}

bool MusicSourceAccount::isValid() const
{
    if (clientId.length() > 256 || (((! adapted && ! usesWebsite()) || clientId.isNotEmpty()) && ! TrackSource::isValidIdentifier (clientId))
        || scope.length() > 512
        || serviceUrl.length() > 2048 || ! serviceUrl.startsWithIgnoreCase ("https://") || serviceUrl.endsWithChar ('/'))
        return false;
    for (const auto& token : juce::StringArray::fromTokens (scope, " ", {}))
        if (token.isEmpty() || ! token.containsOnly ("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_.~:/"))
            return false;

    if (! capabilities.isEmpty())
    {
        if (! capabilities.contains ("login") || ! capabilities.contains ("playlists") || ! capabilities.contains ("logout")
            || (website.likedPage.isNotEmpty() && ! capabilities.contains ("liked"))
            || (website.dailyPage.isNotEmpty() && ! capabilities.contains ("daily")))
            return false;
        juce::StringArray allowed { "login", "playlists", "logout" };
        if (adapted) allowed.add ("account");
        if (adapted || website.likedPage.isNotEmpty() || website.listClass.isNotEmpty()) allowed.add ("liked");
        if (adapted || website.dailyPage.isNotEmpty()) allowed.add ("daily");
        if (adapted) allowed.add ("recommendations");
        for (const auto& capability : capabilities)
        {
            const auto index = allowed.indexOf (capability);
            if (index < 0) return false;
            allowed.remove (index);
        }
    }

    // The host appends endpoint paths. Keep the service root unambiguous
    // across the manifest, the persisted configuration and the HTTP client.
    const auto address = serviceUrl.substring (8);
    const auto authority = address.upToFirstOccurrenceOf ("/", false, false);
    if (authority.isEmpty() || ! authority.containsOnly ("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-.[]:"))
        return false;
    const auto separator = authority.lastIndexOfChar (':');
    if (separator > authority.lastIndexOfChar (']'))
    {
        const auto port = authority.substring (separator + 1);
        if (port.length() > 5 || ! port.containsOnly ("0123456789") || port.getIntValue() < 1 || port.getIntValue() > 65535)
            return false;
    }
    for (const auto& part : juce::StringArray::fromTokens (address.fromFirstOccurrenceOf ("/", false, false), "/", {}))
        if (part == "." || part == ".." || ! TrackSource::isValidIdentifier (part)) return false;
    if (! SourceHttp::isHttpUrl (juce::URL::createWithoutParsing (serviceUrl), false)) return false;
    if (! usesWebsite()) return website == WebsitePlaylists {};
    const auto path = [] (const juce::String& s)
    {
        return s.startsWithChar ('/') && ! s.startsWith ("//") && s.length() <= 256
            && s.containsOnly ("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789/_.-#?=&~");
    };
    const auto routesValid = [&] (const juce::StringArray& routes)
    {
        if (routes.size() > 8) return false;
        for (const auto& route : routes)
            if (! path (route) || (! route.endsWithChar ('/') && ! route.endsWithChar ('=') && ! route.endsWithChar ('_')))
                return false;
        return true;
    };
    constexpr auto wordChars = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-";
    const bool alphanumeric = website.idFormat == "alphanumeric";
    if (adapted || clientId.isNotEmpty() || scope.isNotEmpty() || authority != address || ! path (website.page)
        || (website.routes.isEmpty() && website.listClass.isEmpty())
        || ! routesValid (website.routes) || ! routesValid (website.trackRoutes)
        || (website.idFormat.isNotEmpty() && ! alphanumeric)
        || website.idPrefix.length() > 64
        || (website.idPrefix.isNotEmpty() && ! TrackSource::isValidIdentifier (website.idPrefix))) return false;
    for (const auto& page : { website.libraryPage, website.dailyPage, website.likedPage, website.savedPage })
        if (page.isNotEmpty() && ! path (page)) return false;
    for (const auto& cssClass : { website.listClass, website.loginClass, website.loginButtonClass, website.scanButtonClass,
                                  website.loginPanelClass, website.libraryLinkClass, website.paginationClass })
        if (cssClass.length() > 64 || ! cssClass.containsOnly (wordChars)) return false;
    if (website.profileID.isNotEmpty())
    {
        const juce::Uuid profile (website.profileID);
        if (profile.isNull() || profile.toString() != website.profileID) return false;
    }
    std::unordered_set<std::string> ids;
    for (const auto& item : website.saved)
    {
        if (item.id == "web.daily" || item.id == "web.liked")
        {
            if (item.tracks.isEmpty() || (item.id == "web.daily" ? website.dailyPage : website.likedPage).isEmpty())
                return false;
        }
        else
        {
            const auto suffix = item.id.substring (website.idPrefix.length());
            if (! item.id.startsWith (website.idPrefix) || suffix.isEmpty() || suffix.length() > (alphanumeric ? 128 : 32)
                || ! suffix.containsOnly (alphanumeric ? wordChars : "0123456789") || suffix.containsOnly ("0"))
                return false;
        }
        if (! ids.insert (item.id.toStdString()).second || ! item.name.containsNonWhitespaceChars() || item.name.length() > 256
            || (item.category.isNotEmpty() && item.category != "Liked" && item.category != "Created"
                && item.category != "Saved" && item.category != "Daily picks")
            || (! item.tracks.isEmpty() && website.trackRoutes.isEmpty()) || item.tracks.size() > 10000) return false;
        for (const auto& track : item.tracks)
            if (track.isEmpty() || track.length() > 128 || ! track.containsOnly (wordChars)) return false;
    }
    return true;
}

namespace
{
constexpr int schemaVersion = 3, accountSchemaVersion = 4, adapterSchemaVersion = 5, websiteSchemaVersion = 6,
              websiteLibrarySchemaVersion = 7, capabilitiesSchemaVersion = 8, websitePanelSchemaVersion = 9;
constexpr int maxConfigBytes = 2 * 1024 * 1024;

int optionalAttributes (const juce::XmlElement& element, std::initializer_list<const char*> names)
{
    int count = 0;
    for (const auto* name : names)
        if (element.hasAttribute (name)) ++count;
    return count;
}

// Inactive extensions survive a WebDAV edit even in a build without the script runtime.
bool validDeclaration (const MusicSourceProvider& provider, MusicSourceProtocol protocol)
{
    return protocol == MusicSourceProtocol::moonwake1 && provider.actions.contains ("collections")
        && provider.actions.contains ("playlist")
        && (provider.account.website.trackRoutes.isEmpty() || provider.actions.contains ("details"))
        && provider.account.isValid();
}

juce::Result validate (const MusicSourceConfiguration& configuration)
{
    if (configuration.audioCacheBudget <= 0) return juce::Result::fail ("Choose a positive audio cache budget.");
    if (configuration.artworkCacheBudget < 0) return juce::Result::fail ("Choose a valid online cover limit.");
    if (configuration.preloadTracks < 0 || configuration.preloadTracks > 5 || configuration.preloadTracks == 4)
        return juce::Result::fail ("Choose 0, 1, 2, 3 or 5 tracks to preload.");
    std::unordered_set<std::string> ids;
    for (const auto& connection : configuration.webDavConnections)
    {
        if (! TrackSource::isValidIdentifier (connection.id) || ! ids.insert (connection.id.toStdString()).second
            || connection.name.trim().isEmpty() || WebDavClient::resourceUrl (connection, {}).isEmpty()
            || connection.username.containsChar (':')
            || (connection.credentialId.isNotEmpty() && ! TrackSource::isValidIdentifier (connection.credentialId))
            || (connection.username.isEmpty() != connection.credentialId.isEmpty()))
            return juce::Result::fail ("Invalid or duplicate WebDAV connection.");
    }

    ids.clear();
    for (const auto& source : configuration.importedSources)
    {
        if (source.id.isEmpty() || ! ids.insert (source.id.toStdString()).second
            || source.name.trim().isEmpty() || source.scriptFile == juce::File {} || source.digest.isEmpty())
            return juce::Result::fail ("Invalid or duplicate imported music source.");
        if (source.scriptUrl.isNotEmpty() && ! ImportedMusicSource::canRememberScriptUrl (source.scriptUrl))
            return juce::Result::fail ("Use a direct HTTPS script link without credentials, query or fragment for updates.");
        for (const auto& [provider, descriptor] : source.providers)
        {
            if (! TrackSource::isValidIdentifier (provider) || descriptor.name.trim().isEmpty()
                || descriptor.actions.isEmpty() || descriptor.actions.contains ({}) || descriptor.qualities.contains ({}))
                return juce::Result::fail ("Invalid imported music source capabilities.");
            if (descriptor.account != MusicSourceAccount {} && ! validDeclaration (descriptor, source.protocol))
                return juce::Result::fail ("Invalid music source account configuration.");
        }
    }
    return juce::Result::ok();
}
}

bool MusicSourceProvider::hasValidAccount (MusicSourceProtocol protocol) const
{
   #if JUCE_MAC && ! MOONWAKE_DISTRIBUTION_APPSTORE
    return validDeclaration (*this, protocol);
   #else
    juce::ignoreUnused (protocol);
    return false;
   #endif
}

MusicSourceStore::MusicSourceStore()
    : MusicSourceStore (ProductPaths::musicSourcesRoot().getChildFile ("sources.xml"))
{
}

MusicSourceStore::MusicSourceStore (juce::File configFile) : file (std::move (configFile)) {}

juce::Result MusicSourceStore::load (MusicSourceConfiguration& configuration, Revision* revision) const
{
    if (revision) *revision = {};
    if (! file.exists())
    {
        configuration = {};
        if (revision) revision->loaded = true;
        return juce::Result::ok();
    }
    juce::MemoryBlock bytes;
    if (! file.existsAsFile() || file.getSize() > maxConfigBytes
        || ! file.loadFileAsData (bytes) || bytes.getSize() > maxConfigBytes)
        return juce::Result::fail ("Could not read music source configuration.");
    // A valid prefix is not sufficient for a file we may later overwrite. JUCE
    // stops at a NUL in the input string and at the first complete XML element.
    const auto* data = static_cast<const juce::uint8*> (bytes.getData());
    const auto size = bytes.getSize();
    const bool utf16 = size >= 2 && (juce::CharPointer_UTF16::isByteOrderMarkBigEndian (data)
                                   || juce::CharPointer_UTF16::isByteOrderMarkLittleEndian (data));
    if (utf16 && size % 2 != 0) return juce::Result::fail ("Could not read music source configuration.");
    for (size_t i = 0; i < size; i += utf16 ? 2 : 1)
        if (data[i] == 0 && (! utf16 || data[i + 1] == 0))
            return juce::Result::fail ("Could not read music source configuration.");

    const auto content = juce::String::createStringFromData (data, static_cast<int> (size));
    const auto document = content.contains ("<!DOCTYPE") ? nullptr
        : juce::XmlDocument::parse ("<Document>" + content + "<End/></Document>");
    const auto* root = document != nullptr ? document->getFirstChildElement() : nullptr;
    if (root == nullptr || ! root->hasTagName ("MusicSources") || document->getNumChildElements() != 2
        || ! document->getChildElement (1)->hasTagName ("End"))
        return juce::Result::fail ("Unsupported music source configuration.");
    const auto version = root->getStringAttribute ("version").trim();
    if (version.isEmpty() || version.length() > 9 || ! version.containsOnly ("0123456789")
        || version.getIntValue() < 1 || version.getIntValue() > websitePanelSchemaVersion)
        return juce::Result::fail ("Unsupported music source configuration.");

    MusicSourceConfiguration restored;
    if (root->hasAttribute ("audioCacheBytes")) restored.audioCacheBudget = root->getStringAttribute ("audioCacheBytes").getLargeIntValue();
    restored.artworkCacheBudget = root->getStringAttribute ("artworkCacheBytes").getLargeIntValue();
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
            source.scriptUrl = entry->getStringAttribute ("scriptUrl");
            if (source.scriptUrl.isNotEmpty())
            {
                source.automaticUpdates = entry->getBoolAttribute ("automaticUpdates", false);
                source.lastUpdateCheckMs = entry->getStringAttribute ("lastUpdateCheckMs").getLargeIntValue();
                source.updateAvailable = entry->getBoolAttribute ("updateAvailable", false);
            }
            source.description = entry->getStringAttribute ("description");
            for (const auto* provider : entry->getChildIterator())
            {
                auto [position, inserted] = source.providers.try_emplace (provider->getStringAttribute ("id"));
                if (! provider->hasTagName ("Provider") || ! inserted)
                    return juce::Result::fail ("Invalid imported music source provider.");
                auto& descriptor = position->second;
                descriptor.name = legacy ? position->first : provider->getStringAttribute ("name");
                if (legacy) descriptor.actions.add ("resolve");
                for (const auto* field : provider->getChildIterator())
                {
                    if (! legacy && field->hasTagName ("Action"))
                    {
                        descriptor.actions.addIfNotAlreadyThere (field->getStringAttribute ("id"));
                        continue;
                    }
                    if (field->hasTagName ("Quality"))
                    {
                        descriptor.qualities.addIfNotAlreadyThere (field->getStringAttribute ("id"));
                        continue;
                    }
                    const bool declared = root->getIntAttribute ("version") >= capabilitiesSchemaVersion
                                       && field->hasAttribute ("capabilities");
                    if (root->getIntAttribute ("version") >= websiteSchemaVersion && field->hasTagName ("Website"))
                    {
                        const bool extended = root->getIntAttribute ("version") >= websiteLibrarySchemaVersion;
                        const auto panels = root->getIntAttribute ("version") >= websitePanelSchemaVersion
                            ? optionalAttributes (*field, { "loginButtonClass", "scanButtonClass", "loginPanelClass",
                                                            "libraryLinkClass", "paginationClass" }) : 0;
                        const auto extra = extended ? optionalAttributes (*field, { "libraryPage", "dailyPage", "likedPage", "savedPage",
                                                                                   "idFormat", "loginClass", "trackRoutes", "profileID" }) : 0;
                        if (descriptor.account.serviceUrl.isNotEmpty()
                            || field->getNumAttributes() != 4 + int (field->hasAttribute ("listClass")) + extra + panels + int (declared)
                            || field->getStringAttribute ("serviceUrl").isEmpty() || field->getStringAttribute ("page").isEmpty()
                            || ! field->hasAttribute ("idPrefix") || ! field->hasAttribute ("routes"))
                            return juce::Result::fail ("Invalid playlist website.");
                        descriptor.account.serviceUrl = field->getStringAttribute ("serviceUrl");
                        auto& web = descriptor.account.website;
                        web.page = field->getStringAttribute ("page");
                        web.idPrefix = field->getStringAttribute ("idPrefix");
                        web.listClass = field->getStringAttribute ("listClass");
                        web.routes = juce::StringArray::fromTokens (field->getStringAttribute ("routes"), "|", {});
                        web.libraryPage = field->getStringAttribute ("libraryPage");
                        web.dailyPage = field->getStringAttribute ("dailyPage");
                        web.likedPage = field->getStringAttribute ("likedPage");
                        web.savedPage = field->getStringAttribute ("savedPage");
                        web.idFormat = field->getStringAttribute ("idFormat");
                        web.loginClass = field->getStringAttribute ("loginClass");
                        web.loginButtonClass = field->getStringAttribute ("loginButtonClass");
                        web.scanButtonClass = field->getStringAttribute ("scanButtonClass");
                        web.loginPanelClass = field->getStringAttribute ("loginPanelClass");
                        web.libraryLinkClass = field->getStringAttribute ("libraryLinkClass");
                        web.paginationClass = field->getStringAttribute ("paginationClass");
                        web.profileID = field->getStringAttribute ("profileID");
                        web.trackRoutes = juce::StringArray::fromTokens (field->getStringAttribute ("trackRoutes"), "|", {});
                        for (const auto* row : field->getChildIterator())
                        {
                            const auto attributes = extended ? optionalAttributes (*row, { "category", "tracks" }) : 0;
                            if (! row->hasTagName ("Playlist") || row->getNumAttributes() != 2 + attributes || row->getFirstChildElement())
                                return juce::Result::fail ("Invalid website playlist.");
                            web.saved.push_back ({ row->getStringAttribute ("id"), row->getStringAttribute ("name"),
                                                   juce::StringArray::fromTokens (row->getStringAttribute ("tracks"), "|", {}),
                                                   row->getStringAttribute ("category") });
                        }
                    }
                    else if (root->getIntAttribute ("version") >= accountSchemaVersion && field->hasTagName ("Account"))
                    {
                        const bool adapted = root->getIntAttribute ("version") >= adapterSchemaVersion
                                          && field->getStringAttribute ("adapter") == "1";
                        if (descriptor.account.serviceUrl.isNotEmpty() || field->getFirstChildElement() != nullptr
                            || field->getNumAttributes() != (field->hasAttribute ("scope") ? 3 : 2) + int (adapted) + int (declared)
                            || field->getStringAttribute ("serviceUrl").isEmpty() || ! field->hasAttribute ("clientId"))
                            return juce::Result::fail ("Invalid music source account declaration.");
                        descriptor.account = { field->getStringAttribute ("serviceUrl"), field->getStringAttribute ("clientId"),
                                               field->getStringAttribute ("scope"), adapted };
                    }
                    else
                        return juce::Result::fail ("Invalid imported music source provider field.");
                    if (declared)
                    {
                        descriptor.account.capabilities = juce::StringArray::fromTokens (field->getStringAttribute ("capabilities"), "|", {});
                        if (descriptor.account.capabilities.isEmpty())
                            return juce::Result::fail ("Invalid account capabilities.");
                    }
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
    if (revision) *revision = { true, juce::SHA256 (bytes.getData(), bytes.getSize()).toHexString() };
    return juce::Result::ok();
}

juce::Result MusicSourceStore::save (const MusicSourceConfiguration& configuration, Revision* revision) const
{
    if (const auto valid = validate (configuration); valid.failed()) return valid;

    juce::XmlElement root ("MusicSources");
    root.setAttribute ("version", schemaVersion);
    root.setAttribute ("audioCacheBytes", juce::String (configuration.audioCacheBudget));
    root.setAttribute ("artworkCacheBytes", juce::String (configuration.artworkCacheBudget));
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
        if (source.scriptUrl.isNotEmpty())
        {
            entry->setAttribute ("scriptUrl", source.scriptUrl);
            entry->setAttribute ("automaticUpdates", source.automaticUpdates);
            entry->setAttribute ("lastUpdateCheckMs", juce::String (source.lastUpdateCheckMs));
            entry->setAttribute ("updateAvailable", source.updateAvailable);
        }
        for (const auto& [provider, descriptor] : source.providers)
        {
            auto* node = entry->createNewChildElement ("Provider");
            node->setAttribute ("id", provider);
            node->setAttribute ("name", descriptor.name);
            for (const auto& action : descriptor.actions)
                node->createNewChildElement ("Action")->setAttribute ("id", action);
            for (const auto& format : descriptor.qualities)
                node->createNewChildElement ("Quality")->setAttribute ("id", format);
            if (descriptor.account.serviceUrl.isEmpty()) continue;
            const auto& capabilities = descriptor.account.capabilities;
            const auto version = ! capabilities.isEmpty() ? capabilitiesSchemaVersion
                               : descriptor.account.usesWebsite() ? websiteLibrarySchemaVersion
                               : descriptor.account.adapted ? adapterSchemaVersion : accountSchemaVersion;
            root.setAttribute ("version", juce::jmax (root.getIntAttribute ("version"), version));
            auto* account = node->createNewChildElement (descriptor.account.usesWebsite() ? "Website" : "Account");
            account->setAttribute ("serviceUrl", descriptor.account.serviceUrl);
            if (! capabilities.isEmpty()) account->setAttribute ("capabilities", capabilities.joinIntoString ("|"));
            if (descriptor.account.usesWebsite())
            {
                const auto& web = descriptor.account.website;
                auto* website = account;
                website->setAttribute ("page", web.page);
                website->setAttribute ("idPrefix", web.idPrefix);
                if (web.listClass.isNotEmpty()) website->setAttribute ("listClass", web.listClass);
                website->setAttribute ("routes", web.routes.joinIntoString ("|"));
                if (web.libraryPage.isNotEmpty()) website->setAttribute ("libraryPage", web.libraryPage);
                if (web.dailyPage.isNotEmpty()) website->setAttribute ("dailyPage", web.dailyPage);
                if (web.likedPage.isNotEmpty()) website->setAttribute ("likedPage", web.likedPage);
                if (web.savedPage.isNotEmpty()) website->setAttribute ("savedPage", web.savedPage);
                if (web.idFormat.isNotEmpty()) website->setAttribute ("idFormat", web.idFormat);
                if (web.loginClass.isNotEmpty()) website->setAttribute ("loginClass", web.loginClass);
                if (web.loginButtonClass.isNotEmpty() || web.scanButtonClass.isNotEmpty() || web.loginPanelClass.isNotEmpty()
                    || web.libraryLinkClass.isNotEmpty() || web.paginationClass.isNotEmpty())
                    root.setAttribute ("version", websitePanelSchemaVersion);
                if (web.loginButtonClass.isNotEmpty()) website->setAttribute ("loginButtonClass", web.loginButtonClass);
                if (web.scanButtonClass.isNotEmpty()) website->setAttribute ("scanButtonClass", web.scanButtonClass);
                if (web.loginPanelClass.isNotEmpty()) website->setAttribute ("loginPanelClass", web.loginPanelClass);
                if (web.libraryLinkClass.isNotEmpty()) website->setAttribute ("libraryLinkClass", web.libraryLinkClass);
                if (web.paginationClass.isNotEmpty()) website->setAttribute ("paginationClass", web.paginationClass);
                if (web.profileID.isNotEmpty()) website->setAttribute ("profileID", web.profileID);
                if (! web.trackRoutes.isEmpty()) website->setAttribute ("trackRoutes", web.trackRoutes.joinIntoString ("|"));
                for (const auto& item : web.saved)
                {
                    auto* row = website->createNewChildElement ("Playlist");
                    row->setAttribute ("id", item.id);
                    row->setAttribute ("name", item.name);
                    if (item.category.isNotEmpty()) row->setAttribute ("category", item.category);
                    if (! item.tracks.isEmpty()) row->setAttribute ("tracks", item.tracks.joinIntoString ("|"));
                }
            }
            else
            {
                if (descriptor.account.adapted) account->setAttribute ("adapter", "1");
                account->setAttribute ("clientId", descriptor.account.clientId);
                if (descriptor.account.scope.isNotEmpty()) account->setAttribute ("scope", descriptor.account.scope);
            }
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
    // Serialize cooperating writers and check the bytes just before replacing the file.
    // Keep the digest of our staged data, even if an external restore follows the rename.
    const auto digest = revision ? juce::SHA256 (temporary.getFile()).toHexString() : juce::String {};
    static juce::CriticalSection writers;
    const juce::ScopedLock guard (writers);
    juce::InterProcessLock lock ("Moonwake.MusicSources." + juce::String::toHexString (file.getFullPathName().toLowerCase().hashCode64()));
    if (! lock.enter (0)) return juce::Result::fail ("Could not write music source configuration.");
    juce::ScopeGuard unlock { [&] { lock.exit(); } };
    MusicSourceConfiguration previous;
    Revision current;
    if (const auto result = load (previous, &current); result.failed())
        return juce::Result::fail ("Existing music source configuration was preserved. " + result.getErrorMessage());
    if (revision && *revision != current)
        return juce::Result::fail ("Music source settings changed on disk. Your changes weren't saved. Restart Moonwake to reload the settings.");
    // A retry would need a fresh check of the destination revision.
    if (! temporary.getFile().replaceFileIn (file))
        return juce::Result::fail ("Could not write music source configuration.");
    if (revision) *revision = { true, digest };
    return juce::Result::ok();
}
