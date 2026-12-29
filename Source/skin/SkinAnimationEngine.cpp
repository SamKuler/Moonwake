#include "SkinAnimationEngine.h"

#include <algorithm>
#include <cmath>
#include <set>

struct SkinAnimationEngine::TransitionState
{
    SkinCompiledRenderValue from = 0.0;
    SkinCompiledRenderValue to = 0.0;
    double startMs = 0.0;
    int durationMs = 0;
    SkinAnimationEasing easing = SkinAnimationEasing::linear;
    bool interpolable = true;
    bool respectReduceMotion = true;
    bool entering = false;
    std::shared_ptr<const SkinAssetCache> fromResource;
    std::shared_ptr<const SkinAssetCache> toResource;
};

struct SkinAnimationEngine::TargetState
{
    SkinAnimationInput input;
    SkinAnimationPropertyMap values;
    SkinAnimationResourceMap resources;
    History::iterator position;
    bool initialised = false;
};

namespace
{
constexpr size_t channelLimit = 128;
constexpr size_t historyLimit = 1024;
constexpr auto instanceSeparator = "::";

double srgbToLinear (double value)
{
    value = juce::jlimit (0.0, 1.0, value);
    return value <= 0.04045 ? value / 12.92
                            : std::pow ((value + 0.055) / 1.055, 2.4);
}

double linearToSrgb (double value)
{
    value = juce::jlimit (0.0, 1.0, value);
    return value <= 0.0031308 ? value * 12.92
                              : 1.055 * std::pow (value, 1.0 / 2.4) - 0.055;
}

SkinCompiledRenderValue displayedValue (
    const SkinAnimationEngine::TransitionState& transition, double time)
{
    if (transition.durationMs <= 0 || time >= transition.startMs + transition.durationMs)
        return transition.to;
    if (time <= transition.startMs) return transition.from;
    const auto raw = (time - transition.startMs) / transition.durationMs;
    return SkinAnimationEngine::interpolateValue (
        transition.from, transition.to,
        transition.interpolable
            ? SkinAnimationEngine::applyEasing (transition.easing, raw)
            : (raw >= 1.0 ? 1.0 : 0.0));
}

std::shared_ptr<const SkinAssetCache> displayedResource (
    const SkinAnimationEngine::TransitionState& transition, double time)
{
    return transition.durationMs <= 0
            || time >= transition.startMs + transition.durationMs
        ? transition.toResource : transition.fromResource;
}

bool stateValue (const SkinControlState& state, SkinAnimationTrigger trigger)
{
    switch (trigger)
    {
        case SkinAnimationTrigger::hover: return state.hover;
        case SkinAnimationTrigger::pressed: return state.pressed;
        case SkinAnimationTrigger::selected: return state.selected;
        case SkinAnimationTrigger::focused: return state.focused;
        case SkinAnimationTrigger::disabled: return ! state.enabled;
        case SkinAnimationTrigger::value:
        case SkinAnimationTrigger::workspaceEnter:
        case SkinAnimationTrigger::previewEnter:
            break;
    }
    return false;
}

bool isEntry (SkinAnimationTrigger trigger)
{
    return trigger == SkinAnimationTrigger::workspaceEnter
        || trigger == SkinAnimationTrigger::previewEnter;
}

bool renderValuesEqual (const SkinCompiledRenderValue& first,
                        const SkinCompiledRenderValue& second)
{
    if (first.index() != second.index()) return false;
    if (const auto* value = std::get_if<double> (&first))
        return juce::exactlyEqual (*value, std::get<double> (second));
    if (const auto* value = std::get_if<bool> (&first))
        return *value == std::get<bool> (second);
    if (const auto* value = std::get_if<juce::String> (&first))
        return *value == std::get<juce::String> (second);
    if (const auto* value = std::get_if<juce::Colour> (&first))
        return *value == std::get<juce::Colour> (second);
    if (const auto* value = std::get_if<SkinFontValue> (&first))
    {
        const auto& other = std::get<SkinFontValue> (second);
        return value->lineHeight == other.lineHeight && value->sizeUnit == other.sizeUnit
            && value->source == other.source && value->families == other.families
            && value->weight == other.weight && value->italic == other.italic
            && juce::exactlyEqual (value->tracking, other.tracking);
    }
    const auto& value = std::get<SkinGradientValue> (first);
    const auto& other = std::get<SkinGradientValue> (second);
    if (value.type != other.type || ! juce::exactlyEqual (value.angle, other.angle)
        || ! juce::exactlyEqual (value.centreX, other.centreX)
        || ! juce::exactlyEqual (value.centreY, other.centreY)
        || ! juce::exactlyEqual (value.radius, other.radius)
        || value.stops.size() != other.stops.size())
        return false;
    for (size_t i = 0; i < value.stops.size(); ++i)
        if (! juce::exactlyEqual (value.stops[i].position, other.stops[i].position)
            || value.stops[i].colour != other.stops[i].colour)
            return false;
    return true;
}
} // namespace

