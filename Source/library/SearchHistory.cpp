#include "SearchHistory.h"
#include <algorithm>

namespace
{
juce::File backupOf (const juce::File& file)
{
    return file.getSiblingFile (file.getFileName() + ".bak");
}

bool sameSearch (const SearchHistoryEntry& a, const SearchHistoryEntry& b)
{
    return a.scope == b.scope && a.source == b.source && a.provider == b.provider
        && a.query.equalsIgnoreCase (b.query) && (a.scope == "online" || a.filter == b.filter);
}

bool readHistory (const juce::File& file, std::vector<SearchHistoryEntry>& entries, bool& enabled)
{
    juce::var data;
    if (juce::JSON::parse (file.loadFileAsString(), data).failed()) return false;
    const auto* rows = data["entries"].getArray();
    if (! rows || ! data["enabled"].isBool()) return false;
    std::vector<SearchHistoryEntry> loaded;
    for (const auto& row : *rows)
    {
        for (const auto* key : { "scope", "source", "provider", "query", "filter" })
            if (! row[key].isString()) return false;
        SearchHistoryEntry entry { row["scope"].toString(), row["source"].toString(), row["provider"].toString(),
                                   row["query"].toString(), row["filter"].toString() };
        // Older files stored a separate online entry for every result group, newest first.
        if (entry.scope != "online" || std::none_of (loaded.begin(), loaded.end(),
            [&entry] (const auto& saved) { return sameSearch (entry, saved); }))
            loaded.push_back (std::move (entry));
    }
    entries = std::move (loaded);
    enabled = static_cast<bool> (data["enabled"]);
    return true;
}
}

SearchHistory::SearchHistory (juce::File target) : file (std::move (target))
{
    const auto backup = backupOf (file);
    if (! file.exists() && ! backup.exists()) return;
    if (readHistory (file, recent, recording)) return;
    damaged = true;
    lastStorageError = "Open Recent Searches to repair search history.";
    recording = false;
    damagedBackup = backup.exists() && ! readHistory (backup, recent, recording);
}

juce::Result SearchHistory::save (std::vector<SearchHistoryEntry> rows, bool enabled)
{
    const auto result = write (std::move (rows), enabled);
    lastStorageError = result.getErrorMessage();
    return result;
}

juce::Result SearchHistory::write (std::vector<SearchHistoryEntry> rows, bool enabled)
{
    juce::Array<juce::var> entries;
    for (const auto& row : rows)
    {
        auto* item = new juce::DynamicObject();
        item->setProperty ("scope", row.scope);
        item->setProperty ("source", row.source);
        item->setProperty ("provider", row.provider);
        item->setProperty ("query", row.query);
        item->setProperty ("filter", row.filter);
        entries.add (juce::var (item));
    }
    auto* object = new juce::DynamicObject();
    juce::var document (object);
    object->setProperty ("enabled", enabled);
    object->setProperty ("entries", entries);
    const auto writeFailure = [] (const juce::Result& failure)
    {
        return juce::Result::fail ("Could not save search history. " + failure.getErrorMessage());
    };
    if (auto result = file.getParentDirectory().createDirectory(); result.failed()) return writeFailure (result);
    juce::TemporaryFile tmp (file);
    {
        juce::FileOutputStream stream (tmp.getFile());
        if (! stream.openedOk()) return writeFailure (stream.getStatus());
        juce::JSON::writeToStream (stream, document);
        stream.flush();
        if (stream.getStatus().failed()) return writeFailure (stream.getStatus());
    }
    const auto preserve = [] (const juce::File& source)
    {
        return ! source.existsAsFile() || source.copyFileTo (
            source.getParentDirectory().getNonexistentChildFile (source.getFileName(), ".corrupt"));
    };
    if ((damaged && ! preserve (file)) || (damagedBackup && ! preserve (backupOf (file))))
        return juce::Result::fail ("Could not preserve the damaged search history.");
    if (! tmp.overwriteTargetFileWithTemporary())
        return juce::Result::fail ("Could not save search history.");
    recent = std::move (rows);
    recording = enabled;
    damaged = damagedBackup = false;
    juce::TemporaryFile backup (backupOf (file));
    if (! file.copyFileTo (backup.getFile()) || ! backup.overwriteTargetFileWithTemporary())
        return juce::Result::fail ("Search history saved. Could not refresh its backup.");
    return juce::Result::ok();
}

juce::Result SearchHistory::remember (SearchHistoryEntry entry)
{
    if (damaged) return juce::Result::fail (lastStorageError);
    entry.query = entry.query.trim();
    if (! recording || entry.query.isEmpty()) return juce::Result::ok();
    auto rows = recent;
    std::erase_if (rows, [&entry] (const auto& saved) { return sameSearch (entry, saved); });
    rows.insert (rows.begin(), std::move (entry));
    if (rows.size() > 100) rows.resize (100);
    if (recent == rows && lastStorageError.isEmpty()) return juce::Result::ok();
    return save (std::move (rows), recording);
}

juce::Result SearchHistory::remove (const SearchHistoryEntry& entry)
{
    auto rows = recent;
    std::erase_if (rows, [&] (const auto& saved) { return sameSearch (saved, entry); });
    return save (std::move (rows), recording);
}

juce::Result SearchHistory::clear (const juce::String& scope)
{
    auto rows = recent;
    std::erase_if (rows, [&] (const auto& entry) { return entry.scope == scope; });
    return save (std::move (rows), recording);
}

juce::Result SearchHistory::setEnabled (bool value)
{
    return save (recent, value);
}
