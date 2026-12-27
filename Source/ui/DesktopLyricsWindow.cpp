#include "DesktopLyricsWindow.h"
#include "i18n/TranslationManager.h"
#include "ui/SkinMenu.h"

DesktopLyricsWindow::DesktopLyricsWindow (JuceSkinAdapter& adapter)
    : ResizableWindow (I18n::tr ("help.lyrics.desktop"), juce::Colours::transparentBlack, false), skin (adapter)
{
    getProperties().set (JuceSkinAdapter::styleProperty, "lyrics.desktop");
    I18n::bind (*this, [this] { setName (I18n::tr ("help.lyrics.desktop")); });
    setLookAndFeel (&adapter);
    setUsingNativeTitleBar (false);
    setOpaque (false);
    setDropShadowEnabled (false);
    setWantsKeyboardFocus (false);
    setMouseClickGrabsKeyboardFocus (false);
    setResizeLimits (240, 64, 8192, 8192);
    lyrics.setComponentID ("lyrics.view");
    lyrics.setInterceptsMouseClicks (false, false);
    lyrics.setSeekEnabled (false);
    lyrics.setWantsKeyboardFocus (false);
    setContentNonOwned (&lyrics, false);
    setResizable (true, true);
    applySkinSlots();
    applyAppearance();
}

DesktopLyricsWindow::~DesktopLyricsWindow()
{
    restoring = true;
    setVisible (false);
    clearContentComponent();
    setLookAndFeel (nullptr);
}

int DesktopLyricsWindow::getDesktopWindowStyleFlags() const
{
    return ResizableWindow::getDesktopWindowStyleFlags() | juce::ComponentPeer::windowIgnoresKeyPresses
           | (prefs.clickThrough ? juce::ComponentPeer::windowIgnoresMouseClicks : 0);
}

void DesktopLyricsWindow::project (std::shared_ptr<const LyricsDocument> doc, const juce::String& track,
                                   double time, double end, juce::String title, juce::String detail)
{
    const bool changedTrack = projectedDocument != doc || projectedTrack != track;
    if (changedTrack)
    {
        projectedDocument = std::move (doc);
        projectedTrack = track;
        lyrics.setDocument (projectedDocument, track, time, end);
    }
    else lyrics.setPlaybackPosition (time, track, end);
    const bool changedStatus = lyrics.setStatus (std::move (title), std::move (detail));
    if ((changedTrack || changedStatus) && skin.hasSlotStyle (*this, SkinRenderTarget::lyrics, "desktop.surface"))
        repaint();
}

void DesktopLyricsWindow::applySkinSlots()
{
    if (skin.hasSlotStyle (*this, SkinRenderTarget::lyrics, "desktop.content"))
        skin.applySlotStyle (lyrics, *this, SkinRenderTarget::lyrics, "desktop.content");
    else
        lyrics.getProperties().set (JuceSkinAdapter::styleProperty, "lyrics.desktop");
    const auto next = juce::roundToInt (juce::jlimit (0.0f, 64.0f,
        skin.metricTokenFor (*this, SkinRenderTarget::lyrics, "metrics.lyrics.desktop.margin", 0.0f)));
    if (margin != next)
    {
        margin = next;
        ResizableWindow::resized();
    }
}

std::optional<LyricsComponent::AppearanceMetrics> DesktopLyricsWindow::appearanceDefaults()
{
    applySkinSlots();
    return lyrics.getSkinMetrics (skin);
}

juce::BorderSize<int> DesktopLyricsWindow::getContentComponentBorder() const
{
    const auto edge = ResizableWindow::getContentComponentBorder();
    const auto inset = juce::jmin (margin, juce::jmax (0, (getHeight() - edge.getTopAndBottom() - 40) / 2));
    return edge.addedTo (juce::BorderSize<int> (inset));
}

void DesktopLyricsWindow::paint (juce::Graphics& graphics)
{
    if (skin.hasSlotStyle (*this, SkinRenderTarget::lyrics, "desktop.surface"))
        skin.drawCustomSlot (graphics, *this, SkinRenderTarget::lyrics, "desktop.surface", SkinRenderTarget::surface,
                             lyrics.contextFor (-1, getLocalBounds().toFloat()));
    else
        ResizableWindow::paint (graphics);
}

void DesktopLyricsWindow::refreshSkin()
{
    applySkinSlots();
    sendLookAndFeelChange();
    repaint();
}

void DesktopLyricsWindow::restore (DesktopLyricsPreferences next)
{
    const juce::ScopedValueSetter<bool> guard (restoring, true);
    prefs = std::move (next);
    applyAppearance();
    applyInteraction();
    if (prefs.open && ! isOnDesktop()) addToDesktop();
    fitToScreen();
    setVisible (prefs.open);
}

