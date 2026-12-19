#pragma once

#include "OnlineMusicCatalog.h"

namespace WebsiteTrackPage
{
[[nodiscard]] juce::Result load (const OnlineMusicCatalog&, const ImportedMusicSource&, const juce::String& provider,
                                 const juce::String& playlistId, const juce::String& cursor, const juce::String& binding,
                                 const std::atomic_bool& cancelled, CatalogPage& result);
}
