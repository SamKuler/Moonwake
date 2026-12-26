#include "PlayerWindow.h"
#include "UiMotionImage.h"
#include "NativeWindowAppearance.h"

PlayerWindow::PlayerWindow (juce::String name)
    : DocumentWindow (std::move (name), juce::Desktop::getInstance().getDefaultLookAndFeel()
          .findColour (juce::ResizableWindow::backgroundColourId), allButtons)
{
    setUsingNativeTitleBar (true);
   #if JUCE_MAC
    applyWindowChrome();
   #endif
    content = new MainComponent();
   #if JUCE_MAC
    WindowDrag::enableFor (*this);
    content->addMouseListener (this, true);
   #endif
    content->onPresentationRequested = [this] (auto mode) { present (mode); };
    content->presentationIntent = [this]
    {
        return requestedPresentation;
    };
    content->onAppearanceChanged = [this] (bool dark)
    {
        const auto background = content->windowBackgroundColour();
        if (getBackgroundColour() != background) setBackgroundColour (background);
       #if JUCE_MAC
        applyAppearance (dark);
       #else
        juce::ignoreUnused (dark);
       #endif
    };
    content->onPinRequested = [this] (bool pinned) { setMiniPinned (pinned); };
    content->onRestoreRequested = [this] { restore(); };
    content->onMiniSizeChanged = [this]
    { if (presentation == PlayerPresentation::mini) applyWindowedPresentation (PlayerPresentation::mini); };
    {
        const juce::ScopedValueSetter<bool> guard (changing, true);
        setContentOwned (content, false);
        setResizable (true, true);
        setContentResizeLimits (content->windowSizing (PlayerPresentation::normal));
        centreWithSize (1240, 800);
    }
    updateContentPresentation();
    normalBounds = getBounds();
    setVisible (true);
   #if JUCE_MAC
    installFullScreenObserver();
    applyWindowChrome();
    applyAppearance (false);
    normalBounds = getBounds();
   #endif
}

PlayerWindow::~PlayerWindow()
{
    miniResizeAnimation.cancel();
    miniSnapshot.reset();
   #if JUCE_MAC
    if (removeFullScreenObserver) removeFullScreenObserver();
   #endif
    stopTimer();
    if (content)
    {
       #if JUCE_MAC
        content->removeMouseListener (this);
       #endif
        content->onPresentationRequested = {};
        content->presentationIntent = {};
        content->onPinRequested = {};
        content->onRestoreRequested = {};
        content->onMiniSizeChanged = {};
        content->onAppearanceChanged = {};
    }
    clearContentComponent();
    content = nullptr;
}

void PlayerWindow::closeButtonPressed()
{
    if (auto* application = juce::JUCEApplication::getInstance()) application->systemRequestedQuit();
}

void PlayerWindow::showStatus (const juce::String& message, bool isError)
{
    if (content) content->showStatus (message, isError);
}

void PlayerWindow::rememberNormalBounds()
{
    if (content && ! changing && ! fullScreenTransitioning && ! nativeFullScreenRequest && ! windowedPropertiesDirty
        && presentation == PlayerPresentation::normal && requestedPresentation == PlayerPresentation::normal && ! isFullScreen() && ! isMinimised())
        normalBounds = getBounds();
}

void PlayerWindow::moved() { rememberNormalBounds(); }

void PlayerWindow::mouseDown (const juce::MouseEvent& event)
{
   #if JUCE_MAC
    if (content != nullptr && content->usesIntegratedTitleBar())
    {
        if (! isFullScreen() && WindowDrag::canStart (*event.eventComponent, event.mods))
            beginNativeWindowDrag();
        return;
    }
   #endif
    if (event.eventComponent == this) DocumentWindow::mouseDown (event);
}

juce::BorderSize<int> PlayerWindow::getContentComponentBorder() const
{
    auto border = DocumentWindow::getContentComponentBorder();
   #if JUCE_MAC
    if (presentation == PlayerPresentation::mini && content != nullptr && content->usesIntegratedTitleBar())
        border.setTop (border.getTop() + 28);
   #endif
    return border;
}

void PlayerWindow::resized()
{
    if (! content) { DocumentWindow::resized(); return; }
    if (changing) return;
    if (fullScreenTransitioning || nativeFullScreenRequest)
    {
        // Presentation changes at the native completion notification; geometry follows every frame.
        DocumentWindow::resized();
        return;
    }
    miniResizeAnimation.cancel();
    miniSnapshot.reset();
   #if ! JUCE_MAC
    if (isFullScreen() && presentation == PlayerPresentation::normal)
        requestedPresentation = PlayerPresentation::immersive;
    else if (! isFullScreen() && presentation == PlayerPresentation::immersive)
        requestedPresentation = PlayerPresentation::normal;
   #endif
    if (windowedPropertiesDirty || presentation != requestedPresentation
        || isFullScreen() != (presentation == PlayerPresentation::immersive))
    {
        reconcilePresentation();
        return;
    }
    updateContentPresentation();
    rememberNormalBounds();
}

void PlayerWindow::setContentResizeLimits (const PlayerWindowSizing& sizing)
{
    auto border = getContentComponentBorder();
    if (auto* peer = getPeer())
        if (const auto frame = peer->getFrameSizeIfPresent())
            border = border.addedTo (*frame);
    setResizeLimits (sizing.minimumWidth + border.getLeftAndRight(),
                     sizing.minimumHeight + border.getTopAndBottom(),
                     sizing.maximumWidth + border.getLeftAndRight(),
                     sizing.maximumHeight + border.getTopAndBottom());
}

void PlayerWindow::updateContentPresentation()
{
    const juce::ScopedValueSetter<bool> guard (changing, true);
    content->setPlayerPresentation (presentation, getContentComponentBorder().subtractedFrom (getLocalBounds()));
    DocumentWindow::resized();
}

