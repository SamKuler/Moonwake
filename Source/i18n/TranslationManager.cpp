#include "TranslationManager.h"
#include "LibraryDiagnostics.h"
#include "PluginDiagnostics.h"
#include <span>
#include "MoonwakeLanguages.h"
#include <juce_gui_basics/juce_gui_basics.h>
#include <array>
#include <map>
#include <mutex>
#include <vector>

namespace I18n
{
namespace
{
using Dictionary = std::map<juce::String, juce::String>;

// Load only the languages that are used. After publication, dictionaries stay
// immutable so background status formatting can safely finish during a switch.
const Dictionary& catalogue (Language language)
{
    struct Pack
    {
        std::once_flag loaded;
        Dictionary entries;
    };
    static std::array<Pack, std::size (languageOptions)> packs;
    auto& pack = packs.at (static_cast<size_t> (language) - 1);
    std::call_once (pack.loaded, [&]
    {
        using namespace MoonwakeLanguages;
        const auto suffix = "." + juce::String (tag (language)) + ".json";
        for (int i = 0; i < namedResourceListSize; ++i)
        {
            if (! juce::String (originalFilenames[i]).endsWith (suffix)) continue;
            int bytes = 0;
            const auto* data = getNamedResource (namedResourceList[i], bytes);
            const auto root = juce::JSON::parse (juce::String::fromUTF8 (data, bytes));
            const auto* entries = root.getDynamicObject();
            if (entries == nullptr)
            {
                jassertfalse;
                continue;
            }
            for (const auto& entry : entries->getProperties())
            {
                auto value = entry.value.toString();
                if (value.isNotEmpty()) pack.entries.emplace (entry.name.toString(), std::move (value));
            }
        }
    });
    return pack.entries;
}

// JUCE owns its standard controls and their English source strings. Keep their
// mappings separate from application text so equal English labels can diverge.
void installNativeMappings (Language language)
{
    if (language == Language::english)
    {
        juce::LocalisedStrings::setCurrentMappings (nullptr);
        return;
    }
    juce::String lines;
    for (const auto& [id, source] : catalogue (Language::english))
        if (id.startsWith ("native."))
            lines << juce::JSON::toString (source, true) << " = " << juce::JSON::toString (tr (id), true) << "\n";
    // JUCE's macOS menu translates the verb, appends the app name, then translates
    // the entire title again. Languages with a final verb need this second lookup.
    const auto applicationTitle = [&] (const juce::String& verb, const juce::String& title)
    {
        lines << juce::JSON::toString (verb + " Moonwake", true) << " = "
              << juce::JSON::toString (title, true) << "\n";
    };
    applicationTitle (tr ("native.hide"), tr ("native.hideApplication"));
    applicationTitle (tr ("native.quit"), tr ("native.quitApplication"));
    juce::LocalisedStrings::setCurrentMappings (new juce::LocalisedStrings (lines, false));
}

juce::String substitute (const juce::String& pattern, std::span<const Argument> arguments)
{
    // Parse the template only. A song title may itself contain "{count}".
    juce::String result;
    int start = 0;
    for (;;)
    {
        const auto left = pattern.indexOfChar (start, '{');
        if (left < 0) break;
        const auto right = pattern.indexOfChar (left + 1, '}');
        if (right < 0) break;
        const auto name = pattern.substring (left + 1, right);
        result += pattern.substring (start, left);
        const auto arg = std::find_if (arguments.begin(), arguments.end(), [&] (const auto& pair) { return pair.first == name; });
        result += arg != arguments.end() ? arg->second : pattern.substring (left, right + 1);
        start = right + 1;
    }
    return result + pattern.substring (start);
}

constexpr unsigned languageBit (Language language) { return 1u << static_cast<unsigned> (language); }
std::atomic<unsigned> usedLanguages { languageBit (Language::english) };
std::atomic<Language> active { Language::english };

// Components can disappear during a refresh (for example, when rebuilding a
// help topic list). Only invoke callbacks whose original owner is still alive.
struct Bindings final : juce::ComponentListener
{
    struct Entry
    {
        juce::Component::SafePointer<juce::Component> owner;
        std::function<void()> refresh;
    };
    std::vector<std::shared_ptr<Entry>> entries;

