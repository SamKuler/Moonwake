#pragma once

#include "lyrics/LyricsDocument.h"
#include "lyrics/LyricsAppearance.h"
#include "skin/SkinRenderer.h"
#include "skin/SkinFontResolver.h"

#include <juce_gui_basics/juce_gui_basics.h>
#include <functional>
#include <memory>
#include <optional>

class JuceSkinAdapter;
class UiContentTransition;

class LyricsComponent final : public juce::Component, private juce::Timer
{
public:
    LyricsComponent();
    ~LyricsComponent() override;

    void setDocument (std::shared_ptr<const LyricsDocument>, juce::String trackIdentity = {},
                      std::optional<double> initialPosition = {}, double endPosition = 0.0);
    void suspendPlaybackUpdates();
    void setPlaybackPosition (double lyricTimeSeconds, const juce::String& trackIdentity = {}, double endPosition = 0.0);
    bool setStatus (juce::String title, juce::String detail);
    void setTranslatedStatus (juce::String titleId, std::function<juce::String()> detail = {});
    const juce::String& getStatusTitle() const noexcept { return statusTitle; }
    const juce::String& getStatusDetail() const noexcept { return statusDetail; }
    void setFollowing (bool);
    void setDisplayedCueCount (int);
    void setSeekEnabled (bool);
    void setAnnotationsVisible (bool translation, bool romanization);
    void setFontFamily (juce::String);
    struct AppearanceMetrics { float textSizePoints, lineGapPoints; };
    void setAppearance (LyricsAppearance, std::optional<AppearanceMetrics> previewDefaults = {});
    void setContentOpacity (float);
    [[nodiscard]] LyricsAppearance getAppearance() const { return appearance; }
    [[nodiscard]] std::optional<AppearanceMetrics> getAppearanceMetrics() const;
    [[nodiscard]] std::optional<AppearanceMetrics> getSkinMetrics (const JuceSkinAdapter&,
                                                                  const juce::Component* playbackView = nullptr,
                                                                  std::optional<double> playbackTime = {}) const;
    [[nodiscard]] const juce::String& getFontFamily() const noexcept { return appearance.fontFamily; }
    [[nodiscard]] bool isTranslationVisible() const noexcept { return showTranslation; }
    [[nodiscard]] bool isRomanizationVisible() const noexcept { return showRomanization; }
    [[nodiscard]] bool hasTranslation() const;
    [[nodiscard]] bool hasRomanization() const;
    [[nodiscard]] bool isFollowing() const noexcept { return following; }

    std::function<bool (double)> onSeek;
    std::function<bool()> onOpenDocument;
    std::function<void (bool)> onFollowingChanged;
    std::function<std::optional<SkinExpressionValue> (std::string_view)> extraContext;

    void paint (juce::Graphics&) override;
    void resized() override;
    void lookAndFeelChanged() override;
    void enablementChanged() override;
    void focusGained (FocusChangeType) override;
    void focusLost (FocusChangeType) override;
    void mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails&) override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseMove (const juce::MouseEvent&) override;
    void mouseEnter (const juce::MouseEvent&) override;
    void mouseExit (const juce::MouseEvent&) override;
    bool keyPressed (const juce::KeyPress&) override;
    std::unique_ptr<juce::AccessibilityHandler> createAccessibilityHandler() override;

private:
    friend class LyricsComponentTests;
    friend class LyricsMultilingualTests;
    friend class DesktopLyricsWindow;
    friend class SkinReadingStyleTests;
    enum class Role { original, romanization, translation };
    struct Part
    {
        juce::String text;
        Role role = Role::original;
        float y = 0, height = 0;
        juce::Image blurredText {};
        bool requiresBatches = false;
        float glyphOutset = 0;
    };
    struct Row { juce::String text; float y = 0, height = 0; std::vector<Part> parts; };
    [[nodiscard]] static const char* roleName (Role);
    [[nodiscard]] juce::String slotFor (Role) const;
    [[nodiscard]] juce::String rowText (int index) const;
    [[nodiscard]] bool compact() const;
    [[nodiscard]] bool reduceMotion() const;
    [[nodiscard]] SkinRenderContext baseContextFor (int index, juce::Rectangle<float>, int part,
                                                    const char* presentation = nullptr) const;
    [[nodiscard]] SkinRenderContext contextFor (int index, juce::Rectangle<float>, int part = -1) const;
    [[nodiscard]] int rowAt (juce::Point<float>) const;
    [[nodiscard]] int visibleLineAt (double seconds) const;
    [[nodiscard]] float maximumScroll() const;
    void rebuildRows();
    void applyTextSize (SkinRenderContext&) const;
    void rebuildEdgeMasks (float height);
    void drawPart (juce::Graphics&, int row, int part, juce::Rectangle<float>, bool inactive = false);
    void drawBlurredPart (juce::Graphics&, int row, int part, juce::Rectangle<float>, float amount);
    bool seekToLine (int index);
    void updateFollowPosition (bool animate);
    void scrollTo (float);
    void updateHoveredLine();
    void refreshTranslatedStatus();
    bool setStatusText (juce::String title, juce::String detail);
    void applyWordAnimation (SkinRenderContext&, int row, int textOffset = 0) const;
    void timerCallback() override;
    [[nodiscard]] juce::Font textFont (const SkinFontValue&, float) const;

    std::shared_ptr<const LyricsDocument> document;
    std::vector<Row> rows;
    juce::String statusTitle, statusDetail, documentTrackIdentity;
    juce::String statusTitleId;
    std::function<juce::String()> statusDetailText;
    LyricsAppearance appearance;
    std::optional<float> textSizePoints, lineGapPoints;
    float contentOpacity = 1.0f;
    mutable std::vector<SkinResolvedFontFace> fontFaces;
    double playbackPosition = 0, playbackEndPosition = 0;
    int activeLine = -1, keyboardLine = -1, hoveredLine = -1;
    std::optional<juce::Point<float>> mousePosition;
    float scrollPosition = 0, targetScroll = 0, documentHeight = 0;
    float padding = 0, lineGap = 0, followAnchor = 0, followDurationMs = 0;
    float annotationGapRatio = 0.25f, wordLift = 2.0f, pendingOpacity = 0.52f;
    float desktopLineHeightRatio = 1.28f, futureOpacity = 0.68f;
    float inactiveBlurRadius = 0, focusActivation = 0;
    float blurDistance = 0.44f, blurContrastLoss = 0.36f, blurContrastRate = 6.0f;
    juce::Image topEdgeMask, bottomEdgeMask;
    float edgeFadeHeight = 0;
    int displayedCueCount = 0;
    bool desktopLineOverflows = false;
    bool following = true, seekEnabled = true, playbackSuspended = false;
    bool showTranslation = true, showRomanization = true;
    std::unique_ptr<UiContentTransition> annotationTransition;
    double lastAnimationTime = 0, followResumeTime = 0;
};
