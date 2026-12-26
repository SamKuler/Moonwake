#include "i18n/TranslationManager.h"
#include "SkinEffectChainViewport.h"

#include "JuceSkinAdapter.h"

SkinEffectChainViewport::SkinEffectChainViewport()
{
    I18n::bind (*this, [this]
    {
        addButton.setButtonText (I18n::tr ("player.addEffect"));
        addButton.setTitle (addButton.getButtonText());
        addButton.setTooltip (I18n::tr ("player.chooseAnEffectToAddToThe"));
    });
    addButton.onClick = [this] { if (onAddEffect) onAddEffect(); };
}

int SkinEffectChainViewport::footerExtent (const SkinResolvedRowLayout& layout) const
{
    if (getProperties()[JuceSkinAdapter::presentationProperty].toString() != "rack") return 0;
    const auto footer = layout.slots.find ("chain.add");
    return footer == layout.slots.end() ? 0 : juce::roundToInt (footer->second.getBottom());
}

void SkinEffectChainViewport::layoutFooter (const SkinResolvedRowLayout& layout, int rowsHeight)
{
    const auto extent = footerExtent (layout);
    if (auto* content = getViewedComponent(); content != nullptr && extent > 0)
    {
        content->addAndMakeVisible (addButton);
        addButton.setBounds (layout.slots.at ("chain.add").translated (0.0f, static_cast<float> (rowsHeight)).toNearestInt());
        addButton.setExplicitFocusOrder (slotCount + 1);
    }
    else
    {
        addButton.setVisible (false);
        if (auto* parent = addButton.getParentComponent()) parent->removeChildComponent (&addButton);
    }
}

void SkinEffectChainViewport::focusAddButton()
{
    if (! addButton.isShowing()) return;
    reveal (addButton);
    addButton.grabKeyboardFocus();
}

void SkinEffectChainViewport::AddButton::paintButton (juce::Graphics& graphics, bool over, bool down)
{
    if (auto* adapter = dynamic_cast<JuceSkinAdapter*> (&getLookAndFeel()))
    {
        SkinRenderContext context;
        context.bounds = context.contentBounds = getLocalBounds().toFloat();
        context.primaryText = getButtonText();
        context.extraLookup = [count = owner.getSlotCount()] (std::string_view path) -> std::optional<SkinExpressionValue>
        {
            if (path == "chain.slotCount") return SkinExpressionValue (static_cast<double> (count));
            return std::nullopt;
        };
        context.state.enabled = isEnabled();
        context.state.hover = over;
        context.state.pressed = down;
        context.state.focused = JuceSkinAdapter::hasVisibleKeyboardFocus (*this);
        adapter->drawCustomSlot (graphics, owner, SkinRenderTarget::effectChain,
                                "chain.add", SkinRenderTarget::textButton, std::move (context));
    }
}

void SkinEffectChainViewport::reveal (const juce::Component& control)
{
    auto* content = getViewedComponent();
    if (content == nullptr || ! content->isParentOf (&control)) return;
    reveal (content->getLocalArea (&control, control.getLocalBounds()));
}

void SkinEffectChainViewport::reveal (juce::Rectangle<int> bounds)
{
    const auto view = getViewArea();
    if (bounds.getY() < view.getY()) setViewPosition (getViewPositionX(), bounds.getY());
    else if (bounds.getBottom() > view.getBottom())
        setViewPosition (getViewPositionX(), bounds.getBottom() - view.getHeight());
}

void SkinEffectChainViewport::setSlotCount (int count)
{
    count = juce::jmax (0, count);
    if (slotCount == count) return;
    slotCount = count;
    repaint();
}

void SkinEffectChainViewport::paint (juce::Graphics& graphics)
{
    auto* adapter = dynamic_cast<JuceSkinAdapter*> (&getLookAndFeel());
    if (adapter == nullptr)
        return;

    SkinRenderContext context;
    context.repeatItemCount = slotCount;
    context.extraLookup = [count = slotCount] (std::string_view path)
        -> std::optional<SkinExpressionValue>
    {
        if (path == "chain.slotCount")
            return SkinExpressionValue (static_cast<double> (count));
        return std::nullopt;
    };
    static_cast<void> (adapter->drawCustomComponent (
        graphics, *this, SkinRenderTarget::effectChain,
        std::move (context), "chain"));
}
