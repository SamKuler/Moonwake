#pragma once

#include "lyrics/LyricsDocument.h"
#include "skin/SkinRenderer.h"

#include <juce_gui_basics/juce_gui_basics.h>
#include <memory>

class UiContentTransition;

class LyricsComponent final : public juce::Component, private juce::Timer
{
public:
    LyricsComponent();
    ~LyricsComponent() override;

    void setDocument (std::shared_ptr<const LyricsDocument>);
    void setPlaybackPosition (double lyricTimeSeconds);
    void setStatus (juce::String title, juce::String detail);
    void setFollowing (bool);
    void setSeekEnabled (bool);
    void setAnnotationsVisible (bool translation, bool romanization);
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
    void focusGained (FocusChangeType) override;
    void focusLost (FocusChangeType) override;
    void mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails&) override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseMove (const juce::MouseEvent&) override;
    void mouseExit (const juce::MouseEvent&) override;
    bool keyPressed (const juce::KeyPress&) override;
    std::unique_ptr<juce::AccessibilityHandler> createAccessibilityHandler() override;

private:
    friend class LyricsComponentTests;
    friend class LyricsMultilingualTests;
    enum class Role { original, romanization, translation };
    struct Part { juce::String text; Role role = Role::original; float y = 0, height = 0; };
    struct Row { juce::String text; float y = 0, height = 0; std::vector<Part> parts; };
    [[nodiscard]] static const char* roleName (Role);
    [[nodiscard]] juce::String slotFor (Role) const;
    [[nodiscard]] juce::String rowText (int index) const;
    [[nodiscard]] bool compact() const;
    [[nodiscard]] SkinRenderContext contextFor (int index, juce::Rectangle<float>, int part = -1) const;
    [[nodiscard]] int rowAt (juce::Point<float>) const;
    [[nodiscard]] int visibleLineAt (double seconds) const;
    [[nodiscard]] float maximumScroll() const;
    void rebuildRows();
    void rebuildEdgeMasks (float height);
    bool seekToLine (int index);
    void updateFollowPosition (bool animate);
    void scrollTo (float);
    void timerCallback() override;

    std::shared_ptr<const LyricsDocument> document;
    std::vector<Row> rows;
    juce::String statusTitle, statusDetail;
    double playbackPosition = 0;
    int activeLine = -1, keyboardLine = -1, hoveredLine = -1;
    float scrollPosition = 0, targetScroll = 0, documentHeight = 0;
    float padding = 0, lineGap = 0, followAnchor = 0, followDurationMs = 0;
    juce::Image topEdgeMask, bottomEdgeMask;
    float edgeFadeHeight = 0;
    bool following = true, seekEnabled = true;
    bool showTranslation = true, showRomanization = true;
    std::unique_ptr<UiContentTransition> annotationTransition;
    double lastAnimationTime = 0, followResumeTime = 0;
};
