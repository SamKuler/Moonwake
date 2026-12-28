#include "AudioVisualiserWindow.h"
#include "i18n/TranslationManager.h"
#include "SkinLayoutHost.h"
#include "VisualiserSkin.h"
#if JUCE_MAC
#include "NativeWindowAppearance.h"
#endif

namespace
{
constexpr std::array<juce::Point<int>, 4> defaultSizes {{ {620, 320}, {440, 300}, {620, 260}, {360, 360} }};
constexpr std::array<juce::Point<int>, 4> minimumSizes {{ {360, 216}, {320, 216}, {360, 200}, {300, 256} }};
}

AudioVisualiserWindow::AudioVisualiserWindow (VisualiserWindowState record, AudioVisualiserFeed& feed, SkinRenderer& renderer)
    : DocumentWindow (visualiserPlotTitle (record.panel.plot), juce::Colours::black, allButtons, false),
      saved (std::move (record)), display (feed),
      adapter ([this] (const juce::Component&, SkinRenderTarget target, const juce::String& name)
      {
          if (! session) return JuceSkinAdapter::RuntimeBinding {};
          const auto it = ancillary.find (skinRenderTargetName (target));
          const auto style = name == "default" && it != ancillary.end() ? it->second : name;
          return JuceSkinAdapter::RuntimeBinding { session->compiledSkin()->resolveStyle (target, style),
              &session->animations(), session.get(), false, session.get() };
      }, renderer), panel (display, adapter, saved.panel.plot)
{
    display.setOptions (saved.panel.options);
    display.onOptionsChanged = [this] (const auto& options)
    {
        saved.panel.options = options;
        if (onStateChanged) onStateChanged (saved);
    };
    panel.onPlotChanged = [this] (VisualiserPlot plot) { setPlot (plot); };
    panel.onReadoutLayoutChanged = [this] { updateResizeLimits(); };
    setUsingNativeTitleBar (true);
    setResizable (true, true);
    setContentNonOwned (&panel, false);
    panel.setLookAndFeel (&adapter);
    tooltip.setLookAndFeel (&adapter);
   #if JUCE_MAC
    panel.onTitleDrag = [this] { if (! isFullScreen()) dragNativeWindow (*this); };
   #endif
    const auto size = defaultSizes[static_cast<size_t> (saved.panel.plot)];
    const auto* screen = juce::Desktop::getInstance().getDisplays().getDisplayForPoint (juce::Desktop::getMousePosition().toFloat());
    if (screen)
    {
        const auto area = screen->userBounds.toNearestInt();
        const auto index = static_cast<int> (saved.panel.plot);
        const auto centre = area.getPosition() + juce::Point<int> { area.getWidth() * (1 + 2 * (index % 2)) / 4,
                                                                    area.getHeight() * (1 + 2 * (index / 2)) / 4 };
        setBounds (juce::Rectangle<int> (size.x, size.y).withCentre (centre).constrainedWithin (area));
    }
    else centreWithSize (size.x, size.y);
    I18n::bind (*this, [this] { setName (visualiserPlotTitle (saved.panel.plot)); updateResizeLimits(); });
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

void AudioVisualiserWindow::paint (juce::Graphics& graphics)
{
    {
        juce::Graphics::ScopedSaveState savedGraphics (graphics);
        DocumentWindow::paint (graphics);
    }
    SkinRenderContext context;
    context.bounds = DocumentWindow::getContentComponentBorder().subtractedFrom (getLocalBounds()).toFloat();
    context.contentBounds = panel.getBounds().toFloat();
    adapter.drawCustomComponent (graphics, *this, SkinRenderTarget::visualizer, context);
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
    auto style = plotNode ? plotNode->common.style : juce::String ("default");
    if (const auto* owner = session->compiledSkin()->resolveStyle (SkinRenderTarget::visualizer, style))
        if (const auto window = owner->slotStyles.find ("plot.window"); window != owner->slotStyles.end())
            style = window->second;
    getProperties().set (JuceSkinAdapter::styleProperty, style);
    panel.getProperties().set (JuceSkinAdapter::styleProperty, style);
    const auto inset = VisualiserSkin (adapter, *this).pixels ("windowInset", 12, 0, 48);
    if (std::exchange (contentInset, inset) != inset) DocumentWindow::resized();
    setBackgroundColour (SkinLayoutHost::resolveBackdrop (*session, selection.root.common.style, bounds, resolvedScale));
    repaint();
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
    const auto floor = minimumSizes[static_cast<size_t> (saved.panel.plot)];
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
    if (restoring || ! isShowing() || isMinimised()) return;
    auto normal = getWindowStateAsString();
    if (normal.startsWith ("fs ")) normal = normal.substring (3);
    const VisualiserWindowPlacement placement { normal, isAlwaysOnTop() };
    if (saved.placement == placement) return;
    saved.placement = placement;
    if (onStateChanged) onStateChanged (saved);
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
    if (onClosed) onClosed();
}

bool AudioVisualiserWindow::keyPressed (const juce::KeyPress& key)
{
    if (key != juce::KeyPress ('w', juce::ModifierKeys::commandModifier, 0))
        return DocumentWindow::keyPressed (key);
    closeButtonPressed();
    return true;
}

void AudioVisualiserWindow::setPlot (VisualiserPlot plot)
{
    if (saved.panel.plot == plot) return;
    saved.panel.plot = plot;
    panel.setPlot (plot);
    setName (visualiserPlotTitle (plot));
    updateResizeLimits();
    if (onStateChanged) onStateChanged (saved);
}

AudioVisualiserWindows::~AudioVisualiserWindows()
{
    cancelPendingUpdate();
    closeAll();
}

void AudioVisualiserWindows::requestOpen (VisualiserPlot kind, std::optional<VisualiserOptions> options)
{
    if (openAfterRestore) openAfterRestore (kind, options);
    else pending.emplace_back (kind, std::move (options));
}

void AudioVisualiserWindows::setOpenAction (std::function<void (VisualiserPlot, std::optional<VisualiserOptions>)> open)
{
    openAfterRestore = std::move (open);
    const auto requests = std::exchange (pending, {});
    for (const auto& [kind, options] : requests) openAfterRestore (kind, options);
}

void AudioVisualiserWindows::setRecords (std::vector<VisualiserWindowState> records)
{
    saved = std::move (records);
}

void AudioVisualiserWindows::updateRecord (const VisualiserWindowState& record)
{
    const auto found = std::find_if (saved.begin(), saved.end(), [&] (const auto& old) { return old.panel.id == record.panel.id; });
    if (found != saved.end())
    {
        if (*found == record) return;
        *found = record;
    }
    else saved.push_back (record);
    if (onRecordsChanged) onRecordsChanged (saved);
}

AudioVisualiserWindow& AudioVisualiserWindows::open (const VisualiserWindowState& record,
                                                     std::shared_ptr<SkinSession> session, SkinLayoutState state)
{
    updateRecord (record);
    auto& window = windows[record.panel.id];
    if (! window)
    {
        window = std::make_unique<AudioVisualiserWindow> (record, feed, renderer);
        window->onStateChanged = [this] (const auto& next) { updateRecord (next); };
        window->onClosed = [this, id = record.panel.id]
        {
            closing.addIfNotAlreadyThere (id);
            triggerAsyncUpdate();
        };
    }
    window->setPlot (record.panel.plot);
    window->setOptions (record.panel.options);
    window->applySkin (std::move (session), state);
    window->show (window->state().placement);
    return *window;
}

bool AudioVisualiserWindows::isOpen (const juce::String& id) const
{
    const auto found = windows.find (id);
    return found != windows.end() && found->second->isVisible();
}

bool AudioVisualiserWindows::openDetached (const VisualiserPanelState& panel, const AudioVisualiserDisplay& source,
                                          juce::Point<int> point, std::shared_ptr<SkinSession> session,
                                          SkinLayoutState state)
{
    if (! session || windows.contains (panel.id)) return false;
    auto& window = open ({ panel, {} }, std::move (session), state);
    if (! window.isOnDesktop() || ! window.isShowing())
    {
        forget (panel.id);
        return false;
    }
    window.copyPresentationFrom (source);
    auto bounds = window.getBounds().withPosition (point - juce::Point<int> (80, 16));
    if (const auto* screen = juce::Desktop::getInstance().getDisplays().getDisplayForPoint (point.toFloat()))
        bounds = bounds.constrainedWithin (screen->userBounds.toNearestInt());
    window.setBounds (bounds);
    return true;
}

void AudioVisualiserWindows::handleAsyncUpdate()
{
    const auto closed = std::exchange (closing, {});
    for (const auto& id : closed)
        if (! isOpen (id)) windows.erase (id);
}

void AudioVisualiserWindows::forget (const juce::String& id)
{
    if (const auto found = windows.find (id); found != windows.end())
    {
        found->second->onStateChanged = {};
        found->second->onClosed = {};
        windows.erase (found);
    }
    std::erase_if (saved, [&] (const auto& record) { return record.panel.id == id; });
    if (onRecordsChanged) onRecordsChanged (saved);
}

void AudioVisualiserWindows::applySkin (std::shared_ptr<SkinSession> skin, SkinLayoutState state)
{
    for (auto& [id, window] : windows)
    {
        juce::ignoreUnused (id);
        window->applySkin (skin, state);
    }
}

void AudioVisualiserWindows::refreshVisibility()
{
    for (auto& [id, window] : windows)
    {
        juce::ignoreUnused (id);
        if (window->isVisible()) window->refreshVisibility();
    }
}

void AudioVisualiserWindows::closeAll()
{
    cancelPendingUpdate();
    closing.clear();
    windows.clear();
}
