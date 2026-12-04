#pragma once

#include <array>
#include <string_view>

enum class AppearanceMode { light, dark, system };
enum class ArtworkStyle { cover, vinyl, tapeMachine };

inline constexpr std::array<int, 3> vuReferenceLevelsDb { -18, -12, -6 };
inline constexpr int defaultVuReferenceDb = -18;

[[nodiscard]] inline constexpr int normaliseVuReferenceDb (int value)
{
    for (const auto level : vuReferenceLevelsDb)
        if (value == level) return value;
    return defaultVuReferenceDb;
}

enum class ListeningView { deck, artwork, lyrics, visualizer };
enum class SettingsSection { audio, calibration, loudness, music, plugins, appearance, sources, playback, lyrics, menuBar, shortcuts, about };

[[nodiscard]] inline constexpr SettingsSection settingsSectionGroup (SettingsSection section)
{
    if (section == SettingsSection::calibration || section == SettingsSection::loudness)
        return SettingsSection::audio;
    if (section == SettingsSection::lyrics || section == SettingsSection::menuBar) return SettingsSection::appearance;
    if (section == SettingsSection::music) return SettingsSection::sources;
    return section;
}

inline constexpr std::array<std::string_view, 4> listeningViewNames { "deck", "artwork", "lyrics", "visualizer" };
inline constexpr std::array<std::string_view, 12> settingsSectionNames {
    "audio", "calibration", "loudness", "music", "plugins", "appearance", "sources", "playback", "lyrics", "menuBar", "shortcuts", "about"
};

[[nodiscard]] inline std::string_view listeningViewName (ListeningView view)
{
    return listeningViewNames[static_cast<std::size_t> (view)];
}

[[nodiscard]] inline std::string_view settingsSectionName (SettingsSection section)
{
    return settingsSectionNames[static_cast<std::size_t> (section)];
}
