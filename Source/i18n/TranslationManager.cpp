#include "TranslationManager.h"
#include "MoonwakeLanguages.h"
#include <juce_gui_basics/juce_gui_basics.h>
#include <map>

namespace I18n
{
namespace
{
using Dictionary = std::map<juce::String, juce::String>;

struct Catalogue
{
    Dictionary english, chinese;

    Catalogue()
    {
        using namespace MoonwakeLanguages;
        for (int i = 0; i < namedResourceListSize; ++i)
        {
            int bytes = 0;
            const auto* data = getNamedResource (namedResourceList[i], bytes);
            const auto root = juce::JSON::parse (juce::String::fromUTF8 (data, bytes));
            const auto* entries = root.getDynamicObject();
            if (entries == nullptr)
            {
                jassertfalse;
                continue;
            }
            auto& target = juce::String (originalFilenames[i]).endsWith (".en.json") ? english : chinese;
            for (const auto& entry : entries->getProperties())
            {
                auto value = entry.value.toString();
                if (value.isNotEmpty()) target.emplace (entry.name.toString(), std::move (value));
            }
        }
    }
};

const Catalogue& catalogue()
{
    static const Catalogue instance;
    return instance;
}

// JUCE owns its standard controls and their English source strings. Keep their
// mappings separate from application text so equal English labels can diverge.
void installNativeMappings (bool chinese)
{
    if (! chinese)
    {
        juce::LocalisedStrings::setCurrentMappings (nullptr);
        return;
    }
    juce::String lines;
    for (const auto& [id, source] : catalogue().english)
        if (id.startsWith ("native."))
            lines << juce::JSON::toString (source, true) << " = " << juce::JSON::toString (tr (id), true) << "\n";
    juce::LocalisedStrings::setCurrentMappings (new juce::LocalisedStrings (lines, false));
}

std::atomic<bool> chineseActive { false };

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

Language fromTag (juce::String text)
{
    const auto code = text.trim().replaceCharacter ('_', '-').toLowerCase();
    if (code == "en" || code.startsWith ("en-")) return Language::english;
    if (code == "zh" || code == "zh-cn" || code == "zh-sg" || code == "zh-hans" || code.startsWith ("zh-hans-"))
        return Language::simplifiedChinese;
    return Language::system;
}

const char* tag (Language language)
{
    if (language == Language::simplifiedChinese) return "zh-Hans";
    if (language == Language::english) return "en";
    return "system";
}

bool isChinese() noexcept { return chineseActive.load (std::memory_order_relaxed); }

void setLanguage (Language choice, const juce::String& systemTag)
{
    const auto resolved = choice == Language::system ? fromTag (systemTag) : choice;
    const auto next = resolved == Language::simplifiedChinese;
    if (chineseActive.exchange (next) == next) return;
    installNativeMappings (next);
    bindings().update();
}

juce::String tr (const juce::String& id)
{
    const auto& entries = catalogue();
    if (isChinese())
        if (auto it = entries.chinese.find (id); it != entries.chinese.end()) return it->second;
    if (auto it = entries.english.find (id); it != entries.english.end()) return it->second;
    jassertfalse; // The build-time catalogue check should catch unknown IDs.
    return id;
}

juce::String effectError (const juce::String& stored)
{
    if (! isChinese()) return stored;
    const auto& english = catalogue().english;
    for (const auto* id : { "status.restoringPlugIn", "status.speakerIsDormant",
                            "status.plugInIsNotInstalledOrTheCache", "status.couldNotRestoreThePlugInSBypass",
                            "status.thePlugInFailedWhileRestoringItsStateMessage", "status.plugInCouldNotBeRestored" })
        if (const auto it = english.find (id); it != english.end() && stored == it->second) return tr (id);
    const auto prefix = english.find ("status.thePlugInFailedWhileRestoringItsState");
    if (prefix != english.end() && stored.startsWith (prefix->second))
        return tr (prefix->first) + stored.substring (prefix->second.length());
    return stored;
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
