#include "SessionBackup.h"

#if JUCE_MAC
#include "AtomicTextFile.h"
#include "BoundedXml.h"
#include "ListeningPresetStore.h"
#include "app/ProductIdentity.h"
#include "i18n/LibraryDiagnostics.h"
#include "platform/StrictUtf8.h"

#include <juce_cryptography/juce_cryptography.h>
#include <AppleArchive/AppleArchive.h>
#include <fcntl.h>
#include <span>
#include <sys/stat.h>

namespace SessionBackup
{
namespace
{
using namespace juce;
using ArchiveStream = std::unique_ptr<AAByteStream_impl, decltype (&AAByteStreamClose)>;
using Context = std::unique_ptr<AEAContext_impl, decltype (&AEAContextDestroy)>;

constexpr auto profile = AEA_PROFILE__HKDF_SHA256_AESCTR_HMAC__SCRYPT__NONE;
constexpr size_t documentLimit = 128 * 1024 * 1024;
constexpr int nodeLimit = 1000000;
// A visualiser split can nest once per docked panel. Match XmlDocument's nesting limit.
constexpr int sessionDepthLimit = 256;
constexpr auto pendingName = "Pending Restore";
constexpr auto transactionName = "Restore In Progress";
constexpr auto stateName = "state.xml";
constexpr auto presetName = "presets.xml";
constexpr auto desktopName = "DesktopPreferences.xml";
constexpr auto stateBackupName = "state.xml.bak";
constexpr auto desktopBackupName = "DesktopPreferences.xml.bak";
constexpr std::array sessionFiles { stateName, presetName, desktopName, "presets.xml.bak", desktopBackupName, stateBackupName };
constexpr std::array workspaceFiles { stateName, desktopName, desktopBackupName, stateBackupName };
using FileSet = std::span<const char* const>;

struct RestoreSet
{
    Scope scope;
    const char* prefix;
    FileSet files;
};
constexpr RestoreSet sessionSet { Scope::session, "session:", sessionFiles };
constexpr RestoreSet workspaceSet { Scope::workspace, "workspace:", workspaceFiles };

RestoreSet restoreSet (const String& checksum)
{
    if (checksum.startsWith (workspaceSet.prefix)) return workspaceSet;
    if (checksum.startsWith (sessionSet.prefix)) return sessionSet;
    // Transactions prepared before sessions had a recovery copy covered five files.
    return { Scope::session, "", sessionSet.files.first (5) };
}

struct Documents
{
    explicit Documents (Scope scope)
        : signature (scope == Scope::session ? "MoonwakeBackup/1\n" : "MoonwakeWorkspace/1\n"),
          entries (scope == Scope::session ? 3u : 2u) {}
    std::string_view signature;
    std::vector<String> entries;
};

bool setPassword (AEAContext context, const String& password)
{
    // AppleArchive accepts a bounded password length. Use a fixed-size input to its scrypt KDF.
    const auto input = SHA256 (password.toRawUTF8(), password.getNumBytesAsUTF8()).getRawData();
    return context && AEAContextGetProfile (context) == profile
        && AEAContextSetPassword (context, static_cast<const uint8_t*> (input.getData()), input.getSize()) == 0;
}

bool encrypt (const File& file, const String& password, const Documents& documents)
{
    ArchiveStream output (AAFileStreamOpenWithPath (file.getFullPathName().toRawUTF8(),
                                                    O_CREAT | O_WRONLY | O_EXCL, 0600), AAByteStreamClose);
    Context context (AEAContextCreateWithProfile (profile), AEAContextDestroy);
    if (! output || ! setPassword (context.get(), password)) return false;
    ArchiveStream archive (AEAEncryptionOutputStreamOpen (output.get(), context.get(), 0, 1), AAByteStreamClose);
    const auto write = [&] (const void* data, size_t bytes)
    {
        return AAByteStreamWrite (archive.get(), data, bytes) == static_cast<ssize_t> (bytes);
    };
    if (! archive || ! write (documents.signature.data(), documents.signature.size())) return false;
    for (const auto& document : documents.entries)
    {
        const auto size = document.getNumBytesAsUTF8();
        const auto length = ByteOrder::swapIfBigEndian (static_cast<uint32_t> (size));
        if (! write (&length, sizeof length) || ! write (document.toRawUTF8(), size)) return false;
    }
    return AAByteStreamClose (archive.release()) == 0 && AAByteStreamClose (output.release()) == 0;
}

bool decrypt (const File& file, const String& password, Documents& documents)
{
    if (file.getSize() <= 0 || file.getSize() > static_cast<int64> (3 * documentLimit)) return false;
    ArchiveStream input (AAFileStreamOpenWithPath (file.getFullPathName().toRawUTF8(), O_RDONLY, 0), AAByteStreamClose);
    if (! input) return false;
    Context context (AEAContextCreateWithEncryptedStream (input.get()), AEAContextDestroy);
    if (! setPassword (context.get(), password)) return false;
    ArchiveStream archive (AEADecryptionInputStreamOpen (input.get(), context.get(), 0, 1), AAByteStreamClose);
    if (! archive || AEAContextGetContainerSize (context.get()) != static_cast<uint64_t> (file.getSize())) return false;
    const auto read = [&] (void* data, size_t bytes)
    {
        return AAByteStreamRead (archive.get(), data, bytes) == static_cast<ssize_t> (bytes);
    };
    std::string magic (documents.signature.size(), 0);
    if (! read (magic.data(), magic.size()) || magic != documents.signature) return false;
    for (auto& document : documents.entries)
    {
        uint32_t length = 0;
        if (! read (&length, sizeof length)) return false;
        length = ByteOrder::swapIfBigEndian (length);
        if (length == 0 || length > documentLimit) return false;
        std::string text (length, 0);
        if (! read (text.data(), length) || ! moonwake::isStrictUtf8 (text)) return false;
        document = String::fromUTF8 (text.data(), static_cast<int> (length));
        const bool session = &document == &documents.entries.front();
        if (! Moonwake::boundedXml (document, nodeLimit, session ? sessionDepthLimit : 16)) return false;
    }
    char extra;
    return AAByteStreamRead (archive.get(), &extra, 1) == 0 && AAByteStreamClose (archive.release()) == 0;
}

// Use the same allowlist on export and import. Device profiles, calibration, volume,
// local paths, the library and playback belong to the destination session.
void copyWorkspace (const PlayerAppState& from, PlayerAppState& to)
{
    to.workspaceMode = from.workspaceMode;
    to.preferredListeningView = from.preferredListeningView;
    to.visualiserWorkspace = from.visualiserWorkspace;
    to.desktopLyrics = from.desktopLyrics;
    to.darkAppearance = from.darkAppearance;
    to.appearanceMode = from.appearanceMode;
    to.artworkStyle = from.artworkStyle;
    to.artworkPreferences = from.artworkPreferences;
    to.themeAccent = from.themeAccent;
    to.activeSkinId = from.activeSkinId;
    to.activeSkinVersion = from.activeSkinVersion;
    to.pluginFormats = from.pluginFormats;
    to.pluginIsolationEnabled = from.pluginIsolationEnabled;
    to.pluginReconfigurationMode = from.pluginReconfigurationMode;
    to.console = from.console;
    to.effectChain = from.effectChain;
    to.vuReferenceDb = from.vuReferenceDb;
    to.consoleVuTap = from.consoleVuTap;
    to.outputChannelMix = from.outputChannelMix;
    to.outputLayout = from.outputLayout;
    to.monitorMode = from.monitorMode;
    to.beforeMixReturnLayout = from.beforeMixReturnLayout;
    to.beforeMixReturnMonitor = from.beforeMixReturnMonitor;
    to.spatial = from.spatial;
    to.spatialPathPresets = from.spatialPathPresets;
    to.sourceEffects = from.sourceEffects;
    to.sourceEffectsUsed = from.sourceEffectsUsed;
    to.loudness = from.loudness;
    to.songTransition = from.songTransition;
}

// Transform only local library paths. WebDAV paths and remote identities belong to their providers.
bool preparePortableState (ValueTree state, const File& home, bool importing)
{
    const auto localPath = [&] (ValueTree node)
    {
        const auto path = node["path"].toString();
        if (path.contains ("/../") || path.endsWith ("/..")) return false;
        if (importing && path.startsWith ("~/"))
            node.setProperty ("path", home.getFullPathName() + path.substring (1), nullptr);
        else if (! path.startsWithChar ('/')) return false;
        else if (! importing && path.startsWith (home.getFullPathName() + "/"))
            node.setProperty ("path", "~" + path.substring (home.getFullPathName().length()), nullptr);
        return true;
    };
    state.removeProperty ("developerSkinDirectory", nullptr);
    state.removeProperty ("librarySearchQuery", nullptr);
    state.setProperty ("systemPlayback", false, nullptr);
    if (auto directories = state.getChildWithName ("PluginDirectories"); directories.isValid())
        directories.removeAllChildren (nullptr);
    for (auto directory : state.getChildWithName ("MusicDirectories"))
        if (! localPath (directory)) return false;
    const auto library = state.getChildWithName ("MusicLibrary");
    for (auto track : library.getChildWithName ("Tracks"))
    {
        track.removeProperty ("artworkCacheKey", nullptr);
        track.removeProperty ("reservedEffectChainState", nullptr);
        if (auto source = track.getChildWithName ("Source"); source.isValid())
        {
            source.removeProperty ("artworkUrl", nullptr);
            source.removeProperty ("externalUrl", nullptr);
        }
        else
        {
            track.removeProperty ("fileIdentity", nullptr);
            if (! localPath (track)) return false;
        }
    }
    for (auto playlist : library.getChildWithName ("SavedPlaylists"))
        playlist.removeProperty ("artworkCacheKey", nullptr);
    return true;
}

bool renameDirectory (const File& from, const File& to)
{
    return ::renamex_np (from.getFullPathName().toRawUTF8(), to.getFullPathName().toRawUTF8(), RENAME_EXCL) == 0;
}

struct PrivateDirectory
{
    explicit PrivateDirectory (const File& root)
        : path (root.getChildFile ("." + Uuid().toString())),
          created (::mkdir (path.getFullPathName().toRawUTF8(), 0700) == 0) {}
    ~PrivateDirectory() { if (created) path.deleteRecursively(); }
    bool publish (const File& destination)
    {
        if (! created || ! renameDirectory (path, destination)) return false;
        created = false;
        return true;
    }
    File path;
    bool created;
};

Result prepareDocuments (const Documents& documents, const File& directory, const File& home, Scope scope)
{
    const auto xml = XmlDocument::parse (documents.entries.front());
    if (! xml || ! xml->hasTagName (MoonwakeIdentity::stateRootType) || xml->getIntAttribute ("schemaVersion") <= 0
        || ! xml->getChildByName ("MusicLibrary") || ! xml->getChildByName ("Playlist")
        || ! xml->getChildByName ("Console") || xml->getChildByName ("EffectChain"))
        return Result::fail ("The imported session is incomplete or unsupported.");
    auto tree = ValueTree::fromXml (*xml);
    if (! preparePortableState (tree, home, true))
        return Result::fail ("The selected file contains an invalid local music path.");

    const auto session = directory.getChildFile (stateName);
    const auto presets = directory.getChildFile (presetName);
    const auto desktop = directory.getChildFile (desktopName);
    if (! tree.createXml()->writeTo (session) || ! Moonwake::writeTextAtomically (desktop, documents.entries.back())
        || (scope == Scope::session && ! Moonwake::writeTextAtomically (presets, documents.entries[1])))
        return Result::fail ("Could not prepare the import. Check available disk space.");

    PlayerAppState candidate;
    String error;
    if (! AppStateStore::readFromFile (session, candidate, error)) return Result::fail (error);
    if (scope == Scope::session)
        if (auto valid = ListeningPresetStore::validateLibraryFile (presets); valid.failed()) return valid;
    if (! DesktopPreferences::read (desktop)) return Result::fail ("The imported desktop preferences are invalid.");
    if ((scope == Scope::session && ! presets.copyFileTo (ListeningPresetStore::backupFileFor (presets)))
        || ! desktop.copyFileTo (directory.getChildFile (desktopBackupName)))
        return Result::fail ("Could not prepare recovery copies of the imported settings.");
    return Result::ok();
}

Result mergeWorkspace (const File& pending, const File& root, const File& merged, const File& mergedDesktop,
                       String& recoveryNotice)
{
    PlayerAppState workspace, current;
    String error;
    if (! AppStateStore::readFromFile (pending.getChildFile (stateName), workspace, error)) return Result::fail (error);
    const auto file = root.getChildFile (stateName);
    if ((file.exists() || AppStateStore::backupFileFor (file).exists())
        && ! AppStateStore::readWithRecovery (file, current, recoveryNotice))
        return Result::fail (recoveryNotice);
    copyWorkspace (workspace, current);
    if (! AppStateStore::writeAtomically (current, merged, error)) return Result::fail (error);

    // Keep the destination's final language choice, even for older workspaces
    // that include one. Do not change the validated staging files or the originals.
    auto preferences = DesktopPreferences::read (pending.getChildFile (desktopName));
    if (! preferences) return Result::fail ("The imported desktop preferences are invalid.");
    preferences->language = I18n::Language::system;
    for (const auto* name : { desktopName, desktopBackupName })
    {
        const auto local = root.getChildFile (name);
        if (local.isSymbolicLink()) continue;
        if (const auto saved = DesktopPreferences::read (local))
        {
            preferences->language = saved->language;
            break;
        }
    }
    if (! Moonwake::writeTextAtomically (mergedDesktop, preferences->toXml().toString()))
        return Result::fail ("Could not save the merged desktop preferences.");
    return Result::ok();
}

String fingerprint (const File& directory, RestoreSet set, bool original = false)
{
    String result (set.prefix);
    for (const auto* name : set.files)
    {
        // The installed session and its recovery copy both come from the final, merged state.
        if (! original && std::string_view (name) == stateBackupName) continue;
        const auto file = directory.getChildFile (name);
        if (file.isSymbolicLink()) return {};
        if (original && ! file.exists()) { result += "-"; continue; }
        if (! file.existsAsFile() || (! original && (file.getSize() <= 0
            || file.getSize() > static_cast<int64> (documentLimit)))) return {};
        auto input = file.createInputStream();
        if (! input) return {};
        result += SHA256 (*input).toHexString();
        if (input->getStatus().failed()) return {};
    }
    return result;
}

bool installFiles (const File& source, const File& root, RestoreSet set, const File& replacementState = {},
                   const File& replacementDesktop = {})
{
    const bool rollback = replacementState == File {};
    for (const auto* name : set.files)
    {
        const auto entry = std::string_view (name);
        const bool useReplacement = ! rollback && (entry == stateName || entry == stateBackupName);
        const auto useDesktop = ! rollback && set.scope == Scope::workspace && (entry == desktopName || entry == desktopBackupName);
        const auto from = useReplacement ? replacementState : useDesktop ? replacementDesktop : source.getChildFile (name);
        const auto to = root.getChildFile (name);
        if (rollback && ! from.exists())
        {
            if (! to.deleteFile()) return false;
            continue;
        }
        TemporaryFile copy (to);
        if (! from.copyFileTo (copy.getFile()) || ! copy.overwriteTargetFileWithTemporary()) return false;
    }
    return true;
}

StartupResult finishTransaction (const File& root)
{
    const auto previous = root.getChildFile (transactionName);
    const auto pending = root.getChildFile (pendingName);
    const StartupResult interrupted { StartupResult::Status::interrupted, true, false };
    const auto checksum = previous.getChildFile ("checksum").loadFileAsString();
    const auto set = restoreSet (checksum);
    // Moving the validated folder inside the transaction commits all replacements together.
    if (previous.getChildFile ("Applied").isDirectory())
    {
        const auto retained = root.getNonexistentChildFile ("Before Restore", "");
        if (! renameDirectory (previous, retained)) return interrupted;
        retained.getChildFile ("Applied").deleteRecursively();
        return { set.scope == Scope::workspace ? StartupResult::Status::workspace : StartupResult::Status::backup,
                 false, true, retained.getFullPathName() };
    }

    const auto original = fingerprint (previous, set, true);
    const auto retired = root.getChildFile ("." + Uuid().toString());
    if (original.isEmpty() || original != checksum
        || ! installFiles (previous, root, set) || ! pending.deleteRecursively()
        || ! renameDirectory (previous, retired)) return interrupted;
    retired.deleteRecursively();
    return { StartupResult::Status::rolledBack, true };
}
}

juce::Result exportFile (const Snapshot& snapshot, const juce::File& destination,
                         const juce::String& password, const juce::File& home, Scope scope)
{
    if (password.length() < 8) return Result::fail ("Use at least eight characters for the export password.");
    PlayerAppState workspace;
    if (scope == Scope::workspace) copyWorkspace (snapshot.state, workspace);
    auto state = AppStateStore::toValueTree (scope == Scope::session ? snapshot.state : workspace);
    // The console already carries the master inserts in modern sessions.
    if (auto legacy = state.getChildWithName ("EffectChain"); legacy.isValid()) state.removeChild (legacy, nullptr);
    if (! preparePortableState (state, home, false)) return Result::fail ("A local music path is invalid.");
    Documents documents (scope);
    auto& session = documents.entries.front();
    session = state.createXml()->toString();
    String error;
    if (scope == Scope::session && ! ListeningPresetStore::serialize (snapshot.presets, documents.entries[1], error))
        return Result::fail (error);
    auto preferences = snapshot.desktop;
    preferences.lastCheck = 0;
    if (scope == Scope::workspace) preferences.language = I18n::Language::system;
    documents.entries.back() = preferences.toXml().toString();
    if (session.getNumBytesAsUTF8() > documentLimit || ! Moonwake::boundedXml (session, nodeLimit, sessionDepthLimit))
        return Result::fail ("The session exceeds the export size or XML structure limits.");

    return Moonwake::writeFileAtomically (destination, [&] (const File& staged)
    {
        return encrypt (staged, password, documents) ? Result::ok()
            : Result::fail ("Could not write the encrypted file. Check available disk space and permissions.");
    });
}

juce::Result stageImport (const juce::File& source, const juce::String& password,
                          const juce::File& root, const juce::File& home, Scope scope)
{
    Documents documents (scope);
    if (! decrypt (source, password, documents))
        return Result::fail (scope == Scope::workspace ? "Could not verify the workspace. Check the password and file."
                                                       : "Check the backup password and file. Moonwake could not verify this backup.");
    if (root.createDirectory().failed()) return Result::fail ("Could not create the settings folder.");
    PrivateDirectory staging (root);
    if (! staging.created) return Result::fail ("Could not create a private restore folder.");
    if (const auto prepared = prepareDocuments (documents, staging.path, home, scope); prepared.failed()) return prepared;
    const auto checksum = fingerprint (staging.path, scope == Scope::workspace ? workspaceSet : sessionSet);
    if (checksum.isEmpty() || ! Moonwake::writeTextAtomically (staging.path.getChildFile ("checksum"), checksum))
        return Result::fail ("Could not verify the files prepared for import.");
    if (! staging.publish (root.getChildFile (pendingName)))
        return Result::fail ("Could not prepare the import. Check permissions or restart Moonwake to finish a pending restore.");
    return Result::ok();
}

juce::String StartupResult::message() const
{
    juce::String text;
    switch (status)
    {
        case Status::none: return {};
        case Status::interrupted: return I18n::tr ("status.restoreInterrupted");
        case Status::workspace: text = I18n::format ("status.restoredWorkspace", {{"path", previousFolder}}); break;
        case Status::backup: text = I18n::format ("status.restoredBackup", {{"path", previousFolder}}); break;
        case Status::rolledBack: return I18n::tr ("status.restoreRolledBack");
        case Status::badFolder: return I18n::tr ("status.restoreBadFolder");
        case Status::changed: return I18n::tr ("status.restoreChanged");
        case Status::cancelled: text = I18n::tr ("status.restoreCancelled"); break;
        case Status::postponed: return I18n::tr ("status.restorePostponed");
    }
    if (diagnostic.isNotEmpty()) text += " " + I18n::sessionDiagnostic (diagnostic);
    return text;
}

StartupResult installPending (const juce::File& root)
{
    const auto pending = root.getChildFile (pendingName);
    const auto previous = root.getChildFile (transactionName);
    if (pending.isSymbolicLink() || previous.isSymbolicLink())
        return { StartupResult::Status::badFolder, true, false };
    if (previous.isDirectory()) return finishTransaction (root);
    if (! pending.isDirectory()) return {};

    const auto checksum = pending.getChildFile ("checksum").loadFileAsString();
    const auto staged = restoreSet (checksum);
    if (checksum.isEmpty() || checksum != fingerprint (pending, staged))
    {
        pending.deleteRecursively();
        return { StartupResult::Status::changed, true };
    }
    // The app can still save while an import is pending. Merge the final local session at launch.
    const auto set = staged.scope == Scope::workspace ? workspaceSet : sessionSet;
    TemporaryFile merged (pending.getChildFile (stateName));
    TemporaryFile mergedDesktop (pending.getChildFile (desktopName));
    String recoveryNotice;
    if (set.scope == Scope::workspace)
        if (const auto result = mergeWorkspace (pending, root, merged.getFile(), mergedDesktop.getFile(), recoveryNotice); result.failed())
        {
            pending.deleteRecursively();
            return { StartupResult::Status::cancelled, true, true, {}, result.getErrorMessage() };
        }
    PrivateDirectory original (root);
    const StartupResult preservationFailed { StartupResult::Status::postponed, true };
    if (! original.created) return preservationFailed;
    for (const auto* name : set.files)
    {
        const auto file = root.getChildFile (name);
        if (file.isSymbolicLink() || (file.exists() && (! file.existsAsFile()
            || ! file.copyFileTo (original.path.getChildFile (name))))) return preservationFailed;
    }
    const auto saved = fingerprint (original.path, set, true);
    if (saved.isEmpty() || ! Moonwake::writeTextAtomically (original.path.getChildFile ("checksum"), saved)
        || ! original.publish (previous)) return preservationFailed;
    const auto session = set.scope == Scope::workspace ? merged.getFile() : pending.getChildFile (stateName);
    if (installFiles (pending, root, set, session, mergedDesktop.getFile()))
        renameDirectory (pending, previous.getChildFile ("Applied"));
    auto result = finishTransaction (root);
    if (! result.failed) result.diagnostic = recoveryNotice;
    return result;
}
}
#endif
