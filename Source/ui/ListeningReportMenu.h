#pragma once

#include "i18n/TranslationManager.h"
#include "ui/SkinMenu.h"
#include "library/ListeningStats.h"
#include <juce_gui_basics/juce_gui_basics.h>

#include <algorithm>
#include <functional>

namespace ListeningReportMenu
{
inline juce::String playCount (int count)
{
    return juce::String (count) + (count == 1 ? I18n::tr ("library.playSuffix") : I18n::tr ("library.playsSuffix"));
}

inline void append (juce::PopupMenu& menu, const MusicLibrary& library, juce::Time now,
                    const std::function<void (const juce::String&)>& copyReport)
{
    const auto dot = juce::String::fromUTF8 (" · ");
    menu.addSeparator();
    menu.addSectionHeader (I18n::tr ("library.listeningReports"));
    const auto addPeriod = [&] (const juce::String& periodName, ListeningPeriod period)
    {
        const auto stats = listeningStats (library, period, now);
        const auto title = periodName + dot + playCount (stats.plays);
        if (stats.plays == 0)
        {
            menu.addItem (juce::PopupMenu::Item (title).setEnabled (false));
            return;
        }

        juce::PopupMenu report;
        juce::StringArray lines { "Moonwake" + dot + title, I18n::tr ("library.fromSavedPlayHistory") + dot + now.formatted ("%Y-%m-%d %H:%M") };
        const auto heading = [&] (const juce::String& name)
        {
            report.addSectionHeader (name);
            lines.add ("");
            lines.add (name);
        };
        const auto detail = [&] (const juce::String& line)
        {
            lines.add (line);
            const auto label = line.length() > 52 ? line.substring (0, 51) + juce::String::fromUTF8 ("…") : line;
            report.addItem (juce::PopupMenu::Item (label).setEnabled (false));
        };

        detail (juce::String (static_cast<int> (stats.tracks.size())) + (stats.tracks.size() == 1 ? I18n::tr ("library.songSuffix") : I18n::tr ("library.songsSuffix"))
                + dot + I18n::format (stats.activeDays == 1 ? "library.activeDayCount" : "library.activeDaysCount",
                                      {{ "count", juce::String (stats.activeDays) }}));
        const auto top = [&] (const juce::String& name, const auto& ranks, auto label)
        {
            if (ranks.empty()) return;
            heading (name);
            for (size_t i = 0; i < std::min<size_t> (3, ranks.size()); ++i)
                detail (playCount (ranks[i].plays) + dot + label (ranks[i].key).replaceCharacters ("\r\n\t", "   "));
        };
        top (I18n::tr ("library.topSongs"), stats.tracks, [&] (const juce::String& id)
        {
            const auto& track = *library.getTrack (id);
            auto name = track.title.isEmpty() ? I18n::tr ("library.untitled") : track.title;
            const auto artists = track.artistNames().joinIntoString (", ");
            if (artists.isNotEmpty()) name += juce::String::fromUTF8 (" — ") + artists;
            return name;
        });
        const auto asName = [] (const juce::String& name) { return name; };
        top (I18n::tr ("library.topArtists"), stats.artists, asName);
        top (I18n::tr ("library.topGenres"), stats.genres, asName);
        heading (I18n::tr ("library.playStartsByLocalTime"));
        const auto& times = stats.playsByTime;
        detail (juce::String::fromUTF8 ("00–06   ") + juce::String (times[0]) + dot
                + juce::String::fromUTF8 ("06–12   ") + juce::String (times[1]));
        detail (juce::String::fromUTF8 ("12–18   ") + juce::String (times[2]) + dot
                + juce::String::fromUTF8 ("18–24   ") + juce::String (times[3]));
        report.addSeparator();
        SkinMenu::add (report, "copy", I18n::tr ("library.copyReport"), [copyReport, text = lines.joinIntoString ("\n")] { copyReport (text); });
        menu.addSubMenu (title, std::move (report));
    };
    addPeriod (I18n::tr ("library.last7Days"), ListeningPeriod::last7Days);
    addPeriod (I18n::tr ("library.last30Days"), ListeningPeriod::last30Days);
    addPeriod (I18n::tr ("library.savedHistory"), ListeningPeriod::savedHistory);
}
}
