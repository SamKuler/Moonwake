#pragma once

#include "skin/SkinAnimationEngine.h"
#include "skin/SkinRenderer.h"
#include "skin/SkinRowLayout.h"
#include "skin/SkinControlStyle.h"

#include <juce_gui_basics/juce_gui_basics.h>

#include <functional>
#include <map>
#include <memory>
#include <vector>

class SkinPopupExit;
class SkinSession;
class SkinTokenStore;
class ScrollBarAutoFade;

class JuceSkinAdapter final : public juce::LookAndFeel_V4,
                              private juce::ComponentListener,
                              private juce::Timer
{
public:
    struct RuntimeBinding
    {
        const SkinRenderStyleEntry* styleEntry = nullptr;
        SkinAnimationEngine* animations = nullptr;
        SkinRuntimeFaultSink* faultSink = nullptr;
        bool requiredComponent = false;
        const SkinSession* session = nullptr;
    };

    using StyleProvider = std::function<RuntimeBinding (
        const juce::Component&, SkinRenderTarget, const juce::String& style)>;

    JuceSkinAdapter (StyleProvider, SkinRenderer&);
    ~JuceSkinAdapter() override;

    enum class ButtonMark { none, menu, showSection, hideSection, showBottomInspector, hideBottomInspector,
                            showLeftInspector, hideLeftInspector, showRightInspector, hideRightInspector,
                            sectionExpanded, sectionCollapsed };
    static void setButtonMark (juce::Button&, ButtonMark);
    static const juce::Identifier styleProperty;
    static const juce::Identifier scaleFactorProperty;
    [[nodiscard]] static float renderingScaleFactorFor (const juce::Component&);
    static const juce::Identifier presentationProperty;
    static const juce::Identifier focusVisibleProperty;
    [[nodiscard]] static bool hasVisibleKeyboardFocus (const juce::Component&, bool includeChildren = false);
    [[nodiscard]] bool isAnimationDriveActive() const noexcept;

    void drawButtonBackground (juce::Graphics&, juce::Button&, const juce::Colour&,
                               bool highlighted, bool down) override;
    void drawButtonText (juce::Graphics&, juce::TextButton&, bool highlighted,
                         bool down) override;
    void drawToggleButton (juce::Graphics&, juce::ToggleButton&, bool highlighted,
                           bool down) override;
    void drawComboBox (juce::Graphics&, int width, int height, bool down,
                       int buttonX, int buttonY, int buttonW, int buttonH,
                       juce::ComboBox&) override;
    void drawComboBoxTextWhenNothingSelected (juce::Graphics&, juce::ComboBox&, juce::Label&) override;
    juce::Label* createComboBoxTextBox (juce::ComboBox&) override;
    void positionComboBoxText (juce::ComboBox&, juce::Label&) override;
    void fillTextEditorBackground (juce::Graphics&, int width, int height,
                                   juce::TextEditor&) override;
    void drawTextEditorOutline (juce::Graphics&, int width, int height,
                                juce::TextEditor&) override;
    void drawLinearSlider (juce::Graphics&, int x, int y, int width, int height,
                           float sliderPos, float minSliderPos, float maxSliderPos,
                           juce::Slider::SliderStyle, juce::Slider&) override;
    void drawRotarySlider (juce::Graphics&, int x, int y, int width, int height,
                           float sliderPos, float startAngle, float endAngle,
                           juce::Slider&) override;
    juce::Slider::SliderLayout getSliderLayout (juce::Slider&) override;
    int getSliderThumbRadius (juce::Slider&) override;
    void drawProgressBar (juce::Graphics&, juce::ProgressBar&, int width, int height,
                          double progress, const juce::String&) override;
    void drawScrollbar (juce::Graphics&, juce::ScrollBar&, int x, int y,
                        int width, int height, bool vertical, int thumbStart,
                        int thumbSize, bool over, bool down) override;
    void drawScrollbarButton (juce::Graphics&, juce::ScrollBar&, int width,
                              int height, int buttonDirection, bool vertical,
                              bool over, bool down) override;
    int getDefaultScrollbarWidth() override;
    int getMinimumScrollbarThumbSize (juce::ScrollBar&) override;
    juce::Font getPopupMenuFont() override;
    int getPopupMenuBorderSize() override;
    void preparePopupMenuWindow (juce::Component&) override;
    void drawResizableFrame (juce::Graphics&, int, int, const juce::BorderSize<int>&) override;
    void getIdealPopupMenuItemSize (const juce::String&, bool separator, int standardHeight,
                                    int& width, int& height) override;
    juce::Rectangle<int> getTooltipBounds (const juce::String&, juce::Point<int>,
                                          juce::Rectangle<int>) override;
    void setTooltipTarget (juce::Component* component, juce::Component* coordinateParent = nullptr)
    {
        tooltipTarget = component;
        tooltipCoordinateParent = component != nullptr ? coordinateParent : nullptr;
    }
    void drawPopupMenuBackground (juce::Graphics&, int width, int height) override;
    // Menu elevation is owned by the skin renderer.
    int getMenuWindowFlags() override { return 0; }
    void drawPopupMenuItem (juce::Graphics&, const juce::Rectangle<int>&,
                            bool separator, bool active, bool highlighted,
                            bool ticked, bool hasSubMenu, const juce::String& text,
                            const juce::String& shortcut, const juce::Drawable* icon,
                            const juce::Colour* textColour) override;
    void drawPopupMenuItemWithOptions (
        juce::Graphics&, const juce::Rectangle<int>& area, bool highlighted,
        const juce::PopupMenu::Item&, const juce::PopupMenu::Options&) override;
    void drawPopupMenuValue (juce::Graphics&, const juce::PopupMenu::CustomComponent&,
                             bool ticked, const juce::String& text, const juce::String& value);
    void drawPopupMenuSectionHeader (juce::Graphics&,
                                     const juce::Rectangle<int>& area,
                                     const juce::String& sectionName) override;
    void drawPopupMenuUpDownArrow (juce::Graphics&, int width, int height,
                                   bool isScrollUpArrow) override;
    void drawPopupMenuColumnSeparatorWithOptions (
        juce::Graphics&, const juce::Rectangle<int>&,
        const juce::PopupMenu::Options&) override;
    void drawTooltip (juce::Graphics&, const juce::String& text,
                      int width, int height) override;
    void drawTableHeaderBackground (juce::Graphics&,
                                    juce::TableHeaderComponent&) override;
    void drawTableHeaderColumn (juce::Graphics&, juce::TableHeaderComponent&,
                                const juce::String& name, int columnId,
                                int width, int height, bool over, bool down,
                                int flags) override;
    void drawLabel (juce::Graphics&, juce::Label&) override;

    void configureListBox (juce::ListBox&) const;
    void configureListContentClip (juce::ListBox&, SkinRenderTarget) const;
    void configureTextEditor (juce::TextEditor&) const;
    [[nodiscard]] std::optional<SkinResolvedRowLayout> rowLayoutFor (
        const juce::Component&, SkinRenderTarget, SkinRenderContext = {}) const;
    [[nodiscard]] std::optional<SkinResolvedControlStyle> controlStyleFor (
        const juce::Component&, SkinRenderTarget, SkinRenderContext = {}, const juce::String& forcedStyle = {}) const;
    [[nodiscard]] bool usesContext (const juce::Component&, SkinRenderTarget, juce::StringRef) const;
    void applyActionIcon (juce::Button&, const juce::Component& owner, SkinRenderTarget,
                          juce::StringRef iconSlot, juce::StringRef textSlot, juce::StringRef glyph) const;
    [[nodiscard]] bool slotUsesContext (const juce::Component& owner, SkinRenderTarget ownerTarget,
                                        juce::StringRef slot, SkinRenderTarget slotTarget, juce::StringRef context) const;
    [[nodiscard]] bool ownsRotaryIndicator (const juce::Slider&) const;
    bool hasSlotStyle (const juce::Component& owner, SkinRenderTarget, juce::StringRef slot) const;
    void applySlotStyle (juce::Component& child, const juce::Component& owner,
                         SkinRenderTarget ownerTarget, juce::StringRef slot, juce::StringRef fallback = {}) const;
    struct ListBoxRowGeometry
    {
        juce::Rectangle<float> title;
        juce::Rectangle<float> location;
        juce::Rectangle<float> duration;
        juce::Rectangle<float> artist {};
        juce::Rectangle<float> album {};
        juce::Rectangle<float> index {};
        std::optional<juce::Rectangle<float>> surface {};

        static ListBoxRowGeometry proportional (float width, float height)
        {
            return { { 0.0f, 0.0f, width * 0.5f, height },
                     { width * 0.5f, 0.0f, width * 0.3f, height },
                     { width * 0.8f, 0.0f, width * 0.2f, height } };
        }
    };

    struct ArtworkImageStyle
    {
        juce::Rectangle<float> bounds;
        float cornerRadius = 0.0f;
        bool clip = false;
        float opacity = 1.0f;
        bool visible = true;
    };

    bool drawListBoxBackground (juce::Graphics&, juce::ListBox&,
                                int rowCount = 0, int columnCount = 3);
    void drawListBoxRow (juce::Graphics&, juce::Component&, int rowNumber,
                         int width, int height, bool selected,
                         const juce::String& primaryText,
                         const juce::String& locationText = {},
                         const juce::String& durationText = {},
                         const std::optional<ListBoxRowGeometry>& geometry = std::nullopt,
                         bool hovered = false, bool pressed = false,
                         bool available = true,
                         const juce::String& artist = {},
                         const juce::String& album = {},
                         bool playing = false, bool favourite = false, int dropEdge = 0,
                         bool playbackActive = false, double playbackSeconds = 0.0);

    [[nodiscard]] std::optional<ArtworkImageStyle> artworkImageStyleFor (
        const juce::Component&, SkinRenderContext) const;
    [[nodiscard]] std::optional<ArtworkImageStyle> artworkAmbienceStyleFor (
        const juce::Component&, SkinRenderContext) const;

    bool drawCustomComponent (juce::Graphics&, const juce::Component&,
                              SkinRenderTarget, SkinRenderContext,
                              const juce::String& instanceKey = {});
    bool drawCustomSlot (juce::Graphics&, const juce::Component& owner,
                         SkinRenderTarget ownerTarget, juce::StringRef slotName,
                         SkinRenderTarget slotTarget, SkinRenderContext,
                         const juce::String& instanceKey = {});

    [[nodiscard]] int durationFor (const juce::Component&, SkinRenderTarget, juce::StringRef key, int fallback) const;
    [[nodiscard]] int pageFadeDurationFor (const juce::Component&, SkinRenderTarget) const;
    [[nodiscard]] bool reduceMotionFor (const juce::Component&, SkinRenderTarget) const;
    [[nodiscard]] static SkinControlState stateFor (const juce::Component&, bool over,
                                                    bool down, bool selected = false);
    [[nodiscard]] bool slotUsesOwnerStyle (const juce::Component&, SkinRenderTarget, juce::StringRef slot) const;
    [[nodiscard]] const SkinTokenStore* tokensFor (const juce::Component&, SkinRenderTarget) const;
    [[nodiscard]] float metricTokenFor (const juce::Component&, SkinRenderTarget, juce::StringRef token, float fallback) const;
    [[nodiscard]] juce::Colour colourTokenFor (const juce::Component&, SkinRenderTarget,
                                                juce::StringRef token, juce::Colour fallback) const;

    [[nodiscard]] juce::Font fontForTokens (const juce::Component&, SkinRenderTarget,
                                             juce::StringRef face, juce::StringRef size, const juce::Font& fallback) const;

    struct TextStyle
    {
        juce::Font font { juce::FontOptions {} };
        juce::Colour colour;
        juce::Rectangle<float> bounds;
        juce::Justification alignment { juce::Justification::centredLeft };
        int maxLines = 1;
        float horizontalInset = 0.0f;
        float verticalInset = 0.0f;
    };
    [[nodiscard]] std::optional<TextStyle> textStyleFor (
        const juce::Component&, SkinRenderTarget, SkinRenderContext, const juce::String& forcedStyle = {}) const;
    [[nodiscard]] std::optional<TextStyle> slotTextStyleFor (
        const juce::Component&, SkinRenderTarget owner, juce::StringRef slot,
        SkinRenderContext, const juce::String& forcedStyle = {}) const;
    struct TableRowText { juce::String title, location, duration, artist, album; };
    [[nodiscard]] std::optional<TextStyle> tableCellTextStyleFor (
        const juce::ListBox&, int rowNumber, bool selected, const TableRowText&,
        juce::Rectangle<float>, const juce::String& columnId, const juce::String& text,
        const juce::String& alignment = "left") const;

private:
    friend class SkinListContentPainter;
    friend class SkinPopupWindowPainter;
    friend class SkinPopupExit;
    friend class SkinPopupItemPainter;
    juce::Graphics* popupFrameGraphics = nullptr;
    void clipListContent (juce::Graphics&, const juce::ListBox&,
                          const juce::Component& child, SkinRenderTarget) const;
    [[nodiscard]] std::optional<ArtworkImageStyle> artworkLayerStyleFor (
        const juce::Component&, SkinRenderContext, juce::StringRef layerId) const;
    [[nodiscard]] RuntimeBinding bindingFor (const juce::Component&, SkinRenderTarget,
                                             const juce::String& forcedStyle = {}) const;
    bool drawBinding (juce::Graphics&, const juce::Component&, SkinRenderTarget,
                      SkinRenderContext, const juce::String& forcedStyle = {},
                      const juce::String& instanceKey = {},
                      std::optional<juce::Rectangle<float>> iconArea = std::nullopt,
                      const juce::String& slotPath = {});
    bool drawSlotBinding (juce::Graphics&, const juce::Component&,
                          SkinRenderTarget ownerTarget, juce::StringRef slotName,
                          SkinRenderTarget slotTarget, SkinRenderContext,
                          const juce::String& instanceKey = {}, const juce::String& fixedPart = {});
    [[nodiscard]] juce::String animationKeyFor (
        const juce::Component&, SkinAnimationEngine&, SkinRenderTarget,
        const juce::String& style, const juce::String& instanceKey);
    void watchAnimations (const juce::Component&, SkinRenderTarget, const juce::String& style);
    void componentBeingDeleted (juce::Component&) override;
    void timerCallback() override;
    void watchScrollBar (juce::ScrollBar&);
    void drawPopupMenuPart (juce::Graphics&, const juce::Rectangle<int>&,
                            bool separator, bool active, bool highlighted,
                            bool ticked, bool hasSubMenu, const juce::String& text,
                            const juce::String& shortcut, int itemIndex,
                            const juce::String& glyph, bool reserveColumn);
    int popupItemIndexFor (const juce::PopupMenu::Item*, bool separator);

    struct AnimationOwner
    {
        juce::String key = juce::Uuid().toString();
        std::vector<juce::WeakReference<SkinAnimationEngine>> engines;
    };

    struct AnimationWatch
    {
        SkinRenderTarget target = SkinRenderTarget::surface;
        juce::String style;
    };

    StyleProvider styleProvider;
    SkinRenderer& renderer;
    juce::Component ancillaryProxy;
    juce::Component::SafePointer<juce::Component> tooltipTarget;
    juce::Component::SafePointer<juce::Component> tooltipCoordinateParent;
    std::map<juce::Component*, AnimationOwner> animationOwners;
    std::map<juce::Component*, AnimationWatch> animationWatches;
    std::vector<std::unique_ptr<ScrollBarAutoFade>> scrollBarFades;
    std::map<const juce::PopupMenu::Item*, int> popupItemIndices;
    int nextPopupItemIndex = 0;
    std::shared_ptr<SkinPopupExit> popupExit;
};
