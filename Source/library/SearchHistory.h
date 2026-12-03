#pragma once

#include <juce_core/juce_core.h>
#include <vector>

struct SearchHistoryEntry
{
    juce::String scope, source, provider, query, filter;
    bool operator== (const SearchHistoryEntry&) const = default;
};

class SearchHistory
{
public:
    explicit SearchHistory (juce::File);
    const auto& entries() const { return recent; }
    bool enabled() const { return recording; }
    bool needsRepair() const { return damaged; }
    const juce::String& storageError() const { return lastStorageError; }
    juce::Result remember (SearchHistoryEntry);
    juce::Result remove (const SearchHistoryEntry&);
    juce::Result clear (const juce::String& scope);
    juce::Result setEnabled (bool);
private:
    juce::Result save (std::vector<SearchHistoryEntry>, bool);
    juce::Result write (std::vector<SearchHistoryEntry>, bool);
    juce::File file;
    std::vector<SearchHistoryEntry> recent;
    juce::String lastStorageError;
    bool recording = true;
    bool damaged = false, damagedBackup = false;
};
