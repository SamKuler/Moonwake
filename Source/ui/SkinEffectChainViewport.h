#pragma once

#include <juce_gui_basics/juce_gui_basics.h>
#include "skin/SkinRowLayout.h"

class SkinEffectChainViewport final : public juce::Viewport
{
public:
    SkinEffectChainViewport();
    std::function<void()> onAddEffect;
    [[nodiscard]] int footerExtent (const SkinResolvedRowLayout&) const;
    void layoutFooter (const SkinResolvedRowLayout&, int rowsHeight);
    void focusAddButton();
    void setSlotCount (int);
    void reveal (const juce::Component&);
    void reveal (juce::Rectangle<int> contentBounds);
    [[nodiscard]] int getSlotCount() const noexcept { return slotCount; }
    void paint (juce::Graphics&) override;

private:
    class AddButton final : public juce::TextButton
    {
    public:
        explicit AddButton (SkinEffectChainViewport& viewport) : TextButton ("Add effect"), owner (viewport) {}
        void paintButton (juce::Graphics&, bool over, bool down) override;
        void focusGained (FocusChangeType cause) override
        { TextButton::focusGained (cause); owner.reveal (*this); }
    private:
        SkinEffectChainViewport& owner;
    };
    AddButton addButton { *this };
    int slotCount = 0;
};
