#pragma once

#include <array>
#include <string_view>

enum class AppearanceMode { light, dark, system };
enum class ArtworkStyle { cover, vinyl };

enum class ListeningView { deck, artwork, lyrics, visualizer };
enum class SettingsSection { audio, calibration, loudness, music, plugins, appearance, sources };

inline constexpr std::array<std::string_view, 4> listeningViewNames { "deck", "artwork", "lyrics", "visualizer" };
inline constexpr std::array<std::string_view, 7> settingsSectionNames {
    "audio", "calibration", "loudness", "music", "plugins", "appearance", "sources"
};

[[nodiscard]] inline std::string_view listeningViewName (ListeningView view)
{
    return listeningViewNames[static_cast<std::size_t> (view)];
}

[[nodiscard]] inline std::string_view settingsSectionName (SettingsSection section)
{
    return settingsSectionNames[static_cast<std::size_t> (section)];
}
