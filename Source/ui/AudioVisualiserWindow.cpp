#include "AudioVisualiserWindow.h"
#include "SkinLayoutHost.h"
#if JUCE_MAC
#include "NativeWindowAppearance.h"
#endif

namespace
{
constexpr std::array<juce::Point<int>, 4> defaultSizes {{ {620, 320}, {440, 300}, {620, 260}, {360, 360} }};
constexpr std::array<juce::Point<int>, 4> minimumSizes {{ {360, 216}, {320, 216}, {360, 200}, {300, 256} }};
}

AudioVisualiserWindow::AudioVisualiserWindow (VisualiserPlot kind, AudioVisualiserDisplay& display, SkinRenderer& renderer)
    : DocumentWindow (visualiserPlotTitles[static_cast<size_t> (kind)], juce::Colours::black, allButtons, false), plot (kind),
      adapter ([this] (const juce::Component&, SkinRenderTarget target, const juce::String& name)
      {
          if (! session) return JuceSkinAdapter::RuntimeBinding {};
          const auto it = ancillary.find (skinRenderTargetName (target));
          const auto style = name == "default" && it != ancillary.end() ? it->second : name;
          return JuceSkinAdapter::RuntimeBinding { session->compiledSkin()->resolveStyle (target, style),
              &session->animations(), session.get(), false, session.get() };
      }, renderer), panel (display, adapter, kind)
{
    panel.onReadoutLayoutChanged = [this] { updateResizeLimits(); };
    setUsingNativeTitleBar (true);
    setResizable (true, true);
    setContentNonOwned (&panel, false);
    panel.setLookAndFeel (&adapter);
    tooltip.setLookAndFeel (&adapter);
   #if JUCE_MAC
    panel.onTitleDrag = [this] { if (! isFullScreen()) dragNativeWindow (*this); };
   #endif
    const auto size = defaultSizes[static_cast<size_t> (kind)];
    const auto* screen = juce::Desktop::getInstance().getDisplays().getDisplayForPoint (juce::Desktop::getMousePosition());
    if (screen)
    {
        const auto area = screen->userArea;
        const auto index = static_cast<int> (kind);
        const auto centre = area.getPosition() + juce::Point<int> { area.getWidth() * (1 + 2 * (index % 2)) / 4,
                                                                    area.getHeight() * (1 + 2 * (index / 2)) / 4 };
        setBounds (juce::Rectangle<int> (size.x, size.y).withCentre (centre).constrainedWithin (area));
    }
    else centreWithSize (size.x, size.y);
}

AudioVisualiserWindow::~AudioVisualiserWindow()
{
    savePlacement();
    restoring = true;
    setVisible (false);
    tooltip.hideTip();
    tooltip.setLookAndFeel (nullptr);
    clearContentComponent();
    panel.setLookAndFeel (nullptr);
}

void AudioVisualiserWindow::applySkin (std::shared_ptr<SkinSession> next, SkinLayoutState state)
{
    state.listeningView = ListeningView::visualizer;
    state.fullscreen = isFullScreen();
    if (session == next && layoutState == state) return;
    session = std::move (next);
    layoutState = state;
    resolveSkin();
}

void AudioVisualiserWindow::resized()
{
    DocumentWindow::resized();
    resolveSkin();
    savePlacement();
}

void AudioVisualiserWindow::resolveSkin()
{
    if (! session || getLocalBounds().isEmpty()) return;
    const auto& layout = session->compiledSkin()->layouts.at (SkinLayoutEntry::listening);
    layoutState.fullscreen = isFullScreen();
    resolvedScale = JuceSkinAdapter::renderingScaleFactorFor (*this);
    const auto state = layout.projectState (layoutState);
    const auto bounds = getLocalBounds().toFloat();
    auto selection = layout.select (bounds, resolvedScale, WorkspaceMode::listening, state);
    const auto* plotNode = selection.root.visibleComponent ("visualizer.view", state);
    ancillary = std::move (selection.ancillary);
    panel.getProperties().set (JuceSkinAdapter::styleProperty, plotNode ? plotNode->common.style : juce::String ("default"));
    setBackgroundColour (SkinLayoutHost::resolveBackdrop (*session, selection.root.common.style, bounds, resolvedScale));
    tooltip.hideTip();
    panel.sendLookAndFeelChange();
   #if JUCE_MAC
    applyNativeWindowAppearance (*this, state.darkAppearance);
    panel.setTitleLeadingInset (std::max (0, nativeWindowControlsRight (*this) - panel.getX()));
   #endif
    updateResizeLimits();
}

