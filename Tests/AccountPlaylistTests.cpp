#include "app/PlayerController.h"
#include "fixtures/LibraryAudioBackend.h"
#include "fixtures/AccountService.h"

namespace
{
class AccountTestPlayer final : public PlayerController
{
public:
    using PlayerController::PlayerController;
    std::vector<LiveInputDevice> getAudioInputDevices() const override { return {}; }
};

class AccountPlaylistTests final : public juce::UnitTest
{
public:
    AccountPlaylistTests() : UnitTest ("Account playlist integration", "sources") {}

    void runTest() override
    {
        beginTest ("A cancelled device prompt cannot establish a connection even if approval arrives late");
        const auto root = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile (juce::Uuid().toString());
        if (! checked (root.createDirectory().wasOk())) return;
        const juce::ScopeGuard cleanup ([&] { root.deleteRecursively(); });
        const auto script = root.getChildFile ("source.js");
        if (! checked (script.replaceWithText (R"JS(
            moonwake.register({
                name:'Gallery', providers:[{
                    id:'gallery', name:'Gallery', actions:['collections','playlist'],
                    account:{serviceUrl:'https://library.example/v1', clientId:'gallery', scope:'playlists.read'}
                }]
            }, async ({action}) => action === 'collections'
                ? {items:[{id:'weekly', name:'Public weekly', kind:'playlist'}], nextCursor:null}
                : {id:'weekly', name:'Public weekly', items:[{
                    id:'03', title:'Breeze', artists:['Solo'], album:'Dawn', durationSeconds:88
                }], nextCursor:null})
        )JS"))) return;

        auto service = std::make_shared<accountFixture::AccountService>();
        auto credentials = std::make_shared<accountFixture::MemoryCredentials>();
        auto transport = accountFixture::transportFor (service);
        MusicSourceStore store (root.getChildFile ("sources.xml"));
        MusicSourceRuntime runtime (juce::File (MOONWAKE_RUNNER_PATH));
        AccountTestPlayer player (std::make_unique<LibraryAudioBackend>(), {}, root.getChildFile ("covers"),
                                  root.getChildFile ("cache"), store, runtime, credentials, nullptr);
        PlayerMusicSources api (player, store, runtime, credentials, transport);
        const juce::ScopeGuard release ([&] { service->allowToken.signal(); service->allowDirectory.signal(); });
        const auto& view = api.view();
        const auto waitFor = [&] (auto ready)
        {
            const auto deadline = juce::Time::getMillisecondCounterHiRes() + 10000;
            while (! ready())
            {
                if (juce::Time::getMillisecondCounterHiRes() >= deadline)
                    return checked (false, "Account operation timed out. " + view.error);
                juce::MessageManager::getInstance()->runDispatchLoopUntil (5);
            }
            return true;
        };
        const auto done = [&] (bool success = true)
        {
            return waitFor ([&] { return ! view.busy && ! view.appendingCollections; }) && checked (view.error.isEmpty() == success, view.error);
        };
        api.inspect (script);
        if (! done() || ! checked (api.acceptInspected().wasOk()) || ! checked (! view.configuration.importedSources.empty())) return;
        const auto id = view.configuration.importedSources.front().id;
        const juce::String provider = "gallery";
        if (! checked (api.setEnabled (id, true).wasOk())) return;
        const auto prompt = [&]
        {
            api.connectAccount (id, provider);
            return waitFor ([&] { return ! view.busy || (view.accountPrompt && service->tokenRequested.wait (0)); })
                && checked (view.busy && view.accountPrompt.has_value(), view.error);
        };
        if (! prompt()) return;
        expect (view.accountPrompt->code == "ABCD-EFGH" && view.accountPrompt->qr.isValid()
                && view.accountPrompt->url == "https://library.example/activate");
        api.cancel();
        expect (! view.busy && ! view.accountPrompt);
        service->allowToken.signal();
        api.accountPlaylists (id, provider);
        if (! done (false)) return;
        expect (credentials->empty() && ! view.collections);

        beginTest ("Approval opens the personal directory and paginates independently of the public catalogue");
        const auto connect = [&]
        {
            if (! prompt()) return false;
            service->allowToken.signal();
            return done() && checked (! view.accountPrompt && view.collections && view.collections->personal
                                     && view.collections->items.size() == 1 && ! view.collections->accountBinding.isEmpty());
        };
        if (! connect()) return;
        const auto binding = view.collections->accountBinding;
        api.accountPlaylists (id, provider, true);
        if (! done() || ! checked (view.collections && view.collections->items.size() == 2)) return;
        expect (view.collections->accountBinding == binding && view.collections->items[0].id == "weekly"
                && view.collections->items[1].id == "shared" && view.collections->nextCursor.isEmpty());

        beginTest ("Opening, paging and importing an account playlist preserve duplicate recording occurrences");
        api.accountPlaylist (id, provider, "weekly");
        if (! done() || ! checked (view.page && view.page->accountBinding == binding && view.page->items.size() == 2)) return;
        api.nextPage();
        if (! done() || ! checked (view.page && view.page->accountBinding == binding && view.page->items.size() == 1)) return;
        expect (view.page->items.front().track.source.itemId == "02");
        api.previousPage();
        if (! done() || ! checked (view.page && view.page->items.size() == 2)) return;
        api.importPlaylist();
        const auto& library = player.getLibrary();
        if (! done() || ! checked (library.getPlaylists().size() == 1)) return;
        const auto saved = library.getPlaylists().front();
        if (! checked (saved.entries.size() == 3 && saved.catalogAccountBinding == binding)) return;
        expect (saved.entries[0].trackId == saved.entries[1].trackId && saved.entries[0].id != saved.entries[1].id
                && saved.entries[0].trackId != saved.entries[2].trackId);
        service->revised = true;
        api.refreshPlaylist (saved.id);
        if (! done()) return;
        const std::vector<PlaylistEntry> reordered { saved.entries[2], saved.entries[0], saved.entries[1] };
        const auto unchanged = [&]
        {
            auto* playlist = library.getPlaylist (saved.id);
            return playlist && playlist->entries == reordered && playlist->catalogAccountBinding == binding;
        };
        expect (unchanged());

        beginTest ("The saved origin survives an atomic application state round-trip");
        PlayerAppState snapshot, recovered;
        juce::String error;
        const auto state = root.getChildFile ("state.xml");
        if (! checked (player.captureStateSnapshot (snapshot, error), error)
            || ! checked (AppStateStore::writeAtomically (snapshot, state, error), error)
            || ! checked (AppStateStore::readFromFile (state, recovered, error), error)) return;
        const auto* restored = recovered.library.getPlaylist (saved.id);
        expect (restored && restored->catalogAccountBinding == binding && restored->entries == reordered);
        {
            AccountTestPlayer restarted (std::make_unique<LibraryAudioBackend>(), {}, root.getChildFile ("restored-covers"),
                                         root.getChildFile ("restored-cache"), store, runtime, credentials, nullptr);
            PlayerMusicSources reopened (restarted, store, runtime, credentials, transport);
            reopened.accountPlaylists (id, provider);
            if (! waitFor ([&] { return ! reopened.view().busy; })) return;
            const auto& directory = reopened.view().collections;
            expect (directory && directory->personal && directory->accountBinding == binding, reopened.view().error);
        }

        beginTest ("A delayed personal directory cannot replace public results or mix identical playlist IDs");
        service->holdDirectory = true;
        api.accountPlaylists (id, provider);
        if (! waitFor ([&] { return ! view.busy || service->directoryRequested.wait (0); })
            || ! checked (view.busy, view.error)) return;
        api.collections (id, provider);
        service->allowDirectory.signal();
        if (! done() || ! checked (view.collections && ! view.collections->personal && view.collections->items.size() == 1)) return;
        expect (view.accountSourceId.isEmpty() && view.collections->accountBinding.isEmpty());
        api.playlist (id, provider, "weekly");
        if (! done() || ! checked (view.page && view.page->accountBinding.isEmpty() && view.page->items.size() == 1)) return;
        expect (view.page->items.front().track.source.itemId == "03");
        api.importPlaylist (saved.id);
        if (! done (false)) return;
        expect (unchanged());

        beginTest ("Signing in as another user cannot refresh or overwrite a previous account's local playlist");
        service->nextAccount = true;
        service->revised = false;
        if (! connect()) return;
        expect (view.collections->accountBinding != binding);
        api.refreshPlaylist (saved.id);
        if (! done (false)) return;
        expect (unchanged());
        api.accountPlaylist (id, provider, "weekly");
        if (! done()) return;
        api.importPlaylist (saved.id);
        if (! done (false)) return;
        expect (unchanged());

        beginTest ("Disconnect clears credentials and remote pages, retaining the saved local playlist");
        api.disconnectAccount (id, provider);
        if (! done()) return;
        expect (credentials->empty() && ! view.accountPrompt && ! view.page && ! view.collections);
        expect (unchanged());
        api.accountPlaylists (id, provider);
        if (! done (false)) return;
        expect (! view.collections && credentials->empty());

        beginTest ("Removing the extension clears its credential and account selection without deleting local playlists");
        if (! connect() || ! checked (! credentials->empty())) return;
        const auto removed = api.removeSource (id);
        if (! checked (removed.wasOk(), removed.getErrorMessage())) return;
        if (! waitFor ([&] { return ! view.busy && credentials->empty(); })) return;
        expect (view.configuration.importedSources.empty() && ! view.collections && ! view.page
                && view.accountSourceId.isEmpty() && view.accountProvider.isEmpty());
        expect (unchanged());
    }

private:
    bool checked (bool result, const juce::String& detail = {})
    {
        expect (result, detail);
        return result;
    }
};
AccountPlaylistTests accountPlaylistTests;
}
