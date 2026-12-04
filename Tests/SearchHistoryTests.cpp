#include "library/SearchHistory.h"

class SearchHistoryTests final : public juce::UnitTest
{
public:
    SearchHistoryTests() : UnitTest ("Search history", "library") {}
    void runTest() override
    {
        beginTest ("Persistence, independent search contexts and recording preference");
        juce::TemporaryFile fixture;
        const auto file = fixture.getFile().getChildFile ("history.json");
        SearchHistory history (file);
        SearchHistoryEntry local { "local", "overview", {}, "  Viola  ", "albums" };
        SearchHistoryEntry online { "online", "catalogue", "archive", "Viola", "2" };
        expect (history.remember (local).wasOk());
        expect (history.remember (online).wasOk());
        local.query = "viola";
        expect (history.remember (local).wasOk());
        SearchHistory reopened (file);
        expect (reopened.entries() == std::vector<SearchHistoryEntry> { local, online });
        expect (reopened.setEnabled (false).wasOk());
        SearchHistory paused (file);
        expect (! paused.enabled());
        expect (paused.remember ({ "local", "overview", {}, "Fiddle", "artists" }).wasOk());
        expect (paused.entries() == reopened.entries());
        expect (paused.clear ("local").wasOk());
        expect (paused.entries() == std::vector<SearchHistoryEntry> { online });
        expect (paused.clear ("online").wasOk());
        expect (SearchHistory (file).entries().empty());

        beginTest ("Older online searches retain their newest group and distinct providers");
        const auto older = fixture.getFile().getChildFile ("older.json");
        expect (older.replaceWithText (R"json({
            "enabled": true,
            "entries": [
                {"scope":"online","source":"catalogue","provider":"archive","query":"Viola","filter":"3"},
                {"scope":"online","source":"catalogue","provider":"archive","query":"viola","filter":"1"},
                {"scope":"online","source":"catalogue","provider":"other","query":"Viola","filter":"1"},
                {"scope":"local","source":"overview","provider":"","query":"Viola","filter":"albums"},
                {"scope":"local","source":"overview","provider":"","query":"Viola","filter":"artists"}
            ]
        })json"));
        SearchHistory migrated (older);
        auto latest = online;
        latest.filter = "3";
        const SearchHistoryEntry other { "online", "catalogue", "other", "Viola", "1" };
        const SearchHistoryEntry albums { "local", "overview", {}, "Viola", "albums" };
        const SearchHistoryEntry artists { "local", "overview", {}, "Viola", "artists" };
        expect (migrated.entries() == std::vector<SearchHistoryEntry> { latest, other, albums, artists });
        expect (migrated.remember (online).wasOk());
        expect (SearchHistory (older).entries() == std::vector<SearchHistoryEntry> { online, other, albums, artists });

        beginTest ("Corrupt history keeps the last good entries, blocks automatic writes, and repairs on explicit disable");
        expect (paused.setEnabled (true).wasOk());
        expect (paused.remember (online).wasOk());
        expect (file.replaceWithText ("broken primary"));
        SearchHistory recovered (file);
        expect (recovered.needsRepair() && recovered.entries() == std::vector<SearchHistoryEntry> { online });
        expect (recovered.remember (local).failed());
        expectEquals (file.loadFileAsString(), juce::String ("broken primary"));
        expect (recovered.setEnabled (false).wasOk());
        SearchHistory repaired (file);
        expect (! repaired.needsRepair() && ! repaired.enabled());
        expect (repaired.remember (local).wasOk());
        expect (repaired.entries() == std::vector<SearchHistoryEntry> { online });
        const auto archived = file.getParentDirectory().findChildFiles (juce::File::findFiles, false, "*.corrupt");
        expect (archived.size() == 1 && archived[0].loadFileAsString() == "broken primary");
        expect (file.replaceWithText ("broken again"));
        SearchHistory pausedBackup (file);
        expect (! pausedBackup.enabled() && pausedBackup.needsRepair());
        expect (pausedBackup.clear ("online").wasOk());
        expect (! SearchHistory (file).enabled() && SearchHistory (file).entries().empty());

        beginTest ("A failed write preserves the active history and recording preference");
        const auto inaccessible = file.getChildFile ("history.json");
        SearchHistory failed (inaccessible);
        expect (failed.remember (local).failed());
        expect (failed.entries().empty());
        expect (failed.setEnabled (false).failed());
        expect (failed.enabled());

        beginTest ("History errors survive skipped writes and clear when the shared store is repaired");
        const auto retryFile = fixture.getFile().getChildFile ("retry.json");
        const auto retryBackup = retryFile.getSiblingFile ("retry.json.bak");
        SearchHistory retry (retryFile);
        expect (retryBackup.createDirectory().wasOk());
        expect (retryBackup.getChildFile ("block replacement").replaceWithText ("occupied"));
        const auto result = retry.remember (local);
        expect (result.failed());
        expect (retry.entries() == std::vector<SearchHistoryEntry> { local });
        expectEquals (retry.storageError(), result.getErrorMessage());
        expect (retry.remember ({ "online", "catalogue", "archive", "  ", "2" }).wasOk());
        expectEquals (retry.storageError(), result.getErrorMessage());

        expect (retryBackup.deleteRecursively());
        expect (retry.remember (local).wasOk());
        expect (retry.storageError().isEmpty());
        expect (retryBackup.existsAsFile());
        expect (SearchHistory (retryFile).entries() == std::vector<SearchHistoryEntry> { local });
    }
};
static SearchHistoryTests searchHistoryTests;
