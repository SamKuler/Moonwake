#include "AudioVisualiserWindow.h"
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
    clearContentComponent();
    panel.setLookAndFeel (nullptr);
}

void AudioVisualiserWindow::applySkin (std::shared_ptr<SkinSession> next, SkinLayoutState state, juce::Colour background)
{
    const bool changed = session != next || dark != state.darkAppearance;
    session = std::move (next);
    if (! session) return;
    dark = state.darkAppearance;
    setBackgroundColour (background);
    if (changed)
    {
        state.listeningView = ListeningView::visualizer;
        const auto skin = session->compiledSkin();
        const auto& layout = skin->layouts.at (SkinLayoutEntry::listening);
        SkinValidationReport report;
        const auto resolved = SkinLayoutEngine::resolve (layout, { 0, 0, 1240, 800 }, 1, report, WorkspaceMode::listening, skin.get(), state);
        if (resolved)
        {
            ancillary = resolved->ancillaryStyles;
            if (const auto* node = resolved->component ("visualizer.view"))
                panel.getProperties().set (JuceSkinAdapter::styleProperty, node->style);
        }
        panel.sendLookAndFeelChange();
    }
   #if JUCE_MAC
    applyNativeWindowAppearance (*this, dark);
   #endif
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
    applyNativeWindowAppearance (*this, dark);
   #endif
    panel.refreshVisibility();
    toFront (true);
}

void AudioVisualiserWindow::closeButtonPressed()
{
    setVisible (false);
    panel.refreshVisibility();
}

void AudioVisualiserWindow::showTrack (const juce::String& track)
{
    auto caption = juce::String ("Output visualizer");
    if (track.isNotEmpty()) caption += juce::String::fromUTF8 (" — ") + track;
    if (getName() != caption) setName (caption);
}
