#include "i18n/NumberFormat.h"
#include "AudioVisualiserToolbar.h"
#include "i18n/TranslationManager.h"
#include "ui/SkinMenu.h"
#include "NativeWindowAppearance.h"
#include "SourcePanelActions.h"
#include "VisualiserSkin.h"

namespace
{
constexpr auto target = SkinRenderTarget::visualizer;

std::optional<VisualiserTap> singleAlternative (const AudioVisualiserFeed& feed, std::optional<VisualiserTap> current)
{
    if (! current) return {};
    std::optional<VisualiserTap> next;
    for (auto tap : visualiserTaps)
    {
        if (tap == *current || ! feed.hasTap (tap)) continue;
        if (next) return {};
        next = tap;
    }
    return next;
}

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
    setRepaintsOnMouseActivity (true);
    if (styleOwner == nullptr)
    {
        WindowDrag::enableFor (*this);
        WindowDrag::enableFor (status);
    }
    int order = 1;
    for (auto* c : std::initializer_list<juce::Component*> { &addPanel, &freeze, &clear, &window })
    {
        addAndMakeVisible (c);
        c->setExplicitFocusOrder (order++);
    }
    if (shared.canSelectTap())
    {
        addAndMakeVisible (tapButton);
        tapButton.setExplicitFocusOrder (order);
        tapButton.onClick = [this]
        {
            if (! isEnabled() || ! onPageTap) return;
            if (const auto next = singleAlternative (shared, pageTap))
            {
                onPageTap (*next);
                return;
            }
            juce::PopupMenu menu;
            const juce::Component::SafePointer<AudioVisualiserToolbar> safe (this);
            menu.addSectionHeader (I18n::tr ("studio.signalSourceForThisPage"));
            for (auto tap : visualiserTaps)
                if (shared.hasTap (tap))
                    menu.addItem (shared.tapDescription (tap), true, pageTap == tap,
                        [safe, tap] { if (safe && safe->isEnabled() && safe->onPageTap) safe->onPageTap (tap); });
            SkinMenu::show (std::move (menu), juce::PopupMenu::Options().withTargetComponent (&tapButton));
        };
    }
    if (allowTrack) addAndMakeVisible (trackLabel);
    addAndMakeVisible (status);
    addPanel.onClick = [this] { showAddPanelMenu(); };
    I18n::bind (*this, [this]
    {
        clear.setButtonText (I18n::tr ("studio.clear"));
        addPanel.setButtonText (I18n::tr ("studio.addPanel"));
        trackLabel.setTitle (I18n::tr ("studio.currentTrack"));
        clear.setTitle (I18n::tr ("studio.clearAllPanelsOnThisPage"));
        clear.setTooltip (clear.getTitle());
        addPanel.setTitle (I18n::tr ("studio.addAnalysisPanel"));
        addPanel.setTooltip (I18n::tr ("studio.addAChartToThisPageOr"));
        if (! window.onClick)
        {
            window.setButtonText (I18n::tr ("studio.openWindow"));
            window.setTitle (window.getButtonText());
            window.setTooltip (I18n::tr ("studio.chooseAnAnalysisPlotToOpenIn"));
        }
        refresh (true);
    });
    clear.onClick = [this] { if (clear.isEnabled() && clearAll) clearAll(); };
    freeze.onClick = [this] { if (freeze.isEnabled() && freezeAll) freezeAll(); refresh(); };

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
    window.onClick = [this, callback = std::move (action)] { if (window.isEnabled() && callback) callback(); };
    resized();
}

void AudioVisualiserToolbar::setPageTap (std::optional<VisualiserTap> tap)
{
    pageTap = tap;
    refresh();
}