    void componentBeingDeleted (juce::Component& owner) override
    {
        std::erase_if (entries, [&] (const auto& entry) { return entry->owner == &owner; });
    }

    void update()
    {
        const auto snapshot = entries;
        for (const auto& entry : snapshot)
            if (entry->owner != nullptr) entry->refresh();
    }
};

Bindings& bindings()
{
    static Bindings instance;
    return instance;
}
}

juce::String LanguageOption::label() const
{
    return id == Language::system ? tr ("player.followSystem") : juce::String::fromUTF8 (nativeName);
}

Language fromTag (juce::String text)
{
    const auto code = text.trim().replaceCharacter ('_', '-').upToFirstOccurrenceOf (".", false, false);
    if (code.equalsIgnoreCase ("zh") || code.equalsIgnoreCase ("zh-CN") || code.equalsIgnoreCase ("zh-SG"))
        return Language::simplifiedChinese;

    for (const auto& option : languageOptions)
        if (option.id != Language::system
            && (code.equalsIgnoreCase (option.code) || code.startsWithIgnoreCase (juce::String (option.code) + "-")))
            return option.id;
    return Language::system;
}

const char* tag (Language language)
{
    for (const auto& option : languageOptions)
        if (option.id == language) return option.code;
    return "system";
}

Language currentLanguage() noexcept { return active.load(); }

void setLanguage (Language choice, const juce::String& systemTag)
{
    const auto resolved = choice == Language::system ? fromTag (systemTag) : choice;
    const auto supported = std::any_of (std::begin (languageOptions), std::end (languageOptions),
                                        [resolved] (const auto& option) { return option.id == resolved; });
    const auto next = supported && resolved != Language::system ? resolved : Language::english;
    if (currentLanguage() == next) return;
    static_cast<void> (catalogue (next));
    usedLanguages.fetch_or (languageBit (next));
    active.store (next);
    installNativeMappings (next);
    bindings().update();
}

juce::String tr (const juce::String& id)
{
    const auto language = currentLanguage();
    if (language != Language::english)
    {
        const auto& local = catalogue (language);
        if (auto it = local.find (id); it != local.end()) return it->second;
    }
    const auto& english = catalogue (Language::english);
    if (auto it = english.find (id); it != english.end()) return it->second;
    jassertfalse; // The build-time catalogue check should catch unknown IDs.
    return id;
}

namespace
{
// A diagnostic may outlive the language in which it was created. Only index
// application-owned messages, never arbitrary catalogue text or provider data.
// Stable English messages from helpers and old sessions remain valid on disk.
bool isDiagnostic (const juce::String& id)
{
    return id.startsWith ("status.diag.") || id.startsWith ("status.source.") || id.startsWith ("status.movie.")
        || id.startsWith ("library.config") || id.startsWith ("help.document.")
        || id.startsWith ("help.provider.") || id.startsWith ("help.systemLyrics.")
        || (id.startsWith ("status.remote.") && id != "status.remote.numberedSource" && id != "status.remote.playbackAndDetails")
        || id == "status.chooseAFaderLevelBetween60And6"
        || id == "player.theBackgroundStateWriterWasUnavailable"
        || id == "player.unableToUpdateOutputChannel" || id == "player.systemPlayerControlIsUnavailable"
        || id == "player.theSignalPathChangedReopenSignalPath" || id == "player.couldNotStartRestoringTheSavedLibrary"
        || id == "player.couldNotStartPlaylistExport" || id == "player.couldNotStartTheMusicImport"
        || id == "player.couldNotRemoveEffect" || id == "player.couldNotReorderEffect"
        || id == "player.waitForTheCurrentBackupSessionOr" || id == "player.theSavedSessionCouldNotBeOpened"
        || id == "player.checkingWorkspace" || id == "player.encryptingWorkspace"
        || id == "player.checkingBackup" || id == "player.encryptingBackup"
        || id == "player.workspaceExported" || id == "player.encryptedBackupExported"
        || id == "player.confirmFileReplacement" || id == "player.saveWithExtension"
        || id == "status.plugInStateMustBeCapturedOnThe" || id == "status.theEffectChainChangedWhileCapturingPlugIn"
        || id == "status.timedOutWhilePreparingPlugInsForState" || id == "status.aPlugInFailedWhileSerializingItsState"
        || id == "library.repeatedCollectionId"
        || id == "library.offlineCopyRemovedMessage" || id == "library.noNewWebDAVRecordingsToQueueMessage"
        || id == "library.webdavConnectionRemovedMessage" || id == "library.webdavConnectionSavedMessage"
        || id == "library.webDavAddressInvalid" || id == "library.webDavPasswordRequired" || id == "library.webDavLocationRequired"
        || id == "library.enterAConnectionNameMessage" || id == "library.unknownWebDAVConnectionMessage"
        || id == "library.chooseASupportedWebDAVAudioFileMessage" || id == "library.webDavCredentialRemovalError"
        || id == "library.chooseProviderPlayback" || id == "library.repeatedAlbumId" || id == "library.catalogueActionRequired"
        || id == "library.differentPlaylistReceived" || id == "library.musicSourceScriptsRequireMacOSMessage"
        || id == "library.playlistRefreshHint" || id == "library.accountNameUnavailableMessage"
        || id == "status.restoringPlugIn" || id == "status.speakerIsDormant"
        || id == "status.plugInIsNotInstalledOrTheCache" || id == "status.couldNotRestoreThePlugInSBypass"
        || id == "status.thePlugInFailedWhileRestoringItsStateMessage" || id == "status.plugInCouldNotBeRestored"
        || id == "status.insert.safeMode" || id == "status.insert.interrupted" || id == "status.insert.recoveryWriteFailed";
}

struct DiagnosticPattern
{
    struct Field { juce::String name, delimiter; };
    juce::String id, prefix;
    std::vector<Field> fields;
    int literalLength = 0;

