#include "LyricsFontPicker.h"
#include "i18n/TranslationManager.h"

namespace
{
juce::String fontLabel (const juce::String& family)
{
    return family.isEmpty() ? I18n::tr ("help.lyrics.skin") : family;
}
}

class LyricsFontPicker::FontList final : public juce::TableListBox,
                                        private juce::TableListBoxModel
{
public:
    explicit FontList (JuceSkinAdapter& a) : adapter (a)
    {
        getHeader().addColumn (I18n::tr ("help.font.family"), 1, 240);
        I18n::bind (*this, [this]
        {
            setName (I18n::tr ("help.font.system"));
            setTitle (I18n::tr ("help.lyrics.fontName"));
            setDescription (I18n::tr ("help.font.instructions"));
            getHeader().setColumnName (1, I18n::tr ("help.font.family"));
            repaint();
        });
        setHeaderHeight (0);
        setModel (this);
        setMultipleSelectionEnabled (false);
        setOutlineThickness (0);
        setColour (juce::ListBox::backgroundColourId, juce::Colours::transparentBlack);
        setColour (juce::ListBox::outlineColourId, juce::Colours::transparentBlack);
        setWantsKeyboardFocus (true);
    }

    ~FontList() override { setModel (nullptr); }

    void setFonts (juce::StringArray names, const juce::String& selected)
    {
        fonts = std::move (names);
        updateContent();
        juce::SparseSet<int> rows;
        const auto index = fonts.indexOf (selected);
        if (index >= 0) rows.addRange ({ index, index + 1 });
        setSelectedRows (rows, juce::dontSendNotification);
        if (index >= 0) scrollToEnsureRowIsOnscreen (index);
        else getViewport()->setViewPosition (0, 0);
        repaint();
        if (auto* accessibility = getAccessibilityHandler())
            accessibility->notifyAccessibilityEvent (juce::AccessibilityEvent::structureChanged);
    }

    bool selectFirst()
    {
        if (fonts.isEmpty()) return false;
        if (getSelectedRow() < 0) selectRow (0);
        return true;
    }

    bool keyPressed (const juce::KeyPress& key) override
    {
        if (key == juce::KeyPress::returnKey)
        {
            const auto row = getSelectedRow();
            if (onSelection && juce::isPositiveAndBelow (row, fonts.size())) onSelection (fonts[row]);
            return true;
        }
        return juce::TableListBox::keyPressed (key);
    }

    void resized() override
    {
        juce::TableListBox::resized();
        if (const auto layout = adapter.rowLayoutFor (*this, SkinRenderTarget::table))
            setRowHeight (juce::jmax (1, juce::roundToInt (layout->rowHeight + layout->rowGap)));
        getHeader().setColumnWidth (1, getVisibleContentWidth());
        adapter.configureListContentClip (*this, SkinRenderTarget::table);
    }

    void lookAndFeelChanged() override { resized(); repaint(); }

    void paint (juce::Graphics& graphics) override
    {
        juce::TableListBox::paint (graphics);
        adapter.drawListBoxBackground (graphics, *this, fonts.size(), 1);
        if (fonts.isEmpty())
        {
            SkinRenderContext context;
            context.bounds = getLocalBounds().toFloat().reduced (12.0f);
            context.contentBounds = context.bounds;
            context.primaryText = I18n::tr ("help.font.none");
            context.textAlignment = "center";
            adapter.drawCustomSlot (graphics, *this, SkinRenderTarget::table,
                                    "cell.title", SkinRenderTarget::label, context);
        }
    }

    std::function<void (const juce::String&)> onSelection;

private:
    int getNumRows() override { return fonts.size(); }
    juce::String getNameForRow (int row) override { return fontLabel (fonts[row]); }
    void paintRowBackground (juce::Graphics& graphics, int row, int width, int height, bool selected) override
    {
        if (! juce::isPositiveAndBelow (row, fonts.size())) return;
        auto bounds = juce::Rectangle<float> (0, 0, static_cast<float> (width), static_cast<float> (height));
        if (const auto layout = adapter.rowLayoutFor (*this, SkinRenderTarget::table))
            if (const auto title = layout->slots.find ("cell.title"); title != layout->slots.end())
                bounds = title->second;
        adapter.drawListBoxRow (graphics, *this, row, width, height, selected, fontLabel (fonts[row]), {}, {},
                               JuceSkinAdapter::ListBoxRowGeometry { bounds, {}, {} });
    }
    void paintCell (juce::Graphics&, int, int, int, int, bool) override {}
    void cellClicked (int row, int, const juce::MouseEvent&) override
    {
        if (onSelection && juce::isPositiveAndBelow (row, fonts.size())) onSelection (fonts[row]);
    }
    JuceSkinAdapter& adapter;
    juce::StringArray fonts;
};

