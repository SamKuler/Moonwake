#pragma once

#include <juce_animation/juce_animation.h>
#include <juce_events/juce_events.h>

#include <functional>
#include <memory>
#include <optional>

class UiValueAnimation final : private juce::Timer
{
public:
    UiValueAnimation() = default;
    ~UiValueAnimation() override { cancel(); }

    void start (float from, float to, int durationMs,
                std::function<void (float)> onValue,
                std::function<void()> onComplete = {})
    {
        cancel();
        auto next = std::make_shared<Run>();
        next->onComplete = std::move (onComplete);
        next->deadline = juce::Time::getMillisecondCounterHiRes() + durationMs;
        run = next;
        if (durationMs <= 0 || juce::approximatelyEqual (from, to))
        {
            juce::WeakReference<UiValueAnimation> safe (this);
            if (onValue) onValue (to);
            if (safe != nullptr && run == next) finish (next);
            return;
        }
        next->animator.emplace (juce::ValueAnimatorBuilder {}
            .withDurationMs (durationMs)
            .withEasing (juce::Easings::createEaseOut())
            .withValueChangedCallback ([from, to, callback = std::move (onValue)] (float progress)
            {
                if (callback) callback (from + (to - from) * progress);
            }).build());
        next->updater.addAnimator (*next->animator);
        next->animator->start();
        startTimerHz (60);
        timerCallback();
    }

    void cancel()
    {
        stopTimer();
        run.reset();
    }

    [[nodiscard]] bool isRunning() const noexcept { return run != nullptr; }

[[nodiscard]] int remainingMilliseconds() const noexcept
    { return run == nullptr ? 0 : juce::jmax (0, juce::roundToInt (run->deadline - juce::Time::getMillisecondCounterHiRes())); }

private:
    struct Run
    {
        double deadline = 0.0;
        juce::AnimatorUpdater updater;
        std::optional<juce::Animator> animator;
        std::function<void()> onComplete;
    };

    void timerCallback() override
    {
        const auto current = run;
        if (current == nullptr) return;
        juce::WeakReference<UiValueAnimation> safe (this);
        current->updater.update();
        if (safe != nullptr && run == current && current->animator->isComplete())
            finish (current);
    }

    void finish (const std::shared_ptr<Run>& completed)
    {
        auto onComplete = std::move (completed->onComplete);
        cancel();
        if (onComplete) onComplete();
    }

    std::shared_ptr<Run> run;
    JUCE_DECLARE_WEAK_REFERENCEABLE (UiValueAnimation)
    JUCE_DECLARE_NON_COPYABLE (UiValueAnimation)
};
