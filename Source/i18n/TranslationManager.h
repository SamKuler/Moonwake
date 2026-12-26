#pragma once

#include <juce_core/juce_core.h>
#include <functional>
#include <initializer_list>
#include <utility>

namespace juce { class Component; }

namespace I18n
{
enum class Language { system = 1, english, simplifiedChinese };
[[nodiscard]] Language fromTag (juce::String);
[[nodiscard]] const char* tag (Language);
[[nodiscard]] bool isChinese() noexcept;

// Change the language on the message thread, before creating windows or when the
// user selects a language. A system preference is resolved once per selection.
void setLanguage (Language, const juce::String& systemTag = juce::SystemStats::getDisplayLanguage());

// UI strings only. Never translate user metadata, persisted IDs or protocol names.
[[nodiscard]] juce::String tr (const juce::String& id);
// Existing sessions store these application-defined effect errors in English.
[[nodiscard]] juce::String effectError (const juce::String& stored);
using Argument = std::pair<juce::String, juce::String>;
[[nodiscard]] juce::String format (const juce::String& id, std::initializer_list<Argument> arguments);

// Runs now, then on every language change until owner is destroyed. Callbacks
// must only refresh presentation and must not emit control change notifications.
void bind (juce::Component& owner, std::function<void()> refresh);
}
