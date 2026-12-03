#pragma once

#include "library/SearchHistory.h"
#include <juce_gui_basics/juce_gui_basics.h>

class SearchHistoryEditor : public juce::TextEditor
{
public:
    SearchHistory* history = nullptr;
    juce::String historyScope;
    std::function<void (const SearchHistoryEntry&)> restore;
    std::function<void (const juce::Result&)> onHistoryEdited;
    std::function<juce::String (const SearchHistoryEntry&)> describe;

    void record (SearchHistoryEntry entry)
    {
        if (history) report (history->remember (std::move (entry)));
    }

    void showHistory (juce::Component* anchor = nullptr)
    {
        if (! history || ! restore) return;
        juce::PopupMenu menu;
        populate (menu);
        menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (anchor ? anchor : this));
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
            menu.addSubMenu ("Search history", submenu);
        }
    }
private:
    void report (const juce::Result& result)
    {
        if (onHistoryEdited) onHistoryEdited (result);
    }
    void populate (juce::PopupMenu& menu)
    {
        menu.setLookAndFeel (&getLookAndFeel());
        auto safe = juce::Component::SafePointer<SearchHistoryEditor> (this);
        juce::PopupMenu remove;
        for (const auto& entry : history->entries())
        {
            if (entry.scope != historyScope) continue;
            auto name = entry.query;
            const auto context = describe ? describe (entry) : entry.filter;
            if (context.isNotEmpty()) name += "  (" + context + ")";
            menu.addItem (name, [safe, entry] { if (safe && safe->restore) safe->restore (entry); });
            remove.addItem (name, [safe, entry] { if (safe) safe->report (safe->history->remove (entry)); });
        }
        if (remove.getNumItems() > 0)
        {
            menu.addSeparator();
            menu.addSubMenu ("Delete entry", remove);
        }
        else menu.addSectionHeader ("No recent searches");
        if (remove.getNumItems() > 0 || history->needsRepair())
            menu.addItem ("Clear history", [safe] { if (safe) safe->report (safe->history->clear (safe->historyScope)); });
        if (history->needsRepair())
            menu.addItem ("Repair history and pause recording", [safe] { if (safe) safe->report (safe->history->setEnabled (false)); });
        const bool enabled = history->enabled();
        menu.addItem ("Record searches", true, enabled, [safe, enabled]
            { if (safe) safe->report (safe->history->setEnabled (! enabled)); });
    }
};