SkinAnimationEngine::SkinAnimationEngine (Clock clockToUse)
    : clock (std::move (clockToUse))
{
    if (! clock)
        clock = [] { return juce::Time::getMillisecondCounterHiRes(); };
}

SkinAnimationEngine::~SkinAnimationEngine() = default;

juce::String SkinAnimationEngine::instanceKey (
    const juce::String& base, const juce::String& instance)
{
    return instance.isEmpty() ? base : base + instanceSeparator + instance;
}

SkinAnimationEngine::History& SkinAnimationEngine::historyFor (const juce::String& key)
{
    // Scrolling through virtual rows must leave the layout and control histories intact.
    return key.contains (instanceSeparator) ? instanceHistory : controlHistory;
}

SkinAnimationEngine::TargetState& SkinAnimationEngine::targetFor (const juce::String& key)
{
    auto& history = historyFor (key);
    auto [it, inserted] = targets.try_emplace (key);
    auto& target = it->second;
    if (! inserted)
        history.splice (history.end(), history, target.position);
    else
    {
        static_assert (historyLimit > channelLimit);
        while (history.size() >= historyLimit)
        {
            const auto& oldest = history.front();
            const auto channel = active.lower_bound ({ oldest, {} });
            if (channel != active.end() && channel->first.first == oldest)
            {
                // Keep in-flight targets hot across a burst of new rows.
                history.splice (history.end(), history, history.begin());
                continue;
            }
            targets.erase (oldest);
            history.pop_front();
        }
        target.position = history.insert (history.end(), key);
    }
    return target;
}

SkinAnimationPropertyMap SkinAnimationEngine::resolve (
    const juce::String& key, const SkinRenderProgram& program,
    const SkinAnimationInput& input, const SkinAnimationPropertyMap& computedValues)
{
    SkinAnimationResourceMap ignoredResources;
    return resolve (key, program, input, computedValues, {}, ignoredResources);
}