void AudioVisualiserWindow::updateResizeLimits()
{
    if (! session) return;
    const auto floor = minimumSizes[static_cast<size_t> (plot)];
    const auto needed = panel.minimumPlotSize();
    const auto border = getContentComponentBorder();
    const int w = std::max (floor.x, needed.x + border.getLeftAndRight());
    const int h = std::max (floor.y, needed.y + border.getTopAndBottom());
    if (! getConstrainer() || getConstrainer()->getMinimumWidth() != w || getConstrainer()->getMinimumHeight() != h)
        setResizeLimits (w, h, 8192, 8192);
}

void AudioVisualiserWindow::refreshVisibility()
{
    panel.refreshVisibility();
    if (isShowing() && session && (layoutState.fullscreen != isFullScreen()
        || ! juce::approximatelyEqual (resolvedScale, JuceSkinAdapter::renderingScaleFactorFor (*this))))
        resolveSkin();
}

juce::BorderSize<int> AudioVisualiserWindow::getContentComponentBorder() const
{
    return juce::BorderSize<int> (0, contentInset, contentInset, contentInset).addedTo (DocumentWindow::getContentComponentBorder());
}

void AudioVisualiserWindow::show (const VisualiserWindowPlacement& placement)
{
    const bool opening = ! isVisible();
    restoring = true;
    if (! isOnDesktop()) addToDesktop();
    setMinimised (false);
   #if JUCE_MAC
    applyIntegratedWindowTitle (*this, true);
   #endif
    if (opening)
    {
        auto bounds = placement.bounds;
        if (bounds.startsWith ("fs ")) bounds = bounds.substring (3);
        if (bounds.isNotEmpty()) restoreWindowStateFromString (bounds);
        setAlwaysOnTop (placement.pinned);
    }
    setVisible (true);
    resolveSkin();
    restoring = false;
    refreshVisibility();
    toFront (true);
    savePlacement();
}

void AudioVisualiserWindow::moved()
{
    DocumentWindow::moved();
    savePlacement();
}

void AudioVisualiserWindow::savePlacement()
{
    if (restoring || ! onPlacementChanged || ! isShowing() || isMinimised()) return;
    auto normal = getWindowStateAsString();
    if (normal.startsWith ("fs ")) normal = normal.substring (3);
    onPlacementChanged ({ normal, isAlwaysOnTop() });
}

void AudioVisualiserWindow::togglePin()
{
    setAlwaysOnTop (! isAlwaysOnTop());
    savePlacement();
}

void AudioVisualiserWindow::closeButtonPressed()
{
    savePlacement();
    tooltip.hideTip();
    setVisible (false);
    panel.refreshVisibility();
}

bool AudioVisualiserWindow::keyPressed (const juce::KeyPress& key)
{
    if (key != juce::KeyPress ('w', juce::ModifierKeys::commandModifier, 0))
        return DocumentWindow::keyPressed (key);
    closeButtonPressed();
    return true;
}

void AudioVisualiserWindows::requestOpen (VisualiserPlot kind)
{
    if (openAfterRestore) openAfterRestore (kind);
    else pending[static_cast<size_t> (kind)] = true;
}

void AudioVisualiserWindows::setOpenAction (std::function<void (VisualiserPlot)> open)
{
    openAfterRestore = std::move (open);
    for (auto kind : visualiserPlots)
        if (std::exchange (pending[static_cast<size_t> (kind)], false)) openAfterRestore (kind);
}

AudioVisualiserWindow& AudioVisualiserWindows::open (VisualiserPlot plot, const VisualiserWindowPlacement& placement,
                                                     std::shared_ptr<SkinSession> session, SkinLayoutState state)
{
    auto& window = windows[static_cast<size_t> (plot)];
    if (! window)
    {
        window = std::make_unique<AudioVisualiserWindow> (plot, display, renderer);
        window->onPlacementChanged = [this, plot] (const auto& next)
        {
            if (onPlacementChanged) onPlacementChanged (plot, next);
        };
    }
    window->applySkin (std::move (session), state);
    window->show (placement);
    return *window;
}

bool AudioVisualiserWindows::isOpen (VisualiserPlot plot) const
{
    const auto& window = windows[static_cast<size_t> (plot)];
    return window && window->isVisible();
}

void AudioVisualiserWindows::applySkin (std::shared_ptr<SkinSession> skin, SkinLayoutState state)
{
    for (auto& window : windows)
        if (window) window->applySkin (skin, state);
}

void AudioVisualiserWindows::refreshVisibility()
{
    for (auto& window : windows)
        if (window && window->isVisible()) window->refreshVisibility();
}

void AudioVisualiserWindows::closeAll()
{
    for (auto& window : windows) window.reset();
}
