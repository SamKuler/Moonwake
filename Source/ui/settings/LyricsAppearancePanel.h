#pragma once

#include "skin/SkinComponentBindings.h"
#include "skin/SkinLayoutDefinition.h"
#include "LyricsFontPicker.h"
#include "ui/LyricsComponent.h"
#include <array>

class SkinManager;

class LyricsAppearancePanel final : private juce::Timer, private juce::MouseListener
{
public:
    enum class Location { appearance, desktop };
    explicit LyricsAppearancePanel (JuceSkinAdapter&, Location = Location::appearance);
    ~LyricsAppearancePanel() override;

    void addTo (juce::Component&);
    void bind (SkinComponentBindings&, SkinValidationReport&);
    void setAppearance (LyricsAppearance);
    void setBlur (LyricsAppearance::Blur);
    void commitPendingChanges();
    void refresh();
    void refreshAppearance (LyricsAppearance);
    void setAnnotationsVisible (bool translation, bool romanization);
    std::function<juce::Result (bool)> onTranslationChanged, onRomanizationChanged;
    [[nodiscard]] juce::Label& headingControl() noexcept { return heading; }
    std::function<void (const LyricsAppearance&)> onAppearancePreview;
    std::function<juce::Result (const LyricsAppearance&)> onAppearanceChanged;
    std::function<std::optional<LyricsComponent::AppearanceMetrics>()> playbackDefaults;
    static std::optional<LyricsComponent::AppearanceMetrics> playerDefaults (
        const LyricsComponent&, SkinManager&, juce::Rectangle<float>, WorkspaceMode, SkinLayoutState,
        bool supportsSystemPlayback, std::optional<double> playbackTime = {});

private:
    class SkinValueSlider final : public juce::Slider
    {
    public:
        std::function<void()> onFollowSkin;
        void mouseDown (const juce::MouseEvent& event) override
        {
            resetting = event.mods.isLeftButtonDown()
                && (event.getNumberOfClicks() == 2 || event.mods.isAltDown() || event.mods.isCommandDown());
            if (resetting) { if (onFollowSkin) onFollowSkin(); }
            else juce::Slider::mouseDown (event);
        }
        void mouseDrag (const juce::MouseEvent& event) override
        {
            if (! resetting) juce::Slider::mouseDrag (event);
        }
        void mouseUp (const juce::MouseEvent& event) override
        {
            if (! resetting) juce::Slider::mouseUp (event);
            resetting = false;
        }
    private:
        bool resetting = false;
    };
    friend class LyricsAppearancePanelTests;
    [[nodiscard]] std::array<std::pair<const char*, juce::Component*>, 13> controls();
    [[nodiscard]] juce::String componentID (const char*) const;
    void choose (const juce::String&);
    void updateControls();
    void sliderChanged (juce::Slider&);
    void followSkin (juce::Slider&);
    void timerCallback() override;
    void mouseMove (const juce::MouseEvent&) override;
    void mouseExit (const juce::MouseEvent&) override;

    const Location location;
    LyricsAppearance appearance, committed;
    std::optional<LyricsComponent::AppearanceMetrics> defaults;
    juce::Label heading, textSizeLabel, textSizeValue, lineSpacingLabel, lineSpacingValue;
    juce::Label fontLabel;
    SkinValueSlider textSize, lineSpacing;
    bool dragging = false;
    juce::ToggleButton translation { "Show translation" }, romanization { "Show pronunciation" };
    juce::TextButton reset { "Follow Skin" };
    LyricsFontPicker fontPicker;
    LyricsComponent preview;
};
