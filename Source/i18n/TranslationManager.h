#pragma once

#include <juce_core/juce_core.h>
#include <functional>
#include <initializer_list>
#include <utility>

namespace juce { class Component; }

namespace I18n
{
enum class Language { system = 1, english, simplifiedChinese, japanese, korean, spanish, french };

struct LanguageOption
{
    Language id;
    const char* code;
    const char* nativeName;
    [[nodiscard]] juce::String label() const;
};

// Both the settings selector and the macOS menu use these IDs and endonyms.
// Only the system choice follows the current UI language.
inline constexpr LanguageOption languageOptions[] {
    { Language::system,            "system",  "" },
    { Language::english,           "en",      "English" },
    { Language::simplifiedChinese, "zh-Hans", "简体中文" },
    { Language::japanese,          "ja",      "日本語" },
    { Language::korean,            "ko",      "한국어" },
    { Language::spanish,           "es",      "Español" },
    { Language::french,            "fr",      "Français" }
};

[[nodiscard]] Language fromTag (juce::String);
[[nodiscard]] const char* tag (Language);
// The resolved language, never Language::system.
[[nodiscard]] Language currentLanguage() noexcept;

// Change the language on the message thread, before creating windows or when the
// user selects a language. A system preference is resolved once per selection.
void setLanguage (Language, const juce::String& systemTag = juce::SystemStats::getDisplayLanguage());

// UI strings only. Never translate user metadata, persisted IDs or protocol names.
[[nodiscard]] juce::String tr (const juce::String& id);
// Format host-owned diagnostics at display time. Do not pass ordinary data such
// as song titles through these functions. Unknown third-party text is preserved.
[[nodiscard]] juce::String diagnostic (const juce::String& message);
[[nodiscard]] juce::String lyricsError (const juce::String& message);
// Existing sessions store these application-defined effect errors in English.
[[nodiscard]] juce::String effectError (const juce::String& stored);
// Only known built-in diagnostics are translated. Preserve provider and OS details.
[[nodiscard]] juce::String mediaError (const juce::String& message);
using Argument = std::pair<juce::String, juce::String>;
[[nodiscard]] juce::String format (const juce::String& id, std::initializer_list<Argument> arguments);

// Runs now, then on every language change until owner is destroyed. Callbacks
// must only refresh presentation and must not emit control change notifications.
void bind (juce::Component& owner, std::function<void()> refresh);
}