class LyricsFontPicker::FontPopup final : public juce::Component
{
public:
    explicit FontPopup (LyricsFontPicker& p) : owner (p)
    {
        I18n::bind (*this, [this] { setTitle (I18n::tr ("help.font.choose")); });
        setFocusContainerType (FocusContainerType::keyboardFocusContainer);
        addAndMakeVisible (owner.search);
        addAndMakeVisible (*owner.list);
    }
    void paint (juce::Graphics& graphics) override
    {
        if (! owner.adapter.hasSlotStyle (owner, SkinRenderTarget::comboBox, "font.surface"))
        {
            owner.adapter.drawPopupMenuBackground (graphics, getWidth(), getHeight());
            return;
        }
        SkinRenderContext context;
        context.bounds = context.contentBounds = getLocalBounds().toFloat();
        context.state.enabled = owner.isEnabled();
        context.state.focused = JuceSkinAdapter::hasVisibleKeyboardFocus (*this, true);
        owner.adapter.drawCustomSlot (graphics, owner, SkinRenderTarget::comboBox,
                                      "font.surface", SkinRenderTarget::surface, std::move (context));
    }
    void resized() override
    {
        auto area = getLocalBounds().reduced (owner.popupMetric ("padding", 12, 0, 32));
        owner.search.setBounds (area.removeFromTop (owner.popupMetric ("searchHeight", 32, 28, 64)));
        area.removeFromTop (owner.popupMetric ("gap", 8, 0, 24));
        owner.list->setBounds (area);
    }
    void inputAttemptWhenModal() override { owner.dismissPopup(); }
    bool keyPressed (const juce::KeyPress& key) override
    {
        if (key != juce::KeyPress::escapeKey) return false;
        owner.dismissPopup();
        return true;
    }
    std::unique_ptr<juce::AccessibilityHandler> createAccessibilityHandler() override
    {
        return std::make_unique<juce::AccessibilityHandler> (*this, juce::AccessibilityRole::dialogWindow);
    }
private:
    LyricsFontPicker& owner;
};

LyricsFontPicker::LyricsFontPicker (JuceSkinAdapter& skin)
    : adapter (skin), list (std::make_unique<FontList> (skin))
{
    search.addKeyListener (this);
    search.onTextChange = [this] { filter(); };
    list->addKeyListener (this);
    list->onSelection = [this] (juce::String family)
    {
        dismissPopup();
        if (onFamilyChosen) onFamilyChosen (family);
    };
    addItem (fontLabel ({}), 1);
    I18n::bind (*this, [this]
    {
        search.setTitle (I18n::tr ("help.font.search"));
        search.setTextToShowWhenEmpty (search.getTitle(), {});
        changeItemText (1, fontLabel (selectedFamily));
        setSelectedId (1, juce::dontSendNotification);
        if (popup && popup->isVisible()) filter();
    });
}

LyricsFontPicker::~LyricsFontPicker()
{
    if (popup) popup->exitModalState();
    search.removeKeyListener (this);
    list->removeKeyListener (this);
}

void LyricsFontPicker::setPopupBoundsRoot (juce::Component& parent)
{
    uiRoot = &parent;
}

void LyricsFontPicker::setSelectedFamily (juce::String family)
{
    if (family == selectedFamily) return;
    selectedFamily = std::move (family);
    changeItemText (1, fontLabel (selectedFamily));
    setSelectedId (1, juce::dontSendNotification);
    if (popup && popup->isVisible()) filter();
}

void LyricsFontPicker::mouseDown (const juce::MouseEvent& event)
{
    resetting = event.mods.isLeftButtonDown() && (event.mods.isAltDown() || event.mods.isCommandDown());
    if (resetting)
    {
        dismissPopup();
        if (onFamilyChosen) onFamilyChosen ({});
    }
    else juce::ComboBox::mouseDown (event);
}

void LyricsFontPicker::mouseDrag (const juce::MouseEvent& event)
{
    if (! resetting) juce::ComboBox::mouseDrag (event);
}

