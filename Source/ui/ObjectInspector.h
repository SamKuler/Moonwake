#pragma once

#include "i18n/TranslationManager.h"
#include "ConsoleKnob.h"
#include "audio/ObjectMix.h"

class JuceSkinAdapter;
namespace SpatialRoom { struct Style; }

class ObjectInspector final : public juce::Component, private juce::ListBoxModel
{
public:
    explicit ObjectInspector (const SpatialRoom::Style&);
    void applySkin (JuceSkinAdapter&);
    void clearScene();
    void highlight (std::optional<uint64_t> id);
    [[nodiscard]] std::optional<uint64_t> highlightedObject() const { return hovered; }
    void revealSelection (bool focus = false);
    void sync (const ObjectAudio::Scene&, std::optional<uint64_t> selected, const ObjectAudio::ObjectMix&, bool editable);
    [[nodiscard]] int minimumHeight() const { return 348; }
    void resized() override;
    void paint (juce::Graphics&) override;

    std::function<void (uint64_t)> onSelect;
    std::function<void()> onHover;
    std::function<void (ObjectAudio::ObjectEdit)> onEdit;
    std::function<void()> onResetAll;

private:
    class RowControls;
    struct Item
    {
        ObjectAudio::ObjectEdit state;
        uint32_t ordinal;
        float peak;
        juce::String label() const;
    };
    int getNumRows() override { return static_cast<int> (items.size()); }
    juce::String getNameForRow (int) override;
    juce::String getTooltipForRow (int) override;
    void paintListBoxItem (int, juce::Graphics&, int, int, bool) override;
    juce::Component* refreshComponentForRow (int, bool, juce::Component*) override;
    void selectedRowsChanged (int) override;
    void mouseMove (const juce::MouseEvent&) override;
    void mouseExit (const juce::MouseEvent&) override;
    void listWasScrolled() override;
    void highlightRowAt (juce::Point<int>);
    void publish();
    void updateControls (bool replaceDraft);

    const SpatialRoom::Style& style;
    std::vector<Item> items;
    std::optional<uint64_t> hovered;
    juce::ListBox list { I18n::tr ("studio.sourceObjects"), this };
    int current = -1;
    bool showMix = false;
    bool hasPosition = false;
    bool canEdit = false;
    ObjectAudio::ObjectEdit edit;
    ObjectAudio::Position source {};

    juce::TextButton follow, fixed;
    ConsoleKnob x { "studio.xRight", 0, 1, .5, ConsoleKnob::Scale::linear, {}, 3 };
    ConsoleKnob y { "studio.yBack", 0, 1, .5, ConsoleKnob::Scale::linear, {}, 3 };
    ConsoleKnob z { "studio.zUp", -1, 1, 0, ConsoleKnob::Scale::bipolar, {}, 3 };
    juce::TextButton reset, resetAll;
    juce::Rectangle<int> heading, position;
};