void DesktopLyricsWindow::fitToScreen()
{
    const auto& displays = juce::Desktop::getInstance().getDisplays();
    const auto* display = prefs.bounds.isEmpty() ? displays.getPrimaryDisplay() : displays.getDisplayForRect (prefs.bounds);
    if (display && ! prefs.bounds.isEmpty() && ! display->logicalBounds.toNearestInt().intersects (prefs.bounds))
        display = displays.getPrimaryDisplay();
    if (display) setBounds (prefs.restoredBounds (display->userBounds.toNearestInt()));
}

void DesktopLyricsWindow::setOpen (bool open)
{
    if (prefs.open == open && isVisible() == open) return;
    {
        const juce::ScopedValueSetter<bool> guard (restoring, true);
        prefs.open = open;
        if (open)
        {
            addToDesktop();
            fitToScreen();
            prefs.bounds = getBounds();
        }
        setVisible (open);
        if (open) toFront (false);
    }
    changed();
}

void DesktopLyricsWindow::setLocked (bool locked)
{
    if (prefs.locked == locked && (locked || ! prefs.clickThrough)) return;
    prefs.locked = locked;
    if (! locked) prefs.clickThrough = false;
    applyInteraction();
    changed();
}

void DesktopLyricsWindow::setClickThrough (bool enabled)
{
    if (prefs.clickThrough == enabled) return;
    prefs.clickThrough = enabled;
    applyInteraction();
    changed();
}

void DesktopLyricsWindow::applyInteraction()
{
    const juce::ScopedValueSetter<bool> guard (restoring, true);
    const auto resizable = ! prefs.locked && ! prefs.clickThrough;
    if (resizable != isResizable()) setResizable (resizable, resizable);
    if (isOnDesktop()) addToDesktop();
}

void DesktopLyricsWindow::applyAppearance()
{
    const bool annotationsChanged = prefs.translation != lyrics.isTranslationVisible()
                                 || prefs.romanization != lyrics.isRomanizationVisible();
    lyrics.setAppearance (prefs.appearance);
    lyrics.setAnnotationsVisible (prefs.translation, prefs.romanization);
    lyrics.setDisplayedCueCount (prefs.lines);
    setAlwaysOnTop (prefs.pinned);
    setAlpha (prefs.opacity);
    if (annotationsChanged && skin.hasSlotStyle (*this, SkinRenderTarget::lyrics, "desktop.surface"))
        repaint();
}

void DesktopLyricsWindow::changed()
{
    if (! restoring && onPreferencesChanged) onPreferencesChanged();
}

void DesktopLyricsWindow::recordPlacement()
{
    if (! restoring && isShowing() && prefs.bounds != getBounds())
    {
        prefs.bounds = getBounds();
        changed();
    }
}

void DesktopLyricsWindow::moved() { ResizableWindow::moved(); recordPlacement(); }
void DesktopLyricsWindow::resized() { ResizableWindow::resized(); recordPlacement(); }
void DesktopLyricsWindow::parentSizeChanged()
{
    ResizableWindow::parentSizeChanged();
    if (! restoring && isShowing()) fitToScreen();
}

void DesktopLyricsWindow::mouseDown (const juce::MouseEvent& e)
{
    if (e.mods.isPopupMenu()) showOptions();
    else if (! prefs.locked) dragger.startDraggingComponent (this, e);
}

void DesktopLyricsWindow::mouseDrag (const juce::MouseEvent& e)
{
    if (! prefs.locked && ! e.mods.isPopupMenu()) dragger.dragComponent (this, e, getConstrainer());
}

void DesktopLyricsWindow::mouseDoubleClick (const juce::MouseEvent& e)
{
    if (! e.mods.isPopupMenu()) showOptions();
}

void DesktopLyricsWindow::showOptions (juce::Component* anchor)
{
    juce::PopupMenu menu;
    const auto safe = juce::Component::SafePointer<DesktopLyricsWindow> (this);
    menu.addItem (I18n::tr ("help.lyrics.pinned"), true, prefs.pinned, [safe]
    {
        if (! safe) return;
        safe->prefs.pinned = ! safe->prefs.pinned;
        safe->applyAppearance();
        safe->changed();
    });
    menu.addItem (I18n::tr ("help.lyrics.lock"), true, prefs.locked,
                  [safe] { if (safe) safe->setLocked (! safe->prefs.locked); });
    menu.addItem (I18n::tr ("help.lyrics.clickThrough"), true, prefs.clickThrough,
                  [safe] { if (safe) safe->setClickThrough (! safe->prefs.clickThrough); });
    SkinMenu::add (menu, "settings", I18n::tr ("help.lyrics.appearance"), [safe] { if (safe && safe->onOpenSettings) safe->onOpenSettings(); });
    SkinMenu::add (menu, "close", I18n::tr ("help.lyrics.hide"), [safe] { if (safe) safe->setOpen (false); });
    auto options = juce::PopupMenu::Options().withTargetComponent (anchor ? anchor : this);
    if (! anchor) options = options.withTargetScreenArea (juce::Rectangle<int> (1, 1).withPosition (juce::Desktop::getMousePosition()));
    SkinMenu::show (std::move (menu), options);
}
