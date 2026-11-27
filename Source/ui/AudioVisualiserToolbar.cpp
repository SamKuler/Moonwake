#include "AudioVisualiserToolbar.h"
#include "SourcePanelActions.h"

namespace
{
constexpr auto target = SkinRenderTarget::visualizer;

int textWidth (JuceSkinAdapter& adapter, juce::Component& c, SkinRenderTarget type, const juce::String& text)
{
    SkinRenderContext context;
    context.bounds = context.contentBounds = { 0, 0, 512, 32 };
    context.primaryText = text;
    const auto style = adapter.textStyleFor (c, type, context);
    const auto font = style ? style->font : c.getLookAndFeel().getPopupMenuFont();
    const auto inset = style ? style->horizontalInset : 8.0f;
    return static_cast<int> (std::ceil (juce::GlyphArrangement::getStringWidth (font, text) + inset)) + 2;
}
}

AudioVisualiserToolbar::AudioVisualiserToolbar (AudioVisualiserFeed& display, JuceSkinAdapter& skin,
                                                const juce::Component* styleOwner, bool showTrack)
    : shared (display), adapter (skin), owner (styleOwner ? *styleOwner : *this), allowTrack (showTrack)
{
    int order = 1;
    for (auto* c : std::initializer_list<juce::Component*> { &addPanel, &freeze, &clear, &pairs, &window })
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
    clear.setTitle ("Clear all panels on this page");
    clear.setTooltip (clear.getTitle());
    freeze.setTitle ("Freeze all panels on this page");
    freeze.setTooltip (freeze.getTitle());
    addPanel.setTitle ("Add analysis panel");
    addPanel.setTooltip ("Add another chart to this page");
    addPanel.onClick = [this] { showAddPanelMenu(); };
    window.setTooltip ("Choose an analysis plot to open in a window");
    clear.onClick = [this] { if (clear.isEnabled() && clearAll) clearAll(); };
    freeze.onClick = [this] { if (freeze.isEnabled() && freezeAll) freezeAll(); refresh(); };

    pairs.onChange = [this]
    {
        if (! pairs.isEnabled()) { refresh(); return; }
        const int i = pairs.getSelectedItemIndex();
        if (juce::isPositiveAndBelow (i, static_cast<int> (choices.size())))
            shared.selectPair (choices[static_cast<size_t> (i)]);
    };
    shared.addConsumer (*this);
}

AudioVisualiserToolbar::~AudioVisualiserToolbar() { shared.removeConsumer (*this); }

void AudioVisualiserToolbar::setWindowAction (const juce::String& name, const juce::String& tip,
                                             const juce::String& icon, std::function<void()> action)
{
    windowIcon = icon;
    window.setButtonText (name);
    window.setTitle (name);
    window.setTooltip (tip);
    window.onClick = [this, action = std::move (action)] { if (window.isEnabled() && action) action(); };
    resized();
}

