#pragma once

#include "i18n/TranslationManager.h"
#include "library/SearchHistory.h"
#include "ui/SkinMenu.h"
#include <juce_gui_basics/juce_gui_basics.h>

class SearchHistoryEditor : public juce::TextEditor
{
public:
    SearchHistory* history = nullptr;
    juce::String historyScope;
    std::function<void (const SearchHistoryEntry&)> restore;
    std::function<void (const juce::Result&)> onHistoryEdited;
    std::function<juce::String (const SearchHistoryEntry&)> describe;

    [[nodiscard]] juce::String recentSearchesTitle() const { return I18n::format ("library.recentSearchesForScope", {{ "scope", scopeName() }}); }

    void record (SearchHistoryEntry entry)
    {
        if (history) report (history->remember (std::move (entry)));
    }

    void showHistory (juce::Component* anchor = nullptr)
    {
        if (! history || ! restore) return;
        juce::PopupMenu menu;
        populate (menu);
        SkinMenu::show (std::move (menu), juce::PopupMenu::Options().withTargetComponent (anchor ? anchor : this).withDeletionCheck (*this));
    }

    bool keyPressed (const juce::KeyPress& key) override
    {
        if (key == juce::KeyPress::downKey && history && restore)
        {
            showHistory();
            return true;
        }
        return juce::TextEditor::keyPressed (key);
    }

    void addPopupMenuItems (juce::PopupMenu& menu, const juce::MouseEvent* event) override
    {
        juce::TextEditor::addPopupMenuItems (menu, event);
        if (history && restore)
        {
            juce::PopupMenu submenu;
            populate (submenu);
            SkinMenu::subMenu (menu, "history", I18n::tr ("library.recentSearches"), std::move (submenu));
            SkinMenu::alignColumns (menu);
        }
    }
private:
    [[nodiscard]] juce::String scopeName() const
    {
        if (historyScope == "global") return I18n::tr ("library.scopeGlobal");
        if (historyScope == "online") return I18n::tr ("library.scopeOnline");
        if (historyScope == "queue") return I18n::tr ("library.scopeQueue");
        return I18n::tr ("library.scopeLibrary");
    }

    void report (const juce::Result& result)
    {
        if (onHistoryEdited) onHistoryEdited (result);
    }
    void populate (juce::PopupMenu& menu)
    {
        auto safe = juce::Component::SafePointer<SearchHistoryEditor> (this);
        bool hasEntries = false;
        menu.addSectionHeader (recentSearchesTitle());
        for (const auto& entry : history->entries())
        {
            if (entry.scope != historyScope) continue;
            hasEntries = true;
            auto name = entry.query;
            const auto context = describe ? describe (entry) : entry.filter;
            if (context.isNotEmpty()) name += "  (" + context + ")";
            menu.addItem (name, [safe, entry]
                { if (safe && safe->restore && safe->historyScope == entry.scope) safe->restore (entry); });
        }
        if (! hasEntries) menu.addItem (1, history->enabled() ? I18n::tr ("library.noSearchesYet") : I18n::tr ("library.recordingIsPaused"), false);
        menu.addSeparator();
        if (hasEntries)
        {
            SkinMenu::add (menu, "remove", I18n::format ("library.clearSearchesForScope", {{ "scope", scopeName() }}), [safe, scope = historyScope]
                { if (safe) safe->report (safe->history->clear (scope)); });
        }
        if (history->needsRepair())
            SkinMenu::add (menu, "reload", I18n::tr ("library.repairSearchHistory"), [safe]
                { if (safe) safe->report (safe->history->setEnabled (safe->history->enabled())); });
        else
        {
            const auto enabled = history->enabled();
            SkinMenu::add (menu, enabled ? "pause" : "play", enabled ? I18n::tr ("library.pauseRecordingInAllViews") : I18n::tr ("library.resumeRecordingInAllViews"), [safe, enabled]
                { if (safe) safe->report (safe->history->setEnabled (! enabled)); });
        }
    }
};
