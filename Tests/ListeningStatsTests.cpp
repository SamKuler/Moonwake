#include "library/ListeningStats.h"
#include "ui/ListeningReportMenu.h"

namespace
{
class ListeningStatsTests final : public juce::UnitTest
{
public:
    ListeningStatsTests() : UnitTest ("Listening stats", "library") {}

    void runTest() override
    {
        using enum ListeningPeriod;
        const juce::Time now (2024, 2, 12, 19, 0);
        TrackItem duet { juce::File ("/music/duet.wav"), "Echo", 360.0 };
        duet.artists = { "Lee", "Kai", " Lee " };
        duet.genre = " Pop ";
        TrackItem solo;
        solo.source.kind = TrackSource::Kind::catalog;
        solo.source.provider = "test";
        solo.source.itemId = "live";
        solo.inLibrary = false;
        solo.title = duet.title;
        solo.artist = "Lee";
        solo.genre = "Pop";
        TrackItem unknown { juce::File ("/music/missing.wav"), "Untitled", 0.0 };
        unknown.available = false;
        MusicLibrary library;

        beginTest ("No playback yields no activity or rankings");
        const auto empty = listeningStats (library, savedHistory, now);
        expectEquals (empty.plays, 0);
        expectEquals (empty.activeDays, 0);
        expect (empty.tracks.empty() && empty.artists.empty() && empty.genres.empty());

        beginTest ("Local calendar windows include midnight, span leap day and exclude future starts");
        const auto at = [] (int month, int day, int hour, int minute)
        {
            return juce::Time (2024, month - 1, day, hour, minute).toMilliseconds();
        };
        expect (library.restore ({ duet, solo, unknown }, {}, {}, {
            { "future", solo.id, now.toMilliseconds() + 1 },
            { "now", duet.id, now.toMilliseconds() },
            { "week boundary", duet.id, at (3, 6, 0, 0) },
            { "before week", unknown.id, at (3, 5, 23, 59) },
            { "morning", solo.id, at (3, 12, 6, 0) },
            { "noon", duet.id, at (3, 12, 12, 0) },
            { "month boundary", solo.id, at (2, 12, 0, 0) },
            { "before month", unknown.id, at (2, 11, 23, 59) }
        }));
        const auto week = listeningStats (library, last7Days, now);
        expectEquals (week.plays, 4);
        expectEquals (week.activeDays, 2);
        expect (week.playsByTime == std::array<int, 4> { 1, 1, 1, 1 });
        const auto month = listeningStats (library, last30Days, now);
        expectEquals (month.plays, 6);
        expectEquals (month.activeDays, 4);
        const auto saved = listeningStats (library, savedHistory, now);
        expectEquals (saved.plays, 7);
        expectEquals (saved.activeDays, 5);
        expect (saved.playsByTime == std::array<int, 4> { 2, 1, 1, 3 });

        beginTest ("Recordings with matching titles stay distinct and each artist receives one credit per play");
        using Ranks = std::vector<ListeningStats::Rank>;
        const auto latest = now.toMilliseconds();
        expect (week.tracks == Ranks { { duet.id, 3, latest }, { solo.id, 1, at (3, 12, 6, 0) } });
        expect (saved.tracks == Ranks { { duet.id, 3, latest }, { solo.id, 2, at (3, 12, 6, 0) },
                                       { unknown.id, 2, at (3, 5, 23, 59) } });
        expect (saved.artists == Ranks { { solo.artist, 5, latest }, { duet.artists[1], 3, latest } });
        expect (saved.genres == Ranks { { solo.genre, 5, latest } });

        beginTest ("Copy actions retain the full report for their period after the library changes");
        duet.title = juce::String::repeatedString (juce::String::fromUTF8 ("回声"), 36);
        expect (library.restore ({ duet, unknown }, {}, {}, {
            { "this month", duet.id, at (3, 1, 12, 0) },
            { "older", unknown.id, at (1, 1, 18, 0) }
        }));
        std::vector<juce::String> copied;
        juce::PopupMenu menu;
        ListeningReportMenu::append (menu, library, now, [&] (const auto& text) { copied.push_back (text); });
        expect (copied.empty());
        expect (library.restore ({}, {}, {}));
        juce::PopupMenu::MenuItemIterator item (menu, true);
        while (item.next())
            if (auto& row = item.getItem(); row.isEnabled && row.action) row.action();
        expectEquals (static_cast<int> (copied.size()), 2);
        if (copied.size() == 2)
        {
            expect (copied[0].contains (duet.title) && ! copied[0].contains (unknown.title));
            expect (copied[1].contains (duet.title) && copied[1].contains (unknown.title));
        }
    }
};

static ListeningStatsTests listeningStatsTests;
}