    DiagnosticPattern (const juce::String& key, const juce::String& text)
        : id (key), prefix (text.upToFirstOccurrenceOf ("{", false, false)), literalLength (prefix.length())
    {
        for (int pos = prefix.length(); pos < text.length();)
        {
            const int end = text.indexOfChar (pos, '}');
            if (end < 0) break;
            const int next = text.indexOfChar (end + 1, '{');
            const auto delimiter = next < 0 ? text.substring (end + 1) : text.substring (end + 1, next);
            fields.push_back ({ text.substring (pos + 1, end), delimiter });
            literalLength += delimiter.length();
            if (next < 0) break;
            pos = next;
        }
    }

    bool match (const juce::String& text, std::vector<Argument>& arguments) const
    {
        if (! text.startsWith (prefix)) return false;
        int start = prefix.length();
        arguments.clear();
        for (const auto& field : fields)
        {
            const bool last = &field == &fields.back();
            if (last && ! text.endsWith (field.delimiter)) return false;
            auto end = last ? text.length() - field.delimiter.length() : text.indexOf (start, field.delimiter);
            if (! last && end >= start && field.name == "detail")
            {
                // A filename or device name may contain ": ". Search from the
                // right, stopping before any following rollback message.
                const auto& next = std::next (&field)->delimiter;
                const auto limit = next.isEmpty() ? text.length() : text.indexOf (end + field.delimiter.length(), next);
                if (limit < 0) return false;
                end = text.substring (0, limit).lastIndexOf (field.delimiter);
            }
            if (end < start || (end == start && field.name != "reason")) return false;
            const auto value = text.substring (start, end);
            if (field.name == "code" || field.name == "count" || field.name == "frames"
                || field.name == "retained" || field.name == "needed")
            {
                const auto digits = field.name == "code" && value.startsWithChar ('-') ? value.substring (1) : value;
                if (digits.isEmpty() || ! digits.containsOnly ("0123456789")) return false;
            }
            arguments.emplace_back (field.name, value);
            start = end + field.delimiter.length();
        }
        return start == text.length();
    }
};

struct DiagnosticIndex
{
    Dictionary exact;
    std::vector<DiagnosticPattern> patterns;

