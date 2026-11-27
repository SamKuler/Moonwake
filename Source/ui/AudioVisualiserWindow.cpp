#include "AudioVisualiserWindow.h"
#include "SkinLayoutHost.h"
#include "skin/PlayerComponentCatalog.h"
#if JUCE_MAC
#include "NativeWindowAppearance.h"
#endif

AudioVisualiserWindow::AudioVisualiserWindow (AudioVisualiserDisplay& display, SkinRenderer& renderer)
    : DocumentWindow ("Output visualizer", juce::Colours::black, allButtons, false),
      adapter ([this] (const juce::Component&, SkinRenderTarget target, const juce::String& name)
      {
          if (! session) return JuceSkinAdapter::RuntimeBinding {};
          const auto it = ancillary.find (skinRenderTargetName (target));
          const auto style = name == "default" && it != ancillary.end() ? it->second : name;
          return JuceSkinAdapter::RuntimeBinding { session->compiledSkin()->resolveStyle (target, style),
              &session->animations(), session.get(), false, session.get() };
      }, renderer), panel (display, adapter, AudioVisualiserComponent::Host::detached)
{
    setUsingNativeTitleBar (true);
    setResizable (true, true);
    const auto minimum = PlayerComponentCatalog::dimensionsForTarget ("visualizer");
    setResizeLimits (juce::roundToInt (minimum.minimumWidth) + 2 * contentInset,
                     juce::roundToInt (minimum.minimumHeight) + 2 * contentInset, 8192, 8192);
    setContentNonOwned (&panel, false);
    panel.setLookAndFeel (&adapter);
    tooltip.setLookAndFeel (&adapter);
    panel.setWindowAction ("Pin window", "Keep this window above other windows", "pin", [this]
    {
        setAlwaysOnTop (! isAlwaysOnTop());
        panel.setWindowPinned (isAlwaysOnTop());
    });
    centreWithSize (1040, 620);
}

AudioVisualiserWindow::~AudioVisualiserWindow()
{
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
    const auto* plot = selection.root.visibleComponent ("visualizer.view", state);
    ancillary = std::move (selection.ancillary);
    panel.getProperties().set (JuceSkinAdapter::styleProperty, plot ? plot->common.style : juce::String ("default"));
    setBackgroundColour (SkinLayoutHost::resolveBackdrop (*session, selection.root.common.style, bounds, resolvedScale));
    tooltip.hideTip();
    panel.sendLookAndFeelChange();
   #if JUCE_MAC
    applyNativeWindowAppearance (*this, state.darkAppearance);
   #endif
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
    return juce::BorderSize<int> (contentInset).addedTo (DocumentWindow::getContentComponentBorder());
}

void AudioVisualiserWindow::show()
{
    if (! isOnDesktop()) addToDesktop();
    setMinimised (false);
    setVisible (true);
   #if JUCE_MAC
    applyNativeWindowAppearance (*this, layoutState.darkAppearance);
   #endif
    refreshVisibility();
    toFront (true);
}

void AudioVisualiserWindow::closeButtonPressed()
{
    tooltip.hideTip();
    setVisible (false);
    panel.refreshVisibility();
}

void AudioVisualiserWindow::showTrack (const juce::String& track)
{
    auto caption = juce::String ("Output visualizer");
    if (track.isNotEmpty()) caption += juce::String::fromUTF8 (" — ") + track;
    if (getName() != caption) setName (caption);
}
