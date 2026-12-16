#pragma once

#include "ObjectScene.h"
#include <array>
#include <optional>

namespace ObjectAudio
{
// Session-local overrides belong to one decoded track. A missing position follows OAMD.
struct ObjectEdit
{
    uint64_t id = 0;
    float gainDb = 0;
    bool muted = false, solo = false;
    std::optional<Position> position;

    bool active() const noexcept { return gainDb != 0.f || muted || solo || position.has_value(); }
};

struct ObjectMix
{
    uint64_t generation = 0, token = 0;
    static constexpr int capacity = 17;
    std::array<ObjectEdit, capacity> edits {};

    bool matches (uint64_t plan, uint64_t track) const noexcept { return generation == plan && token == track; }
    bool active() const noexcept
    {
        for (const auto& e : edits) if (e.active()) return true;
        return false;
    }

    const ObjectEdit* find (uint64_t id) const noexcept
    {
        for (const auto& e : edits)
            if (e.id == id && e.active()) return &e;
        return nullptr;
    }
};
}
