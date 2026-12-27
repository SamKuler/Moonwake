#pragma once

#include "ui/SkinMenu.h"
#include "library/ListeningStats.h"
#include <juce_gui_basics/juce_gui_basics.h>

#include <algorithm>
#include <functional>

namespace ListeningReportMenu
{
inline juce::String playCount (int count)
{
    return juce::String (count) + (count == 1 ? " play" : " plays");
}

inline void append (juce::PopupMenu& menu, const MusicLibrary& library, juce::Time now,
                    const std::function<void (const juce::String&)>& copyReport)
{
    const auto dot = juce::String::fromUTF8 (" · ");
    menu.addSeparator();
    menu.addSectionHeader ("Listening reports");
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
        juce::StringArray lines { "Moonwake" + dot + title, "From saved play history" + dot + now.formatted ("%Y-%m-%d %H:%M") };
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

        detail (juce::String (static_cast<int> (stats.tracks.size())) + (stats.tracks.size() == 1 ? " song" : " songs")
                + dot + juce::String (stats.activeDays) + (stats.activeDays == 1 ? " active day" : " active days"));
        const auto top = [&] (const juce::String& name, const auto& ranks, auto label)
        {
            if (ranks.empty()) return;
            heading (name);
            for (size_t i = 0; i < std::min<size_t> (3, ranks.size()); ++i)
                detail (playCount (ranks[i].plays) + dot + label (ranks[i].key).replaceCharacters ("\r\n\t", "   "));
        };
        top ("Top songs", stats.tracks, [&] (const juce::String& id)
        {
            const auto& track = *library.getTrack (id);
            auto name = track.title.isEmpty() ? juce::String ("Untitled") : track.title;
            const auto artists = track.artistNames().joinIntoString (", ");
            if (artists.isNotEmpty()) name += juce::String::fromUTF8 (" — ") + artists;
            return name;
        });
        const auto asName = [] (const juce::String& name) { return name; };
        top ("Top artists", stats.artists, asName);
        top ("Top genres", stats.genres, asName);
        heading ("Play starts by local time");
        const auto& times = stats.playsByTime;
        detail (juce::String::fromUTF8 ("00–06   ") + juce::String (times[0]) + dot
                + juce::String::fromUTF8 ("06–12   ") + juce::String (times[1]));
        detail (juce::String::fromUTF8 ("12–18   ") + juce::String (times[2]) + dot
                + juce::String::fromUTF8 ("18–24   ") + juce::String (times[3]));
        report.addSeparator();
        SkinMenu::add (report, "copy", "Copy report", [copyReport, text = lines.joinIntoString ("\n")] { copyReport (text); });
        menu.addSubMenu (title, std::move (report));
    };
    addPeriod ("Last 7 days", ListeningPeriod::last7Days);
    addPeriod ("Last 30 days", ListeningPeriod::last30Days);
    addPeriod ("Saved history", ListeningPeriod::savedHistory);
}
}
