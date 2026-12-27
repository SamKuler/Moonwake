#include "app/PlayerController.h"
#include "i18n/TranslationManager.h"
#include "fixtures/AccountFeeds.h"
#include "fixtures/LibraryAudioBackend.h"

namespace
{
class FeedTestPlayer final : public PlayerController
{
public:
    using PlayerController::PlayerController;
    std::vector<LiveInputDevice> getAudioInputDevices() const override { return {}; }
};

class AccountFeedsTests final : public juce::UnitTest
{
public:
    AccountFeedsTests() : UnitTest ("Account feeds integration", "sources") {}

    void runTest() override
    {
        beginTest ("A signed-out source can browse its public catalogue without fetching personal data");
        const auto root = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile (juce::Uuid().toString());
        if (! checked (root.createDirectory().wasOk())) return;
        const juce::ScopeGuard cleanup ([&] { root.deleteRecursively(); });
        auto service = std::make_shared<accountFixture::FeedService>();
        auto credentials = std::make_shared<accountFixture::MemoryCredentials>();
        auto transport = accountFixture::transportFor (service);
        MusicSourceStore store (root.getChildFile ("sources.xml"));
        MusicSourceRuntime runtime (juce::File (MOONWAKE_RUNNER_PATH));
        FeedTestPlayer player (std::make_unique<LibraryAudioBackend>(), {}, root.getChildFile ("covers"),
                               root.getChildFile ("cache"), store, runtime, credentials, nullptr);
        PlayerMusicSources api (player, store, runtime, credentials, transport);
        const auto& view = api.view();
        const auto done = [&] (bool success = true)
        {
            const auto deadline = juce::Time::getMillisecondCounterHiRes() + 15000;
            while ((view.busy || view.appendingCollections) && juce::Time::getMillisecondCounterHiRes() < deadline)
                juce::MessageManager::getInstance()->runDispatchLoopUntil (5);
            return checked (! view.busy && ! view.appendingCollections && view.error.isEmpty() == success, view.error);
        };
        api.inspect (juce::File (MOONWAKE_SOURCE_DIR).getChildFile ("docs/examples/MoonwakeAccountFeeds.js"));
        if (! done() || ! checked (api.acceptInspected().wasOk()) || ! checked (! view.configuration.importedSources.empty())) return;
        const auto id = view.configuration.importedSources.front().id;
        const juce::String provider = "harbour-feeds";
        if (! checked (api.setEnabled (id, true).wasOk())) return;
        api.collections (id, provider);
        if (! done()) return;
        expect (view.collections && ! view.collections->personal && view.collections->items.size() == 1);
        api.accountPlaylists (id, provider);
        if (! done (false)) return;
        expect (! view.collections && credentials->empty() && service->personalReads == 0);

        beginTest ("Account profile and built-in feeds appear once across directory pages");
        api.connectAccount (id, provider);
        if (! done() || ! checked (view.collections && view.collections->personal && view.collections->items.size() == 4)) return;
        const auto first = view.collections;
        const auto binding = first->accountBinding;
        const juce::String liked = "mw.account.liked", daily = "mw.account.daily", recommendations = "mw.account.recommendations";
        expect (first->accountName == "Skye" && first->accountWarning.isEmpty() && binding.isNotEmpty());
        expect (first->total == 5);
        expect (first->items[0].id == liked && first->items[1].id == daily && first->items[2].id == recommendations
                && first->items[3].id == "mine");
        api.accountPlaylists (id, provider, true);
        if (! done() || ! checked (view.collections && view.collections->items.size() == 5)) return;
        expect (view.collections->items.back().id == "shared" && view.collections->nextCursor.isEmpty());
        expect (view.collections->accountName == "Skye" && service->profileReads == 1 && view.collections->total == 5);

        beginTest ("Opening each feed invokes its own mapping, with ordinary account playlists still accessible");
        const auto shows = [&] (const juce::String& page, const juce::String& song)
        {
            return checked (view.page && view.page->accountBinding == binding && view.page->playlistId == page
                            && view.page->items.size() == 1 && view.page->items.front().track.source.itemId == song,
                            "Unexpected recording or origin for " + page);
        };
        const auto open = [&] (const juce::String& page, const juce::String& song)
        {
            api.accountPlaylist (id, provider, page);
            return done() && shows (page, song);
        };
        if (! open ("mine", "owned") || ! open (liked, "favourite") || ! open (recommendations, "discovery")
            || ! open (daily, "today")) return;
        expectWithinAbsoluteError (view.page->items.front().track.durationSeconds, 91.5, 0.001);
        api.nextPage();
        if (! done() || ! shows (daily, "encore")) return;
        api.previousPage();
        if (! done() || ! shows (daily, "today")) return;

        beginTest ("Saving a paginated daily feed and refreshing it follow the account origin");
        const auto previousLanguage = I18n::currentLanguage();
        const juce::ScopeGuard restoreLanguage ([&] { I18n::setLanguage (previousLanguage); });
        I18n::setLanguage (I18n::Language::japanese);
        expect (api.navigationTitle (false) == I18n::tr ("library.recommendations"));
        expect (PlayerMusicSources::collectionTitle (view.configuration, id, provider, daily, "Custom", false) == "Custom");
        expect (PlayerMusicSources::collectionTitle (view.configuration, id, provider, "mine", "Daily picks", true) == "Daily picks");
        api.importPlaylist();
        const auto& library = player.getLibrary();
        if (! done() || ! checked (library.getPlaylists().size() == 1)) return;
        const auto saved = library.getPlaylists().front();
        if (! checked (saved.catalogAccountBinding == binding && saved.catalogPlaylistId == daily && saved.entries.size() == 2)) return;
        expect (saved.name == I18n::tr ("library.dailyPicks") && saved.name != "Daily picks");
        I18n::setLanguage (previousLanguage);
        expect (api.navigationTitle (false) == I18n::tr ("library.recommendations"));
        expect (player.renameSavedPlaylist (saved.id, "Personal name"));
        service->updated = true;
        api.refreshPlaylist (saved.id, {}, true);
        if (! done()) return;
        const auto* refreshed = library.getPlaylist (saved.id);
        if (! checked (refreshed && refreshed->entries.size() == 2)) return;
        expect (refreshed->name == "Personal name" && library.getPlaylists().size() == 2);
        const auto backup = library.getPlaylists().back();
        expect (backup.id != saved.id && backup.entries.size() == 2
                && backup.entries[0].trackId == saved.entries[0].trackId && backup.entries[1].trackId == saved.entries[1].trackId);
        expect (backup.catalogPlaylistId.isEmpty() && backup.catalogSourceId.isEmpty()
                && backup.catalogProvider.isEmpty() && backup.catalogAccountBinding.isEmpty());
        const auto entries = refreshed->entries;
        const auto* track = library.getTrack (entries.front().trackId);
        expect (track && track->source.itemId == "tomorrow" && entries.back() == saved.entries.back());

        beginTest ("Changes made during a refresh remain undoable without creating a backup or replacing entries");
        const auto collectionId = "playlist:" + saved.id;
        api.refreshPlaylist (saved.id, {}, true);
        expect (player.removeCollectionEntries (collectionId, { entries.front().id }));
        if (! done (false)) return;
        expect (view.error == I18n::tr ("library.theDestinationPlaylistChangedMessage"));
        expect (library.getPlaylists().size() == 2 && library.getPlaylist (saved.id)->entries.size() == 1);
        expect (player.undoCollectionEdit (collectionId) && library.getPlaylist (saved.id)->entries == entries);

        beginTest ("Keeping another copy leaves the earlier backup separate and independently named");
        api.refreshPlaylist (saved.id, {}, true);
        if (! done()) return;
        expect (library.getPlaylists().size() == 3 && library.getPlaylists().back().name != backup.name
                && library.getPlaylists().back().catalogPlaylistId.isEmpty());
        expect (library.getPlaylist (backup.id) && library.getPlaylist (backup.id)->entries == backup.entries);

        beginTest ("A directory outage keeps declared feeds usable and drops stale playlists until refresh");
        service->playlistsOffline = true;
        api.accountPlaylists (id, provider);
        if (! done() || ! checked (view.collections && view.collections->items.size() == 3)) return;
        const auto degraded = view.collections;
        expect (degraded->personal && degraded->accountBinding == binding && degraded->accountWarning.isNotEmpty());
        expect (degraded->items[0].id == liked && degraded->items[1].id == daily
                && degraded->items[2].id == recommendations && degraded->nextCursor.isEmpty());
        if (! open (liked, "favourite")) return;
        service->playlistsOffline = false;
        api.accountPlaylists (id, provider);
        if (! done() || ! checked (view.collections && view.collections->items.size() == 4)) return;
        expect (view.collections->accountBinding == binding && view.collections->accountWarning.isEmpty()
                && view.collections->items.back().id == "mine" && view.collections->nextCursor.isNotEmpty());
        if (! open ("mine", "owned")) return;

        beginTest ("Unavailable profile and feed endpoints fail independently without losing other music");
        service->profileOffline = true;
        api.accountPlaylists (id, provider);
        if (! done() || ! checked (view.collections && view.collections->accountWarning.isNotEmpty())) return;
        service->dailyOffline = true;
        api.accountPlaylist (id, provider, daily);
        if (! done (false) || ! open (liked, "favourite")) return;
        api.refreshPlaylist (saved.id, {}, true);
        if (! done (false)) return;
        expect (library.getPlaylists().size() == 3 && library.getPlaylist (saved.id) && library.getPlaylist (saved.id)->entries == entries);
        service->profileOffline = false;
        service->dailyOffline = false;
        api.accountPlaylists (id, provider);
        if (! done() || ! checked (view.collections && view.collections->accountWarning.isEmpty())) return;
        expect (view.collections->accountName == "Skye");
        if (! open (daily, "tomorrow")) return;

        beginTest ("A provider playlist cannot shadow a host feed on a later page");
        service->duplicateId = true;
        api.accountPlaylists (id, provider, true);
        if (! done() || ! checked (view.collectionAppendError.isNotEmpty() && view.collections && view.collections->items.size() == 4)) return;
        if (! open (liked, "favourite")) return;
        service->duplicateId = false;

        beginTest ("Rejected access clears the private results and navigation until sign-in");
        service->secondAccount = true;
        api.accountPlaylists (id, provider);
        if (! done (false)) return;
        expect (! view.collections && ! view.page && ! view.canNavigateBack && ! view.canNavigateForward);

        beginTest ("Reconnect and logout isolate saved feeds from a second account and block signed-out reads");
        service->updated = false;
        api.connectAccount (id, provider);
        if (! done() || ! checked (view.collections && view.collections->accountBinding != binding)) return;
        expect (view.collections->accountName == "Joss");
        const auto reads = service->personalReads.load();
        api.refreshPlaylist (saved.id);
        if (! done (false)) return;
        expectEquals (service->personalReads.load(), reads);
        expect (library.getPlaylist (saved.id) && library.getPlaylist (saved.id)->entries == entries);
        api.disconnectAccount (id, provider);
        if (! done()) return;
        expect (credentials->empty() && ! view.page && ! view.collections && ! view.accountPrompt);
        const auto afterLogout = service->personalReads.load();
        api.accountPlaylists (id, provider);
        if (! done (false)) return;
        api.accountPlaylist (id, provider, liked);
        if (! done (false)) return;
        expectEquals (service->personalReads.load(), afterLogout);
    }

private:
    bool checked (bool result, const juce::String& detail = {})
    {
        expect (result, detail);
        return result;
    }
};
AccountFeedsTests accountFeedsTests;
}
