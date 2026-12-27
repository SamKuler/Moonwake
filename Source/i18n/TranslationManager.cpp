#include "TranslationManager.h"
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
    juce::LocalisedStrings::setCurrentMappings (new juce::LocalisedStrings (lines, false));
}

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

juce::String effectError (const juce::String& stored)
{
    if (currentLanguage() == Language::english) return stored;
    const auto& english = catalogue (Language::english);
    for (const auto* id : { "status.restoringPlugIn", "status.speakerIsDormant",
                            "status.plugInIsNotInstalledOrTheCache", "status.couldNotRestoreThePlugInSBypass",
                            "status.thePlugInFailedWhileRestoringItsStateMessage", "status.plugInCouldNotBeRestored",
                            "status.insert.safeMode", "status.insert.interrupted", "status.insert.recoveryWriteFailed" })
        if (const auto it = english.find (id); it != english.end() && stored == it->second) return tr (id);
    const auto prefix = english.find ("status.thePlugInFailedWhileRestoringItsState");
    if (prefix != english.end() && stored.startsWith (prefix->second))
        return tr (prefix->first) + stored.substring (prefix->second.length());
    return stored;
}

juce::String mediaError (const juce::String& message)
{
    if (message.isEmpty() || currentLanguage() == Language::english) return message;

    // Helpers and decoders use stable English diagnostics. Keep comparisons and
    // IPC independent of the language selected in the player.
    struct Pattern
    {
        juce::String id, prefix, suffix;
        bool hasReason;
    };
    struct Messages
    {
        Dictionary ids;
        std::vector<Pattern> patterns;
    };
    static const auto messages = []
    {
        Messages result;
        for (const auto& [id, source] : catalogue (Language::english))
        {
            if (! id.startsWith ("status.source.") && ! id.startsWith ("status.movie.")
                && id != "status.remote.playbackCancelled") continue;
            if (! source.contains ("{code}"))
                result.ids.emplace (source, id);
            else
                result.patterns.push_back ({ id, source.upToFirstOccurrenceOf ("{code}", false, false),
                    source.fromFirstOccurrenceOf ("{code}", false, false).upToFirstOccurrenceOf ("{reason}", false, false),
                    source.endsWith ("{reason}") });
        }
        return result;
    }();
    const auto localise = [] (const juce::String& text)
    {
        const auto it = messages.ids.find (text);
        return it != messages.ids.end() ? tr (it->second) : text;
    };
    for (const auto& pattern : messages.patterns)
    {
        if (! message.startsWith (pattern.prefix)) continue;
        const auto start = pattern.prefix.length();
        const auto end = message.indexOf (start, pattern.suffix);
        if (end <= start || (! pattern.hasReason && end + pattern.suffix.length() != message.length())) continue;
        const auto code = message.substring (start, end);
        const auto digits = code.startsWithChar ('-') ? code.substring (1) : code;
        if (digits.isEmpty() || ! digits.containsOnly ("0123456789")) continue;
        if (pattern.hasReason)
            return format (pattern.id, { { "code", code }, { "reason", localise (message.substring (end + pattern.suffix.length())) } });
        return format (pattern.id, { { "code", code } });
    }
    return localise (message);
}

juce::String format (const juce::String& id, std::initializer_list<Argument> arguments)
{
    // Parse the template only. A song title may itself contain "{count}".
    const auto pattern = tr (id);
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

void bind (juce::Component& owner, std::function<void()> refresh)
{
    auto& registry = bindings();
    owner.addComponentListener (&registry);
    auto entry = std::make_shared<Bindings::Entry> (Bindings::Entry { &owner, std::move (refresh) });
    registry.entries.push_back (entry);
    entry->refresh();
}
}
