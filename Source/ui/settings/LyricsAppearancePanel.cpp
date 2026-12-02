#include "LyricsAppearancePanel.h"
#include "LyricsFontPreview.h"

class LyricsAppearancePanel::FontList final : public juce::TableListBox,
                                            private juce::TableListBoxModel
{
public:
    explicit FontList (JuceSkinAdapter& a) : adapter (a)
    {
        setName ("System fonts");
        setTitle ("Lyrics font");
        setDescription ("Use the arrow keys to select and preview a font.");
        getHeader().addColumn ("Font family", 1, 240);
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
            context.primaryText = "No matching fonts";
            context.textAlignment = "center";
            adapter.drawCustomSlot (graphics, *this, SkinRenderTarget::table,
                                    "cell.title", SkinRenderTarget::label, context);
        }
    }

    std::function<void (const juce::String&)> onSelection;

private:
    int getNumRows() override { return fonts.size(); }
    juce::String getNameForRow (int row) override { return fonts[row]; }
    void paintRowBackground (juce::Graphics& graphics, int row, int width, int height, bool selected) override
    {
        if (! juce::isPositiveAndBelow (row, fonts.size())) return;
        auto bounds = juce::Rectangle<float> (0, 0, static_cast<float> (width), static_cast<float> (height));
        if (const auto layout = adapter.rowLayoutFor (*this, SkinRenderTarget::table))
            if (const auto title = layout->slots.find ("cell.title"); title != layout->slots.end())
                bounds = title->second;
        adapter.drawListBoxRow (graphics, *this, row, width, height, selected, fonts[row], {}, {},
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

class LyricsAppearancePanel::FontSelector final : public juce::ComboBox
{
public:
    explicit FontSelector (LyricsAppearancePanel& p) : owner (p) {}
    void showPopup() override
    {
        if (! isPopupActive())
        {
            juce::ComboBox::keyPressed (juce::KeyPress (juce::KeyPress::returnKey));
            return;
        }
        owner.showFontPopup();
    }
    void resized() override { juce::ComboBox::resized(); owner.refreshFontPopup(); }
private:
    LyricsAppearancePanel& owner;
};

class LyricsAppearancePanel::FontPopup final : public juce::Component
{
public:
    explicit FontPopup (LyricsAppearancePanel& p) : owner (p)
    {
        setTitle ("Choose lyrics font");
        setFocusContainerType (FocusContainerType::keyboardFocusContainer);
        addAndMakeVisible (owner.search);
        addAndMakeVisible (*owner.list);
    }
    void paint (juce::Graphics& graphics) override
    {
        owner.adapter.drawPopupMenuBackground (graphics, getWidth(), getHeight());
    }
    void resized() override
    {
        auto area = getLocalBounds().reduced (12);
        owner.search.setBounds (area.removeFromTop (32));
        area.removeFromTop (8);
        owner.list->setBounds (area);
    }
    void inputAttemptWhenModal() override { owner.closeFontPopup(); }
    bool keyPressed (const juce::KeyPress& key) override
    {
        if (key != juce::KeyPress::escapeKey) return false;
        owner.closeFontPopup();
        return true;
    }
    std::unique_ptr<juce::AccessibilityHandler> createAccessibilityHandler() override
    {
        return std::make_unique<juce::AccessibilityHandler> (*this, juce::AccessibilityRole::dialogWindow);
    }
private:
    LyricsAppearancePanel& owner;
};

LyricsAppearancePanel::LyricsAppearancePanel (JuceSkinAdapter& skin)
    : families (juce::Font::findAllTypefaceNames()), list (std::make_unique<FontList> (skin)),
      selector (std::make_unique<FontSelector> (*this)), adapter (skin)
{
    families.sort (true);
    families.removeDuplicates (false);
    heading.setText ("Lyrics", juce::dontSendNotification);
    fontLabel.setText ("Font", juce::dontSendNotification);
    selector->setTitle ("Lyrics font");
    selector->addComponentListener (this);
    search.setTitle ("Search system fonts");
    search.setTextToShowWhenEmpty ("Search system fonts", {});
    search.addKeyListener (this);
    search.onTextChange = [this] { filter(); };
    list->onSelection = [this] (const juce::String& selected) { choose (selected); closeFontPopup(); };
    list->addKeyListener (this);
    reset.setTitle ("Reset lyrics appearance to the skin");
    reset.setTooltip ("Reset font, text size and line spacing to the current skin");
    reset.onClick = [this]
    {
        appearance = {};
        updateControls();
        filter();
        if (onAppearancePreview) onAppearancePreview (appearance);
        commitPendingChanges();
    };
    textSizeLabel.setText ("Text size", juce::dontSendNotification);
    lineSpacingLabel.setText ("Line spacing", juce::dontSendNotification);
    textSize.setRange (80.0, 160.0, 1.0);
    lineSpacing.setRange (50.0, 200.0, 1.0);
    textSize.setTitle ("Lyrics text size");
    lineSpacing.setTitle ("Lyrics line spacing");
    textSize.setDescription ("Percentage of the skin's text size. Arrow keys adjust; double-click resets to 100 percent.");
    lineSpacing.setDescription ("Percentage of the skin's line spacing. Arrow keys adjust; double-click resets to 100 percent.");
    for (auto* slider : { &textSize, &lineSpacing })
    {
        slider->setSliderStyle (juce::Slider::LinearHorizontal);
        slider->setTextBoxStyle (juce::Slider::NoTextBox, false, 0, 0);
        slider->setTextValueSuffix ("%");
        slider->setDoubleClickReturnValue (true, 100.0);
        slider->onValueChange = [this] { sliderChanged(); };
        slider->onDragStart = [this, slider] { dragging = slider->isMouseButtonDown(); if (dragging) stopTimer(); };
        slider->onDragEnd = [this]
        {
            if (dragging)
            {
                sliderChanged();
                dragging = false;
                commitPendingChanges();
            }
            else if (appearance != committed) startTimer (250);
        };
    }
    preview.setTitle ("Lyrics font preview");
    preview.setDescription ("Lyrics in your preferred languages. Scroll to view more samples.");
    preview.setDocument (makeLyricsFontPreview (preferredFontPreviewLanguages()));
    preview.setPlaybackPosition (0.0);
    preview.setSeekEnabled (false);
    setAppearance ({});
}

LyricsAppearancePanel::~LyricsAppearancePanel()
{
    stopTimer();
    closeFontPopup();
    selector->removeComponentListener (this);
    search.removeKeyListener (this);
    list->removeKeyListener (this);
}

void LyricsAppearancePanel::addTo (juce::Component& parent)
{
    uiRoot = &parent;
    for (auto* component : std::initializer_list<juce::Component*> {
             &heading, &reset, &preview,
             &textSizeLabel, &textSizeValue, &textSize, &lineSpacingLabel, &lineSpacingValue, &lineSpacing,
             &fontLabel, selector.get() })
        parent.addAndMakeVisible (component);
}

void LyricsAppearancePanel::bind (SkinComponentBindings& bindings, SkinValidationReport& report)
{
    for (const auto& [id, component] : std::initializer_list<std::pair<const char*, juce::Component*>> {
             { "heading", &heading }, { "reset", &reset }, { "preview", &preview },
             { "textSizeLabel", &textSizeLabel }, { "textSizeValue", &textSizeValue }, { "textSize", &textSize },
             { "fontLabel", &fontLabel }, { "font", selector.get() },
             { "lineSpacingLabel", &lineSpacingLabel }, { "lineSpacingValue", &lineSpacingValue }, { "lineSpacing", &lineSpacing } })
        bindings.bind ("settings.appearance.lyrics." + juce::String (id), *component, report);
}

void LyricsAppearancePanel::setAppearance (LyricsAppearance next)
{
    stopTimer();
    next = next.normalised();
    if (! families.contains (next.fontFamily)) next.fontFamily.clear();
    appearance = committed = std::move (next);
    updateControls();
    filter();
}

void LyricsAppearancePanel::updateControls()
{
    preview.setAppearance (appearance);
    selector->clear (juce::dontSendNotification);
    selector->addItem (appearance.fontFamily.isEmpty() ? "Follow skin" : appearance.fontFamily, 1);
    selector->setSelectedId (1, juce::dontSendNotification);
    textSize.setValue (juce::roundToInt (appearance.textScale * 100), juce::dontSendNotification);
    lineSpacing.setValue (juce::roundToInt (appearance.lineSpacingScale * 100), juce::dontSendNotification);
    textSizeValue.setText (juce::String (juce::roundToInt (appearance.textScale * 100)) + "%", juce::dontSendNotification);
    lineSpacingValue.setText (juce::String (juce::roundToInt (appearance.lineSpacingScale * 100)) + "%", juce::dontSendNotification);
    reset.setEnabled (appearance != LyricsAppearance {});
}

void LyricsAppearancePanel::sliderChanged()
{
    const LyricsAppearance next { appearance.fontFamily, static_cast<float> (textSize.getValue() / 100.0),
                                  static_cast<float> (lineSpacing.getValue() / 100.0) };
    if (next == appearance) return;
    appearance = next;
    updateControls();
    if (onAppearancePreview) onAppearancePreview (appearance);
    if (! dragging) startTimer (250);
}

void LyricsAppearancePanel::timerCallback() { commitPendingChanges(); }

void LyricsAppearancePanel::commitPendingChanges()
{
    stopTimer();
    if (appearance == committed) return;
    if (onAppearanceChanged && onAppearanceChanged (appearance).failed())
    {
        appearance = committed;
        updateControls();
        filter();
        if (onAppearancePreview) onAppearancePreview (appearance);
        return;
    }
    committed = appearance;
}

void LyricsAppearancePanel::choose (const juce::String& next)
{
    if (next == appearance.fontFamily) return;
    appearance.fontFamily = next;
    updateControls();
    if (onAppearancePreview) onAppearancePreview (appearance);
    commitPendingChanges();
}

void LyricsAppearancePanel::filter()
{
    juce::StringArray matches;
    const auto query = search.getText().trim();
    for (const auto& name : families)
        if (name.containsIgnoreCase (query)) matches.add (name);
    list->setFonts (std::move (matches), appearance.fontFamily);
}

bool LyricsAppearancePanel::keyPressed (const juce::KeyPress& key, juce::Component*)
{
    if (key == juce::KeyPress::escapeKey && popup && popup->isVisible())
    {
        closeFontPopup();
        return true;
    }
    if (key == juce::KeyPress::escapeKey && search.getText().isNotEmpty())
    {
        search.setText ({});
        return true;
    }
    if (search.hasKeyboardFocus (true) && (key == juce::KeyPress::downKey || key == juce::KeyPress::returnKey))
    {
        if (list->selectFirst()) list->grabKeyboardFocus();
        return true;
    }
    return false;
}

void LyricsAppearancePanel::showFontPopup()
{
    if (! uiRoot || ! selector->isShowing() || ! selector->isEnabled())
    {
        selector->hidePopup();
        return;
    }
    if (popup && popup->isVisible()) { closeFontPopup(); return; }
    if (! popup) popup = std::make_unique<FontPopup> (*this);
    popup->setLookAndFeel (&adapter);
    search.setText ({}, false);
    filter();
    uiRoot->getTopLevelComponent()->addAndMakeVisible (*popup);
    refreshFontPopup();
    popup->enterModalState (false);
    search.grabKeyboardFocus();
}

void LyricsAppearancePanel::refreshFontPopup()
{
    if (! uiRoot || ! popup || ! popup->isVisible()) return;
    adapter.applySlotStyle (search, *selector, SkinRenderTarget::comboBox, "font.search");
    adapter.applySlotStyle (*list, *selector, SkinRenderTarget::comboBox, "font.list");
    adapter.configureTextEditor (search);
    list->getViewport()->setScrollBarThickness (adapter.getDefaultScrollbarWidth());
    auto& window = *uiRoot->getTopLevelComponent();
    const auto rootBounds = window.getLocalArea (uiRoot.getComponent(), uiRoot->getLocalBounds().reduced (12));
    const auto anchor = window.getLocalArea (selector.get(), selector->getLocalBounds());
    const auto width = juce::jmin (rootBounds.getWidth(), juce::jmax (300, anchor.getWidth()));
    const auto height = juce::jmin (320, rootBounds.getHeight());
    const auto below = anchor.getBottom() + 4;
    const auto y = below + height <= rootBounds.getBottom() ? below : anchor.getY() - height - 4;
    popup->setBounds (juce::Rectangle<int> (anchor.getX(), y, width, height).constrainedWithin (rootBounds));
    popup->resized();
    popup->toFront (false);
}

void LyricsAppearancePanel::closeFontPopup()
{
    selector->hidePopup();
    if (! popup || ! popup->isVisible()) return;
    popup->exitModalState();
    popup->setVisible (false);
    if (selector->isShowing()) selector->grabKeyboardFocus();
}

void LyricsAppearancePanel::componentVisibilityChanged (juce::Component& component)
{
    if (&component != selector.get() || ! popup || ! popup->isVisible()) return;
    // A layout transaction briefly parks its bound controls before reattaching them.
    const juce::Component::SafePointer<juce::ComboBox> safe (selector.get());
    juce::MessageManager::callAsync ([this, safe]
    {
        if (! safe) return;
        if (! safe->isShowing()) closeFontPopup();
        else refreshFontPopup();
    });
}
