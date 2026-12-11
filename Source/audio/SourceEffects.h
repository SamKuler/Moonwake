#pragma once

#include <juce_core/juce_core.h>
#include <algorithm>
#include <cmath>

// The transport consumes one rate. Each deck retains its own controls while
// the other one is selected, or while the source stage is bypassed.
enum class SourceDeck { vinyl, tape };

struct VinylSource
{
    bool fast = false;
    bool locked = false;
    float pitch = 0;

    double ratio() const noexcept { return (fast ? 1.35 : 1.) * (locked ? 1. : 1. + pitch * .01); }
    bool operator== (const VinylSource& other) const noexcept
    {
        return fast == other.fast && locked == other.locked && juce::exactlyEqual (pitch, other.pitch);
    }
};

struct TapeSource
{
    float speed = 0;

    double ratio() const noexcept { return 1. + speed * .01; }
    bool operator== (const TapeSource& other) const noexcept { return juce::exactlyEqual (speed, other.speed); }
};

struct SourceEffects
{
    VinylSource vinyl;
    TapeSource tape;
    SourceDeck selected = SourceDeck::vinyl;
    bool enabled = false;

    bool operator== (const SourceEffects&) const = default;
    bool active (SourceDeck deck) const noexcept { return enabled && selected == deck; }
    double ratio (SourceDeck deck) const noexcept { return deck == SourceDeck::vinyl ? vinyl.ratio() : tape.ratio(); }
    double playbackRate() const noexcept { return enabled ? ratio (selected) : 1.; }
    float trim (SourceDeck deck) const noexcept { return deck == SourceDeck::vinyl ? vinyl.pitch : tape.speed; }
    void setTrim (SourceDeck deck, float value) noexcept
    {
        const auto percent = std::isfinite (value) ? std::clamp (value, -8.f, 8.f) : 0.f;
        (deck == SourceDeck::vinyl ? vinyl.pitch : tape.speed) = std::round (percent * 100.f) / 100.f;
    }
    void toggle (SourceDeck deck) noexcept
    {
        enabled = ! active (deck);
        selected = deck;
    }
    void reset (SourceDeck deck) noexcept
    {
        if (deck == SourceDeck::vinyl) vinyl = {};
        else tape = {};
    }
};
