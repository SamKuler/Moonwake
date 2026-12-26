#pragma once

#include "SkinRenderer.h"

#include <functional>
#include <list>
#include <map>

using SkinAnimationPropertyMap = std::map<juce::String, SkinCompiledRenderValue>;
using SkinAnimationResourceMap =
    std::map<juce::String, std::shared_ptr<const SkinAssetCache>>;

struct SkinAnimationInput
{
    SkinControlState state;
    double normalisedValue = 0.0;
    uint64_t workspaceEntry = 0;
    bool previewEnter = false;
};

class SkinAnimationEngine final
{
public:
    using Clock = std::function<double()>;
    using EntryValueResolver = std::function<SkinCompiledRenderValue (
        const juce::String&, const SkinRenderPropertyBinding&)>;

    explicit SkinAnimationEngine (Clock = {});
    ~SkinAnimationEngine();

    [[nodiscard]] SkinAnimationPropertyMap resolve (
        const juce::String& key, const SkinRenderProgram&, const SkinAnimationInput&,
        const SkinAnimationPropertyMap& computedValues);
    [[nodiscard]] SkinAnimationPropertyMap resolve (
        const juce::String& key, const SkinRenderProgram&, const SkinAnimationInput&,
        const SkinAnimationPropertyMap& computedValues,
        const SkinAnimationResourceMap& computedResources,
        SkinAnimationResourceMap& displayedResources,
        const EntryValueResolver& resolveEntryValue = {});

    void setReduceMotionEnabled (bool enabled);
    [[nodiscard]] bool isReduceMotionEnabled() const noexcept;
    [[nodiscard]] static juce::String instanceKey (
        const juce::String& base, const juce::String& instance);
    void releaseOwner (const juce::String& owner);
    void cancelAll();
    [[nodiscard]] size_t activeTransitionCount() const noexcept;
    [[nodiscard]] bool isTimerNeeded() const;
    [[nodiscard]] bool isTimerNeededFor (const juce::String& key) const;

    [[nodiscard]] static double applyEasing (SkinAnimationEasing, double progress);
    [[nodiscard]] static SkinCompiledRenderValue interpolateValue (
        const SkinCompiledRenderValue& from, const SkinCompiledRenderValue& to,
        double progress);

    struct TransitionState;
    struct TargetState;

private:
    using Channel = std::pair<juce::String, juce::String>;
    using History = std::list<juce::String>;

    [[nodiscard]] double now() const;
    [[nodiscard]] History& historyFor (const juce::String& key);
    [[nodiscard]] TargetState& targetFor (const juce::String& key);

    Clock clock;
    bool reduceMotion = false;
    std::map<Channel, TransitionState> active;
    History controlHistory, instanceHistory;
    std::map<juce::String, TargetState> targets;

    JUCE_DECLARE_WEAK_REFERENCEABLE (SkinAnimationEngine)
};
