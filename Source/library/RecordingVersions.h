#pragma once

#include <cstddef>
#include <span>
#include <string>
#include <vector>

struct MusicSourceConfiguration;
struct TrackItem;

namespace RecordingVersions
{
using Group = std::vector<std::size_t>;

// Empty keys stay separate. Matching metadata still requires distinct origins and compatible durations.
[[nodiscard]] std::string key (const TrackItem&);

// Preserve result ranking and the original track IDs. Each index appears exactly once.
[[nodiscard]] std::vector<Group> group (std::span<const TrackItem* const> tracks);
[[nodiscard]] bool canPlay (const TrackItem&, const MusicSourceConfiguration*, bool systemPlayback);
}
