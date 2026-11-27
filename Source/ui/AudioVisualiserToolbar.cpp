#include "AudioVisualiserToolbar.h"
#include "SourcePanelActions.h"

namespace { constexpr auto target = SkinRenderTarget::visualizer; }

AudioVisualiserToolbar::AudioVisualiserToolbar (AudioVisualiserDisplay& display, JuceSkinAdapter& skin,
                                                const juce::Component* styleOwner, bool showTrack)
    : shared (display), adapter (skin), owner (styleOwner ? *styleOwner : *this), allowTrack (showTrack)
{
    int order = 1;
    for (auto* c : std::initializer_list<juce::Component*> { &freeze, &clear, &pairs, &window })
    {
        addAndMakeVisible (c);
        c->setExplicitFocusOrder (order++);
    }
    if (allowTrack)
    {
        trackLabel.setTitle ("Current track");
        addAndMakeVisible (trackLabel);
    }
    addAndMakeVisible (status);
    addAndMakeVisible (pairLabel);
    pairs.setTitle ("Output channel pair");
    pairs.setTooltip ("Choose the output channels to analyse");
    clear.setTitle ("Clear analysis history");
    clear.setTooltip (clear.getTitle());
    freeze.setTooltip ("Hold the displayed frame");
    window.setTooltip ("Open the visualizer in a separate window");
    clear.onClick = [this] { shared.clear(); };
    freeze.onClick = [this] { shared.setFrozen (freeze.getToggleState()); };

    pairs.onChange = [this]
    {
        const int i = pairs.getSelectedItemIndex();
        if (juce::isPositiveAndBelow (i, static_cast<int> (choices.size())))
            shared.selectPair (choices[static_cast<size_t> (i)]);
    };
    shared.addObserver (*this);
}

AudioVisualiserToolbar::~AudioVisualiserToolbar() { shared.removeObserver (*this); }

void AudioVisualiserToolbar::setWindowAction (const juce::String& name, const juce::String& tip,
                                             const juce::String& icon, std::function<void()> action)
{
    windowIcon = icon;
    window.setButtonText (name);
    window.setTitle (name);
    window.setTooltip (tip);
    window.onClick = std::move (action);
    resized();
}

void AudioVisualiserToolbar::refresh()
{
    const auto& data = shared.snapshot();
    freeze.setToggleState (shared.isFrozen(), juce::dontSendNotification);
    if (allowTrack && trackLabel.getText() != shared.trackCaption())
    {
        trackLabel.setText (shared.trackCaption(), juce::dontSendNotification);
        trackLabel.setTooltip (shared.trackCaption());
    }
    if (labels != data.channelLabels)
    {
        labels = data.channelLabels;
        choices.clear();
        pairs.clear (juce::dontSendNotification);
        for (int l = 0; l < labels.size(); ++l)
            for (int r = labels.size() == 1 ? l : l + 1; r < labels.size(); ++r)
            {
                choices.push_back ({ l, r });
                pairs.addItem (labels[l] + (l == r ? "" : " / " + labels[r]), static_cast<int> (choices.size()));
            }
        pairLabel.setText (choices.empty() ? juce::String {} : pairs.getItemText (0), juce::dontSendNotification);
        resized();
    }
    const auto selected = std::find (choices.begin(), choices.end(), data.pair);
    pairs.setSelectedItemIndex (selected == choices.end() ? -1 : static_cast<int> (selected - choices.begin()), juce::dontSendNotification);
    auto message = data.sampleRate > 0 ? juce::String (data.sampleRate / 1000.0, 1) + " kHz" : juce::String ("No output device");
    if (data.sampleRate > 0 && data.history.empty()) message = "Waiting for output  /  " + message;
    else if (! data.history.empty() && *std::max_element (data.spectrumPower.begin(), data.spectrumPower.end()) < 1e-10f)
        message = "Quiet output  /  " + message;
    if (data.droppedFrames) message = "Interrupted  /  " + message;
    const auto rate = data.sampleRate > 0 ? juce::String (data.sampleRate / 1000.0, 1) + " kHz" : juce::String ("No device");
    if (fullStatus != message || rateText != rate)
    {
        fullStatus = message;
        rateText = rate;
        status.setTooltip (fullStatus);
        resized();
    }
}

void AudioVisualiserToolbar::resized()
{
    if (getParentComponent() == nullptr) return;
    adapter.applySlotStyle (freeze, owner, target, "toolbar.freeze");
    adapter.applyActionIcon (clear, owner, target, "toolbar.actionIcon", "toolbar.clear", "reload");
    adapter.applyActionIcon (window, owner, target, "toolbar.actionIcon",
        adapter.hasSlotStyle (owner, target, "toolbar.window") ? "toolbar.window" : "toolbar.clear", windowIcon);
    adapter.applySlotStyle (pairLabel, owner, target, "toolbar.status");
    trackLabel.setVisible (allowTrack && adapter.hasSlotStyle (owner, target, "toolbar.track"));
    if (trackLabel.isVisible()) adapter.applySlotStyle (trackLabel, owner, target, "toolbar.track");
    adapter.applySlotStyle (pairs, owner, target, "toolbar.selector");
    adapter.applySlotStyle (status, owner, target, "toolbar.status");
    const auto style = adapter.controlStyleFor (owner, target);
    const int gap = juce::roundToInt (style ? style->itemGap.value_or (8) : 8);
    auto tool = getLocalBounds();
    const bool multiple = choices.size() > 1;
    const int pairWidth = multiple ? 108 : 48;
    const int actions = sourceActionWidth (adapter, freeze, 32) + sourceActionWidth (adapter, clear, 32)
        + pairWidth + sourceActionWidth (adapter, window, 32) + 4 * gap;
    const int available = juce::jmax (0, tool.getWidth() - actions);
    const int preferred = juce::jmax (68, 7 * fullStatus.length() + 12);
    const auto text = preferred <= available ? fullStatus : rateText;
    status.setText (text, juce::dontSendNotification);
    const int statusWidth = juce::jmin (available, juce::jmax (68, 7 * text.length() + 12));
    const bool navigation = &owner == this;
    if (! navigation) status.setBounds (tool.removeFromRight (statusWidth));
    if (trackLabel.isVisible())
    {
        trackLabel.setBounds (tool.removeFromLeft (juce::jmax (0, tool.getWidth() - actions)));
        tool.removeFromLeft (gap);
    }
    placeSourceActions (adapter, tool, gap, { &freeze, &clear });
    tool.removeFromLeft (gap);
    pairs.setVisible (multiple);
    pairLabel.setVisible (! multiple);
    auto pairBounds = tool.removeFromLeft (pairWidth);
    (multiple ? static_cast<juce::Component&> (pairs) : static_cast<juce::Component&> (pairLabel)).setBounds (pairBounds);
    tool.removeFromLeft (gap);
    placeSourceActions (adapter, tool, gap, { &window });
    if (navigation)
    {
        tool.removeFromLeft (gap);
        status.setBounds (tool.removeFromLeft (statusWidth));
    }
}