void LyricsFontPicker::mouseUp (const juce::MouseEvent& event)
{
    if (! resetting) juce::ComboBox::mouseUp (event);
    resetting = false;
}

void LyricsFontPicker::filter()
{
    juce::StringArray matches;
    const auto query = search.getText().trim();
    if (fontLabel ({}).containsIgnoreCase (query)) matches.add (juce::String {});
    for (const auto& name : families)
        if (name.containsIgnoreCase (query)) matches.add (name);
    list->setFonts (std::move (matches), selectedFamily);
}

bool LyricsFontPicker::keyPressed (const juce::KeyPress& key, juce::Component* source)
{
    if (key == juce::KeyPress::escapeKey && popup && popup->isVisible())
    {
        dismissPopup();
        return true;
    }
    if (source == &search && (key == juce::KeyPress::downKey || key == juce::KeyPress::returnKey))
    {
        if (list->selectFirst()) list->grabKeyboardFocus();
        return true;
    }
    return false;
}

void LyricsFontPicker::showPopup()
{
    if (! uiRoot || ! isShowing() || ! isEnabled())
    {
        hidePopup();
        return;
    }
    if (! isPopupActive())
    {
        juce::ComboBox::keyPressed (juce::KeyPress (juce::KeyPress::returnKey));
        return;
    }
    if (popup && popup->isVisible()) return;
    if (! popup) popup = std::make_unique<FontPopup> (*this);
    popup->setLookAndFeel (&adapter);
    families = juce::Font::findAllTypefaceNames();
    families.sort (true);
    families.removeDuplicates (false);
    search.setText ({}, false);
    filter();
    uiRoot->getTopLevelComponent()->addAndMakeVisible (*popup);
    refreshPopup();
    popup->enterModalState (false);
    search.grabKeyboardFocus();
}

void LyricsFontPicker::resized()
{
    juce::ComboBox::resized();
    refreshPopup();
}

int LyricsFontPicker::popupMetric (const char* name, int fallback, int minimum, int maximum) const
{
    const auto value = adapter.metricTokenFor (*this, SkinRenderTarget::comboBox,
        "metrics.lyrics.fontPicker." + juce::String (name), static_cast<float> (fallback));
    return juce::roundToInt (juce::jlimit (static_cast<float> (minimum), static_cast<float> (maximum), value));
}

void LyricsFontPicker::refreshPopup()
{
    if (! uiRoot || ! popup || ! popup->isVisible()) return;
    adapter.applySlotStyle (search, *this, SkinRenderTarget::comboBox, "font.search");
    adapter.applySlotStyle (*list, *this, SkinRenderTarget::comboBox, "font.list");
    adapter.configureTextEditor (search);
    list->getViewport()->setScrollBarThickness (adapter.getDefaultScrollbarWidth());
    auto& window = *uiRoot->getTopLevelComponent();
    const auto rootBounds = window.getLocalArea (uiRoot.getComponent(),
        uiRoot->getLocalBounds().reduced (popupMetric ("windowInset", 12, 0, 48)));
    const auto anchor = window.getLocalArea (this, getLocalBounds());
    const auto width = juce::jmin (rootBounds.getWidth(), juce::jmax (popupMetric ("minWidth", 300, 220, 960), anchor.getWidth()));
    const auto height = juce::jmin (popupMetric ("height", 320, 200, 880), rootBounds.getHeight());
    const auto offset = popupMetric ("offset", 4, 0, 32);
    const auto below = anchor.getBottom() + offset;
    const auto y = below + height <= rootBounds.getBottom() ? below : anchor.getY() - height - offset;
    popup->setBounds (juce::Rectangle<int> (anchor.getX(), y, width, height).constrainedWithin (rootBounds));
    popup->resized();
    popup->repaint();
    popup->toFront (false);
}

void LyricsFontPicker::dismissPopup()
{
    hidePopup();
    if (! popup || ! popup->isVisible()) return;
    popup->exitModalState();
    popup->setVisible (false);
    if (isShowing()) grabKeyboardFocus();
}

void LyricsFontPicker::visibilityChanged()
{
    if (! popup || ! popup->isVisible()) return;
    // A layout transaction briefly parks its bound controls before reattaching them.
    juce::MessageManager::callAsync ([safe = juce::Component::SafePointer<LyricsFontPicker> (this)]
    {
        if (! safe) return;
        if (! safe->isShowing()) safe->dismissPopup();
        else safe->refreshPopup();
    });
}
