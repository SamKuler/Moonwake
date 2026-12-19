#include "library/WebsiteTrackPage.h"
#include <future>

namespace
{
class WebsiteTrackPageTests final : public juce::UnitTest
{
public:
    WebsiteTrackPageTests() : UnitTest ("Website playlist tracks", "sources") {}

    void runTest() override
    {
        std::async (std::launch::async, [this] { runBackground(); }).get();
    }

private:
    void runBackground()
    {
        beginTest ("Website track IDs retain order and repeated occurrences across 50-track pages");
        juce::TemporaryFile script (".js");
        if (! script.getFile().replaceWithText (R"JS(
            moonwake.register({name:'Archive',providers:[{
                id:'shelf',name:'Shelf',actions:['collections','playlist','details'],
                account:{serviceUrl:'https://music.example',website:{page:'/library',routes:['/list/'],
                         likedPage:'/likes',dailyPage:'/today',trackRoutes:['/song/']}}
            }]}, async ({action,params}) => {
                const track = id => ({id,title:'Title '+id,artists:['Artist'],album:'LP',
                                      durationSeconds:80,publicMusicInfo:{recording:id}});
                if (action === 'details')
                    return {items:params.ids.filter(id => id !== 'missing').reverse().map(track)};
                const more = params.cursor === 'opaque/2';
                return {id:params.input === '9' ? '8' : params.input,name:'Archive list',
                        items:[track(more ? 'second' : 'first')],nextCursor:more ? null : 'opaque/2'};
            })
        )JS")) { expect (false); return; }
        std::atomic_bool cancelled { false };
        MusicSourceRuntime runtime (juce::File { MOONWAKE_RUNNER_PATH });
        auto inspected = runtime.inspect (script.getFile(), cancelled);
        if (inspected.status.failed()) { expect (false, inspected.status.getErrorMessage()); return; }
        auto& source = inspected.value;
        source.id = juce::Uuid().toString();
        source.enabled = true;
        const OnlineMusicCatalog catalogue (runtime);
        const auto binding = juce::Uuid().toString();
        auto& web = source.providers.at ("shelf").account.website;
        web.profileID = binding;
        juce::StringArray tracks;
        for (int i = 1; i <= 49; ++i) tracks.add (juce::String (i));
        tracks.addArray ({ "1", "1", "3" });
        web.saved = { { "web.liked", "Liked", tracks }, { "web.daily", "Daily", { "30", "20" } },
                      { "6", "Saved", { "20", "20" } }, { "7", "Incomplete", { "20", "missing" } },
                      { "8", "Link" }, { "9", "Wrong ID" } };
        CatalogPage page;
        const auto load = [&] (const juce::String& id, const juce::String& cursor, const juce::String& profile)
        {
            return WebsiteTrackPage::load (catalogue, source, "shelf", id, cursor, profile, cancelled, page);
        };
        auto status = load ("web.liked", {}, binding);
        if (status.failed()) { expect (false, status.getErrorMessage()); return; }
        expect (page.sourceId == source.id && page.digest == source.digest && page.provider == "shelf"
                && page.accountBinding == binding && page.action == "playlist" && page.input == "web.liked"
                && page.entityId == page.input && page.playlistId == page.input && page.name == "Liked");
        expect (page.cursor.isEmpty() && page.nextCursor.isNotEmpty() && page.total == tracks.size());
        const auto next = page.nextCursor;
        juce::StringArray received;
        const auto appendPage = [&]
        {
            for (const auto& item : page.items)
            {
                received.add (item.track.source.itemId);
                expect (item.publicMusicInfo["recording"].toString() == item.track.source.itemId);
            }
        };
        appendPage();
        expectEquals (received.size(), 50);
        status = load ("web.liked", next, binding);
        if (status.failed()) { expect (false, status.getErrorMessage()); return; }
        appendPage();
        expect (received == tracks && page.nextCursor.isEmpty() && page.cursor == next && page.total == tracks.size());

        beginTest ("Reordering tracks or switching the account invalidates an outstanding page");
        web.saved.front().tracks.move (0, 1);
        expect (load ("web.liked", next, binding).failed());
        web.saved.front().tracks = tracks;
        web.profileID = juce::Uuid().toString();
        expect (load ("web.liked", {}, binding).failed());
        expect (load ("web.liked", next, web.profileID).failed());
        web.profileID = binding;
        expect (load ("web.liked", {}, {}).failed());
        expect (load ("8", {}, {}).failed());
        expect (load ("10", {}, binding).failed());

        beginTest ("Daily and saved website snapshots use details and refuse partial track lists");
        expect (load ("web.daily", {}, binding).wasOk() && page.items.size() == 2
                && page.items.front().track.source.itemId == "30" && page.items.back().track.source.itemId == "20");
        expect (load ("6", {}, binding).wasOk() && page.items.size() == 2
                && page.items.front().track.source.itemId == "20" && page.items.back().track.source.itemId == "20");
        expect (load ("7", {}, binding).failed() && page.playlistId == "6");

        beginTest ("Linked playlists keep catalogue pagination, verify IDs and support unbound website libraries");
        expect (load ("8", {}, binding).wasOk() && page.accountBinding == binding && page.nextCursor == "opaque/2"
                && page.items.size() == 1 && page.items.front().track.source.itemId == "first");
        expect (load ("8", page.nextCursor, binding).wasOk() && page.cursor == "opaque/2" && page.nextCursor.isEmpty()
                && page.items.size() == 1 && page.items.front().track.source.itemId == "second");
        expect (load ("9", {}, binding).failed());
        web.profileID.clear();
        expect (load ("8", {}, binding).failed());
        expect (load ("8", {}, {}).wasOk() && page.accountBinding.isEmpty());
    }
};

WebsiteTrackPageTests websiteTrackPageTests;
}
