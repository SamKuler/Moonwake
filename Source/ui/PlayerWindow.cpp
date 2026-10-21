#include "PlayerWindow.h"

PlayerWindow::PlayerWindow (juce::String name)
    : DocumentWindow (std::move (name), juce::Desktop::getInstance().getDefaultLookAndFeel()
          .findColour (juce::ResizableWindow::backgroundColourId), allButtons)
{
    setUsingNativeTitleBar (true);
    content = new MainComponent();
    content->onPresentationRequested = [this] (auto mode) { present (mode); };
    content->presentationIntent = [this]
    {
        return requestedPresentation;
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
   #endif
}

PlayerWindow::~PlayerWindow()
{
   #if JUCE_MAC
    if (removeFullScreenObserver) removeFullScreenObserver();
   #endif
    stopTimer();
    if (content)
    {
        content->onPresentationRequested = {};
        content->presentationIntent = {};
        content->onPinRequested = {};
        content->onRestoreRequested = {};
        content->onMiniSizeChanged = {};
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

void PlayerWindow::resized()
{
    if (! content) { DocumentWindow::resized(); return; }
    if (changing || fullScreenTransitioning || nativeFullScreenRequest) return;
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
    rememberNormalBounds();
    const juce::ScopedValueSetter<bool> guard (changing, true);
    presentation = mode;
    const auto sizing = content->windowSizing (mode);
    setTitleBarButtonsRequired (mode == PlayerPresentation::mini ? closeButton | minimiseButton : allButtons, false);
    setContentResizeLimits (sizing);
    setAlwaysOnTop (mode == PlayerPresentation::mini && miniPinned);
    if (mode == PlayerPresentation::mini)
        setContentComponentSize (sizing.width, sizing.height);
    else if (! normalBounds.isEmpty())
        setBounds (normalBounds);
    updateContentPresentation();
    content->setMiniPinned (miniPinned);
    windowedPropertiesDirty = false;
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
        const juce::File file (token.trim().unquoted());
        if (file.exists()) files.addIfNotAlreadyThere (file);
    }
    if (! files.isEmpty()) content->importFilesAndFolders (files);
}