void AudioVisualiserToolbar::refresh (bool languageChanged)
{
    const auto& data = shared.snapshot (pageTap.value_or (VisualiserTap::output));
    const bool input = pageTap == VisualiserTap::input;
    const auto tapName = pageTap ? shared.tapName (*pageTap) : I18n::tr ("studio.mixed");
    if (shared.canSelectTap() && (languageChanged || tapButton.getButtonText() != tapName))
    {
        tapButton.setButtonText (tapName);
        tapButton.setTitle (I18n::tr ("studio.visualizerSource") + tapButton.getButtonText() + ")");
        const auto next = singleAlternative (shared, pageTap);
        tapButton.setTooltip (next ? I18n::tr ("studio.switchThisPageTo") + shared.tapDescription (*next)
                                   : I18n::tr ("studio.chooseASignalSourceForAllPanels"));
    }
    const bool frozen = allFrozen && allFrozen();
    freeze.setToggleState (frozen, juce::dontSendNotification);
    const auto action = frozen ? I18n::tr ("studio.resume") : I18n::tr ("studio.freeze");
    if (languageChanged || freeze.getButtonText() != action)
    {
        freeze.setButtonText (action);
        freeze.setTitle (frozen ? I18n::tr ("studio.plot.resumeAll") : I18n::tr ("studio.freezeAllPanelsOnThisPage"));
        freeze.setTooltip (freeze.getTitle());
        setActionGlyph (freeze, frozen ? "play" : "pause");
    }
    if (allowTrack && trackLabel.getText() != shared.trackCaption())
    {
        trackLabel.setText (shared.trackCaption(), juce::dontSendNotification);
        trackLabel.setTooltip (shared.trackCaption());
    }
    const auto count = data.channelLabels.size();
    const auto rate = ! pageTap ? juce::String ("") : count > 0 ? I18n::sampleRateText (data.sampleRate)
                                : juce::String (input ? I18n::tr ("studio.noInput") : I18n::tr ("studio.noDevice"));
    auto message = count > 0 ? juce::String (count) + (count == 1 ? I18n::tr ("studio.channelLabel") : I18n::tr ("studio.channels")) + rate
                             : juce::String (input ? I18n::tr ("studio.noInputSignal") : I18n::tr ("studio.noOutputDevice"));
    if (! pageTap) message = I18n::tr ("studio.plot.multipleSources");
    else if (data.droppedFrames) message = I18n::tr ("studio.interrupted") + message;
    if (languageChanged || fullStatus != message || rateText != rate)
    {
        fullStatus = message;
        rateText = rate;
        status.setTooltip (fullStatus);
        resized();
    }
}

void AudioVisualiserToolbar::paint (juce::Graphics& graphics)
{
    if (&owner == this)
        adapter.drawCustomComponent (graphics, *this, target, {});
    else if (adapter.hasSlotStyle (owner, target, "toolbar.surface"))
    {
        SkinRenderContext context;
        context.bounds = context.contentBounds = getLocalBounds().toFloat();
        context.state.enabled = isEnabled();
        context.state.hover = isMouseOver (true);
        context.state.pressed = isMouseButtonDown();
        adapter.drawCustomSlot (graphics, owner, target, "toolbar.surface", SkinRenderTarget::surface,
                                context);
    }
}