void PlayerWindow::present (PlayerPresentation mode)
{
    if (! content || ! content->canChangePresentation() || ! content->supportsPresentation (mode)) return;
    rememberNormalBounds();
    miniResizeAnimation.cancel();
    miniSnapshot.reset();
    if (mode == PlayerPresentation::mini && requestedPresentation != PlayerPresentation::mini)
        beforeMini = requestedPresentation;
    requestedPresentation = mode;
    reconcilePresentation();
}

void PlayerWindow::timerCallback() { reconcilePresentation(); }

void PlayerWindow::reconcilePresentation()
{
    if (fullScreenTransitioning) return;
    if (nativeFullScreenRequest)
    {
       #if ! JUCE_MAC
        if (isFullScreen() == *nativeFullScreenRequest) nativeFullScreenRequest.reset();
       #endif
        if (nativeFullScreenRequest) return;
    }
    const auto wantsFullScreen = requestedPresentation == PlayerPresentation::immersive;
    if (isFullScreen() != wantsFullScreen)
    {
        nativeFullScreenRequest = wantsFullScreen;
        const juce::ScopedValueSetter<bool> guard (changing, true);
        if (wantsFullScreen)
        {
            windowedPropertiesDirty = true;
            setAlwaysOnTop (false);
            setTitleBarButtonsRequired (allButtons, false);
           #if JUCE_MAC
            applyWindowChrome();
           #endif
            auto sizing = content->windowSizing (PlayerPresentation::immersive);
            sizing.maximumWidth = sizing.maximumHeight = 16384;
            setContentResizeLimits (sizing);
        }
        setFullScreen (wantsFullScreen);
        startTimer (30);
        return;
    }
    if (wantsFullScreen)
    {
        presentation = PlayerPresentation::immersive;
        updateContentPresentation();
    }
    else if (windowedPropertiesDirty || presentation != requestedPresentation)
        applyWindowedPresentation (requestedPresentation);
    stopTimer();
}

void PlayerWindow::applyWindowedPresentation (PlayerPresentation mode)
{
    const auto animateMini = presentation == PlayerPresentation::mini && mode == PlayerPresentation::mini && isShowing();
    const auto start = getBounds();
    const auto oldContentBounds = getContentComponentBorder().subtractedFrom (getLocalBounds());
    const auto outgoing = animateMini ? createComponentSnapshot (oldContentBounds, true,
        UiMotionImage::snapshotScale (*this, oldContentBounds)) : juce::Image{};
    miniResizeAnimation.cancel();
    miniSnapshot.reset();
    rememberNormalBounds();
    const juce::ScopedValueSetter<bool> guard (changing, true);
    presentation = mode;
    const auto sizing = content->windowSizing (mode);
    setTitleBarButtonsRequired (mode == PlayerPresentation::mini ? closeButton | minimiseButton : allButtons, false);
   #if JUCE_MAC
    applyWindowChrome();
   #endif
    setContentResizeLimits (sizing);
    setAlwaysOnTop (mode == PlayerPresentation::mini && miniPinned);
    if (mode == PlayerPresentation::mini)
        setContentComponentSize (sizing.width, sizing.height);
    else if (! normalBounds.isEmpty())
        setBounds (normalBounds);
    updateContentPresentation();
    content->setMiniPinned (miniPinned);
    windowedPropertiesDirty = false;
    const auto target = getBounds();
    if (animateMini && start != target)
    {
        const auto entering = target.getHeight() > start.getHeight();
        const auto duration = content->panelTransitionDuration (entering);
        if (duration > 0)
        {
            miniSnapshot = std::make_unique<juce::ImageComponent>();
            miniSnapshot->setInterceptsMouseClicks (false, false);
            miniSnapshot->setImage (outgoing, juce::RectanglePlacement::stretchToFit);
            miniSnapshot->setBounds (oldContentBounds);
            addAndMakeVisible (miniSnapshot.get());
            setBounds (start);
            miniResizeAnimation.setEasing (content->panelTransitionEasing (entering));
            miniResizeAnimation.start (0.0f, 1.0f, duration, [this, start, target, entering] (float amount)
            {
                const juce::ScopedValueSetter<bool> resizeGuard (changing, true);
                const auto p = isShowing() && content->panelTransitionDuration (entering) > 0 ? amount : 1.0f;
                const auto blend = [p] (int from, int to)
                { return juce::roundToInt (static_cast<float> (from) + static_cast<float> (to - from) * p); };
                setBounds ({ blend (start.getX(), target.getX()), blend (start.getY(), target.getY()),
                             blend (start.getWidth(), target.getWidth()), blend (start.getHeight(), target.getHeight()) });
                if (miniSnapshot != nullptr) miniSnapshot->setAlpha (1.0f - p);
                if (p >= 1.0f) { miniResizeAnimation.cancel(); miniSnapshot.reset(); updateContentPresentation(); }
            });
        }
    }
}

void PlayerWindow::restore()
{
    present (beforeMini);
}

void PlayerWindow::setMiniPinned (bool pinned)
{
    miniPinned = pinned;
    setAlwaysOnTop (presentation == PlayerPresentation::mini && pinned);
    if (content) content->setMiniPinned (pinned);
}

void PlayerWindow::importCommandLine (const juce::String& commandLine)
{
    if (! content || commandLine.isEmpty()) return;
    juce::Array<juce::File> files;
    for (const auto& token : juce::StringArray::fromTokens (commandLine, true))
    {
        if (token.trim().unquoted() == "--safe-mode") continue;
        const juce::File file (token.trim().unquoted());
        if (file.exists()) files.addIfNotAlreadyThere (file);
    }
    if (! files.isEmpty()) content->importFilesAndFolders (files);
}