    explicit DiagnosticIndex (Language language)
    {
        for (const auto& [id, text] : catalogue (language))
        {
            if (! isDiagnostic (id)) continue;
            if (text.containsChar ('{')) patterns.emplace_back (id, text);
            else exact.emplace (text, id);
        }
        // A precise diagnostic always wins over a generic wrapper.
        std::stable_sort (patterns.begin(), patterns.end(), [] (const auto& a, const auto& b)
        {
            return a.literalLength > b.literalLength;
        });
    }
};

const DiagnosticIndex& diagnostics (Language language)
{
    struct Slot { std::once_flag loaded; std::unique_ptr<DiagnosticIndex> index; };
    static std::array<Slot, std::size (languageOptions)> slots;
    auto& slot = slots.at (static_cast<size_t> (language) - 1);
    std::call_once (slot.loaded, [&] { slot.index = std::make_unique<DiagnosticIndex> (language); });
    return *slot.index;
}

// AppStateStore and ListeningPresetStore append a second read error in English.
// A filename or a console strip name can itself contain the separator.
bool sessionReadFailure (const juce::String& text)
{
    const auto applicable = [] (const juce::String& id)
    {
        return id.startsWith ("status.diag.collectionState") || id.startsWith ("status.diag.collectionPreset")
            || id.startsWith ("status.diag.backup") || id.startsWith ("status.diag.pluginRoute")
            || id == "status.diag.pluginVirtualLimit" || id == "status.diag.pluginSendLimit" || id == "status.diag.pluginSendSettings";
    };
    const auto& index = diagnostics (Language::english);
    if (const auto match = index.exact.find (text); match != index.exact.end()) return applicable (match->second);
    std::vector<Argument> args;
    for (const auto& pattern : index.patterns)
        if (applicable (pattern.id) && pattern.match (text, args)) return true;
    return text.startsWith ("The selected speaker for ") && pluginDiagnostic (text).isNotEmpty();
}

juce::String renderDiagnostic (const juce::String& message, bool lyrics, int depth)
{
    if (message.isEmpty() || depth >= 4) return message;
    const auto visited = usedLanguages.load();
    if (visited == languageBit (Language::english)) return message;
    std::array<const DiagnosticIndex*, std::size (languageOptions)> indices {};
    size_t count = 0;
    for (const auto& option : languageOptions)
    {
        if ((visited & languageBit (option.id)) == 0) continue;
        const auto& index = diagnostics (option.id);
        if (const auto it = index.exact.find (message); it != index.exact.end()) return tr (it->second);
        indices[count++] = &index;
    }
    if (currentLanguage() != Language::english)
        if (const auto text = pluginDiagnostic (message); text.isNotEmpty()) return text;
    std::vector<Argument> arguments;
    for (size_t i = 0; i < count; ++i)
        for (const auto& pattern : indices[i]->patterns)
        {
            if (! lyrics && pattern.id == "help.provider.file") continue;
            if (! pattern.match (message, arguments)) continue;
            for (auto& [name, value] : arguments)
                if (name == "reason" || name == "error")
                    value = renderDiagnostic (value, lyrics, depth + 1);
            return substitute (tr (pattern.id), arguments);
        }
    return message;
}
}

juce::String diagnostic (const juce::String& message) { return renderDiagnostic (message, false, 0); }
juce::String lyricsError (const juce::String& message) { return renderDiagnostic (message, true, 0); }
juce::String mediaError (const juce::String& message) { return diagnostic (message); }

juce::String sessionDiagnostic (const juce::String& message)
{
    const juce::String marker = " Backup recovery failed: ";
    for (auto split = message.indexOf (marker); split > 0; split = message.indexOf (split + marker.length(), marker))
    {
        const auto backup = message.substring (split + marker.length());
        if (! sessionReadFailure (backup)) continue;
        const auto primary = message.substring (0, split);
        if (sessionReadFailure (primary))
            return diagnostic (primary) + " " + format ("status.diag.collectionStateRecovery", {{ "reason", diagnostic (backup) }});
    }
    return diagnostic (message);
}

juce::String effectError (const juce::String& stored)
{
    const auto& english = catalogue (Language::english);
    const auto prefix = english.find ("status.thePlugInFailedWhileRestoringItsState");
    if (prefix != english.end() && stored.startsWith (prefix->second))
        return tr (prefix->first) + diagnostic (stored.substring (prefix->second.length()));
    return diagnostic (stored);
}

juce::String format (const juce::String& id, std::initializer_list<Argument> arguments)
{
    return substitute (tr (id), arguments);
}

void bind (juce::Component& owner, std::function<void()> refresh)
{
    auto& registry = bindings();
    owner.addComponentListener (&registry);
    auto entry = std::make_shared<Bindings::Entry> (Bindings::Entry { &owner, std::move (refresh) });
    registry.entries.push_back (entry);
    entry->refresh();
}
}