void AudioVisualiserToolbar::resized()
{
    if (getParentComponent() == nullptr) return;
    adapter.applyActionIcon (freeze, owner, target, "toolbar.freezeIcon", "toolbar.freeze", freeze.getToggleState() ? "play" : "pause");
    adapter.applyActionIcon (addPanel, owner, target, "toolbar.actionIcon", "toolbar.clear", "add");
    adapter.applyActionIcon (clear, owner, target, "toolbar.actionIcon", "toolbar.clear", "reload");
    adapter.applyActionIcon (window, owner, target, "toolbar.actionIcon",
        adapter.hasSlotStyle (owner, target, "toolbar.window") ? "toolbar.window" : "toolbar.clear", windowIcon);
    if (shared.canSelectTap()) adapter.applySlotStyle (tapButton, owner, target, "toolbar.clear");
    trackLabel.setVisible (allowTrack && adapter.hasSlotStyle (owner, target, "toolbar.track"));
    if (trackLabel.isVisible()) adapter.applySlotStyle (trackLabel, owner, target, "toolbar.track");
    adapter.applySlotStyle (status, owner, target, "toolbar.status");
    const auto style = adapter.controlStyleFor (owner, target);
    const VisualiserSkin skin (adapter, owner);
    const int requestedGap = skin.pixels ("toolbarGap", juce::roundToInt (style ? style->itemGap.value_or (8) : 8), 0, 24);
    auto tool = getLocalBounds();
    const int inset = skin.pixels ("toolbarInset", 0, 0, 24);
    tool = tool.reduced (inset, std::min (inset, std::max (0, (tool.getHeight() - 32) / 2)));
    const int actionSize = skin.pixels ("toolbarActionSize", 32, 32, 72);
    const int freezeWidth = sourceActionWidth (adapter, freeze, actionSize, I18n::tr ("studio.resume"));
    const int clearWidth = sourceActionWidth (adapter, clear, actionSize);
    const int windowWidth = sourceActionWidth (adapter, window, actionSize);
    const int addWidth = sourceActionWidth (adapter, addPanel, actionSize);
    const int rateWidth = textWidth (adapter, status, SkinRenderTarget::label, rateText);
    const bool separateWindowAction = windowIcon != "openWindow" || ! add;
    window.setVisible (separateWindowAction && freezeWidth + clearWidth + windowWidth + addWidth + rateWidth <= tool.getWidth());
    const int pageActions = freezeWidth + clearWidth + addWidth + (window.isVisible() ? windowWidth : 0);
    int tapWidth = 0;
    if (shared.canSelectTap())
    {
        tapWidth = sourceActionWidth (adapter, tapButton, actionSize, I18n::tr ("studio.mixed"));
        for (auto tap : visualiserTaps)
            if (shared.hasTap (tap))
                tapWidth = std::max (tapWidth, sourceActionWidth (adapter, tapButton, actionSize, shared.tapName (tap)));
    }
    tapButton.setVisible (tapWidth > 0 && pageActions + tapWidth + rateWidth <= tool.getWidth());
    const int buttonCount = 3 + static_cast<int> (window.isVisible()) + static_cast<int> (tapButton.isVisible());
    const int buttons = pageActions + (tapButton.isVisible() ? tapWidth : 0);
    // Size the controls from the rate field, which remains stable as signal/transport status changes.
    const int minimumStatus = std::min (rateWidth, std::max (0, tool.getWidth() - buttonCount * 32));
    const int gap = std::clamp ((tool.getWidth() - buttons - minimumStatus) / buttonCount, 0, requestedGap);
    const int actionWidth = std::min (buttons + (buttonCount - 1) * gap, std::max (0, tool.getWidth() - minimumStatus - gap));
    if (trackLabel.isVisible())
    {
        const int remainder = std::max (0, tool.getWidth() - actionWidth - gap);
        const int statusSlot = std::min (remainder, std::max (minimumStatus, tool.getWidth() / 3));
        trackLabel.setBounds (tool.removeFromLeft (remainder - statusSlot));
    }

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
    if (window.isVisible()) place (window, windowWidth, 32);
    if (tapButton.isVisible()) place (tapButton, tapWidth, 32);
    auto actionBounds = tool.removeFromLeft (actionWidth);
    actions.performLayout (actionBounds.withSizeKeepingCentre (actionWidth, std::min (actionSize, actionBounds.getHeight())));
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
    juce::Component::SafePointer<AudioVisualiserToolbar> safe (this);
    for (auto plot : visualiserPlots)
        menu.addItem (visualiserPlotTitle (plot), true, isOpen (plot),
            [safe, open, plot] { if (safe && safe->isEnabled()) open (plot); });
    SkinMenu::show (std::move (menu), juce::PopupMenu::Options().withTargetComponent (&window));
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
    resized();
}

void AudioVisualiserToolbar::setWindowCreationAction (std::function<void (VisualiserPlot)> action)
{
    createWindow = std::move (action);
}

void AudioVisualiserToolbar::detachDashboard()
{
    // The navigation toolbar outlives the page and its skin layout.
    onPageTap = {};
    add = {};
    createWindow = {};
    freezeAll = {};
    clearAll = {};
    allFrozen = {};
    window.onClick = {};
    addPanel.setEnabled (false);
    freeze.setEnabled (false);
    clear.setEnabled (false);
}

void AudioVisualiserToolbar::showAddPanelMenu (juce::Component* anchor)
{
    if (! isEnabled()) return;
    juce::PopupMenu menu;
    juce::Component::SafePointer<AudioVisualiserToolbar> safe (this);
    for (auto plot : visualiserPlots)
    {
        const auto addHere = [safe, plot] { if (safe && safe->isEnabled() && safe->add) safe->add (plot); };
        if (createWindow)
        {
            juce::PopupMenu destination;
            SkinMenu::add (destination, "add", I18n::tr ("studio.addToThisPage"), addHere);
            SkinMenu::add (destination, "openWindow", I18n::tr ("studio.openInNewWindow"), [safe, plot]
                { if (safe && safe->isEnabled() && safe->createWindow) safe->createWindow (plot); });
            menu.addSubMenu (visualiserPlotTitle (plot), destination);
        }
        else menu.addItem (visualiserPlotTitle (plot), addHere);
    }
    if (! window.isVisible() && window.onClick)
    {
        menu.addSeparator();
        SkinMenu::add (menu, "openWindow", window.getButtonText(), [safe] { if (safe && safe->isEnabled() && safe->window.onClick) safe->window.onClick(); });
    }
    SkinMenu::show (std::move (menu), juce::PopupMenu::Options().withTargetComponent (anchor ? anchor : &addPanel));
}
