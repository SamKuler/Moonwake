#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

#include <cmath>
#include <optional>

class PlaybackMetadataLabel final : public juce::Label, private juce::Timer
{
public:
    juce::Rectangle<float> scrollingFrame (juce::Rectangle<float> viewport, const juce::Font& font,
                                          double speed = 30.0, double pause = 1.4)
    {
        if (! measuredFont || *measuredFont != font)
        {
            measuredFont = font;
            textWidth = std::ceil (juce::GlyphArrangement::getStringWidth (font, getText()));
            stopTimer();
        }
        const auto overflow = textWidth - viewport.getWidth();
        if (overflow <= 0.0f) return viewport;

        scrolling = true;
        const auto now = juce::Time::getMillisecondCounterHiRes() / 1000.0;
        if (! isTimerRunning() || ! juce::approximatelyEqual (lastViewportWidth, viewport.getWidth()))
        {
            started = now;
            lastViewportWidth = viewport.getWidth();
            startTimerHz (30);
        }
        const auto travel = overflow / speed;
        const auto phase = std::fmod (now - started, 2.0 * (pause + travel));
        const auto distance = phase <= pause + travel ? phase - pause : 2.0 * (pause + travel) - phase;
        const auto offset = static_cast<float> (speed * juce::jlimit (0.0, travel, distance));
        return viewport.withX (viewport.getX() - offset).withWidth (textWidth);
    }

    void paint (juce::Graphics& g) override
    {
        scrolling = false;
        juce::Label::paint (g);
        if (! scrolling) stopTimer();
    }

private:
    void textWasChanged() override { measuredFont.reset(); stopTimer(); }
    void timerCallback() override
    {
        if (isShowing()) repaint();
        else stopTimer();
    }

    std::optional<juce::Font> measuredFont;
    double started = 0.0;
    float lastViewportWidth = 0.0f, textWidth = 0.0f;
    bool scrolling = false;
};