SkinAnimationPropertyMap SkinAnimationEngine::resolve (
    const juce::String& key, const SkinRenderProgram& program,
    const SkinAnimationInput& input, const SkinAnimationPropertyMap& computedValues,
    const SkinAnimationResourceMap& computedResources,
    SkinAnimationResourceMap& displayedResources, const EntryValueResolver& resolveEntryValue)
{
    const auto time = now();
    std::erase_if (active, [time] (const auto& channel)
    {
        return time >= channel.second.startMs + channel.second.durationMs;
    });
    auto& previous = targetFor (key);

    const bool pointerClearedFocus = input.state.pointerInput && previous.input.state.focused && ! input.state.focused;
    std::vector<SkinAnimationTrigger> triggered;
    if (previous.initialised)
    {
        for (const auto trigger : { SkinAnimationTrigger::selected,
                                    SkinAnimationTrigger::hover,
                                    SkinAnimationTrigger::pressed,
                                    SkinAnimationTrigger::focused,
                                    SkinAnimationTrigger::disabled })
        {
            const auto enabled = stateValue (input.state, trigger);
            // Focus may have masked an active variant without changing its input state.
            if (stateValue (previous.input.state, trigger) != enabled || (pointerClearedFocus && enabled))
                triggered.push_back (trigger);
        }
        if (std::abs (previous.input.normalisedValue - input.normalisedValue) > 1.0e-12)
            triggered.push_back (SkinAnimationTrigger::value);
    }
    if (input.workspaceEntry != 0 && previous.input.workspaceEntry != input.workspaceEntry)
        triggered.push_back (SkinAnimationTrigger::workspaceEnter);
    // Each preview owns an engine. Apply its patch last on shared properties.
    if (input.previewEnter && ! previous.initialised)
        triggered.push_back (SkinAnimationTrigger::previewEnter);

    const auto currentFor = [&] (const juce::String& property,
                                 const SkinCompiledRenderValue& fallback)
    {
        const auto activeTransition = active.find ({ key, property });
        if (activeTransition != active.end())
            return displayedValue (activeTransition->second, time);
        const auto old = previous.values.find (property);
        return old != previous.values.end() ? old->second : fallback;
    };
    const auto currentResourceFor = [&] (
        const juce::String& property,
        std::shared_ptr<const SkinAssetCache> fallback)
    {
        const auto activeTransition = active.find ({ key, property });
        if (activeTransition != active.end())
            return displayedResource (activeTransition->second, time);
        const auto old = previous.resources.find (property);
        return old != previous.resources.end() ? old->second : std::move (fallback);
    };

    std::set<juce::String> retargetedProperties;
    for (const auto trigger : triggered)
    {
        if (trigger == SkinAnimationTrigger::focused && pointerClearedFocus) continue;
        const auto transitionIt = program.transitions.find (trigger);
        if (transitionIt == program.transitions.end()) continue;
        const auto& transition = transitionIt->second;
        const bool stillActive = pointerClearedFocus && stateValue (previous.input.state, trigger) && stateValue (input.state, trigger);
        const auto collapse = reduceMotion && transition.respectReduceMotion;
        for (const auto& property : transition.properties)
        {
            const auto target = computedValues.find (property);
            if (target == computedValues.end()) continue;
            if (stillActive)
            {
                const auto old = previous.values.find (property);
                if (old != previous.values.end() && renderValuesEqual (old->second, target->second)) continue;
            }
            auto from = currentFor (property, target->second);
            const auto targetResource = computedResources.find (property);
            auto fromResource = currentResourceFor (
                property, targetResource != computedResources.end()
                              ? targetResource->second : nullptr);
            const Channel channelKey { key, property };
            if (collapse || transition.durationMs == 0
                || (active.size() >= channelLimit && ! active.contains (channelKey)))
            {
                active.erase (channelKey);
                continue;
            }
            if (isEntry (trigger))
            {
                const auto& binding = transition.from.at (property);
                from = resolveEntryValue ? resolveEntryValue (property, binding)
                                         : binding.resolve ({}, {});
                fromResource = binding.assets;
            }
            bool interpolable = false;
            const auto descriptor = program.propertyDescriptors.find (property);
            if (descriptor != program.propertyDescriptors.end() && descriptor->second != nullptr)
                interpolable = descriptor->second->interpolable;
            else
                interpolable = std::holds_alternative<double> (target->second)
                            || std::holds_alternative<juce::Colour> (target->second);
            active.insert_or_assign (channelKey,
                TransitionState { std::move (from), target->second,
                                  time + transition.delayMs, transition.durationMs,
                                  transition.easing, interpolable,
                                  transition.respectReduceMotion, isEntry (trigger),
                                  std::move (fromResource),
                                  targetResource != computedResources.end()
                                      ? targetResource->second : nullptr });
            retargetedProperties.insert (property);
        }
    }

    for (auto it = active.lower_bound ({ key, {} }); it != active.end() && it->first.first == key;)
    {
        const auto& property = it->first.second;
        if (retargetedProperties.contains (property))
        {
            ++it;
            continue;
        }
        const auto target = computedValues.find (property);
        const auto targetResource = computedResources.find (property);
        const auto resource = targetResource != computedResources.end()
            ? targetResource->second : nullptr;
        if (target == computedValues.end() || it->second.toResource != resource)
            it = active.erase (it);
        else if (renderValuesEqual (it->second.to, target->second))
            ++it;
        else if (it->second.entering && triggered.empty())
        {
            // A responsive layout can change the endpoint while the entry clock keeps running.
            it->second.to = target->second;
            ++it;
        }
        else
            it = active.erase (it);
    }

    previous.input = input;
    previous.values.clear();
    previous.resources.clear();
    // Entry patches supply their own starting values. Only state changes read prior properties.
    for (const auto& [trigger, transition] : program.transitions)
        if (! isEntry (trigger) && transition.durationMs > 0)
            for (const auto& property : transition.properties)
                if (const auto value = computedValues.find (property); value != computedValues.end())
                {
                    previous.values.insert (*value);
                    if (const auto resource = computedResources.find (property); resource != computedResources.end())
                        previous.resources.insert (*resource);
                }
    previous.initialised = true;

    auto displayed = computedValues;
    displayedResources = computedResources;
    for (auto it = active.lower_bound ({ key, {} }); it != active.end() && it->first.first == key; ++it)
    {
        const auto& property = it->first.second;
        const auto& transition = it->second;
        displayed[property] = displayedValue (transition, time);
        if (const auto resource = displayedResource (transition, time))
            displayedResources.insert_or_assign (property, resource);
        else
            displayedResources.erase (property);
    }
    return displayed;
}