void AudioVisualiserToolbar::refresh()
{
    const auto& data = shared.snapshot();
    freeze.setToggleState (allFrozen && allFrozen(), juce::dontSendNotification);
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
    const auto index = selected == choices.end() ? -1 : static_cast<int> (selected - choices.begin());
    const bool pairChanged = index != pairs.getSelectedItemIndex();
    pairs.setSelectedItemIndex (index, juce::dontSendNotification);
    auto message = data.sampleRate > 0 ? juce::String (data.sampleRate / 1000.0, 1) + " kHz" : juce::String ("No output device");
    if (data.sampleRate > 0 && data.history.empty()) message = "Waiting for output  /  " + message;
    else if (! data.history.empty() && *std::max_element (data.spectrumPower.begin(), data.spectrumPower.end()) < 1e-10f)
        message = "Quiet output  /  " + message;
    if (data.droppedFrames) message = "Interrupted  /  " + message;
    const auto rate = data.sampleRate > 0 ? juce::String (data.sampleRate / 1000.0, 1) + " kHz" : juce::String ("No device");
    if (pairChanged || fullStatus != message || rateText != rate)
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
    adapter.applyActionIcon (addPanel, owner, target, "toolbar.actionIcon", "toolbar.clear", "add");
    adapter.applyActionIcon (clear, owner, target, "toolbar.actionIcon", "toolbar.clear", "reload");
    adapter.applyActionIcon (window, owner, target, "toolbar.actionIcon",
        adapter.hasSlotStyle (owner, target, "toolbar.window") ? "toolbar.window" : "toolbar.clear", windowIcon);
    adapter.applySlotStyle (pairLabel, owner, target, "toolbar.status");
    trackLabel.setVisible (allowTrack && adapter.hasSlotStyle (owner, target, "toolbar.track"));
    if (trackLabel.isVisible()) adapter.applySlotStyle (trackLabel, owner, target, "toolbar.track");
    adapter.applySlotStyle (pairs, owner, target, "toolbar.selector");
    adapter.applySlotStyle (status, owner, target, "toolbar.status");
    const auto style = adapter.controlStyleFor (owner, target);
    const int requestedGap = juce::roundToInt (style ? style->itemGap.value_or (8) : 8);
    auto tool = getLocalBounds();
    const bool multiple = choices.size() > 1;
    const int preferredPair = multiple ? 108 : 48;
    const int minimumPair = multiple ? std::clamp (textWidth (adapter, pairs, SkinRenderTarget::comboBox, pairs.getText()), 40, preferredPair)
                                     : std::clamp (textWidth (adapter, pairLabel, SkinRenderTarget::label, pairLabel.getText()), 32, preferredPair);
    const int freezeWidth = sourceActionWidth (adapter, freeze, 32);
    const int clearWidth = sourceActionWidth (adapter, clear, 32);
    const int windowWidth = sourceActionWidth (adapter, window, 32);
    const int addWidth = sourceActionWidth (adapter, addPanel, 32);
    const int rateWidth = textWidth (adapter, status, SkinRenderTarget::label, rateText);
    window.setVisible (freezeWidth + clearWidth + windowWidth + addWidth + minimumPair + rateWidth <= tool.getWidth());
    const int buttonCount = window.isVisible() ? 4 : 3;
    const int buttons = freezeWidth + clearWidth + addWidth + (window.isVisible() ? windowWidth : 0);
    // Size the controls from the rate field, which remains stable as signal/transport status changes.
    const int minimumStatus = std::min (rateWidth, std::max (0, tool.getWidth() - buttonCount * 32 - minimumPair));
    const int gap = std::clamp ((tool.getWidth() - buttons - minimumPair - minimumStatus) / (buttonCount + 1), 0, requestedGap);
    const int pairWidth = std::clamp (tool.getWidth() - buttons - (buttonCount + 1) * gap - minimumStatus, minimumPair, preferredPair);
    const int actionWidth = std::min (buttons + pairWidth + buttonCount * gap, std::max (0, tool.getWidth() - minimumStatus - gap));
    if (trackLabel.isVisible())
    {
        const int remainder = std::max (0, tool.getWidth() - actionWidth - gap);
        const int statusSlot = std::min (remainder, std::max (minimumStatus, tool.getWidth() / 3));
        trackLabel.setBounds (tool.removeFromLeft (remainder - statusSlot));
    }

    pairs.setVisible (multiple);
    pairLabel.setVisible (! multiple);
    auto& pair = multiple ? static_cast<juce::Component&> (pairs) : static_cast<juce::Component&> (pairLabel);
    juce::FlexBox actions;
    const auto place = [&] (juce::Component& c, int preferred, int minimum)
    {
        auto item = juce::FlexItem (c).withFlex (0, 1, static_cast<float> (preferred)).withMinWidth (static_cast<float> (minimum));
        item.margin.left = actions.items.isEmpty() ? 0.f : static_cast<float> (gap);
        actions.items.add (item);
    };
    place (addPanel, addWidth, 32);
    place (freeze, freezeWidth, 32);
    place (clear, clearWidth, 32);
    place (pair, pairWidth, minimumPair);
    if (window.isVisible()) place (window, windowWidth, 32);
    actions.performLayout (tool.removeFromLeft (actionWidth));
    tool.removeFromLeft (gap);
    const int fullWidth = textWidth (adapter, status, SkinRenderTarget::label, fullStatus);
    const bool fullFits = fullWidth <= tool.getWidth();
    status.setText (fullFits ? fullStatus : rateText, juce::dontSendNotification);
    if (&owner != this) tool = tool.removeFromRight (std::min (tool.getWidth(), fullFits ? fullWidth : rateWidth));
    status.setBounds (tool);
}


void AudioVisualiserToolbar::showWindowsMenu (std::function<void (VisualiserPlot)> open, std::function<bool (VisualiserPlot)> isOpen)
{
    if (! isEnabled()) return;
    juce::PopupMenu menu;
    menu.setLookAndFeel (&adapter);
    juce::Component::SafePointer<AudioVisualiserToolbar> safe (this);
    for (auto plot : visualiserPlots)
        menu.addItem (visualiserPlotTitles[static_cast<size_t> (plot)], true, isOpen (plot),
            [safe, open, plot] { if (safe && safe->isEnabled()) open (plot); });
    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&window));
}

void AudioVisualiserToolbar::setPanelActions (std::function<void (VisualiserPlot)> addAction,
                                             std::function<void()> freezeAction, std::function<void()> clearAction,
                                             std::function<bool()> frozenState)
{
    add = std::move (addAction);
    freezeAll = std::move (freezeAction);
    clearAll = std::move (clearAction);
    allFrozen = std::move (frozenState);
    addPanel.setEnabled (add != nullptr);
    freeze.setEnabled (freezeAll != nullptr);
    clear.setEnabled (clearAll != nullptr);
    refresh();
}

void AudioVisualiserToolbar::showAddPanelMenu (juce::Component* anchor)
{
    if (! isEnabled()) return;
    juce::PopupMenu menu;
    menu.setLookAndFeel (&adapter);
    juce::Component::SafePointer<AudioVisualiserToolbar> safe (this);
    for (auto plot : visualiserPlots)
        menu.addItem (visualiserPlotTitles[static_cast<size_t> (plot)], [safe, plot] { if (safe && safe->isEnabled() && safe->add) safe->add (plot); });
    if (! window.isVisible() && window.onClick)
    {
        menu.addSeparator();
        menu.addItem (window.getButtonText(), [safe] { if (safe && safe->isEnabled() && safe->window.onClick) safe->window.onClick(); });
    }
    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (anchor ? anchor : &addPanel));
}
