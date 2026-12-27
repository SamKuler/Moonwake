#pragma once

#include "OnlineMusicCatalog.h"

namespace WebsiteTrackPage
{
[[nodiscard]] const juce::StringArray* orderFor (const ImportedMusicSource&, const CatalogPage&);
[[nodiscard]] juce::Result load (const OnlineMusicCatalog&, const ImportedMusicSource&, const juce::String& provider,
                                 const juce::String& playlistId, const juce::String& cursor, const juce::String& binding,
                                 const std::atomic_bool& cancelled, CatalogPage& result);
}