void SkinAnimationEngine::setReduceMotionEnabled (bool enabled)
{
    reduceMotion = enabled;
    if (enabled)
    {
        for (auto it = active.begin(); it != active.end();)
            if (it->second.respectReduceMotion)
                it = active.erase (it);
            else
                ++it;
    }
}

bool SkinAnimationEngine::isReduceMotionEnabled() const noexcept
{
    return reduceMotion;
}

void SkinAnimationEngine::releaseOwner (const juce::String& owner)
{
    const auto prefix = owner + ":";
    for (auto it = active.lower_bound ({ prefix, {} });
         it != active.end() && it->first.first.startsWith (prefix);)
        it = active.erase (it);
    for (auto it = targets.lower_bound (prefix);
         it != targets.end() && it->first.startsWith (prefix);)
    {
        historyFor (it->first).erase (it->second.position);
        it = targets.erase (it);
    }
}

void SkinAnimationEngine::cancelAll()
{
    active.clear();
    targets.clear();
    controlHistory.clear();
    instanceHistory.clear();
}

size_t SkinAnimationEngine::activeTransitionCount() const noexcept
{
    return active.size();
}

bool SkinAnimationEngine::isTimerNeeded() const
{
    const auto time = now();
    return std::any_of (active.begin(), active.end(), [time] (const auto& channel)
    {
        return time < channel.second.startMs + channel.second.durationMs;
    });
}

bool SkinAnimationEngine::isTimerNeededFor (const juce::String& key) const
{
    const auto nestedPrefix = key + ":";
    const auto time = now();
    return std::any_of (active.begin(), active.end(), [&] (const auto& channel)
    {
        return time < channel.second.startMs + channel.second.durationMs
            && (channel.first.first == key || channel.first.first.startsWith (nestedPrefix));
    });
}

double SkinAnimationEngine::applyEasing (SkinAnimationEasing easing, double progress)
{
    const auto x = juce::jlimit (0.0, 1.0, progress);
    switch (easing)
    {
        case SkinAnimationEasing::linear: return x;
        case SkinAnimationEasing::easeIn: return x * x;
        case SkinAnimationEasing::easeOut: return 1.0 - (1.0 - x) * (1.0 - x);
        case SkinAnimationEasing::easeInOut:
            return x < 0.5 ? 2.0 * x * x
                           : 1.0 - std::pow (-2.0 * x + 2.0, 2.0) / 2.0;
        case SkinAnimationEasing::springGentle:
        {
            if (x <= 0.0 || x >= 1.0) return x;
            const auto value = 1.0 - std::exp (-7.0 * x) * std::cos (10.0 * x);
            return juce::jlimit (0.0, 1.0, value);
        }
    }
    return x;
}

SkinCompiledRenderValue SkinAnimationEngine::interpolateValue (
    const SkinCompiledRenderValue& from, const SkinCompiledRenderValue& to,
    double progress)
{
    const auto x = juce::jlimit (0.0, 1.0, progress);
    if (const auto* fromNumber = std::get_if<double> (&from))
        if (const auto* toNumber = std::get_if<double> (&to))
            return *fromNumber + (*toNumber - *fromNumber) * x;

    if (const auto* fromColour = std::get_if<juce::Colour> (&from))
        if (const auto* toColour = std::get_if<juce::Colour> (&to))
        {
            const auto a0 = static_cast<double> (fromColour->getFloatAlpha());
            const auto a1 = static_cast<double> (toColour->getFloatAlpha());
            const auto alpha = a0 + (a1 - a0) * x;
            std::array<double, 3> components {};
            const std::array<double, 3> fromSrgb {
                fromColour->getFloatRed(), fromColour->getFloatGreen(),
                fromColour->getFloatBlue()
            };
            const std::array<double, 3> toSrgb {
                toColour->getFloatRed(), toColour->getFloatGreen(),
                toColour->getFloatBlue()
            };
            for (size_t i = 0; i < components.size(); ++i)
            {
                const auto premultiplied = srgbToLinear (fromSrgb[i]) * a0 * (1.0 - x)
                                         + srgbToLinear (toSrgb[i]) * a1 * x;
                components[i] = alpha > 0.0 ? linearToSrgb (premultiplied / alpha) : 0.0;
            }
            return juce::Colour::fromFloatRGBA (
                static_cast<float> (components[0]), static_cast<float> (components[1]),
                static_cast<float> (components[2]), static_cast<float> (alpha));
        }

    return x >= 1.0 ? to : from;
}

double SkinAnimationEngine::now() const
{
    return clock();
}
