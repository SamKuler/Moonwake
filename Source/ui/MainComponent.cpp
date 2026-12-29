#include "i18n/TranslationManager.h"
#include "i18n/LibraryDiagnostics.h"
#include "i18n/AudioLabels.h"
#include "i18n/NumberFormat.h"
#include "ConsoleKnob.h"
#include "PluginEditorHost.h"
#include "plugins/IsolatedPluginInstance.h"
#include "ui/SkinMenu.h"
#include "MainComponent.h"

#include "EffectRackLayout.h"
#include "ConsoleLayout.h"
#include "ConsoleInsertParameters.h"
#include "NativeWindowAppearance.h"
#include "NowPlayingFormatDisplay.h"
#include "SignalPath.h"
#include "ResetMenu.h"
#include "OutputLayoutMenu.h"
#include "ConsoleChannelName.h"
#include "RackIconButton.h"
#include "EffectScopeMenu.h"
#include "UiValueAnimation.h"
#include "app/ProductIdentity.h"
#include "app/ProductPaths.h"
#include "state/SessionBackup.h"
#include "library/ArtworkStore.h"
#include "audio/LiveAudioCapture.h"
#include "playlist/PlaylistFile.h"
#include "PlaylistImportReview.h"

#include <algorithm>
#include <iterator>
#include <utility>
#include <unordered_map>
#if JUCE_MAC && MOONWAKE_DISTRIBUTION_APPSTORE
 #include <pwd.h>
 #include <unistd.h>
#endif

namespace
{
constexpr int vuViewId = 5;

struct RepeatControl
{
    juce::String label;
    juce::String tooltip;
    RepeatMode next;
};

RepeatControl repeatControl (RepeatMode mode)
{
    switch (mode)
    {
        case RepeatMode::all: return { I18n::tr ("player.repeatAll"), I18n::tr ("player.queueRepeatHint"), RepeatMode::one };
        case RepeatMode::one: return { I18n::tr ("player.repeatOne"), I18n::tr ("player.trackRepeatHint"), RepeatMode::off };
        case RepeatMode::off: break;
    }
    return { I18n::tr ("player.repeatOff"), I18n::tr ("player.noRepeatHint"), RepeatMode::all };
}

void updateRepeatButton (juce::TextButton& button, RepeatMode mode, bool sourcePlayer)
{
    const auto control = repeatControl (mode);
    const bool unavailable = sourcePlayer && ! button.isEnabled();
    button.setToggleState (mode != RepeatMode::off, juce::dontSendNotification);
    button.setButtonText (unavailable ? I18n::tr ("player.noRepeat") : control.label);
    button.setTitle (button.getButtonText() + (sourcePlayer ? I18n::tr ("player.inSourcePlayer") : ""));
    button.setTooltip (unavailable ? I18n::tr ("player.sourcePlayerDoesNotProvideRepeatControl")
        : sourcePlayer ? button.getTitle() + I18n::tr ("player.changeRepeatHint") : juce::String (control.tooltip));
    button.getProperties().set (SkinComponentBindings::iconNameProperty, mode == RepeatMode::one ? "repeatOne" : "repeat");
}

void updateConsoleMeters (ConsoleMixerComponent& mixer, int selection)
{
    using Mode = OutputStageComponent::MeterMode;
    const auto mode = selection == 2 ? Mode::rms : selection == 3 ? Mode::loudness : Mode::peak;
    mixer.setMasterMeterMode (mode, selection == vuViewId);
}

#if JUCE_MAC
juce::File backupPathBase()
{
   #if MOONWAKE_DISTRIBUTION_APPSTORE
    // In a sandbox NSHomeDirectory is the container. Portable music paths are
    // relative to the account home. This lookup grants no file access.
    passwd record {};
    passwd* account = nullptr;
    const auto hint = sysconf (_SC_GETPW_R_SIZE_MAX);
    std::vector<char> buffer (hint > 0 ? static_cast<size_t> (hint) : size_t { 16384 });
    if (getpwuid_r (getuid(), &record, buffer.data(), buffer.size(), &account) != 0 || ! account || ! account->pw_dir)
        return {};
    const auto path = juce::String::fromUTF8 (account->pw_dir);
    return juce::File::isAbsolutePath (path) ? juce::File (path) : juce::File {};
   #else
    return juce::File::getSpecialLocation (juce::File::userHomeDirectory);
   #endif
}
#endif

void appendReport (SkinValidationReport& destination,
                   const SkinValidationReport& source)
{
    for (const auto& diagnostic : source.getDiagnostics())
    {
        if (diagnostic.severity == SkinDiagnosticSeverity::error)
            destination.addError (diagnostic.code, diagnostic.file,
                                  diagnostic.pointer, diagnostic.message,
                                  diagnostic.suggestion);
        else
            destination.addWarning (diagnostic.code, diagnostic.file,
                                    diagnostic.pointer, diagnostic.message,
                                    diagnostic.suggestion);
    }
}

bool updateWorkspaceLayoutMenu (juce::ComboBox& box, int availableChannels)
{
    return updateOutputLayoutMenu (box, availableChannels, false);
}

juce::String workCountText (int count)
{
    return I18n::format (count == 1 ? "player.trackCountOne" : "player.trackCount", {{ "count", juce::String (count) }});
}


class RackSkinLabel final : public juce::Label
{
public:
    using SkinPainter = std::function<bool (juce::Graphics&)>;

    void setSkinPainter (SkinPainter painterToUse)
    {
        skinPainter = std::move (painterToUse);
    }

    void paint (juce::Graphics& graphics) override
    {
        if (skinPainter)
            static_cast<void> (skinPainter (graphics));
    }

private:
    SkinPainter skinPainter;
};

} // namespace

ConsolePalette::ConsolePalette (const juce::Component& component)
{
    auto* window = component.findParentComponentOfClass<MainComponent>();
    if (!window)
        if (const auto* tool = component.findParentComponentOfClass<juce::TopLevelWindow>())
            if (const auto* source = tool->getAssociatedComponent())
                window = source->findParentComponentOfClass<MainComponent>();
    if (window)
        *this = window->consolePalette;
}

void ConsolePalette::apply (const SkinTokenStore& tokens, bool darkAppearance)
{
    dark = darkAppearance;
    const juce::String prefix = dark ? "colors.console.dark." : "colors.console.light.";
    const juce::String theme = dark ? "colors.studio." : "colors.listening.";
    const auto read = [&] (const juce::String& key, juce::Colour fallback)
    {
        const auto* value = tokens.find<juce::Colour> (key);
        return value ? *value : fallback;
    };
    const auto colour = [&] (const char* name, juce::Colour fallback) { return read (prefix + name, fallback); };
    ink = colour ("ink", read (theme + "text", dark ? juce::Colours::white : juce::Colours::black));
    ink2 = colour ("ink2", read (theme + "muted", ink.withAlpha (.8f)));
    ink3 = colour ("ink3", ink2);
    floor = colour ("floor", read (theme + "background", dark ? juce::Colours::black : juce::Colours::white));
    strip = colour ("strip", read (theme + "surface", floor.contrasting (.06f)));
    panel = colour ("panel", strip);
    stripGroup = colour ("stripGroup", strip);
    stripAux = colour ("stripAux", strip);
    stripMaster = colour ("stripMaster", strip);
    lift = colour ("lift", read (theme + "control", strip.contrasting (.1f)));
    lift2 = colour ("lift2", lift.contrasting (.1f));
    sink = colour ("sink", floor);
    well = colour ("well", floor);
    hair = colour ("hair", ink.withAlpha (.1f));
    grid = colour ("grid", hair);
    tick = colour ("tick", ink.withAlpha (.22f));
    accent = colour ("accent", read (theme + "active", ink));
    onAccent = colour ("onAccent", read (theme + "onActive", floor));
    accentInk = colour ("accentInk", accent);
    group = colour ("group", ink2);
    aux = colour ("aux", ink2);
    go = colour ("go", read (theme + "meter.nominal", accentInk));
    warn = colour ("warn", read (theme + "meter.warn", juce::Colours::orange));
    clip = colour ("clip", read (theme + "meter.clip", juce::Colours::red));
    mute = colour ("mute", read (theme + "mixer.mute", clip));
    solo = colour ("solo", read (theme + "mixer.solo", warn));
    onFlag = colour ("onFlag", floor);
    dyn = colour ("dyn", accentInk);
    sat = colour ("sat", aux);
    filt = colour ("filt", go);
    verb = colour ("verb", group);
    dly = colour ("dly", accentInk);
    img = colour ("img", accentInk);
}

const ConsolePalette::PluginInfo* ConsolePalette::pluginInfo (const juce::String& identifier) const
{
    if (plugins)
        if (const auto match = plugins->find (identifier); match != plugins->end())
            return &match->second;
    return nullptr;
}

juce::String ConsolePalette::insertLabel (const juce::String& id, const juce::String& name,
                                         const juce::Font& font, int width) const
{
    const auto fits = [&] (const juce::String& text) { return juce::GlyphArrangement::getStringWidthInt (font, text) <= width; };
    if (fits (name)) return name;
    auto label = name;
    if (const auto* info = pluginInfo (id))
    {
        const auto& maker = info->manufacturer;
        if (maker.isNotEmpty() && label.startsWithIgnoreCase (maker))
        {
            const auto rest = label.substring (maker.length());
            const auto product = rest.trimCharactersAtStart (juce::String::fromUTF8 (" -–—:"));
            if (product.isNotEmpty() && product != rest) label = product;
        }
        const auto format = info->format == "AudioUnit" ? juce::String ("AU") : info->format;
        const auto suffix = " (" + format + ")";
        if (label.endsWithIgnoreCase (suffix) && label.length() > suffix.length())
            label = label.dropLastCharacters (suffix.length());
        if (fits (label)) return label;
    }

    // Keep model numbers and the last word intact when shortening a multi-word name.
    juce::String initials;
    auto rest = label;
    while (rest.containsChar (' '))
    {
        const auto word = rest.upToFirstOccurrenceOf (" ", false, false);
        if (word.containsAnyOf ("0123456789")) break;
        initials += word.substring (0, 1).toUpperCase();
        rest = rest.fromFirstOccurrenceOf (" ", false, false).trimStart();
        if (rest.isEmpty()) break;
        const auto candidate = initials + " " + rest;
        if (fits (candidate)) return candidate;
    }
    if (initials.length() >= 2 && rest.isNotEmpty() && !rest.containsAnyOf ("0123456789"))
    {
        const auto monogram = initials + rest.substring (0, 1).toUpperCase();
        if (fits (monogram)) return monogram;
    }
    return label;
}

juce::Colour ConsolePalette::plugin (const juce::String& identifier) const
{
    const auto* info = pluginInfo (identifier);
    if (!info) return dyn;
    const auto& key = info->category;
    if (key.contains ("reverb") || key.contains ("room")) return verb;
    if (key.contains ("delay") || key.contains ("echo")) return dly;
    if (key.contains ("filter") || key.contains ("eq") || key.contains ("pass")) return filt;
    if (key.contains ("distort") || key.contains ("tape") || key.contains ("saturat")) return sat;
    if (key.contains ("stereo") || key.contains ("spatial") || key.contains ("pan")) return img;
    return dyn;
}

juce::PopupMenu MainComponent::MeterModeBox::menuForCurrentMode() const
{
    auto menu = *getRootMenu();
    for (juce::PopupMenu::MenuItemIterator it (menu); it.next();)
        it.getItem().isTicked = it.getItem().itemID == getSelectedId();
    if (getSelectedId() == vuViewId)
    {
        menu.addSeparator();
        owner.consoleMixer.appendVuSettings (menu);
    }
    return menu;
}

void MainComponent::MeterModeBox::showPopup()
{
    if (getSelectedId() != vuViewId) return juce::ComboBox::showPopup();
    if (! isEnabled() || ! isShowing()) return hidePopup();
    // Calibration actions have their own check marks and never select a different meter mode.
    SkinMenu::show (menuForCurrentMode(), juce::PopupMenu::Options().withTargetComponent (this),
        [safe = juce::Component::SafePointer<MeterModeBox> (this)] (int result)
        {
            if (! safe) return;
            safe->hidePopup();
            if (result > 0 && safe->indexOfItemId (result) >= 0) safe->setSelectedId (result);
        });
}

class MainComponent::EffectSlotRow final : public juce::Component
{
public:
    EffectSlotRow (MainComponent& ownerToUse, const ConsoleChannelId& channelToUse, int slotIdToUse)
        : owner (ownerToUse),
          channelId (channelToUse), slotId (slotIdToUse)
    {
        setRepaintsOnMouseActivity (true);
        nameLabel.setJustificationType (juce::Justification::centredLeft);
        nameLabel.setInterceptsMouseClicks (false, false);

        bypassButton.setClickingTogglesState (true);
        I18n::bind (*this, [this]
        {
            editorButton.setTooltip (I18n::tr ("player.openPlugInInAFloatingWindow"));
            expandButton.setTooltip (I18n::tr ("player.expandPlugInControlsInTheRack"));
            removeButton.setTooltip (I18n::tr ("player.removeEffect"));
            scopeButton.setTooltip (I18n::tr ("player.chooseTheChannelsProcessedByThisEffect"));
        });
        expandButton.setClickingTogglesState (true);
        expandButton.onClick = [this] { setExpanded (! expanded); };

        bypassButton.onClick = [this]
        {
            owner.controller.setEffectBypassedAtIndex (index, bypassButton.getToggleState());
            owner.refreshEffects();
        };
        editorButton.onClick = [this] { owner.openPluginEditor (index); };
        removeButton.onClick = [this] { owner.removeEffect (index); };
        scopeButton.onClick = [this, id = slotIdToUse]
        {
            auto choices = EffectScopeMenu (toAudioChannelSet (owner.controller.getViewState().outputLayout));
            SkinMenu::show (std::move (choices.menu), juce::PopupMenu::Options().withTargetComponent (&scopeButton),
                [safe = juce::Component::SafePointer<MainComponent> (&owner), channel = channelId, id, scopes = std::move (choices.scopes)] (int selected)
                {
                    if (! safe || safe->controller.getConsoleState().selectedChannelId != channel
                        || ! juce::isPositiveAndBelow (selected - 1, static_cast<int> (scopes.size()))) return;
                    const auto& chain = safe->controller.getEffectChain();
                    for (int row = 0; row < chain.size(); ++row)
                        if (chain.getSlot (row)->id == id)
                        {
                            if (! safe->controller.setEffectScopeAtIndex (row, scopes[static_cast<size_t> (selected - 1)]))
                                safe->showStatus (safe->controller.getLastStatusMessage(), true);
                            safe->refreshEffects();
                            break;
                        }
                });
        };
        scopeButton.setSkinPainter ([this] (juce::Graphics& graphics, bool over, bool down)
        {
            return drawSlot (graphics, scopeButton, "slot.scope", SkinRenderTarget::textButton,
                             scopeButton.getButtonText(), {}, over, down, false);
        });

        nameLabel.setSkinPainter ([this] (juce::Graphics& graphics)
        {
            return drawSlot (graphics, nameLabel, "slot.name",
                             SkinRenderTarget::label, nameLabel.getText(), {},
                             nameLabel.isMouseOver (true), false, false);
        });
        bypassButton.setSkinPainter ([this] (juce::Graphics& graphics,
                                             bool over, bool down)
        {
            return drawSlot (graphics, bypassButton, "slot.bypass",
                             SkinRenderTarget::textButton,
                             bypassButton.getToggleState() ? I18n::tr ("player.bypassed") : I18n::tr ("player.active"), "bypass",
                             over, down, bypassButton.getToggleState());
        });
        editorButton.setSkinPainter ([this] (juce::Graphics& graphics,
                                             bool over, bool down)
        {
            return drawSlot (graphics, editorButton, "slot.editor",
                             SkinRenderTarget::textButton, I18n::tr ("player.popOut"), "editor",
                             over, down, false);
        });
        removeButton.setSkinPainter ([this] (juce::Graphics& graphics,
                                             bool over, bool down)
        {
            return drawSlot (graphics, removeButton, "slot.remove",
                             SkinRenderTarget::textButton,
                             juce::String::charToString (0x00d7), "remove",
                             over, down, false);
        });

        addAndMakeVisible (nameLabel);
        addAndMakeVisible (bypassButton);
        expandButton.setSkinPainter ([this] (juce::Graphics& graphics, bool over, bool down)
        {
            return drawSlot (graphics, expandButton, "slot.expand", SkinRenderTarget::textButton,
                             expanded ? I18n::tr ("player.collapse") : I18n::tr ("player.expand"), {}, over, down, expanded);
        });
        addAndMakeVisible (expandButton);
        addAndMakeVisible (editorButton);
        addAndMakeVisible (removeButton);
        addAndMakeVisible (scopeButton);
        int focusOrder = 1;
        for (auto* button : { &expandButton, &scopeButton, &bypassButton, &editorButton, &removeButton })
        {
            button->setExplicitFocusOrder (focusOrder++);
            button->onFocusGained = [this, button] { owner.effectRackViewport.reveal (*button); };
        }
    }

    ~EffectSlotRow() override { revealAnimation.cancel(); }
    void finishReveal()
    {
        revealAnimation.cancel();
        reveal = expanded ? 1.0f : 0.0f;
    }

    [[nodiscard]] int getSlotId() const noexcept { return slotId; }

    bool matches (const ConsoleChannelId& channel, int stableId) const
    {
        return channelId == channel && slotId == stableId
            && (! editorHost || retainedNode == owner.controller.retainChannelPluginForEditor (channelId, slotId));
    }

    bool keepFloating() const
    {
        return editorHost && editorHost->isFloating() && matches (channelId, slotId);
    }

    void updateState (int indexToUse, int count, const EffectSlotState& slot, const juce::String& manufacturer)
    {
        index = indexToUse;
        slotCount = count;
        bypassed = slot.bypassed;
        hasError = ! slot.available || slot.errorMessage.isNotEmpty();
        slotName = slot.pluginName;
        slotFormat = slot.pluginFormat;
        slotByline = (manufacturer.isEmpty() ? juce::String {} : manufacturer + juce::String::fromUTF8 (" \xc2\xb7 ")) + slotFormat;
        const auto formatSuffix = slot.pluginFormat.isNotEmpty() ? "  /  " + slot.pluginFormat : juce::String{};
        nameLabel.setText (slot.pluginName + formatSuffix + (slot.available ? juce::String{} : I18n::tr ("player.unavailableSuffix")),
                           juce::dontSendNotification);
        nameLabel.setTooltip (! slot.available && slot.errorMessage.isNotEmpty()
                                  ? I18n::effectError (slot.errorMessage) : nameLabel.getText());
        bypassButton.setTooltip (slot.bypassed ? I18n::tr ("player.enableEffect") : I18n::tr ("player.bypassEffect"));
        bypassButton.setModelToggleState (slot.bypassed);
        bypassButton.setEnabled (slot.available);
        editorButton.setEnabled (slot.available);
        editorButton.setButtonText (I18n::tr ("player.popOutLabel") + slotName);
        expandButton.setEnabled (slot.available);
        scopeButton.setButtonText (::effectScopeLabel (slot.scope));
        scopeButton.setEnabled (slot.available && channelId == "master");
        repaint();
    }

    void closeEditor()
    {
        expanded = false;
        suspendEditor();
    }

    void suspendEditor()
    {
        revealAnimation.cancel();
        reveal = 0.0f;
        measuredRackWidth = fullEditorHeight = 0;
        editorHost.reset();
        retainedNode = nullptr;
    }

    void showEditorWindow()
    {
        const PluginControlScope control;
       #if JUCE_MAC
        if (const auto node = owner.controller.retainChannelPluginForEditor (channelId, slotId))
            if (auto* isolated = dynamic_cast<IsolatedPluginInstance*> (node->getProcessor()))
            {
                if (const auto result = isolated->showEditor(); result.failed())
                    owner.showStatus (result.getErrorMessage(), true);
                return;
            }
       #endif
        if (ensureEditor (control)) editorHost->showWindow();
    }

    void applyEditorSkin()
    {
        if (editorHost) editorHost->applySkin (owner.skinAdapter);
    }

    void prepareEditorWidth (int width, const PluginControlScope& control)
    {
        if (expanded && editorHost == nullptr && ensureEditor (control)) reveal = 1.0f;
        if (! hasDockedEditor()) return;
        // The host negotiates size only if the available width including skin padding changed.
        editorHost->fitToRack (width);
        measuredRackWidth = width;
        fullEditorHeight = editorHost->requiredHeight (width);
    }

    void setOccludingOverlay (PluginEditorOcclusion* overlay)
    {
        if (editorHost != nullptr) editorHost->setOccludingOverlay (overlay);
    }

    int rowHeight (int width) const
    {
        const auto editorHeight = editorHost == nullptr || editorHost->isFloating() ? 0
            : width == measuredRackWidth ? fullEditorHeight : editorHost->requiredHeight (width);
        return owner.effectRowHeight + juce::roundToInt (reveal * static_cast<float> (editorHeight));
    }

    void setExpanded (bool value)
    {
        const PluginControlScope control;
        if (value && ! ensureEditor (control)) return;
        if (value && editorHost->isFloating())
            editorHost->dock();
        if (expanded == value) return;
        expanded = value;
        const auto animate = isRevealVisible()
            && ! owner.skinAdapter.reduceMotionFor (owner.effectRackViewport, SkinRenderTarget::effectChain);
        auto durationMs = owner.skinAdapter.durationFor (owner.effectRackViewport, SkinRenderTarget::effectChain,
            expanded ? "durations.panelEnter" : "durations.panelExit", expanded ? 220 : 140);
        if (const auto& session = owner.appliedSkinSession)
            revealAnimation.setEasing (session->motionSetting (expanded ? "panelEnterEasing" : "panelExitEasing"));
        durationMs = juce::roundToInt (static_cast<float> (durationMs) * std::abs ((expanded ? 1.0f : 0.0f) - reveal));
        owner.layoutEffects();
        const juce::Component::SafePointer<EffectSlotRow> safe (this);
        revealAnimation.start (reveal, expanded ? 1.0f : 0.0f, animate ? durationMs : 0,
            [safe] (float amount)
            {
                if (safe == nullptr) return;
                if (! safe->isRevealVisible()
                    || safe->owner.skinAdapter.reduceMotionFor (safe->owner.effectRackViewport, SkinRenderTarget::effectChain))
                {
                    safe->revealAnimation.cancel();
                    safe->reveal = safe->expanded ? 1.0f : 0.0f;
                }
                else safe->reveal = amount;
                safe->owner.layoutEffects (true);
            },
            [safe]
            {
                if (safe != nullptr)
                {
                    safe->owner.layoutEffects();
                    if (safe->editorHost != nullptr) safe->editorHost->revealFocusedControl();
                }
            });
        if (safe != nullptr && safe->expanded) safe->owner.effectRackViewport.reveal (safe->expandButton);
    }

    void focusOfChildComponentChanged (FocusChangeType) override
    {
        auto* focused = juce::Component::getCurrentlyFocusedComponent();
        if (focused != nullptr && isParentOf (focused))
            owner.effectRackViewport.reveal (focused->getHeight() > owner.effectRackViewport.getHeight()
                ? static_cast<const juce::Component&> (expandButton) : *focused);
    }

    void mouseDoubleClick (const juce::MouseEvent&) override { setExpanded (! expanded); }

    void mouseDown (const juce::MouseEvent& event) override
    {
        dragging = false;
        dragStart = event.position;
    }

    void mouseDrag (const juce::MouseEvent& event) override
    {
        if (event.position.getDistanceFrom (dragStart) > 4.0f)
        {
            dragging = true;
            repaint();
        }
    }

    void mouseUp (const juce::MouseEvent& event) override
    {
        if (! dragging)
            return;

        dragging = false;
        const auto rackEvent = event.getEventRelativeTo (&owner.effectRackContent);
        repaint();
        owner.moveEffectFromDrag (index, juce::roundToInt (rackEvent.position.y));
    }

    void paint (juce::Graphics& g) override
    {
        const auto frame = [&] (const juce::String& slot)
        {
            const auto found = owner.effectRowLayout.slots.find (slot);
            return found != owner.effectRowLayout.slots.end() ? found->second : juce::Rectangle<float>{};
        };
        auto bounds = frame ("slot.surface");
        if (getHeight() > owner.effectRowHeight
            && owner.effectRackViewport.getProperties()[JuceSkinAdapter::presentationProperty].toString() == "rack")
            bounds.setHeight (bounds.getHeight() + static_cast<float> (getHeight() - owner.effectRowHeight));
        if (! bounds.isEmpty())
            static_cast<void> (drawSlot (g, *this, "slot.surface", SkinRenderTarget::surface,
                {}, {}, isMouseOver (false), isMouseButtonDown(), false, bounds));

        if (hasDockedEditor() && owner.skinAdapter.hasSlotStyle (owner.effectRackViewport,
                                                                SkinRenderTarget::effectChain, "editor.background"))
        {
            const auto editorArea = getLocalBounds().withTrimmedTop (owner.effectRowHeight).toFloat();
            if (! editorArea.isEmpty())
                drawSlot (g, *this, "editor.background", SkinRenderTarget::surface,
                          {}, {}, false, false, false, editorArea);
        }
        const auto indicator = frame ("slot.dragIndicator");
        if (! indicator.isEmpty()) static_cast<void> (drawSlot (
            g, *this, "slot.dragIndicator", SkinRenderTarget::surface,
            {}, "drag", isMouseOver (false), isMouseButtonDown(),
            false, indicator));
    }

    void resized() override
    {
        const auto place = [&] (juce::Component& component, const juce::String& slot)
        {
            const auto found = owner.effectRowLayout.slots.find (slot);
            component.setBounds (found != owner.effectRowLayout.slots.end()
                ? found->second.getSmallestIntegerContainer() : juce::Rectangle<int>{});
        };
        place (nameLabel, "slot.name");
        place (scopeButton, "slot.scope");
        place (bypassButton, "slot.bypass");
        expandButton.setButtonText ((expanded ? I18n::tr ("player.collapseLabel") : I18n::tr ("player.expandLabel")) + slotName);
        expandButton.setModelToggleState (expanded);
        expandButton.setTooltip (expanded ? I18n::tr ("player.collapsePlugInControls") : I18n::tr ("player.expandPlugInControlsInTheRack"));
        place (expandButton, "slot.expand");
        expandButton.setVisible (! expandButton.getBounds().isEmpty());
        place (editorButton, "slot.editor");
        place (removeButton, "slot.remove");
        if (editorHost != nullptr)
        {
            editorHost->setVisible (hasDockedEditor());
            editorHost->setBounds (0, owner.effectRowHeight, getWidth(), editorHost->requiredHeight (getWidth()));
        }
    }

private:
    [[nodiscard]] bool hasDockedEditor() const
    {
        return editorHost != nullptr && ! editorHost->isFloating() && (expanded || reveal > 0.0f);
    }

    [[nodiscard]] bool isRevealVisible() const
    {
        return isShowing() && owner.effectRackViewport.getLocalArea (this, getLocalBounds())
            .intersects (owner.effectRackViewport.getLocalBounds());
    }

    bool ensureEditor (const PluginControlScope& control)
    {
        if (editorHost != nullptr) return true;
        retainedNode = owner.controller.retainChannelPluginForEditor (channelId, slotId);
        if (retainedNode == nullptr) return false;
        editorHost = std::make_unique<PluginEditorHost> (*retainedNode->getProcessor(), control);
        addChildComponent (*editorHost);
        applyEditorSkin();
        editorHost->onSizeChanged = [this]
        {
            measuredRackWidth = 0;
            if (hasDockedEditor()) owner.layoutEffects();
        };
        editorHost->onEditorFocusChanged = [this] (juce::Rectangle<int> focused)
        {
            if (focused.getHeight() > owner.effectRackViewport.getHeight())
                owner.effectRackViewport.reveal (expandButton);
            else
                owner.effectRackViewport.reveal (owner.effectRackContent.getLocalArea (editorHost.get(), focused));
        };
        editorHost->onPlacementChanged = [this]
        {
            measuredRackWidth = 0;
            revealAnimation.cancel();
            expanded = false;
            reveal = 0.0f;
            owner.layoutEffects();
            repaint();
        };
        return true;
    }

    bool drawSlot (juce::Graphics& graphics, const juce::Component& control,
                   juce::StringRef slot, SkinRenderTarget target,
                   juce::String primaryText, juce::String icon,
                   bool over, bool down, bool selected,
                   juce::Rectangle<float> bounds = {})
    {
        SkinRenderContext context;
        context.bounds = bounds.isEmpty() ? control.getLocalBounds().toFloat() : bounds;
        context.contentBounds = context.bounds;
        context.primaryText = std::move (primaryText);
        if (slot == juce::StringRef ("slot.name")) context.secondaryText = slotFormat;
        context.iconName = std::move (icon);
        context.state.enabled = control.isEnabled();
        context.state.hover = over;
        context.state.pressed = down;
        context.state.focused = JuceSkinAdapter::hasVisibleKeyboardFocus (control);
        context.state.selected = selected;
        context.state.dragging = dragging;
        context.extraLookup = [count = slotCount, row = index,
                               isBypassed = bypassed, isExpanded = expanded, error = hasError,
                               name = slotName, byline = slotByline] (std::string_view path)
            -> std::optional<SkinExpressionValue>
        {
            if (path == "chain.slotCount")
                return SkinExpressionValue (static_cast<double> (count));
            if (path == "slot.index")
                return SkinExpressionValue (static_cast<double> (row));
            if (path == "slot.bypassed") return SkinExpressionValue (isBypassed);
            if (path == "slot.expanded") return SkinExpressionValue (isExpanded);
            if (path == "slot.hasError") return SkinExpressionValue (error);
            if (path == "slot.name") return SkinExpressionValue (name);
            if (path == "slot.byline") return SkinExpressionValue (byline);
            return std::nullopt;
        };
        return owner.skinAdapter.drawCustomSlot (
            graphics, owner.effectRackViewport, SkinRenderTarget::effectChain,
            slot, target, std::move (context),
            "slot:" + juce::String (index) + ":" + juce::String (slot));
    }

    juce::AudioProcessorGraph::Node::Ptr retainedNode;
    std::unique_ptr<PluginEditorHost> editorHost;
    UiValueAnimation revealAnimation;
    float reveal = 0.0f;
    int measuredRackWidth = 0, fullEditorHeight = 0;
    bool expanded = false;
    RackIconButton expandButton { I18n::tr ("player.expandPlugIn") };
    MainComponent& owner;
    const ConsoleChannelId channelId;
    const int slotId;
    int index = -1;
    int slotCount = 0;
    bool bypassed = false;
    bool hasError = false;
    juce::String slotName, slotFormat, slotByline;
    bool dragging = false;
    juce::Point<float> dragStart;
    RackSkinLabel nameLabel;
    RackIconButton bypassButton { I18n::tr ("player.bypass") };
    RackIconButton editorButton { I18n::tr ("player.editor") };
    RackIconButton removeButton { I18n::tr ("player.remove") };
    RackIconButton scopeButton { I18n::tr ("player.channels") };
};

MainComponent::MainComponent() : MainComponent (nullptr, createSystemNowPlayingBridge()) {}

MainComponent::MainComponent (std::unique_ptr<IAudioDeviceBackend> device, std::unique_ptr<NowPlayingBridge> bridge)
    : controller (device ? PlayerController (std::move (device)) : PlayerController()),
      nowPlayingCoordinator (std::move (bridge)),
      remoteCommandLifetime (std::make_shared<std::atomic_bool> (true)),
   #if JUCE_MAC && MOONWAKE_DISTRIBUTION_APPSTORE
      stateRestoreService (ProductPaths::artworkCacheRoot(), &libraryFileAccess),
      libraryImportService (ProductPaths::artworkCacheRoot(), &libraryFileAccess),
   #else
      stateRestoreService (ProductPaths::artworkCacheRoot()),
      libraryImportService (ProductPaths::artworkCacheRoot()),
   #endif
      musicDirectoryScanService (ProductPaths::artworkCacheRoot()),
      skinAdapter ([this] (const juce::Component& component,
                           SkinRenderTarget target,
                           const juce::String& style)
      {
          const auto session = appliedSkinSession != nullptr
                                 ? appliedSkinSession : skinManager.activeSession();
          const auto skin = session != nullptr ? session->compiledSkin() : nullptr;
          if (skin == nullptr) return JuceSkinAdapter::RuntimeBinding {};

          const auto id = component.getProperties()[SkinComponentBindings::componentIdProperty].toString();
          const bool required = id.isNotEmpty() && skinBindings.find (id) == &component
              && PlayerComponentCatalog::isRequired (id, activeSkinLayoutEntry);
          return JuceSkinAdapter::RuntimeBinding {
              skin->resolveStyle (target, style == "default"
                  ? skinLayoutHost.ancillaryStyleFor (target) : style), &session->animations(),
              session.get(), required, session.get()
          };
      }, skinRenderer),
      audioSettingsPanel (controller, &skinAdapter),
      pluginSettingsPanel (controller, &skinAdapter),
      musicDirectoriesPanel (skinAdapter),
      skinLibraryPanel (skinManager, &skinAdapter),
      musicLibraryPanel (controller, skinAdapter),
      currentArtwork ([] (const juce::File& file, bool& invalid)
          { return ArtworkStore (ProductPaths::artworkCacheRoot()).loadImage (file, &invalid); }),
      skinLayoutHost (skinManager, skinBindings)
{
    visualizerView.setPanels (controller.getVisualiserWorkspace().panels, controller.getVisualiserWorkspace().layout);
    visualizerView.onPanelsChanged = [this] (const auto& panels) { controller.setVisualiserPanels (panels, visualizerView.layout()); };
    visualizerView.onOpenWindow = [this] (const VisualiserPanelState& panel)
        { visualizerWindows.requestOpen (panel.plot, panel.options); };
    visualizerView.onDetachPanel = [this] (const VisualiserPanelState& panel, const AudioVisualiserDisplay& display,
                                         juce::Point<int> point)
    {
        if (controller.isSystemPlaybackActive() || restoreStatus != RestoreStatus::ready) return false;
        const auto session = skinManager.sessionForListeningView (SkinLayoutEntry::listening, ListeningView::visualizer);
        return visualizerWindows.openDetached (panel, display, point, session, layoutState());
    };
    visualizerWindows.setRecords (controller.getVisualiserWorkspace().windows);
    visualizerWindows.onRecordsChanged = [this] (const auto& records) { controller.setVisualiserWindows (records); };

    workspaceMode = controller.getViewState().workspaceMode;
    SkinValidationReport skinReport;
    const auto skinReady = skinManager.initialise (
        ProductPaths::installedSkinsRoot(), skinReport);
    setLookAndFeel (&skinAdapter);
    tooltipWindow.setLookAndFeel (&skinAdapter);
    tooltipWindow.setOpaque (false);
   #if JUCE_MAC
    skinLayoutHost.occludingOverlay()->watchTooltip (tooltipWindow);
   #endif
    if (skinReady)
    {
        skinManager.setPersistenceCallback ([this] (const SkinSelection& selection)
        {
            auto state = controller.getSkinPersistenceState();
            state.activeSkinId = selection.id;
            state.activeSkinVersion = selection.version;
            state.developerDirectory = skinManager.developerDirectory();
            controller.setSkinPersistenceState (std::move (state));
        });

        appliedSkinSession = skinManager.activeSession();
        appliedSkinSession->refreshMotionPreference();
        skinManager.addListener (this);
        if (skinReport.hasErrors())
            skinFallbackDiagnostic.setMessage (skinReport.toText());
    }
    else
    {
        skinFallbackDiagnostic.setMessage (skinReport.toText());
    }

    WindowDrag::enableFor (*this);
    for (auto* heading : { &appEyebrowLabel, &titleLabel, &nowPlayingEyebrowLabel,
                           &effectRackTitleLabel, &settingsTitleLabel })
        WindowDrag::enableFor (*heading);

    appEyebrowLabel.setText ("by Sam Kuler", juce::dontSendNotification);
    appEyebrowLabel.setJustificationType (juce::Justification::centredLeft);

    titleLabel.setText (MoonwakeIdentity::productName,
                        juce::dontSendNotification);
    titleLabel.setTitle (MoonwakeIdentity::productName);
    titleLabel.setJustificationType (juce::Justification::centredLeft);

    nowPlayingEyebrowLabel.setJustificationType (juce::Justification::centredLeft);

    queueTitleLabel.setText (I18n::tr ("player.playQueue"), juce::dontSendNotification);
    queueTitleLabel.setJustificationType (juce::Justification::centredLeft);
    queueCountLabel.setJustificationType (juce::Justification::centredRight);
    emptyQueueLabel.setJustificationType (juce::Justification::centred);

    effectRackTitleLabel.setText (effectsDrawerOpen ? I18n::tr ("player.effects") : I18n::tr ("player.effectChain"), juce::dontSendNotification);
    effectRackTitleLabel.setJustificationType (juce::Justification::centredLeft);
    emptyRackLabel.setJustificationType (juce::Justification::centred);
    effectsSystemPlaybackLabel.setJustificationType (juce::Justification::centred);
    for (auto* label : { &outputUnavailableLabel, &visualizerUnavailableLabel })
    {
        label->setJustificationType (juce::Justification::centred);
    }

    settingsTitleLabel.setJustificationType (juce::Justification::centredLeft);

    statusLabel.setMouseClickGrabsKeyboardFocus (false);
    statusLabel.setJustificationType (juce::Justification::centredLeft);
    statusLabel.setMouseCursor (juce::MouseCursor::PointingHandCursor);
    statusActions.setMouseClickGrabsKeyboardFocus (false);
    nowPlayingLabel.setText (I18n::tr ("player.noTrackLoaded"), juce::dontSendNotification);
    nowPlayingLabel.setJustificationType (juce::Justification::centredLeft);
    trackMetaLabel.setText (I18n::tr ("player.selectATrackToBegin"), juce::dontSendNotification);
    trackMetaLabel.setJustificationType (juce::Justification::centredLeft);
    artworkMetaLabel.setJustificationType (juce::Justification::centred);
    effectsSummaryLabel.setJustificationType (juce::Justification::centredLeft);
    deviceStatusLabel.setJustificationType (juce::Justification::centredRight);
    volumeLabel.setJustificationType (juce::Justification::centredRight);
    volumeValueLabel.setJustificationType (juce::Justification::centredRight);
    liveLevelMeter.setInterceptsMouseClicks (false, false);
    liveLevelMeter.setWantsKeyboardFocus (false);
    liveSignalLabel.setInterceptsMouseClicks (false, false);
    liveStatusLabel.setInterceptsMouseClicks (false, false);
    liveOutputLabel.setInterceptsMouseClicks (false, false);
    timeLabel.setText ("0:00 / 0:00", juce::dontSendNotification);
    timeLabel.setJustificationType (juce::Justification::centred);
    for (auto* link : { &timeLabel, &systemTimeLabel, &deviceStatusLabel, &nowPlayingFormatLabel, &artworkMetaLabel })
        link->onOpen = [this] (auto& anchor) { showSignalPath (anchor); };

    repeatModeBox.addItem (I18n::tr ("player.repeatOff"), 1);
    repeatModeBox.addItem (I18n::tr ("player.repeatAll"), 2);
    repeatModeBox.addItem (I18n::tr ("player.repeatOne"), 3);
    repeatModeBox.setSelectedId (1, juce::dontSendNotification);

    consoleViews.setFocusContainerType (juce::Component::FocusContainerType::focusContainer);
    const auto initialOutputState = controller.getViewState();
    updateWorkspaceLayoutMenu (outputLayoutBox, mixLayoutCapacity (initialOutputState.availableOutputChannels, initialOutputState.monitorMode));
    outputLayoutBox.setSelectedId (static_cast<int> (initialOutputState.outputLayout) + 1,
                                   juce::dontSendNotification);

    playlistTable.setModel (this);
    playlistTable.accessibleRowName = [this] (int rowNumber) -> juce::String
    {
        if (const auto* entry = queueEntryAtRow (rowNumber))
        {
            juce::StringArray parts { entry->track.title, entry->track.artist };
            if (entry->failed) parts.add (I18n::tr ("player.queueSkippedKeyboard"));
            parts.removeEmptyStrings();
            return parts.joinIntoString (", ");
        }
        return {};
    };
    playlistTable.setOutlineThickness (0);
    playlistTable.setMultipleSelectionEnabled (true);
    playlistTable.setRowHeight (32);
    playlistTable.setHeaderHeight (24);
    playlistTable.getHeader().addColumn (I18n::tr ("player.trackLabel"), 1, 240, 80, -1, juce::TableHeaderComponent::defaultFlags & ~juce::TableHeaderComponent::sortable);
    playlistTable.getHeader().addColumn (I18n::tr ("player.artistAlbum"), 2, 360, 100, -1, juce::TableHeaderComponent::defaultFlags & ~juce::TableHeaderComponent::sortable);
    playlistTable.getHeader().addColumn (I18n::tr ("player.time"), 3, 90, 40, 120, juce::TableHeaderComponent::defaultFlags & ~juce::TableHeaderComponent::sortable);
    playlistTable.getHeader().addColumn (I18n::tr ("player.album"), 4, 240, 80, -1, juce::TableHeaderComponent::defaultFlags & ~juce::TableHeaderComponent::sortable);
    skinAdapter.configureListBox (playlistTable);

    librarySearchEditor.onTextChange = [this]
    {
        if (hasLibraryPages())
        {
            if (musicLibraryPanel.page() == MusicLibraryPanel::Page::collection)
            {
                musicLibraryPanel.setQuery (librarySearchEditor.getText());
                updateTransportState();
            }
            return;
        }
        libraryFilter.setQuery (librarySearchEditor.getText());
        refreshPlaylist();
    };
    librarySearchEditor.onEscapeKey = [this]
    {
        librarySearchEditor.clear();
        grabKeyboardFocus();
    };

    musicLibraryPanel.configureCollectionHistory (librarySearchEditor);
    auto recordCollectionSearch = librarySearchEditor.onReturnKey;
    librarySearchEditor.onReturnKey = [this, recordCollectionSearch]
    {
        if (librarySearchEditor.historyScope == "queue")
            librarySearchEditor.record ({ "queue", "queue", {}, librarySearchEditor.getText(), {} });
        else recordCollectionSearch();
    };
    auto restoreCollectionSearch = librarySearchEditor.restore;
    librarySearchEditor.restore = [this, restoreCollectionSearch] (const auto& entry)
    {
        if (entry.scope == "queue") librarySearchEditor.setText (entry.query);
        else restoreCollectionSearch (entry);
    };
    librarySearchHistoryButton.onClick = [this] { librarySearchEditor.showHistory (&librarySearchHistoryButton); };

    calibrationTitleLabel.setJustificationType (juce::Justification::centredLeft);
    pluginFilterLabel.setText (I18n::tr ("player.filter"), juce::dontSendNotification);
    pluginFilterLabel.setJustificationType (juce::Justification::centredLeft);
    pluginCombo.setTextWhenNothingSelected (I18n::tr ("player.noMatchingEffects"));
    meterModeBox.addItem (I18n::tr ("player.peak"), 1);
    meterModeBox.addItem ("TP/RMS", 2);
    meterModeBox.addItem ("VU", vuViewId);
    meterModeBox.addItem (I18n::tr ("player.loudness"), 3);
    meterModeBox.addItem (I18n::tr ("player.mixer"), 4);
    meterModeBox.setSelectedId (4, juce::dontSendNotification);
    vuReferenceSlider.setSliderStyle (juce::Slider::LinearVertical);
    vuReferenceSlider.setRange (0, 2, 1);
    vuReferenceSlider.setTextBoxStyle (juce::Slider::NoTextBox, false, 0, 0);
    vuReferenceSlider.setSliderSnapsToMousePosition (true);
    vuReferenceSlider.setScrollWheelEnabled (false);
    vuReferenceSlider.setWantsKeyboardFocus (true);
    vuReferenceSlider.textFromValueFunction = [] (double value)
    {
        return "0 VU = " + juce::String (vuReferenceLevelsDb[static_cast<size_t> (2 - juce::roundToInt (value))]) + " dBFS";
    };
    vuReferenceSlider.valueFromTextFunction = [this] (const juce::String& text)
    {
        auto number = text.trim();
        if (number.startsWith ("0 VU =")) number = number.substring (6);
        if (number.endsWithIgnoreCase ("dBFS")) number = number.dropLastCharacters (4);
        if (const auto reference = I18n::parseNumber (number, true))
            for (size_t index = 0; index < vuReferenceLevelsDb.size(); ++index)
                if (juce::exactlyEqual (*reference, static_cast<double> (vuReferenceLevelsDb[index])))
                    return static_cast<double> (2 - index);
        return vuReferenceSlider.getValue();
    };
    vuReferenceSlider.onValueChange = [this]
    {
        controller.setVuReferenceDb (vuReferenceLevelsDb[static_cast<size_t> (2 - juce::roundToInt (vuReferenceSlider.getValue()))]);
        updateOutputView();
    };
    meterModeBox.onChange = [this]
    {
        skinLayoutHost.animateContentReplacement (outputMixer.isVisible()
            ? static_cast<juce::Component&> (outputMixer) : static_cast<juce::Component&> (outputStage),
            [this] { updateOutputView(); });
    };
    resetMeterButton.onClick = [this]
    {
        auto& stripEditor = outputMixer.channelStripEditor();
        const auto editing = stripEditor.isShowing();
        if (editing)
        {
            controller.stopCalibrationTestSignal();
            const auto result = controller.setOutputCalibration ({ stripEditor.getSelectedSpeaker() });
            if (result.failed()) showStatus (result.getErrorMessage(), true);
        }
        else if (outputCalibration.isVisible())
        {
            controller.stopCalibrationTestSignal();
            if (controller.getMonitorMode() == MonitorMode::speakers) controller.resetOutputCalibration();
            else if (const auto result = controller.setHeadphoneEqualizer ({}); result.failed())
                showStatus (result.getErrorMessage(), true);
        }
        else if (outputMixer.isVisible()) controller.resetOutputChannelMix();
        else controller.resetOutputMeter();
        updateTransportState();
        if (editing) stripEditor.discardEdits();
        else if (outputCalibration.isVisible()) outputCalibration.discardEdits();
    };
    outputMixer.onChange = [this] (auto channel, float gain, bool muted, bool solo)
    {
        if (! controller.setOutputChannelMix (channel, gain, muted, solo))
            showStatus (I18n::tr ("player.unableToUpdateOutputChannel"), true);
        updateTransportState();
    };
    outputCalibration.onHeadphoneChange = [this] (const OutputEqualizer& eq)
    {
        const auto result = controller.setHeadphoneEqualizer (eq);
        if (result.failed()) showStatus (result.getErrorMessage(), true);
        return result;
    };
    outputCalibration.onChange = [this] (const auto& calibration)
    {
        const auto result = controller.setOutputCalibration (calibration);
        juce::MessageManager::callAsync ([safe = juce::Component::SafePointer<MainComponent> (this)]
        {
            if (safe != nullptr) safe->updateTransportState();
        });
        return result;
    };
    outputCalibration.onTestChange = [this] (auto& signal, bool starting)
    {
        auto result = juce::Result::ok();
        if (! starting && signal.kind != CalibrationTestSignal::Kind::off
            && controller.getCalibrationTestSignal().kind == CalibrationTestSignal::Kind::off)
            signal.kind = CalibrationTestSignal::Kind::off;
        else
        {
            result = controller.setCalibrationTestSignal (signal);
            if (result.wasOk()) signal = controller.getCalibrationTestSignal();
        }
        juce::MessageManager::callAsync ([safe = juce::Component::SafePointer<MainComponent> (this)]
        {
            if (safe != nullptr) safe->updateTransportState();
        });
        return result;
    };
    outputMixer.channelStripEditor().onChange = outputCalibration.onChange;
    outputMixer.channelStripEditor().onTestChange = outputCalibration.onTestChange;
    outputMixer.onStripEditorVisibilityChanged = [this] (bool opened)
    {
        if (! opened) controller.stopCalibrationTestSignal();
        updateOutputResetButton();
    };
    for (auto [controls, kind] : { std::pair { &listeningPresetControls, PlayerController::PresetKind::listening },
                                  std::pair { &effectPresetControls, PlayerController::PresetKind::effectChain } })
    {
        controls->onApply = [this, kind] (const auto& id)
        {
            const juce::Component::SafePointer<MainComponent> safe (this);
            const auto result = controller.applyPreset (kind, id,
                [safe] (bool success, const juce::String& error)
                {
                    if (safe == nullptr) return;
                    safe->audioSettingsPanel.refresh();
                    safe->refreshEffectScopes();
                    safe->refreshEffects();
                    safe->updateTransportState();
                    if (! success) safe->showStatus (error, true);
                }, [safe] { if (safe != nullptr) safe->closePluginEditors(); });
            refreshPresetControls();
            return result;
        };
        controls->onAction = [this, kind] (auto action, const auto& id, const auto& name)
        {
            return handlePresetAction (kind, action, id, name);
        };
        controls->onError = [this] (const auto& error) { showStatus (error, true); };
    }
    refreshEffectScopes();
    effectRackViewport.setViewedComponent (&effectRackContent, false);
    effectRackViewport.onAddEffect = [this] (juce::Component& anchor)
    {
        openConsoleBrowser (controller.getConsoleState().selectedChannelId, 0, anchor);
    };
    effectRackViewport.setScrollBarsShown (true, false);

    volumeSlider.setRange (0.0, 1.0, 0.01);
    volumeSlider.setValue (0.8, juce::dontSendNotification);
    volumeSlider.setSliderStyle (juce::Slider::LinearHorizontal);
    ConsoleKnob::configureInput (volumeSlider, {});
    volumeSlider.setTextBoxStyle (juce::Slider::NoTextBox, false, 0, 0);
    volumeSlider.setWantsKeyboardFocus (true);

    seekSlider.setRange (0.0, 1.0, 0.0);
    ConsoleKnob::configureInput (seekSlider, {});
    seekSlider.setTextBoxStyle (juce::Slider::NoTextBox, false, 0, 0);
    seekSlider.setWantsKeyboardFocus (true);


    studioModeButton.setClickingTogglesState (true);
    listeningModeButton.setClickingTogglesState (true);
    studioModeButton.setRadioGroupId (101);
    listeningModeButton.setRadioGroupId (101);
    settingsButton.setClickingTogglesState (true);
    effectsButton.setClickingTogglesState (true);
    for (auto* back : { &effectsCloseButton, &settingsCloseButton })
        back->getProperties().set (SkinComponentBindings::iconGlyphProperty, "back");
    clearEffectTailsButton.onClick = [this]
    {
        const auto cleared = controller.clearEffectTails();
        clearEffectTailsButton.setToggleState (cleared, juce::dontSendNotification);
        clearEffectTailsButton.setButtonText (cleared ? I18n::tr ("player.tailsDone") : I18n::tr ("player.clearTails"));
        if (cleared) startTimer (3, 1100);
        else showStatus (controller.getLastStatusMessage(), true);
        updateTransportState();
    };
    bypassAllEffectsButton.setClickingTogglesState (true);
    bypassAllEffectsButton.onClick = [this]
    {
        controller.setAllEffectsBypassed (bypassAllEffectsButton.getToggleState());
        updateTransportState();
    };
    const auto sendSystemCommand = [this] (SystemMediaCommand command)
    {
        if (! systemNowPlayingService.sendCommand (command))
            showStatus (I18n::tr ("player.systemPlayerControlIsUnavailable"), true);
    };
    systemPreviousButton.onClick = [sendSystemCommand] { sendSystemCommand (SystemMediaCommand::previous); };
    systemPlayPauseButton.onClick = [sendSystemCommand] { sendSystemCommand (SystemMediaCommand::togglePlayback); };
    systemNextButton.onClick = [sendSystemCommand] { sendSystemCommand (SystemMediaCommand::next); };
    systemShuffleButton.onClick = [sendSystemCommand] { sendSystemCommand (SystemMediaCommand::toggleShuffle); };
    systemRepeatButton.onClick = [sendSystemCommand] { sendSystemCommand (SystemMediaCommand::cycleRepeat); };
    systemShuffleButton.setClickingTogglesState (false);
    systemSeekSlider.setRange (0.0, 1.0, 0.0);
    systemSeekSlider.setSliderStyle (juce::Slider::LinearHorizontal);
    ConsoleKnob::configureInput (systemSeekSlider, {});
    systemSeekSlider.setTextBoxStyle (juce::Slider::NoTextBox, false, 0, 0);
    const auto commitSystemSeek = [this]
    {
        const auto media = systemNowPlayingService.snapshot();
        seekSystemPlayback (systemSeekSlider.getValue() * media->durationSeconds,
                            systemSeekIdentity.isEmpty() ? media->identity : systemSeekIdentity);
    };
    systemSeekSlider.onDragStart = [this]
    {
        systemSeekGestureInProgress = true;
        systemSeekIdentity = systemNowPlayingService.snapshot()->identity;
    };
    systemSeekSlider.onDragEnd = [this, commitSystemSeek]
    {
        systemSeekGestureInProgress = false;
        commitSystemSeek();
        systemSeekIdentity.clear();
        updateTransportState();
    };
    systemSeekSlider.onValueChange = [this, commitSystemSeek]
    {
        if (! systemSeekGestureInProgress) commitSystemSeek();
        updateTransportState();
    };
    for (auto* button : { &systemPreviousButton, &systemPlayPauseButton, &systemNextButton })
        button->setEnabled (false);

    juce::Component* children[] = { &appEyebrowLabel,
                                    &titleLabel,
                                    &studioModeButton,
                                    &listeningModeButton,
                                    &settingsButton,
                                    &effectsButton,
                                    &effectsCloseButton,
                                    &settingsCloseButton,
                                    &addFilesButton,
                                    &librarySearchEditor, &librarySearchHistoryButton,
                                    &removeTrackButton,
                                    &clearPlaylistButton,
                                    &moveTrackUpButton,
                                    &moveTrackDownButton,
                                    &pluginFilterLabel,
                                    &pluginCombo,
                                    &effectScopeBox,
                                    &effectScopeLabel,
                                    &meterModeBox,
                                    &vuReferenceSlider,
                                    &resetMeterButton,
                                    &addEffectButton,
                                    &clearEffectTailsButton,
                                    &bypassAllEffectsButton,
                                    &nowPlayingEyebrowLabel,
                                    &queueTitleLabel,
                                    &queueCountLabel,
                                    &playlistTable,
                                    &emptyQueueLabel,
                                    &nowPlayingLabel,
                                    &trackMetaLabel,
                                    &artworkMetaLabel,
                                    &effectsSummaryLabel,
                                    &settingsTitleLabel,
                                    &calibrationTitleLabel,
                                    &deviceStatusLabel,
                                    &systemSeekSlider,
                                    &systemTimeLabel,
                                    &systemShuffleButton,
                                    &systemRepeatButton,
                                    &systemPreviousButton,
                                    &systemPlayPauseButton,
                                    &systemNextButton,
                                    &previousButton,
                                    &playPauseButton,
                                    &nextButton,
                                    &shuffleButton,
                                    &repeatModeBox,
                                    &repeatButton,
                                    &seekSlider,
                                    &timeLabel,
                                    &sourceStatus,
                                    &sourceBypass,
                                    &artworkSourceStatus,
                                    &artworkSourceBypass,
                                    &liveSignalLabel,
                                    &liveStatusLabel,
                                    &liveOutputLabel,
                                    &liveLevelMeter,
                                    &volumeLabel,
                                    &volumeValueLabel,
                                    &volumeSlider,
                                    &outputLayoutBox, &monitoringBox, &mixLabel, &monitorLabel, &consoleViews,
                                    &effectRackTitleLabel,
                                    &effectRackViewport,
                                    &emptyRackLabel,
                                    &effectsSystemPlaybackLabel,
                                    &outputUnavailableLabel,
                                    &visualizerUnavailableLabel,
                                    &statusLabel, &statusActions,
                                    &albumArtwork, &lyricsAmbience,
                                    &outputStage,
                                    &outputMixer,
                                    &outputCalibration,
                                    &skinFallbackDiagnostic };

    for (auto* child : children)
        addAndMakeVisible (child);
    statusLabel.setVisible (false);
    statusActions.setVisible (false);
    skinFallbackDiagnostic.setVisible (! skinReady);

    initialiseListeningControls();
    listeningPresetControls.addTo (*this);
    effectPresetControls.addTo (*this);
    pluginFilters.addTo (*this);
    audioSettingsPanel.addTo (*this);
    loudnessControls.addTo (*this);
    pluginSettingsPanel.addTo (*this);
    musicDirectoriesPanel.addTo (*this);
    for (auto* task : { &pluginSettingsPanel.taskButtons, &musicDirectoriesPanel.taskButtons, &loudnessControls.taskButtons })
        task->onPhaseChanged = [this]
        {
            if (musicSourcesPanel.isVisible()) musicSourcesPanel.resized();
            if (settingsDrawerOpen && layoutState().settingsTaskActive != activeLayoutState.settingsTaskActive) resized();
        };
    musicDirectoriesPanel.onContentHeightChanged = [this] { resized(); };
    skinLibraryPanel.onContentHeightChanged = [this] { resized(); };
    musicDirectoriesPanel.onAdd = [this] { chooseMusicDirectory(); };
    musicDirectoriesPanel.onScan = [this] { requestMusicDirectoryScan (false); };
    musicDirectoriesPanel.onCancel = [this]
    {
        pendingMusicDirectoryScan.reset();
        musicDirectoryScanService.cancel();
        nextDirectoryScanAt = juce::Time::getMillisecondCounterHiRes() / 1000.0 + 60.0;
    };
    musicDirectoriesPanel.onRemove = [this] (const auto& id)
    {
        if (controller.removeMusicDirectory (id)) musicDirectoriesChanged (false);
    };
    musicDirectoriesPanel.onAutomaticChanged = [this] (const auto& id, bool enabled)
    {
        if (controller.setMusicDirectoryAutomatic (id, enabled)) musicDirectoriesChanged (enabled);
    };
    musicDirectoriesPanel.onExclusionsChanged = [this] (const auto& id, const auto& rules)
    {
        if (controller.setMusicDirectoryExclusions (id, rules))
        {
            musicDirectoriesChanged (false);
            requestMusicDirectoryScan (false);
        }
        else showStatus (controller.getLastStatusMessage(), true);
    };
    smartPlaylistEditor = std::make_unique<SmartPlaylistEditor> (skinAdapter,
        [this] (bool entering) { return panelTransitionDuration (entering); });
    skinLibraryPanel.addTo (*this);
    lyricsAppearancePanel.addTo (*this);
    addAndMakeVisible (onlineMusicPanel);
    addChildComponent (onlineMusicPanel.toolbarComponent());
    musicLibraryPanel.onOnlineHistoryChanged = [this]
    {
        onlineMusicPanel.refresh();
        musicLibraryPanel.updateNavigation (true);
    };
    addAndMakeVisible (musicSourcesPanel);
    musicSourcesPanel.onOpenExtensionGuide = [this] { showHelp (HelpTopics::Id::extensions); };
    musicSourcesPanel.onArtworkCacheCleaned = [this] (bool clearCache)
    {
        musicLibraryPanel.clearThumbnails();
        onlineMusicPanel.clearThumbnails();
        listeningHome.clearThumbnails();
        globalSearch.clearThumbnails();
        quickSearch.panel.clearThumbnails();
        if (clearCache)
        {
            currentArtwork.preload ({});
            if (! controller.isLiveInputSelected() && ! currentCoverFile.existsAsFile())
            {
                currentCoverPreview = {};
                currentCoverFile = juce::File {};
                currentArtwork.setImage ({}, {}, {});
            }
        }
    };
    onlineMusicPanel.onManageSources = [this] (bool import)
    {
        showMusicSources();
        if (import) musicSourcesPanel.importExtension();
    };
    musicLibraryPanel.addTo (*this);
    initialiseDiscovery();
    musicLibraryPanel.onChanged = [this] { refreshPlaylist(); updateTransportState(); };
    const auto repairArtwork = [safe = juce::Component::SafePointer<MainComponent> (this)] (const juce::File& file)
    {
        juce::MessageManager::callAsync ([safe, file]
        {
            if (safe == nullptr) return;
            safe->controller.repairArtworkCache (file, [safe] (bool changed, const juce::String& error)
            {
                if (safe == nullptr) return;
                if (changed) { safe->refreshPlaylist(); safe->updateTransportState(); }
                if (error.isNotEmpty()) safe->showStatus (error, true);
            });
        });
    };
    currentArtwork.onReadFailure = repairArtwork;
    const auto showCover = [this] (const juce::String& id, const juce::String& title, const PreparedArtwork& images)
    {
        consoleMixer.setSourceArtwork (title, images.cover);
        for (auto* view : { &albumArtwork, &transportArtwork })
            view->setImage (id, title, images.cover, images.ambience, images.ambienceBrightness);
    };
    currentArtwork.onPreview = showCover;
    currentArtwork.onChange = [this, showCover] (const juce::String& id, const juce::String& title, const PreparedArtwork& images)
    {
        showCover (id, title, images);
        lyricsAmbience.setImage (id, title, images.cover, images.ambience, images.ambienceBrightness);
    };
    musicLibraryPanel.onArtworkReadFailure = repairArtwork;
    listeningHome.onArtworkReadFailure = repairArtwork;
    globalSearch.onArtworkReadFailure = repairArtwork;
    quickSearch.panel.onArtworkReadFailure = repairArtwork;
    musicLibraryPanel.onPageWillChange = [this] { skinLayoutHost.animateNextContentChange(); };
    musicLibraryPanel.onPageChanged = [this]
    {
        closeDrawers();
        applyWorkspaceVisuals();
        resized();
        updateTransportState();
    };
    musicLibraryPanel.onStatus = [this] (const juce::String& message, bool error) { showStatus (message, error); };
    musicLibraryPanel.onOfflineStatus = [this] (PlayerMusicSources::OfflineMessage describe, bool failed)
    {
        showFormattedStatus (std::move (describe), failed);
    };
    onlineMusicPanel.onNotice = [this] (const juce::String& message) { showStatus (message); };
    musicLibraryPanel.onImportPlaylist = [this] { choosePlaylistImport(); };
    musicLibraryPanel.onExportPlaylist = [this] (const auto& tracks) { choosePlaylistExport (tracks); };
   #if JUCE_MAC && MOONWAKE_DISTRIBUTION_APPSTORE
    musicLibraryPanel.onRelocationFolder = [this] (const auto& folder) { rememberFileAccess (folder); };
   #endif
    musicLibraryPanel.onRelocateTrack = [this] (const auto& id) { chooseTrackRelocation (id); };
    musicLibraryPanel.onChoosePlaylistArtwork = [this] (const auto& id) { choosePlaylistArtwork (id); };
    musicLibraryPanel.onShowQueue = [this] { setQueueOpen (true); };
    musicLibraryPanel.onEditSmartPlaylist = [this] (const auto& id) { showSmartPlaylistEditor (id); };
    addAndMakeVisible (queueToggleButton);
    addAndMakeVisible (queueOpenButton);
    queueOpenButton.onClick = [this] { setQueueOpen (true); };
    addAndMakeVisible (queueActionsButton);
    queueActionsButton.onClick = [this] { musicLibraryPanel.showQueueActions (queueActionsButton); };
    addAndMakeVisible (queueBrowseLibraryButton);
    queueBrowseLibraryButton.onClick = [this]
    {
        setQueueOpen (false, false);
        musicLibraryPanel.showLibrary();
    };
    queueToggleButton.onClick = [this] { setQueueOpen (! queueOpen); };

    const auto reportStatus = [this] (const juce::String& message, bool isError)
    {
        showStatus (message, isError);
        updateTransportState();
    };
    audioSettingsPanel.setStatusCallback ([this, reportStatus] (const juce::String& message, bool isError)
    {
        refreshEffectScopes();
        refreshEffects();
        if (isError) reportStatus (message, true);
        else updateTransportState();
    });
    pluginSettingsPanel.setStatusCallback (reportStatus);
    pluginSettingsPanel.setScanFolderCallback ([this] { choosePluginDirectory(); });
    skinLibraryPanel.setStatusCallback ([this] (const juce::String& message, bool isError)
    {
        if (settingsDrawerOpen && layoutState().skinError != activeLayoutState.skinError) resized();
        updateSkinLibraryFeedback (isError);
        if (! isError && message.isNotEmpty())
        {
            updateSkinPersistenceStateFromManager();
            showStatus (message);
        }
    });
    skinLibraryPanel.setImportCallback ([this] { chooseSkinArchive(); });
    skinLibraryPanel.setChooseDeveloperDirectoryCallback (
        [this] { chooseDeveloperSkinDirectory(); });

    addFilesButton.onClick = [this]
    {
        if (libraryImportService.isRunning())
        {
            addFilesButton.setEnabled (false);
            libraryImportService.cancel();
        }
        else
        {
            chooseFiles();
        }
    };
    speakerRoom.setInspectorStyleSource (consoleInspector);
    consoleMixer.attachRoom (speakerRoom);
    consoleMixer.onOpenCalibration = [this] { showSettings (SettingsSection::calibration); };
    consoleMixer.onChooseMonitor = [this] (MonitorMode mode)
    {
        requestMix (controller.mixForMonitor (mode), mode);
    };
    audioSettingsPanel.onMixChange = [this] (OutputLayout mix, MonitorMode mode)
    {
        requestMix (mix, mode);
    };
    consoleMixer.onDevice = [this] { showSettings (SettingsSection::audio); };
    consoleMixer.onSignalPath = [this] (juce::Component& link) { showSignalPath (link); };
    consoleMixer.onViewChanged = [this] { if (consoleMixer.isVisible()) resized(); };
    consoleMixer.onSelect = [this] (const auto& id, auto section) { selectConsoleStrip (id, section); };
    consoleMixer.onChooseInsert = [this] (const auto& id, int slot, juce::Component& anchor)
    {
        openConsoleBrowser (id, slot, anchor);
    };
    consoleInspector.onChooseInsert = consoleMixer.onChooseInsert;
    consoleInspector.onInsertSelectionChanged = [this] { consoleMixer.repaint(); };
    consoleMixer.isEditingInsert = [this] (const auto& id, int slot)
    {
        return consoleInspector.isEditingInsert (id, slot);
    };
    consoleInspector.onCreateInsertEditor = [this] (const auto& id, int slot)
    {
        return makeConsoleInsertParameters (controller, consoleInspector, id, slot);
    };
    consoleMixer.onOpenInsert = [this] (const auto& id, int slot)
    {
        if (! consoleInspector.isVisible()) return consoleMixer.onFloatInsert (id, slot);
        selectConsoleStrip (id);
        consoleInspector.editInsert (slot);
    };
    consoleMixer.onFloatInsert = consoleInspector.onOpenInsert = [this] (const auto& id, int slot)
    {
        selectConsoleStrip (id);
        for (const auto& row : effectRows)
            if (row->matches (id, slot)) { row->showEditorWindow(); break; }
    };
    consoleInspector.onOpenEffects = [this]
    {
        effectsDrawerOpen = true; settingsDrawerOpen = false; applyWorkspaceVisuals(); resized();
    };
    consoleInspector.onExpansionChanged = [this]
    {
        if (controller.getConsoleState().inspectorExpanded && consoleInspector.getWidth() <= 36)
        {
            if (queueOpen) setQueueOpen (false, false);
            if (effectsBrowserOpen) return setEffectsBrowserOpen (false);
        }
        resized();
    };
    consoleMixer.onError = consoleInspector.onError = [this] (const auto& error) { showStatus (error, true); };
    consoleMixer.onChanged = [this] { refreshConsole(); refreshChangedEffects(); };
    addConsoleChannel.onClick = [this] { consoleMixer.showAddMenu (addConsoleChannel); };
    consoleRacks.onClick = [this] { consoleMixer.showRacksMenu (consoleRacks); };
    effectsChannel.onChange = [this]
    {
        const auto index = effectsChannel.getSelectedId()-1;
        if (juce::isPositiveAndBelow (index, static_cast<int> (selectableChannels.size())))
            selectConsoleStrip (selectableChannels[static_cast<size_t>(index)]);
    };
    for (auto* component : std::array<juce::Component*,5> {&consoleMixer,&consoleInspector,&addConsoleChannel,&consoleRacks,&effectsChannel})
        addChildComponent (*component);
    studioModeButton.onClick = [this] { setWorkspaceMode (WorkspaceMode::studio); };
    listeningModeButton.onClick = [this] { setWorkspaceMode (WorkspaceMode::listening); };
    settingsButton.onClick = [this]
    {
        settingsDrawerOpen = (skinBindings.find ("player.open") != nullptr && skinBindings.find ("player.open")->isShowing()) || settingsButton.getToggleState();
        if (settingsDrawerOpen)
        {
            effectsDrawerOpen = false;
            audioSettingsPanel.refresh();
            pluginSettingsPanel.refreshInventory();
            pluginSettingsPanel.refreshScanState();
            skinLibraryPanel.refresh();
        }
        applyWorkspaceVisuals();
        resized();
    };
    effectsButton.onClick = [this]
    {
        effectsDrawerOpen = (skinBindings.find ("player.open") != nullptr && skinBindings.find ("player.open")->isShowing()) || effectsButton.getToggleState();
        if (effectsDrawerOpen)
            settingsDrawerOpen = false;
        applyWorkspaceVisuals();
        resized();
    };
    effectsCloseButton.onClick = [this]
    {
        effectsDrawerOpen = false;
        applyWorkspaceVisuals();
        resized();
    };
    settingsCloseButton.onClick = [this]
    {
        closeDrawers();
        applyWorkspaceVisuals();
        resized();
    };
    removeTrackButton.onClick = [this] { removeQueueSelection(); };
    clearPlaylistButton.onClick = [this]
    {
        controller.clearPlaylist();
        refreshPlaylist();
        updateTransportState();
    };
    moveTrackUpButton.onClick = [this]
    {
        if (! canMoveQueueSelection (-1)) return;
        if (const auto* entry = queueEntryAtRow (playlistTable.getSelectedRow()))
            controller.moveUpcomingQueueEntry (entry->track.id, -1);
        refreshPlaylist();
    };
    moveTrackDownButton.onClick = [this]
    {
        if (! canMoveQueueSelection (1)) return;
        if (const auto* entry = queueEntryAtRow (playlistTable.getSelectedRow()))
            controller.moveUpcomingQueueEntry (entry->track.id, 1);
        refreshPlaylist();
    };
    addEffectButton.onClick = [this] { insertSelectedEffect (false); };
    addAndMakeVisible (pluginChooser);
    pluginChooser.onSelectionChanged = [this] (int row)
    {
        pluginCombo.setSelectedId (juce::isPositiveAndBelow (row, chooserPluginIds.size())
                                      ? chooserPluginIds[row] : 0, juce::sendNotificationSync);
    };
    pluginChooser.onActivate = [this] { insertSelectedEffect (false); };
    pluginChooser.onActivateAndContinue = [this] { insertSelectedEffect (true); };
    pluginFilters.search.onBrowserKey = [this] (const juce::KeyPress& key)
    {
        if (! effectsBrowserOpen) return false;
        if (key == juce::KeyPress::escapeKey)
        {
            setEffectsBrowserOpen (false);
            return true;
        }
        if (key == juce::KeyPress::upKey || key == juce::KeyPress::downKey)
            return pluginChooser.keyPressed (key);
        if (! key.isKeyCode (juce::KeyPress::returnKey)) return false;

        // TextEditor queues text changes. Resolve the latest query before activating a result.
        refreshPlugins();
        pluginChooser.keyPressed (key);
        return true;
    };
    pluginCombo.onChange = [this]
    {
        pluginChooser.setSelectedPlugin (chooserPluginIds.indexOf (pluginCombo.getSelectedId()));
        addEffectButton.setEnabled (canInsertEffect());
    };
    pluginFilters.onChange = [this] { refreshPlugins(); };
    pluginSettingsPanel.onCatalogChanged = [this] { refreshPlugins(); };
    playPauseButton.onClick = [this]
    {
        if (! performPlayCommand (true))
            showStatus (controller.getLastStatusMessage(), true);
        updateTransportState();
    };
    nextButton.onClick = [this]
    {
        if (! controller.nextTrack())
            showStatus (controller.getLastStatusMessage(), true);
        refreshPlaylist();
        updateTransportState();
    };
    previousButton.onClick = [this]
    {
        if (! controller.previousTrack())
            showStatus (controller.getLastStatusMessage(), true);
        refreshPlaylist();
        updateTransportState();
    };
    shuffleButton.onClick = [this]
    {
        controller.setShuffleEnabled (shuffleButton.getToggleState());
        refreshPlaylist();
        updateTransportState();
    };
    repeatButton.onClick = [this]
    {
        const auto mode = controller.getViewState().repeatMode;
        controller.setRepeatMode (repeatControl (mode).next);
        refreshPlaylist();
        updateTransportState();
    };
    repeatModeBox.onChange = [this]
    {
        switch (repeatModeBox.getSelectedId())
        {
            case 2: controller.setRepeatMode (RepeatMode::all); break;
            case 3: controller.setRepeatMode (RepeatMode::one); break;
            default: controller.setRepeatMode (RepeatMode::off); break;
        }
        refreshPlaylist();
        updateTransportState();
    };
    outputLayoutBox.onChange = [this]
    {
        const int id = outputLayoutBox.getSelectedId();
        if (id > 0) requestMix (static_cast<OutputLayout> (id - 1), controller.getMonitorMode());
    };
    monitoringBox.onChange = [this]
    {
        const int id = monitoringBox.getSelectedId();
        if (id <= 0) return;
        const auto mode = static_cast<MonitorMode> (id - 1);
        requestMix (controller.mixForMonitor (mode), mode);
    };
    volumeSlider.onValueChange = [this]
    {
        controller.setVolume (volumeSlider.getValue());
    };
    const auto commitSeek = [this]
    {
        auto& dop = controller.singleTrackDop();
        if (const auto progress = dop.progress(); progress.carrierRate > 0)
            return reportDopAction (dop.seek (juce::jmin (seekSlider.getValue() * progress.lengthSeconds,
                progress.lengthSeconds - 1.0 / progress.carrierRate)));
        const auto display = controller.displayPlayback();
        const auto& id = seekGestureTrackId.isNotEmpty() ? seekGestureTrackId : contentTrackId;
        if (! display.track() || display.track()->id != id) return updateTransportState();
        const bool success = display.incoming == display.track() || controller.getLoadedTrackId() != id
            ? controller.seekDisplayedTrack (seekSlider.getValue() * display.duration, id)
            : controller.seekToRatio (seekSlider.getValue());
        if (! success)
            showStatus (controller.getLastStatusMessage(), true);
        updateTransportState();
    };
    seekSlider.onDragStart = [this] { seekGestureInProgress = true; seekGestureTrackId = contentTrackId; };
    seekSlider.onDragEnd = [this, commitSeek]
    {
        seekGestureInProgress = false;
        commitSeek();
        seekGestureTrackId.clear();
    };
    seekSlider.onValueChange = [this, commitSeek]
    {
        if (! seekGestureInProgress) commitSeek();
    };

    const auto remoteLifetime = remoteCommandLifetime;
    nowPlayingCoordinator.setCommandHandler (
        [this, remoteLifetime] (const RemoteTransportCommand& command)
        {
            juce::MessageManager::callAsync (
                [this, remoteLifetime, command]
                {
                    if (remoteLifetime->load (std::memory_order_acquire)
                        && ! controller.isLiveInputSelected())
                        handleRemoteTransportCommand (command);
                });
        });

    I18n::bind (*this, [this]
    {
        refreshInterfaceText();
        if (statusShowing) updateStatus();
    });
    refreshPlugins();
    audioSettingsPanel.refresh();
    pluginSettingsPanel.refreshInventory();
    pluginSettingsPanel.refreshScanState();
    skinLibraryPanel.refresh();
    refreshEffects();
    refreshPlaylist();
    initialiseDailyListening();
    languageBox.setSelectedId (static_cast<int> (interfaceLanguage()), juce::dontSendNotification);
    bindSkinComponents();
    applyWorkspaceVisuals();
    updateTransportState();
    juce::StringArray startupErrors;
    if (controller.getAudioInitialisationError().isNotEmpty())
        startupErrors.add (I18n::tr ("player.audioDeviceError") + I18n::diagnostic (controller.getAudioInitialisationError()));
    if (skinReport.hasErrors())
        startupErrors.add (skinReport.toText());
    if (! startupErrors.isEmpty())
        showStatus (startupErrors.joinIntoString (" "), true);
    startTimer (1, 200);
    startTimer (2, 33);
    setWantsKeyboardFocus (true);
    setFocusContainerType (juce::Component::FocusContainerType::keyboardFocusContainer);
    juce::Component* focusOrder[] = { &listeningModeButton, &studioModeButton, &settingsButton,
                                      &effectsButton, &effectsCloseButton,
                                      &settingsCloseButton, &addFilesButton,
                                      &librarySearchEditor,
                                      &removeTrackButton, &clearPlaylistButton,
                                      &moveTrackUpButton, &moveTrackDownButton, &playlistTable,
                                      &previousButton, &playPauseButton, &nextButton,
                                      &seekSlider, &outputLayoutBox, &monitoringBox,
                                      &audioSettingsPanel.inputControl(),
                                      &audioSettingsPanel.inputToggleControl(),
                                      &audioSettingsPanel.systemPlaybackControl(),
                                      &audioSettingsPanel.deviceControl(),
                                      &audioSettingsPanel.sampleRateControl(),
                                      &audioSettingsPanel.bufferSizeControl(),
                                      &audioSettingsPanel.channelLayoutControl(),
                                      &pluginFilters.search, &pluginCombo, &addEffectButton,
                                      &clearEffectTailsButton, &bypassAllEffectsButton,
                                      &effectRackViewport };
    int focusIndex = 1;
    for (auto* component : focusOrder)
        component->setExplicitFocusOrder (focusIndex++);

    setSize (1240, 800);
    setRestoreControlsEnabled (false);

    const juce::Component::SafePointer<MainComponent> safeThis (this);
    // Sample Shift before the background library load. The key can be released
    // as soon as the window appears.
    const bool skipPlugins = juce::ModifierKeys::getCurrentModifiersRealtime().isShiftDown()
        || juce::JUCEApplicationBase::getCommandLineParameterArray().contains ("--safe-mode");
    if (! stateRestoreService.start (getStateFile(), getPluginListFile(),
            [safeThis, skipPlugins] (StateRestoreResult result) mutable
            {
                if (safeThis != nullptr)
                    safeThis->finishStateRestore (std::move (result), skipPlugins);
            }))
    {
        restoreStatus = RestoreStatus::failed;
        setRestoreControlsEnabled (true);
        updateTransportState();
        enableVisualizerWindows();
        showStatus (I18n::tr ("player.couldNotStartRestoringTheSavedLibrary"), true);
    }
}

MainComponent::~MainComponent()
{
    controller.beforeListeningProfileApply = {};
    if (controller.singleTrackDop().progress().carrierRate > 0)
        static_cast<void> (controller.singleTrackDop().stop());
    if (dailySettings) dailySettings->setActiveSection (std::nullopt);
    if (desktopIntegration) desktopIntegration->cancelShortcutRecording();
    videoChooser.reset();
   #if JUCE_MAC
    associatedVideo.reset();
   #endif
    playlistTable.accessibleRowName = {};
    lyricsAppearancePanel.commitPendingChanges();
    visualizerWindows.closeAll();
    currentArtwork.onPreview = {};
    currentArtwork.onChange = {};
    currentArtwork.onReadFailure = {};
    themeColourWindow.reset();
    tooltipWindow.hideTip();
    tooltipWindow.setLookAndFeel (nullptr);
    juce::Desktop::getInstance().removeDarkModeSettingListener (this);
    lyricsFileChooser.reset();
    lyricsService.reset();
    controller.stopCalibrationTestSignal();
    stopTimer (1);
    stopTimer (2);
    stopTimer (3);
    stateRestoreService.cancel();
    remoteCommandLifetime->store (false, std::memory_order_release);
    nowPlayingCoordinator.setCommandHandler ({});
    nowPlayingCoordinator.clear();
    libraryImportService.cancel();
    musicDirectoryScanService.cancel();
    consoleMixer.onViewChanged = nullptr;
    speakerRoom.dismiss();
    smartPlaylistEditor.reset();
    helpWindow.reset();
    privacyWindow.reset();
    licencesWindow.reset();
    static_cast<void> (stateSaveService.waitForPendingWrite());
    controller.checkpointPlaybackPosition();
    skinManager.removeListener (this);
    skinLayoutHost.clear();
    updateSkinPersistenceStateFromManager();
    if (restoreStatus == RestoreStatus::ready
        && ! controller.saveState (getStateFile(), getPluginListFile()))
        juce::Logger::writeToLog (
            "Moonwake shutdown save failed: "
            + controller.getLastStatusMessage());
    setLookAndFeel (nullptr);
}

void MainComponent::setRestoreControlsEnabled (bool enabled)
{
    loudnessControls.refresh (enabled);
    musicLibraryPanel.setEnabled (enabled);
    listeningHome.setEnabled (enabled);
    globalSearch.setEnabled (enabled);
    quickSearch.panel.setEnabled (enabled);
    for (auto* button : std::initializer_list<juce::Button*> { &homeButton, &searchMusicButton, &profilesButton, &radioButton })
        button->setEnabled (enabled);
    onlineMusicPanel.setEnabled (enabled);
    onlineMusicPanel.toolbarComponent().setEnabled (enabled);
    musicSourcesPanel.setEnabled (enabled);
    visualizerView.setEditingEnabled (enabled);
    for (auto* component : std::initializer_list<juce::Component*> {
             &studioModeButton, &listeningModeButton, &settingsButton,
             &effectsButton, &volumeSlider, &librarySearchHistoryButton, &queueBrowseLibraryButton,
             &shuffleButton, &repeatModeBox, &repeatButton, &outputLayoutBox, &monitoringBox })
        component->setEnabled (enabled);
}

void MainComponent::finishStateRestore (StateRestoreResult result, bool skipPlugins)
{
    const auto restoredState = controller.applyPreparedState (std::move (result), skipPlugins);
    if (restoredState && desktopLyrics) desktopLyrics->restore (controller.getDesktopLyricsPreferences());
    if (controller.getArtworkStyle() == ArtworkStyle::tapeMachine && controller.getArtworkPresentation().threeDimensional)
        albumArtwork.prepareTapeArtwork();
    if (restoredState)
    {
        visualizerView.setPanels (controller.getVisualiserWorkspace().panels, controller.getVisualiserWorkspace().layout);
        visualizerWindows.setRecords (controller.getVisualiserWorkspace().windows);
    }
    restoreStatus = restoredState ? RestoreStatus::ready : RestoreStatus::failed;
    setRestoreControlsEnabled (true);
    SkinValidationReport skinReport;
    if (restoredState && skinManager.activeSession() != nullptr)
    {
        const auto restored = controller.getSkinPersistenceState();
        if (restored.developerDirectory != juce::File())
        {
            SkinValidationReport developerReport;
            if (! skinManager.restoreDeveloperDirectory (
                    restored.developerDirectory, developerReport))
            {
                appendReport (skinReport, developerReport);
                auto corrected = restored;
                corrected.developerDirectory = juce::File{};
                controller.setSkinPersistenceState (std::move (corrected));
            }
        }

        SkinValidationReport restoreReport;
        if (! skinManager.activate ({ restored.activeSkinId,
                                      restored.activeSkinVersion },
                                    false, restoreReport))
        {
            appendReport (skinReport, restoreReport);
        }

        updateSkinPersistenceStateFromManager();
    }
    workspaceMode = controller.getViewState().workspaceMode;
    librarySearchEditor.setText (controller.getLibrarySearchQuery(), false);
    libraryFilter.setQuery (librarySearchEditor.getText());
    refreshPlaylist();
    refreshPlugins();
    refreshEffectScopes();
    refreshEffects();
    audioSettingsPanel.refresh();
    pluginSettingsPanel.refreshReconfigurationMode();
    pluginSettingsPanel.refreshInventory();
    musicDirectoriesPanel.refresh (controller.getMusicDirectories());
    skinLibraryPanel.refresh();
    applyWorkspaceVisuals();
    resized();
    updateTransportState();
    if (! restoredState)
        showStatus (controller.getLastStatusMessage()
                    + I18n::tr ("player.changesWillNotBeSavedUntilThe"), true);
    else if (! controller.getRestoreDiagnostics().isEmpty() || skinReport.hasErrors())
        showStatus (controller.getRestoreDiagnostics().joinIntoString (" ")
                    + (skinReport.hasErrors() ? " " + skinReport.toText() : juce::String{}), true);
    enableVisualizerWindows();
    if (const auto pending = std::exchange (pendingSettingsPage, {})) showSettings (*pending);
    startLibraryImport ({});
    dispatchQueuedTransportCommands();
}

void MainComponent::updateSkinPersistenceStateFromManager()
{
    if (skinManager.activeSession() == nullptr)
        return;

    const auto selection = skinManager.committedSelection();
    controller.setSkinPersistenceState ({ selection.id, selection.version,
                                          skinManager.developerDirectory() });
}

void MainComponent::bindSkinComponents()
{
    SkinValidationReport report;
    const std::pair<const char*, juce::Component*> publicComponents[] {
        { "app.brand.eyebrow", &appEyebrowLabel },
        { "app.brand.title", &titleLabel },
        { "app.deviceStatus", &deviceStatusLabel },
        { "app.status", &statusLabel },
        { "app.statusActions", &statusActions },
        { "player.appearance", &appearanceButton },
        { "workspace.studio", &studioModeButton },
        { "workspace.listening", &listeningModeButton },
        { "settings.open", &settingsButton },
        { "library.add", &addFilesButton },
        { "library.home", &homeButton },
        { "library.home.panel", &listeningHome },
        { "library.globalSearch", &searchMusicButton },
        { "library.globalSearch.panel", &globalSearch },
        { "listeningProfile.open", &profilesButton },
        { "queue.radio", &radioButton },
        { "library.search", &librarySearchEditor },
        { "library.search.history", &librarySearchHistoryButton },
        { "queue.toggle", &queueToggleButton },
        { "queue.open", &queueOpenButton },
        { "queue.actions", &queueActionsButton },
        { "queue.title", &queueTitleLabel },
        { "queue.count", &queueCountLabel },
        { "queue.table", &playlistTable },
        { "queue.empty", &emptyQueueLabel },
        { "queue.browseLibrary", &queueBrowseLibraryButton },
        { "queue.remove", &removeTrackButton },
        { "queue.clear", &clearPlaylistButton },
        { "queue.moveUp", &moveTrackUpButton },
        { "queue.moveDown", &moveTrackDownButton },
        { "artwork.cover", &albumArtwork },
        { "artwork.actions", &artworkActionsButton },
        { "artwork.sourceStatus", &artworkSourceStatus },
        { "artwork.sourceBypass", &artworkSourceBypass },
        { "artwork.ambience", &lyricsAmbience },
        { "artwork.metadata", &artworkMetaLabel },
        { "nowPlaying.eyebrow", &nowPlayingEyebrowLabel },
        { "nowPlaying.title", &nowPlayingLabel },
        { "nowPlaying.metadata", &trackMetaLabel },
        { "transport.previous", &previousButton },
        { "transport.playPause", &playPauseButton },
        { "transport.next", &nextButton },
        { "transport.systemPrevious", &systemPreviousButton },
        { "transport.systemPlayPause", &systemPlayPauseButton },
        { "transport.systemNext", &systemNextButton },
        { "transport.systemSeek", &systemSeekSlider },
        { "transport.systemTime", &systemTimeLabel },
        { "transport.systemShuffle", &systemShuffleButton },
        { "transport.systemRepeat", &systemRepeatButton },
        { "transport.seek", &seekSlider },
        { "transport.time", &timeLabel },
        { "transport.sourceStatus", &sourceStatus },
        { "transport.sourceBypass", &sourceBypass },
        { "transport.liveSignal", &liveSignalLabel },
        { "transport.liveStatus", &liveStatusLabel },
        { "transport.liveOutput", &liveOutputLabel },
        { "transport.liveLevel", &liveLevelMeter },
        { "transport.shuffle", &shuffleButton },
        { "transport.repeat", &repeatModeBox },
        { "transport.repeatCycle", &repeatButton },
        { "transport.volumeLabel", &volumeLabel },
        { "transport.volumeValue", &volumeValueLabel },
        { "transport.volume", &volumeSlider },
        { "effects.open", &effectsButton },
        { "effects.close", &effectsCloseButton },
        { "effects.summary", &effectsSummaryLabel },
        { "effects.title", &effectRackTitleLabel },
        { "effects.filterLabel", &pluginFilterLabel },
        { "effects.catalog", &pluginCombo },
        { "effects.browser.list", &pluginChooser },
        { "effects.scope", &effectScopeBox },
        { "effects.scopeLabel", &effectScopeLabel },
        { "effects.add", &addEffectButton },
        { "effects.clearTails", &clearEffectTailsButton },
        { "effects.bypassAll", &bypassAllEffectsButton },
        { "effects.chain", &effectRackViewport },
        { "console.views", &consoleViews }, { "console.monitoring", &monitoringBox },
        { "console.mixLabel", &mixLabel }, { "console.monitorLabel", &monitorLabel },
        { "console.mixer", &consoleMixer }, { "console.inspector", &consoleInspector },
        { "console.addChannel", &addConsoleChannel }, { "console.racksMenu", &consoleRacks },
        { "effects.channelSelect", &effectsChannel },
        { "effects.empty", &emptyRackLabel },
        { "effects.systemPlaybackNotice", &effectsSystemPlaybackLabel },
        { "effects.outputLayout", &outputLayoutBox },
        { "output.stage", &outputStage },
        { "output.unavailable", &outputUnavailableLabel },
        { "output.title", &outputTitleLabel },
        { "settings.appearance.accentLabel", &themeAccentLabel },
        { "settings.appearance.accent", &themeAccentBox },
        { "settings.appearance.accentCustom", &themeAccentCustomButton },
        { "settings.appearance.mode", &appearanceModeBox },
        { "settings.appearance.collectionLayoutLabel", &collectionLayoutLabel },
        { "settings.appearance.collectionLayout", &collectionLayoutBox },
        { "settings.appearance.languageLabel", &languageLabel },
        { "settings.appearance.language", &languageBox },
        { "settings.appearance.heading", &appearanceHeading }, { "settings.appearance.themeHeading", &themeHeading }, { "settings.appearance.modeLabel", &appearanceModeLabel },
        { "output.mixer", &outputMixer },
        { "output.calibration", &outputCalibration },
        { "lyrics.view", &lyricsView },
        { "visualizer.view", &visualizerView }, { "visualizer.toolbar", &visualizerTools },
        { "visualizer.unavailable", &visualizerUnavailableLabel },
        { "lyrics.toggle", &lyricsToggleButton },
        { "lyrics.actions", &lyricsActionsButton },
        { "lyrics.follow", &lyricsFollowButton },
        { "player.fullscreen", &fullscreenButton },
        { "player.mini", &miniButton },
        { "player.restore", &restorePlayerButton },
        { "player.pin", &pinPlayerButton },
        { "nowPlaying.artist", &nowPlayingArtistLabel },
        { "transport.artwork", &transportArtwork },
        { "transport.title", &transportTitleLabel },
        { "transport.artist", &transportArtistLabel },
        { "nowPlaying.album", &nowPlayingAlbumLabel },
        { "nowPlaying.format", &nowPlayingFormatLabel },
        { "nowPlaying.position", &nowPlayingPositionLabel },
        { "nowPlaying.favourite", &nowPlayingFavourite },
        { "player.mini.expand", &miniExpandButton },
        { "player.mini.options", &miniOptionsButton },
        { "effects.browser.open", &effectsBrowserOpenButton },
        { "effects.browser.close", &effectsBrowserCloseButton },
        { "output.mode", &meterModeBox },
        { "output.vuReference", &vuReferenceSlider },
        { "output.reset", &resetMeterButton },
        { "settings.title", &settingsTitleLabel },
        { "settings.calibration.title", &calibrationTitleLabel },
        { "settings.close", &settingsCloseButton }
    };
    for (const auto& [id, component] : publicComponents)
        static_cast<void> (skinBindings.bind (id, *component, report));
    const auto pairMediaMotion = [] (juce::Component& local, juce::Component& system, const char* identity)
    {
        local.getProperties().set (SkinComponentBindings::motionIdentityProperty, identity);
        system.getProperties().set (SkinComponentBindings::motionIdentityProperty, identity);
    };
    pairMediaMotion (previousButton, systemPreviousButton, "transport.media.previous");
    pairMediaMotion (playPauseButton, systemPlayPauseButton, "transport.media.playPause");
    pairMediaMotion (nextButton, systemNextButton, "transport.media.next");
    pairMediaMotion (shuffleButton, systemShuffleButton, "transport.media.shuffle");
    pairMediaMotion (repeatButton, systemRepeatButton, "transport.media.repeat");
    pairMediaMotion (seekSlider, systemSeekSlider, "transport.media.seek");
    pairMediaMotion (timeLabel, systemTimeLabel, "transport.media.time");
    for (size_t n = 0; n < listeningViewButtons.size(); ++n)
        skinBindings.bind ("player.view." + juce::String (listeningViewNames[n].data()), listeningViewButtons[n], report);
    for (size_t n = 0; n < settingsSectionButtons.size(); ++n)
        skinBindings.bind ("settings.section." + juce::String (settingsSectionNames[n].data()), settingsSectionButtons[n], report);
    listeningPresetControls.bind (skinBindings, "listeningPreset", report);
    effectPresetControls.bind (skinBindings, "effects.preset", report);
    pluginFilters.bind (skinBindings, "effects", report);
    audioSettingsPanel.bind (skinBindings, report);
    loudnessControls.bind (skinBindings, report);
    pluginSettingsPanel.bind (skinBindings, report);
    musicDirectoriesPanel.bind (skinBindings, report);
    skinLibraryPanel.bind (skinBindings, report);
    lyricsAppearancePanel.bind (skinBindings, report);
    if (dailySettings) dailySettings->bind (skinBindings, report);
    musicLibraryPanel.bind (skinBindings, report);
    skinBindings.bind ("library.online.panel", onlineMusicPanel, report);
    skinBindings.bind ("library.online.toolbar", onlineMusicPanel.toolbarComponent(), report);
    skinBindings.bind ("settings.sources.panel", musicSourcesPanel, report);
    if (report.hasErrors())
        showStatus (report.toText(), true);
    jassert (! report.hasErrors());
}

void MainComponent::skinChanged()
{
    tooltipWindow.hideTip();
    if (settingsDrawerOpen && skinManager.isPreviewing())
        settingsSection = SettingsSection::appearance;
    if (const auto session = skinManager.activeSession())
        session->refreshMotionPreference();
    if (! supportsPresentation (playerPresentation))
    {
        playerPresentation = PlayerPresentation::normal;
        if (onPresentationRequested) onPresentationRequested (PlayerPresentation::normal);
    }
    skinLibraryPanel.refresh();
    if (playerPresentation == PlayerPresentation::mini && onMiniSizeChanged) onMiniSizeChanged();
    resized();
    if (settingsDrawerOpen && skinManager.isPreviewing())
        skinLayoutHost.revealComponent (skinLibraryPanel.applyControl());
    if (smartPlaylistEditor && smartPlaylistEditor->isVisible()) smartPlaylistEditor->resized();
    refreshDesktopSkin();
    repaint();
}

void MainComponent::paint (juce::Graphics& graphics)
{
    graphics.fillAll (windowBackgroundColour());
}

juce::Colour MainComponent::windowBackgroundColour() const
{
    return skinLayoutHost.backgroundColour();
}

void MainComponent::finishPresentationAnimations()
{
    skinLayoutHost.finishAnimations();
    for (auto& row : effectRows) row->finishReveal();
    layoutEffects();
    repaint();
}

void MainComponent::resized()
{
    if (changingPresentation) return;
    if (! changingLanguage) musicLibraryPanel.finishEditing();
    if (skinManager.activeSession() == nullptr)
    {
        skinLayoutHost.clear();
        appliedSkinSession.reset();
        hasAppliedSkinLayout = false;
        for (const auto& id : skinBindings.ids())
            if (auto* component = skinBindings.find (id))
                component->setVisible (false);
        speakerRoom.dismiss();
        skinFallbackDiagnostic.setBounds (getLocalBounds());
        skinFallbackDiagnostic.setVisible (true);
        skinFallbackDiagnostic.toFront (false);
        return;
    }

    skinFallbackDiagnostic.setVisible (false);
    skinManager.activeSession()->setAccentColour (controller.getThemeAccentColour());
    auto requestedEntry = settingsDrawerOpen
                                  ? SkinLayoutEntry::settings
                                  : (effectsDrawerOpen
                                         ? SkinLayoutEntry::effects
                                         : (workspaceMode == WorkspaceMode::studio
                                                ? SkinLayoutEntry::studio
                                                : SkinLayoutEntry::listening));
    const auto libraryPages = hasLibraryPages();
    if (! settingsDrawerOpen && ! effectsDrawerOpen && libraryPages)
    {
        if (musicLibraryPanel.page() == MusicLibraryPanel::Page::overview
            || musicLibraryPanel.page() == MusicLibraryPanel::Page::home) requestedEntry = SkinLayoutEntry::library;
        if (musicLibraryPanel.page() == MusicLibraryPanel::Page::collection) requestedEntry = SkinLayoutEntry::collection;
    }
    if (! settingsDrawerOpen && ! effectsDrawerOpen && (musicLibraryPanel.page() == MusicLibraryPanel::Page::online
        || musicLibraryPanel.page() == MusicLibraryPanel::Page::search))
        requestedEntry = SkinLayoutEntry::online;
    const juce::String searchScope = libraryPages ? "local" : "queue";
    if (librarySearchEditor.historyScope != searchScope)
        librarySearchEditor.setText (libraryPages ? controller.getLibrarySearchQuery() : libraryFilter.query(), false);
    if (playerPresentation == PlayerPresentation::immersive
        && (requestedEntry == SkinLayoutEntry::listening || requestedEntry == SkinLayoutEntry::studio))
        requestedEntry = SkinLayoutEntry::immersive;
    if (playerPresentation == PlayerPresentation::mini) requestedEntry = SkinLayoutEntry::mini;
    const auto page = skinManager.resolvePage (requestedEntry, getLocalBounds().toFloat(), workspaceMode,
                                               layoutState(), controller.supportsSystemPlayback());
    const auto& session = page.session;
    const auto& effectiveState = page.state;
    session->setAccentColour (controller.getThemeAccentColour());
    if (requestedEntry != activeSkinLayoutEntry)
    {
        controller.stopCalibrationTestSignal();
        listeningPresetControls.cancelEditing();
        effectPresetControls.cancelEditing();
    }
    playPauseButton.getProperties().set (SkinComponentBindings::motionIdentityProperty,
        effectiveState.liveInput ? "transport.processing" : "transport.media.playPause");
    timeLabel.getProperties().set (SkinComponentBindings::motionIdentityProperty,
        effectiveState.liveInput ? "transport.liveTime" : "transport.media.time");
    nowPlayingPositionLabel.getProperties().set (SkinComponentBindings::motionIdentityProperty,
        effectiveState.systemMediaAvailable ? "nowPlaying.mediaPosition"
            : effectiveState.liveInput ? "nowPlaying.livePosition" : "nowPlaying.queuePosition");
    resetMeterButton.getProperties().set (SkinComponentBindings::motionIdentityProperty,
        "output.reset:" + juce::String (static_cast<int> (requestedEntry)) + ":"
            + juce::String (static_cast<int> (effectiveState.settingsSection))
            + (meterModeBox.getSelectedId() == 4 ? ":mix" : ":meters"));
    const auto listeningEdit = listeningPresetControls.captureEditingState();
    const auto effectEdit = effectPresetControls.captureEditingState();
    SkinValidationReport report;
    const auto previousSession = std::exchange (appliedSkinSession, session);
    if (skinLayoutHost.apply (requestedEntry, getLocalBounds(),
                              1.0f, report, workspaceMode, effectiveState, session))
    {
        skinManager.pageApplied (page);
        const auto sessionChanged = previousSession != session;
        const auto themeChanged = sessionChanged || activeSkinLayoutEntry != requestedEntry
            || activeLayoutState.darkAppearance != effectiveState.darkAppearance
            || appliedWorkspaceMode != workspaceMode;
        if (themeChanged || ! hasAppliedSkinLayout)
            consolePalette.apply (session->compiledSkin()->tokens, effectiveState.darkAppearance);
        activeSkinLayoutEntry = requestedEntry;
        activeLayoutState = effectiveState;
        if (!consoleInspector.isVisible()) consoleInspector.closeEqualizerWindow();
        if (requestedEntry == SkinLayoutEntry::effects)
            mixLabel.setText (I18n::tr ("player.mixLayout"), juce::dontSendNotification);
        effectPresetControls.selector.setTextWhenNothingSelected (
            requestedEntry == SkinLayoutEntry::effects ? I18n::tr ("player.unsavedCompact") : I18n::tr ("player.unsavedPreset"));
        consoleInspector.setOpensOnLeft (skinLayoutHost.inspectorOpensOnLeft());
        visualizerWindows.applySkin (skinManager.sessionForListeningView (SkinLayoutEntry::listening, ListeningView::visualizer),
                                         layoutState());
        appliedWorkspaceMode = workspaceMode;
        if (sessionChanged)
            for (const auto& id : skinBindings.ids())
                if (auto* editor = dynamic_cast<juce::TextEditor*> (skinBindings.find (id)))
                    skinAdapter.configureTextEditor (*editor);
        if (themeChanged)
        {
            refreshDesktopSkin();
            // Editors can stay open when their channel is no longer in the component tree.
            for (const auto& row : effectRows) row->applyEditorSkin();
            for (const auto& row : floatingRows) row->applyEditorSkin();
            tooltipWindow.hideTip();
            for (const auto& id : skinBindings.ids())
                if (auto* component = skinBindings.find (id); component != nullptr && component->isVisible())
                    component->sendLookAndFeelChange();
        }
        pluginChooser.setRowSelectedOnMouseDown (! pluginChooser.isPopover());
        if (pluginCombo.isVisible() || pluginChooser.isVisible()) pluginFilters.clearHiddenFilters();
        if (requestedEntry == SkinLayoutEntry::settings)
        {
            lyricsAppearancePanel.refresh();
            if (dailySettings) dailySettings->refresh();
            pluginSettingsPanel.filters.clearHiddenFilters();
            pluginSettingsPanel.refreshScanState();
            if (musicSourcesPanel.isVisible()) musicSourcesPanel.resized();
        }
        hasAppliedSkinLayout = true;
        refreshConsole();
        setStatusError (StatusFeedback::ErrorSource::skinLayout, {});
        if (! libraryPages && (requestedEntry == SkinLayoutEntry::studio || requestedEntry == SkinLayoutEntry::listening)
            && ! librarySearchEditor.isVisible() && librarySearchEditor.getText().isNotEmpty())
            librarySearchEditor.clear();
    }
    else
    {
        appliedSkinSession = previousSession;
        if (hasAppliedSkinLayout)
        {
            setStatusError (StatusFeedback::ErrorSource::skinLayout, report.toText());
        }
        else
        {
            skinLayoutHost.clear();
            for (const auto& id : skinBindings.ids())
                if (auto* component = skinBindings.find (id))
                    component->setVisible (false);
            skinFallbackDiagnostic.setMessage (report.toText());
            speakerRoom.dismiss();
            skinFallbackDiagnostic.setBounds (getLocalBounds());
            skinFallbackDiagnostic.setVisible (true);
            skinFallbackDiagnostic.toFront (false);
        }
    }
    listeningPresetControls.restoreEditingState (listeningEdit);
    effectPresetControls.restoreEditingState (effectEdit);
    librarySearchEditor.historyScope = libraryPages ? "local" : "queue";
    librarySearchHistoryButton.setTitle (librarySearchEditor.recentSearchesTitle());
    librarySearchHistoryButton.setTooltip (librarySearchEditor.recentSearchesTitle());
    librarySearchHistoryButton.setVisible (librarySearchEditor.isVisible()
        && librarySearchHistoryButton.getParentComponent() != this
        && librarySearchHistoryButton.getParentComponent() != nullptr
        && ! librarySearchHistoryButton.getBounds().isEmpty());
    updateStatusVisibility();
    updateSkinLibraryFeedback();
    updateEmptyQueueState();
    updateOutputView();
    const auto systemPlayback = controller.isSystemPlaybackActive();
    visualizerView.setVisible (! systemPlayback && visualizerView.getParentComponent() != this
                                                && visualizerView.getParentComponent() != nullptr);
    visualizerTools.setVisible (! systemPlayback && visualizerTools.getParentComponent() != this
                                                 && visualizerTools.getParentComponent() != nullptr);
    visualizerUnavailableLabel.setVisible (systemPlayback && visualizerUnavailableLabel.getParentComponent() != this
                                                          && visualizerUnavailableLabel.getParentComponent() != nullptr);
    musicLibraryPanel.updateVisibility();
    onlineMusicPanel.syncToolbar (skinBindings.find ("library.forward")->isVisible());
    musicLibraryPanel.updateNavigation (libraryPages, ! settingsDrawerOpen && ! effectsDrawerOpen);
    if (listeningHome.isVisible())
    {
        const auto* drawer = skinLayoutHost.queueDrawer();
        listeningHome.setQueueWidth (queueOpen && drawer ? drawer->getWidth() : 0);
    }
    homeButton.setToggleState (listeningHome.isVisible(), juce::dontSendNotification);
    searchMusicButton.setToggleState (globalSearch.isVisible(), juce::dontSendNotification);
    refreshDiscovery();
    layoutEffects();
    if (effectsBrowserOpen && browserAnchor != nullptr)
        skinLayoutHost.positionEffectPopover (getLocalArea (browserAnchor, browserAnchor->getLocalBounds()));
    updateLyricsPlayback();
    updateLyricsControls();
    updateSourceEffects();
    if (consoleMixer.isVisible() && speakerRoom.isVisible()) speakerRoom.sync();
    if (smartPlaylistEditor && smartPlaylistEditor->isVisible())
    {
        smartPlaylistEditor->setBounds (getLocalBounds());
        smartPlaylistEditor->toFront (false);
    }
    layoutQuickSearch();
    for (auto* window : { helpWindow.get(), privacyWindow.get(), licencesWindow.get() })
        if (window && window->isVisible())
            window->applySkin (appliedSkinSession, controller.isDarkAppearance());
    repaint();
}

std::unique_ptr<juce::ComponentTraverser> MainComponent::createKeyboardFocusTraverser()
{
    if (quickSearch.isVisible()) return quickSearch.createKeyboardFocusTraverser();
    return skinLayoutHost.createKeyboardFocusTraverser();
}

juce::PopupMenu MainComponent::signalResetMenu (juce::Component& anchor)
{
    using Stage = PlayerController::StageReset;
    juce::PopupMenu resets;
    resets.setLookAndFeel (&anchor.getLookAndFeel());
    if (controller.singleTrackDop().progress().carrierRate > 0 || controller.isPresetApplyRunning()) return resets;
    const auto add = [&] (Stage stage, const juce::String& title, const juce::String& confirm = {})
    {
        if (! controller.canResetStage (stage)) return;
        ResetMenu::add (resets, title, true,
            [safe = juce::Component::SafePointer<MainComponent> (this), stage,
             device = controller.getAudioDeviceConfigurationRevision(), deck = controller.getSourceEffects().selected]
            {
                if (! safe) return;
                auto& player = safe->controller;
                if ((stage == Stage::outputPorts && device != player.getAudioDeviceConfigurationRevision())
                    || (stage == Stage::speed && deck != player.getSourceEffects().selected))
                {
                    safe->showStatus (I18n::tr ("player.theSignalPathChangedReopenSignalPath"), true);
                    return;
                }
                const auto result = player.resetStage (stage);
                if (result.failed()) { safe->showStatus (result.getErrorMessage(), true); return; }
                if (stage == Stage::calibration)
                {
                    safe->outputCalibration.discardEdits();
                    safe->outputMixer.channelStripEditor().discardEdits();
                }
                safe->updateTransportState();
                if (safe->settingsDrawerOpen) safe->audioSettingsPanel.refresh();
            }, confirm);
    };

    if (! controller.isSystemPlaybackActive())
    {
        add (Stage::normalization, I18n::tr ("player.loudnessNormalization"));
        add (Stage::spatial, I18n::tr ("player.spatialProcessing"), controller.getSpatialSettings().pathSize > 0
            ? I18n::tr ("player.resetSpatialProcessingAndClearTheCurrent")
            : controller.getObjectMix().active() ? I18n::tr ("player.resetSpatialProcessingAndObjectEdits") : "");
        add (Stage::speed, controller.getSourceEffects().selected == SourceDeck::vinyl ? I18n::tr ("player.vinylSpeed") : I18n::tr ("player.tapeSpeed"));
        add (Stage::transitions, I18n::tr ("player.songTransitions"));
        juce::PopupMenu channels, master;
        for (const auto& channel : controller.getConsoleState().channels)
        {
            auto options = consoleMixer.channelResetMenu (channel.id);
            if (! options.containsAnyActiveItems()) continue;
            if (channel.kind == ConsoleChannelKind::master) master = std::move (options);
            else channels.addSubMenu (channel.name, std::move (options));
        }
        if (channels.getNumItems() > 0) resets.addSubMenu (I18n::tr ("player.channelStrips"), std::move (channels));
        if (master.getNumItems() > 0) resets.addSubMenu (I18n::tr ("player.master"), std::move (master));
        add (Stage::levelMatch, I18n::tr ("player.levelMatching"));
        add (Stage::monitor, I18n::tr ("player.dimAndMono"), controller.isMasterDim() ? I18n::tr ("player.turnOffDimAndRestoreFullLevel") : "");
        if (controller.getMonitorMode() == MonitorMode::speakers)
            add (Stage::calibration, I18n::tr ("player.roomCalibrationLabel"), I18n::tr ("player.resetCalibrationForAllSpeakers"));
        else
            add (Stage::calibration, I18n::tr ("player.headphoneEQ"), I18n::tr ("player.resetEQForThisDevice"));
        add (Stage::outputPorts, I18n::tr ("player.outputPorts"), I18n::tr ("player.restoreSequentialOutputMapping"));
        add (Stage::ratePolicy, I18n::tr ("player.useSystemSampleRate"));
        add (Stage::resampling, I18n::tr ("player.resamplingQuality"));
        add (Stage::exclusive, I18n::tr ("player.returnToSharedOutput"));
    }
    add (Stage::volume, I18n::tr ("player.playbackVolume"), I18n::tr ("player.setPlaybackVolumeTo")
         + I18n::decimal (juce::Decibels::gainToDecibels (PlayerViewState {}.volume), 1) + " dB");
    return resets;
}

void MainComponent::requestMix (OutputLayout mix, MonitorMode mode)
{
    if (! supportsMonitorLayout (mix, mode)) mode = controller.afterMixMonitor();
    const auto error = controller.setMixAndMonitor (mix, mode);
    if (error.isNotEmpty()) showStatus (error, true);
    lastSyncedOutputLayout.reset();
    audioSettingsPanel.refresh();
    refreshEffectScopes();
    refreshEffects();
    updateTransportState();
}

SignalPath::Inputs MainComponent::signalInputs (const PlayerViewState& state)
{
    SignalPath::Inputs input (state, controller.getConsoleState());
    input.headphoneEq = controller.getHeadphoneEqualizer();
    input.monitor = controller.spatialMonitor();
    input.spatial = controller.getSpatialSettings();
    input.calibration = controller.getOutputCalibration();
    input.testSignal = controller.getCalibrationTestSignal();
    input.dopDevice = dopDeviceName;
    if (state.liveInputSelected) input.live = controller.getLiveInputStatus();
    return input;
}

void MainComponent::showSignalPath (juce::Component& anchor)
{
    if (restoreStatus == RestoreStatus::loading) return;
    const auto state = controller.getViewState();
    const auto& playlist = controller.getPlaylist();
    auto input = signalInputs (state);
    if (state.liveInputSelected)
    {
        if (controller.getSelectedAudioInputId() == moonwake::live::systemAudioDeviceID)
            if (const auto media = systemNowPlayingService.snapshot(); media->hasMedia())
                input.systemPlayer = media->source;
    }
    else
    {
        const auto playingId = controller.getLoadedTrackId();
        input.track = state.isPlaying && playingId.isNotEmpty() && playingId != state.selectedTrackId
            ? playlist.getTrack (playlist.indexOfId (playingId)) : playlist.getSelectedTrack();
        if (input.track) input.normalizationGain = controller.currentNormalizationGain (*input.track);
        input.sourceEffects = controller.getSourceEffects();
        input.normalization = controller.getLoudnessPreferences();
        const auto transition = controller.getSongTransitionSettings();
        if (transition.mode != SongTransitionMode::gapless)
            input.transition = juce::String (transition.mode == SongTransitionMode::intelligent ? I18n::tr ("player.intelligent") : I18n::tr ("player.crossfade"))
                + I18n::tr ("player.upTo") + I18n::decimal (transition.overlapSeconds, 1) + I18n::tr ("player.s");
    }
    const auto device = controller.getAudioDeviceSettings();
    input.sourceLevels = controller.getSourceMonitor();
    input.monitorPeaks = controller.getMonitorPeaks();
    input.device = &device;
    input.comparison = controller.getLoudnessComparisonStatus();
    input.dim = controller.isMasterDim();
    input.mono = controller.isMasterMonoCheck();
    input.dop = controller.singleTrackDop().progress();
    auto menu = SignalPath::menu (anchor, SignalPath::describe (input), signalResetMenu (anchor));
    appendDopActions (menu, anchor, state, input.track);
    SkinMenu::show (std::move (menu),
        juce::PopupMenu::Options().withTargetComponent (&anchor).withMaximumNumColumns (1),
        [safe = juce::Component::SafePointer<MainComponent> (this)] (int action)
        {
            if (! safe) return;
            if (action == SignalPath::audioSettings) safe->showSettings (SettingsSection::audio);
            if (action == SignalPath::studio)
            {
                if (safe->playerPresentation == PlayerPresentation::mini) safe->restorePresentation();
                safe->setWorkspaceMode (WorkspaceMode::studio);
            }
        });
}

bool MainComponent::keyPressed (const juce::KeyPress& key)
{
    if (key.getModifiers().isCommandDown() && !key.getModifiers().isShiftDown() && !key.getModifiers().isAltDown()
        && (key.getKeyCode() == 'K' || key.getKeyCode() == 'k'))
    {
        showQuickSearch();
        return true;
    }
    if (quickSearch.isVisible())
    {
        if (key == juce::KeyPress::escapeKey) closeQuickSearch();
        else if (key.getModifiers().isCommandDown() && key.getKeyCode() == 'F') quickSearch.panel.focusSearch();
        return key.getKeyCode() != juce::KeyPress::tabKey;
    }
    if (key == juce::KeyPress::F1Key) { showHelp(); return true; }
    if (consoleMixer.isVisible() && speakerRoom.isVisible() && key == juce::KeyPress::escapeKey)
        return speakerRoom.keyPressed (key);
    if (key.getModifiers().isCommandDown() && key.getKeyCode() == ',')
    { showSettings(); return true; }
    revealPlayerControls();
    if (smartPlaylistEditor && smartPlaylistEditor->isVisible()) return false;
    if (key.getModifiers().isCommandDown() && key.getModifiers().isShiftDown()
        && (key.getKeyCode() == 'i' || key.getKeyCode() == 'I'))
    {
        checkSignalPath();
        return true;
    }
    if (playlistTable.hasKeyboardFocus (true)
        && key == juce::KeyPress (juce::KeyPress::F10Key, juce::ModifierKeys::shiftModifier, 0))
        return musicLibraryPanel.showQueueTrackActions (selectedQueueTracks(),
            juce::PopupMenu::Options().withTargetComponent (&playlistTable));
    const auto requestedPresentation = presentationIntent ? presentationIntent() : playerPresentation;
   #if JUCE_MAC
    const auto fullscreenShortcut = key.getModifiers().isCommandDown() && key.getModifiers().isCtrlDown()
        && (key.getKeyCode() == 'f' || key.getKeyCode() == 'F');
   #else
    const auto fullscreenShortcut = key.getKeyCode() == juce::KeyPress::F11Key;
   #endif
    if (fullscreenShortcut)
    {
        requestPresentation (requestedPresentation == PlayerPresentation::immersive
            ? PlayerPresentation::normal : PlayerPresentation::immersive);
        return true;
    }
    if (key.getModifiers().isCommandDown() && key.getModifiers().isShiftDown()
        && (key.getKeyCode() == 'm' || key.getKeyCode() == 'M'))
    {
        if (requestedPresentation == PlayerPresentation::mini) restorePresentation();
        else requestPresentation (PlayerPresentation::mini);
        return true;
    }
    if (key == juce::KeyPress::escapeKey)
    {
        if (visualizerView.isShowing() && visualizerView.restoreGrid()) return true;
        if (effectsBrowserOpen && effectsBrowserCloseButton.isShowing())
        { setEffectsBrowserOpen (false); return true; }
        if (queueOpen && (playlistTable.isShowing() || queueToggleButton.isShowing()))
        { setQueueOpen (false); return true; }
        if (controller.getCalibrationTestSignal().kind != CalibrationTestSignal::Kind::off)
        {
            controller.stopCalibrationTestSignal();
            updateTransportState();
            return true;
        }
        if (requestedPresentation == PlayerPresentation::mini)
        { restorePresentation(); return true; }
        if (settingsDrawerOpen || effectsDrawerOpen)
        {
            closeDrawers();
            applyWorkspaceVisuals();
            resized();
            return true;
        }
        if (requestedPresentation == PlayerPresentation::immersive)
        { requestPresentation (PlayerPresentation::normal); return true; }
        if (activeLayoutState.listeningView != ListeningView::deck && activeSkinLayoutEntry == SkinLayoutEntry::listening)
        { setListeningView (ListeningView::deck); return true; }
        if (const auto* back = skinBindings.find ("library.back"); back && back->isShowing() && back->isEnabled())
        { musicLibraryPanel.goBack(); return true; }
        if (statusLabel.isShowing())
        {
            for (auto* focused = juce::Component::getCurrentlyFocusedComponent();
                 focused != nullptr; focused = focused->getParentComponent())
                if (dynamic_cast<juce::TextEditor*> (focused) != nullptr) return false;
            if (statusFeedback.dismissCurrent())
            {
                updateStatus();
                return true;
            }
        }
    }
    if (! key.getModifiers().isCommandDown() && dynamic_cast<juce::TextEditor*> (juce::Component::getCurrentlyFocusedComponent())) return false;
    if (key == juce::KeyPress::spaceKey)
    {
        if (albumArtwork.displaysTape() && activeLayoutState.systemMediaAvailable)
            systemPlayPauseButton.triggerClick();
        else if (shouldDeferTransportCommands())
            handleRemoteTransportCommand ({ RemoteTransportCommandType::togglePlayPause });
        else
            playPauseButton.triggerClick();
        return true;
    }

    if (key.getModifiers().isCommandDown() && (key.getKeyCode() == 'o' || key.getKeyCode() == 'O'))
    {
        chooseFiles();
        return true;
    }

    if (key.getModifiers().isCommandDown() && (key.getKeyCode() == 'f' || key.getKeyCode() == 'F'))
    {
        if (globalSearch.isShowing()) { globalSearch.focusSearch(); return true; }
        if (onlineMusicPanel.isShowing()) { onlineMusicPanel.focusSearch(); return true; }
        if (! settingsDrawerOpen && ! effectsDrawerOpen && musicLibraryPanel.focusOverviewSearch()) return true;
        if (settingsDrawerOpen && pluginSettingsPanel.filters.search.isShowing())
        {
            pluginSettingsPanel.filters.search.grabKeyboardFocus();
            pluginSettingsPanel.filters.search.selectAll();
            return true;
        }
        if (pluginFilters.search.isShowing())
        {
            pluginFilters.search.grabKeyboardFocus();
            pluginFilters.search.selectAll();
            return true;
        }

        if (! settingsDrawerOpen && librarySearchEditor.isShowing())
        {
            librarySearchEditor.grabKeyboardFocus();
            librarySearchEditor.selectAll();
            return true;
        }

        return false;
    }

    if (key.getKeyCode() == '1')
    {
        setWorkspaceMode (WorkspaceMode::listening);
        return true;
    }

    if (key.getKeyCode() == '2')
    {
        setWorkspaceMode (WorkspaceMode::studio);
        return true;
    }

    return false;
}

void MainComponent::setWorkspaceMode (WorkspaceMode mode)
{
    if (restoreStatus == RestoreStatus::loading) return;
    if (mode == WorkspaceMode::studio && musicLibraryPanel.page() != MusicLibraryPanel::Page::player)
        musicLibraryPanel.showPlayer();
    if (workspaceMode == mode && ! settingsDrawerOpen && ! effectsDrawerOpen)
    {
        applyWorkspaceVisuals();
        return;
    }

    controller.stopCalibrationTestSignal();
    closeDrawers();
    workspaceMode = mode;
    controller.setWorkspaceMode (mode);
    applyWorkspaceVisuals();
    // The new layout attaches the Studio signal path. Populate it before the
    // first paint, even if the language changed while the mixer was hidden.
    resized();
    updateTransportState();
}

void MainComponent::refreshInterfaceText()
{
    refreshPlugins();
    effectPresetControls.selector.setTextWhenNothingSelected (
        activeSkinLayoutEntry == SkinLayoutEntry::effects ? I18n::tr ("player.unsavedCompact") : I18n::tr ("player.unsavedPreset"));
    studioModeButton.setButtonText (I18n::tr ("player.studio"));
    listeningModeButton.setButtonText (I18n::tr ("player.listening"));
    mixLabel.setText (activeSkinLayoutEntry == SkinLayoutEntry::effects ? I18n::tr ("player.mixLayout")
                      : consoleViews.getHeight() >= ConsoleLayout::sideHeader ? I18n::tr ("player.layoutCompact") : I18n::tr ("player.mix"),
                      juce::dontSendNotification);
    for (auto* label : { &outputUnavailableLabel, &visualizerUnavailableLabel })
        label->setText (I18n::tr ("player.unavailableDuringSystemPlayback"), juce::dontSendNotification);
    settingsButton.setButtonText (I18n::tr ("player.settingsLabel"));
    removeTrackButton.setButtonText (I18n::tr ("player.remove"));
    clearPlaylistButton.setButtonText (I18n::tr ("player.clear"));
    clearEffectTailsButton.setButtonText (clearEffectTailsButton.getToggleState() ? I18n::tr ("player.tailsDone") : I18n::tr ("player.clearTails"));
    systemPreviousButton.setButtonText (I18n::tr ("player.previousInSourcePlayer"));
    systemNextButton.setButtonText (I18n::tr ("player.nextInSourcePlayer"));
    systemShuffleButton.setButtonText (I18n::tr ("player.shuffleSourcePlayer"));
    shuffleButton.setButtonText (I18n::tr ("player.shuffle"));
    queueActionsButton.setButtonText (I18n::tr ("player.actions"));
    queueBrowseLibraryButton.setButtonText (I18n::tr ("player.browseLibrary"));
    queueToggleButton.setButtonText (I18n::tr ("player.playQueue"));
    queueOpenButton.setButtonText (I18n::tr ("player.queueCompact"));
    themeAccentCustomButton.setButtonText (I18n::tr ("player.custom"));
    addConsoleChannel.setButtonText (I18n::tr ("player.channel"));
    consoleRacks.setButtonText (I18n::tr ("player.viewCompact"));
    consoleRacks.setTitle (I18n::tr ("player.mixerView"));
    consoleRacks.setTooltip (I18n::tr ("player.mixerRows"));
    artworkActionsButton.setButtonText (I18n::tr ("player.artworkOptions"));
    nowPlayingFavourite.setButtonText (I18n::tr ("player.favourite"));
    miniOptionsButton.setButtonText (I18n::tr ("player.miniPlayerOptions"));
    effectsBrowserOpenButton.setButtonText (I18n::tr ("player.addEffect"));
    effectsBrowserCloseButton.setButtonText (I18n::tr ("player.done"));
    visualizerView.setWindowAction (I18n::tr ("player.analysisWindowsLabel"), I18n::tr ("player.openOrManageAnalysisWindows"), "openWindow",
                                    [this] { showVisualizerWindowsMenu(); });
    nowPlayingEyebrowLabel.setText (I18n::tr ("player.nowPlaying"), juce::dontSendNotification);
    effectsSystemPlaybackLabel.setText (I18n::tr ("player.effectsAreBypassedDuringSystemPlayback"), juce::dontSendNotification);
    statusLabel.setName (I18n::tr ("player.notification"));
    statusLabel.refreshDescription();
    statusActions.setTitle (I18n::tr ("player.closeNotification"));
    statusActions.setTooltip (I18n::tr ("player.closeNotification"));
    volumeLabel.setText (I18n::tr ("player.volume"), juce::dontSendNotification);
    volumeSlider.setName (I18n::tr ("player.volume"));
    volumeSlider.setTitle (volumeSlider.getName());
    volumeSlider.setTooltip (I18n::tr ("player.outputVolume"));
    seekSlider.setName (I18n::tr ("player.playbackPosition"));
    seekSlider.setTitle (seekSlider.getName());
    seekSlider.setTooltip (I18n::tr ("player.seekWithinTheCurrentTrack"));
    liveLevelMeter.setTitle (I18n::tr ("player.liveOutputPeak"));
    outputLayoutBox.setTitle (I18n::tr ("player.mixLayout"));
    mixLabel.setTooltip (I18n::tr ("player.channelLayoutForTheMixerAndMaster"));
    monitorLabel.setTooltip (I18n::tr ("player.chooseHowTheCurrentAudioDeviceReceives"));
    consoleViews.setTitle (I18n::tr ("player.studioViews"));
    playlistTable.setDescription (I18n::tr ("player.pressShiftF10ForSelectedQueueTrack"));
    librarySearchEditor.setName (I18n::tr ("player.searchWorks"));
    librarySearchEditor.setTitle (I18n::tr ("player.searchTitleArtistAlbumFormatOrChannel"));
    librarySearchEditor.setTextToShowWhenEmpty (
        I18n::tr ("player.searchMusic"),
        skinAdapter.findColour (juce::TextEditor::textColourId).withAlpha (0.58f));
    calibrationTitleLabel.setText (I18n::tr ("player.roomCalibration"), juce::dontSendNotification);
    calibrationTitleLabel.setTooltip (I18n::tr ("player.postMasterSpeakerAndRoomAcousticCalibration"));
    pluginFilters.search.setTextToShowWhenEmpty (
        I18n::tr ("player.searchPlugIns"),
        skinAdapter.findColour (juce::TextEditor::textColourId));
    effectScopeLabel.setText (I18n::tr ("player.addTo"), juce::dontSendNotification);
    effectScopeBox.setTitle (I18n::tr ("player.channelsForTheNextEffect"));
    meterModeBox.setTooltip (I18n::tr ("player.meterMenu"));
    meterModeBox.setTitle (I18n::tr ("player.outputView"));
    vuReferenceSlider.setTitle (I18n::tr ("player.vuReferenceLevel"));
    vuReferenceSlider.setDescription (I18n::tr ("player.threePositionsTop18Middle12Bottom"));
    resetMeterButton.setTooltip (I18n::tr ("player.resetMoonwakeLoudnessAndPeakHistoryPlug"));
    previousButton.setButtonText (I18n::tr ("player.prev"));
    playPauseButton.setButtonText (I18n::tr ("player.play"));
    nextButton.setButtonText (I18n::tr ("player.next"));
    moveTrackUpButton.setButtonText (I18n::tr ("player.up"));
    moveTrackDownButton.setButtonText (I18n::tr ("player.down"));
    studioModeButton.setTooltip (I18n::tr ("player.switchTo") + I18n::tr ("player.studio") + " (2)");
    listeningModeButton.setTooltip (I18n::tr ("player.switchTo") + I18n::tr ("player.listening") + " (1)");
    addFilesButton.setButtonText (I18n::tr ("player.music"));
    settingsCloseButton.setButtonText (I18n::tr ("player.close"));
    addFilesButton.setTooltip (I18n::tr ("player.addMusicFilesOrFolders"));
    effectsButton.setTooltip (I18n::tr ("player.openTheEffectsRack"));
    effectsCloseButton.setTooltip (I18n::tr ("player.closeTheEffectsRack"));
    settingsCloseButton.setTooltip (I18n::tr ("player.closeSettings"));
    updateInsertAction();
    clearEffectTailsButton.setTitle (I18n::tr ("player.clearAllEffectTails"));
    clearEffectTailsButton.setTooltip (I18n::tr ("player.clearDelayAndReverbBuffersWithoutChanging"));
    bypassAllEffectsButton.setTitle (I18n::tr ("player.bypassAllInserts"));
    systemSeekSlider.setName (I18n::tr ("player.sourcePlaybackPosition"));
    systemSeekSlider.setTitle (systemSeekSlider.getName());
    systemSeekSlider.setTooltip (I18n::tr ("player.seekInTheSourcePlayer"));
    systemPreviousButton.setTooltip (I18n::tr ("player.previousTrackInTheSourcePlayer"));
    systemNextButton.setTooltip (I18n::tr ("player.nextTrackInTheSourcePlayer"));
    previousButton.setTooltip (I18n::tr ("player.previousTrack"));
    playPauseButton.setTooltip (I18n::tr ("player.play"));
    nextButton.setTooltip (I18n::tr ("player.nextTrack"));
    removeTrackButton.setTooltip (I18n::tr ("player.removeSelectedUpcomingTracks"));
    moveTrackUpButton.setTooltip (I18n::tr ("player.moveTheSelectedTrackUp"));
    moveTrackDownButton.setTooltip (I18n::tr ("player.moveTheSelectedTrackDown"));
    queueOpenButton.setTooltip (I18n::tr ("player.showPlayQueue"));
    queueActionsButton.setTitle (I18n::tr ("player.playQueueActions"));
    queueActionsButton.setTooltip (I18n::tr ("player.playQueueActions"));
    queueBrowseLibraryButton.setTitle (I18n::tr ("player.browseLibrary"));
    addConsoleChannel.setTitle (I18n::tr ("player.addChannel"));
    addConsoleChannel.setTooltip (I18n::tr ("player.addAGroupOrAuxiliaryChannel"));
    effectsChannel.setTitle (I18n::tr ("player.effectsChannel"));
    if (libraryImportService.isRunning())
    {
        addFilesButton.setButtonText (I18n::tr ("player.cancelImport"));
        addFilesButton.setTooltip (I18n::tr ("player.cancelTheCurrentMusicImport"));
    }

    const auto repeat = repeatModeBox.getSelectedId();
    repeatModeBox.changeItemText (1, I18n::tr ("player.repeatOff"));
    repeatModeBox.changeItemText (2, I18n::tr ("player.repeatAll"));
    repeatModeBox.changeItemText (3, I18n::tr ("player.repeatOne"));
    repeatModeBox.setSelectedId (repeat, juce::dontSendNotification);
    const auto meter = meterModeBox.getSelectedId();
    meterModeBox.changeItemText (1, I18n::tr ("player.peak"));
    meterModeBox.changeItemText (3, I18n::tr ("player.loudness"));
    meterModeBox.changeItemText (4, I18n::tr ("player.mixer"));
    meterModeBox.setSelectedId (meter, juce::dontSendNotification);
    auto& header = playlistTable.getHeader();
    header.setColumnName (1, I18n::tr ("player.trackLabel"));
    playlistTable.setMetadataHeading (I18n::tr ("player.artistAlbum"));
    header.setColumnName (3, I18n::tr ("player.time"));
    header.setColumnName (4, I18n::tr ("player.album"));
    if (libraryFilter.query().isEmpty())
        queueCountLabel.setText (workCountText (static_cast<int> (visibleQueue.size())), juce::dontSendNotification);
}

void MainComponent::applyWorkspaceVisuals()
{
    const auto isStudio = workspaceMode == WorkspaceMode::studio;
    studioModeButton.setToggleState (isStudio, juce::dontSendNotification);
    listeningModeButton.setToggleState (! isStudio, juce::dontSendNotification);
    settingsButton.setToggleState (settingsDrawerOpen, juce::dontSendNotification);
    settingsButton.setTooltip (settingsDrawerOpen && ! (skinBindings.find ("player.open") != nullptr && skinBindings.find ("player.open")->isShowing()) ? I18n::tr ("player.closeSettings")
                                                 : I18n::tr ("player.openAudioPlugInAndSkinSettings"));
    effectsButton.setToggleState (effectsDrawerOpen, juce::dontSendNotification);
    juce::String effectsReturnPage;
    switch (musicLibraryPanel.page())
    {
        case MusicLibraryPanel::Page::player: effectsReturnPage = I18n::tr ("player.nowPlaying"); break;
        case MusicLibraryPanel::Page::search: effectsReturnPage = I18n::tr ("help.panel.search"); break;
        case MusicLibraryPanel::Page::home: effectsReturnPage = I18n::tr ("player.home"); break;
        case MusicLibraryPanel::Page::overview: effectsReturnPage = I18n::tr ("player.library"); break;
        case MusicLibraryPanel::Page::online: effectsReturnPage = I18n::tr ("player.online"); break;
        case MusicLibraryPanel::Page::collection:
            effectsReturnPage = libraryCollectionSummary (controller.getLibrary(), controller.getPlaylist(),
                                                          controller.getLibraryCollectionId()).name;
            break;
    }
    effectsCloseButton.setButtonText (I18n::tr ("player.back"));
    effectsCloseButton.setTitle (I18n::format ("player.returnPage", {{ "page", effectsReturnPage }}));
    effectsCloseButton.setTooltip (I18n::format ("player.returnPage", {{ "page", effectsReturnPage }}));
    settingsCloseButton.setButtonText (I18n::tr ("player.back"));
    settingsCloseButton.setTitle (I18n::format ("player.returnPage", {{ "page", effectsReturnPage }}));
    settingsCloseButton.setTooltip (I18n::format ("player.returnPage", {{ "page", effectsReturnPage }}));
    queueTitleLabel.setText (I18n::tr ("player.playQueue"), juce::dontSendNotification);
    effectRackTitleLabel.setText (effectsDrawerOpen ? I18n::tr ("player.effects") : I18n::tr ("player.effectChain"), juce::dontSendNotification);
    settingsTitleLabel.setText (I18n::tr ("player.settingsLabel"), juce::dontSendNotification);
    pluginFilterLabel.setText (I18n::tr ("player.findAPlugIn"), juce::dontSendNotification);
    repaint();
}

void MainComponent::closeDrawers()
{
    effectsDrawerOpen = false;
    settingsDrawerOpen = false;
}

void MainComponent::updateSkinLibraryFeedback (bool revealError)
{
    skinLibraryPanel.updateErrorVisibility();
    auto* inlineError = skinLibraryPanel.inlineErrorControl();
    const auto needsGlobalStatus = settingsDrawerOpen && skinLibraryPanel.libraryControl().isVisible()
                                && inlineError == nullptr;
    const auto skinFailure = needsGlobalStatus && skinLibraryPanel.hasError()
        ? juce::String (skinLibraryPanel.errorSequence()) : juce::String {};
    setStatusError (StatusFeedback::ErrorSource::skinLibrary, skinFailure,
                    skinFailure.isEmpty() ? StatusFeedback::Formatter {}
                                          : [this] { return skinLibraryPanel.errorSummary(); });
    if (revealError && inlineError != nullptr && inlineError->isShowing())
        skinLayoutHost.revealComponent (*inlineError);
}

void MainComponent::showFormattedStatus (StatusFeedback::Formatter describe, bool isError)
{
    if (! describe) return;
    const auto text = describe();
    if (isError)
        statusFeedback.setError (StatusFeedback::ErrorSource::operation, text, StatusFeedback::currentTime(), std::move (describe));
    else
        statusFeedback.showSuccess (text, StatusFeedback::currentTime(), std::move (describe));
    updateStatus();
}

void MainComponent::showExportedFile (const juce::File& output)
{
    showFormattedStatus ([name = output.getFileName()]
    {
        return I18n::format ("player.exported", {{ "file", name }});
    }, false);
}

void MainComponent::showStatus (const juce::String& message, bool isError)
{
    if (isError)
    {
        if (message.isNotEmpty())
            setStatusError (StatusFeedback::ErrorSource::operation, message);
        return;
    }
    statusFeedback.showSuccess (message);
    updateStatus();
}

void MainComponent::setStatusError (StatusFeedback::ErrorSource source, const juce::String& message,
                                    StatusFeedback::Formatter format)
{
    if (statusFeedback.setError (source, message, StatusFeedback::currentTime(), std::move (format)))
        updateStatus();
}

void MainComponent::updateStatusVisibility()
{
    const auto placed = [this] (const juce::Component& control)
    {
        return control.getParentComponent() != nullptr && control.getParentComponent() != this;
    };
    skinLayoutHost.setTransientOpacity (statusLabel, statusOpacity);
    skinLayoutHost.setTransientOpacity (statusActions, statusOpacity);
    statusLabel.setVisible (placed (statusLabel) && (statusShowing || statusFade.isRunning()));
    statusActions.setVisible (placed (statusActions) && statusLabel.isVisible());
    const auto rackBounds = effectRackViewport.getBounds();
    skinLayoutHost.layoutNotification (statusLabel, statusActions, skinAdapter);
    if (effectRackViewport.getBounds() != rackBounds) layoutEffects();

    if (placed (consoleMixer))
    {
        const auto& slot = *consoleMixer.getParentComponent();
        const auto notice = slot.getLocalArea (&statusLabel, statusLabel.getLocalBounds());
        const bool coversContent = statusLabel.isVisible() && notice.getY() == ConsoleLayout::toolbarHeight
            && notice.intersects (slot.getLocalBounds());
        consoleMixer.setContentTop (coversContent ? notice.getBottom() : 0);
    }
}

void MainComponent::updateStatus()
{
    const auto message = I18n::diagnostic (statusFeedback.message());
    const auto showing = message.isNotEmpty();
    if (showing)
    {
        statusLabel.setSeverity (statusFeedback.error() != nullptr);
        statusLabel.setText (message, juce::dontSendNotification);
        statusLabel.repaint();
    }
    const auto wasShowing = std::exchange (statusShowing, showing);
    if (wasShowing == showing)
    {
        updateStatusVisibility();
        return;
    }

    const auto duration = skinAdapter.durationFor (statusLabel, SkinRenderTarget::label, "durations.notice.fade",
                                                  skinAdapter.pageFadeDurationFor (statusLabel, SkinRenderTarget::label));
    if (appliedSkinSession) statusFade.setEasing (appliedSkinSession->motionSetting ("noticeEasing"));
    statusFade.start (statusOpacity, showing ? 1.0f : 0.0f, duration, [this] (float opacity)
    {
        statusOpacity = opacity;
        skinLayoutHost.setTransientOpacity (statusLabel, opacity);
        skinLayoutHost.setTransientOpacity (statusActions, opacity);
    }, [this, showing]
    {
        if (showing)
        {
            statusFeedback.startReading();
            return;
        }
        updateStatusVisibility();
        statusLabel.setText ({}, juce::dontSendNotification);
        statusLabel.clearSeverity();
        statusLabel.setTooltip ({});
    }, [this] { return skinAdapter.reduceMotionFor (statusLabel, SkinRenderTarget::label); });
    updateStatusVisibility();
}

void MainComponent::StatusActionsButton::clicked (const juce::ModifierKeys& mods)
{
    if (mods.isPopupMenu() || mods.isMiddleButtonDown()) return;
    if (owner.statusFeedback.dismissCurrent())
        owner.updateStatus();
}

void MainComponent::mouseUp (const juce::MouseEvent& event)
{
    if (quickSearch.isVisible() || event.originalComponent == &quickSearch || quickSearch.isParentOf (event.originalComponent)) return;
    if (event.originalComponent == &statusActions) return;
    if (event.originalComponent == &statusLabel)
    {
        if (event.mods.isLeftButtonDown() && ! event.mods.isPopupMenu()
            && event.mouseWasClicked())
            copyStatusText (statusLabel.getText());
        return;
    }
    if (queueOpen && dismissQueueOnRelease && event.mouseWasClicked() && skinLayoutHost.queueDrawer() != nullptr
        && ! isQueueTarget (event.originalComponent))
        setQueueOpen (false);
}

void MainComponent::timerCallback (int timerID)
{
    if (timerID == 3)
    {
        stopTimer (3);
        clearEffectTailsButton.setToggleState (false, juce::dontSendNotification);
        clearEffectTailsButton.setButtonText (I18n::tr ("player.clearTails"));
        return;
    }
    if (timerID == 2)
    {
        visualizerView.refreshVisibility();
        visualizerWindows.refreshVisibility();
        const auto focusedPresentation = playerPresentation == PlayerPresentation::immersive
            && activeSkinLayoutEntry == SkinLayoutEntry::immersive && workspaceMode == WorkspaceMode::listening
            && activeLayoutState.listeningView != ListeningView::deck;
        if (focusedPresentation)
        {
            if (queueOpen && ! playlistTable.isShowing()) setQueueOpen (false);
            if (effectsBrowserOpen && ! effectsBrowserCloseButton.isShowing()) setEffectsBrowserOpen (false);
        }
        const auto canHide = focusedPresentation && ! visualizerView.hasKeyboardFocus (true) && ! visualizerTools.hasKeyboardFocus (true) && ! queueOpen && ! effectsBrowserOpen
            && canChangePresentation() && ! seekGestureInProgress && ! systemSeekGestureInProgress
            && ! juce::ModifierKeys::getCurrentModifiersRealtime().isAnyMouseButtonDown();
        if (canHide && controlsVisible && juce::Time::getMillisecondCounterHiRes() - lastPlayerInteraction > 4000)
        {
            controlsVisible = false;
            resized();
            grabKeyboardFocus();
        }
        if (controller.isPlaying())
        {
            if (! controller.isLiveInputSelected() && dopTrackId.isEmpty() && restoreStatus != RestoreStatus::loading)
            {
                const auto display = controller.displayPlayback();
                if (display.track() && display.track()->id != contentTrackId)
                    updateTransportState();
                else if (display.incoming || (albumArtwork.isShowing() && activeLayoutState.artworkStyle != ArtworkStyle::cover))
                    updateDeckClock (display);
            }
            if (playlistTable.isShowing() && ! skinAdapter.reduceMotionFor (playlistTable, SkinRenderTarget::table))
                repaintPlaybackIndicators();
            musicLibraryPanel.repaintPlaybackIndicators();
        }
        updateLyricsPlayback();
        updateDailyListening();
        const bool showConsole = consoleMixer.isShowing();
        const auto showLiveMeter = activeLayoutState.liveInput && liveLevelMeter.isShowing();
        const auto showTape = albumArtwork.displaysTape();
        if (showConsole || outputStage.isShowing() || outputMixer.isShowing() || showLiveMeter || showTape)
        {
            const auto readings = controller.getOutputMeterReadings();
            if (showTape)
            {
                const auto gain = juce::Decibels::decibelsToGain (-static_cast<float> (controller.getVuReferenceDb()));
                albumArtwork.setTapeLevels (readings.available ? readings.vu[0] * gain : 0.0f,
                                            readings.available && readings.channels > 1 ? readings.vu[1] * gain : 0.0f);
            }
            if (showConsole)
            {
                consoleMixer.refreshMeters();
                consoleMixer.masterMeter().setMeterReadings (readings);
                if (speakerRoom.isVisible()) speakerRoom.refreshMeters();
            }
            if (outputStage.isShowing()) outputStage.setMeterReadings (readings);
            if (outputMixer.isShowing()) outputMixer.setPeaks (readings.samplePeak);
            if (showLiveMeter)
            {
                const auto reduced = skinAdapter.reduceMotionFor (liveLevelMeter, SkinRenderTarget::outputStage);
                float peak = 0.0f;
                for (const auto value : readings.samplePeak) peak = juce::jmax (peak, value);
                const auto target = liveProcessing && ! reduced ? peak : 0.0f;
                liveSignalLevel = reduced ? 0.0f : liveSignalLevel + 0.25f * (target - liveSignalLevel);
                if (liveSignalLevel < 0.0001f) liveSignalLevel = 0.0f;
                std::array<float, maximumOutputChannels> levels {};
                levels[0] = juce::jlimit (0.0f, 1.0f, liveSignalLevel);
                liveLevelMeter.setState (liveOutputLayout, workspaceMode, liveProcessing,
                    {}, {}, liveOutputChannels, levels);
            }
        }
        return;
    }

    if (appliedSkinSession && appliedSkinSession->refreshMotionPreference())
        repaint();

    if (statusShowing && ! statusLabel.isMouseOver() && ! statusActions.isMouseOver()
        && statusFeedback.expire (StatusFeedback::currentTime(), statusLabel.lineCount(), statusFade.isRunning()))
        updateStatus();

    if (restoreStatus == RestoreStatus::loading)
        return;

    bool preparationFailed = false;
    const auto playbackChanged = controller.synchronizePlayback (true, &preparationFailed);
    const auto readFailed = controller.handlePlaybackReadError();
    if (playbackChanged || readFailed)
        refreshPlaylist();
    if (auto skipped = controller.takeQueueSkipNotice())
        setStatusError (StatusFeedback::ErrorSource::queueSkip, {}, std::move (skipped));
    else if ((preparationFailed || readFailed) && controller.remotePlaybackErrorText().isEmpty())
    {
        if (readFailed && ! controller.isSystemPlaybackActive())
            showFormattedStatus ([detail = controller.getLastStatusMessage()]
            {
                return I18n::tr ("player.couldNotReadAnAudioFile") + I18n::mediaError (detail);
            }, true);
        else
            showStatus (controller.getLastStatusMessage(), true);
    }
    if (const auto error = controller.takeAudioOutputError(); error.isNotEmpty())
        showStatus (error, true);

    controller.checkpointPlaybackPosition();
    pluginSettingsPanel.refreshScanState();

    if (settingsDrawerOpen)
    {
        const auto next = layoutState();
        if (next.settingsTaskActive != activeLayoutState.settingsTaskActive || next.customAccent != activeLayoutState.customAccent
            || next.skinError != activeLayoutState.skinError || next.releaseNotesAvailable != activeLayoutState.releaseNotesAvailable)
            resized();
    }

    refreshChangedEffects();

    const auto nowSeconds = juce::Time::getMillisecondCounterHiRes() / 1000.0;
    if (restoreStatus == RestoreStatus::ready)
    {
        if (nowSeconds >= nextDirectoryScanAt && ! musicDirectoryScanService.isRunning())
        {
            nextDirectoryScanAt = nowSeconds + 60.0;
            requestMusicDirectoryScan (true);
        }
        startMusicDirectoryScan();
        const auto minute = juce::Time::currentTimeMillis() / 60000;
        if (minute != smartPlaylistRefreshMinute)
        {
            smartPlaylistRefreshMinute = minute;
            const auto& saved = controller.getLibrary().getPlaylists();
            if (std::any_of (saved.begin(), saved.end(), [] (const auto& item) { return item.smartRules.has_value(); }))
                musicLibraryPanel.refresh();
            if (smartPlaylistEditor && smartPlaylistEditor->isVisible())
                smartPlaylistEditor->refreshPreview();
        }
    }
    const auto revision = controller.getStateRevision();
    if (restoreStatus == RestoreStatus::ready
        && autoSaveScheduler.observe (revision, nowSeconds))
    {
        PlayerAppState snapshot;
        juce::String captureError;
        if (! controller.captureStateSnapshot (snapshot, captureError))
        {
            handleAutoSaveCompletion (revision, false, captureError);
        }
        else
        {
            const juce::Component::SafePointer<MainComponent> safeThis (this);
            const auto artworkReferences = controller.retainArtworkForStateSave (snapshot);
            if (! stateSaveService.start (
                    std::move (snapshot), getStateFile(),
                    [safeThis, revision, artworkReferences] (bool saved,
                                          juce::String errorMessage)
                    {
                        if (safeThis != nullptr)
                        {
                            if (saved) safeThis->controller.acknowledgeSavedArtwork (artworkReferences);
                            safeThis->handleAutoSaveCompletion (revision, saved, errorMessage);
                        }
                    }))
            {
                handleAutoSaveCompletion (
                    revision, false,
                    I18n::tr ("player.theBackgroundStateWriterWasUnavailable"));
            }
        }
    }

    updateTransportState();
}

void MainComponent::handleAutoSaveCompletion (
    uint64_t revision,
    bool saved,
    const juce::String& errorMessage)
{
    const auto completedAtSeconds =
        juce::Time::getMillisecondCounterHiRes() / 1000.0;
    autoSaveScheduler.acknowledge (revision, completedAtSeconds, saved);
    if (saved)
    {
        setStatusError (StatusFeedback::ErrorSource::autoSave, {});
        return;
    }

    const auto describeFailure = [reason = errorMessage]
    {
        const auto detail = reason.isNotEmpty() ? I18n::sessionDiagnostic (reason) : I18n::tr ("player.unknownWriteError");
        return I18n::tr ("player.couldNotAutosaveMoonwakeState") + detail;
    };
    if (statusFeedback.setError (StatusFeedback::ErrorSource::autoSave, errorMessage, completedAtSeconds, describeFailure))
        updateStatus();
}

int MainComponent::getNumRows()
{
    return libraryFilter.visibleCount();
}

void MainComponent::paintRowBackground (juce::Graphics& graphics,
                                        int rowNumber,
                                        int width,
                                        int height,
                                        bool rowIsSelected)
{
    const auto* entry = queueEntryAtRow (rowNumber);
    const auto* track = entry != nullptr ? &entry->track : nullptr;
    if (track == nullptr)
        return;

    auto duration = juce::String ("--");
    if (track->durationSeconds > 0.0)
    {
        const auto totalSeconds = juce::jmax (
            0, static_cast<int> (std::round (track->durationSeconds)));
        duration = juce::String (totalSeconds / 60) + ":"
                 + juce::String (totalSeconds % 60).paddedLeft ('0', 2);
    }
    const auto dimmed = entry->failed && ! rowIsSelected && rowNumber != hoveredQueueRow;
    if (dimmed)
        graphics.beginTransparencyLayer (skinAdapter.metricTokenFor (playlistTable, SkinRenderTarget::table,
                                                                    "metrics.disabledTextOpacity", 0.55f));
    skinAdapter.drawListBoxRow (
        graphics, playlistTable, rowNumber, width, height,
        rowIsSelected,
        track->title,
        controller.musicSources().locationDescription (*track),
        duration, playlistTable.rowGeometry (height),
        rowNumber == hoveredQueueRow, false, ! entry->failed || track->available, track->artist, track->album,
        entry->current && ! controller.isLiveInputSelected(), controller.getLibrary().isFavourite (track->libraryId), 0,
        controller.isPlaying(), controller.getCurrentPositionSeconds());
    if (dimmed) graphics.endTransparencyLayer();
}

void MainComponent::paintCell (juce::Graphics&, int, int, int, int, bool)
{
    // The table renderer paints the complete row, including every cell, in
    // paintRowBackground so composite slot styling stays atomic.
}

juce::String MainComponent::getCellTooltip (int rowNumber, int)
{
    const auto* entry = queueEntryAtRow (rowNumber);
    const auto* track = entry != nullptr ? &entry->track : nullptr;
    if (track == nullptr)
        return {};
    juce::StringArray lines { track->title, track->artist, track->album, controller.musicSources().locationDescription (*track) };
    if (entry->failed) lines.add (I18n::tr ("player.queueSkippedRetry"));
    lines.removeEmptyStrings();
    lines.removeDuplicates (false);
    return lines.joinIntoString ("\n");
}

void MainComponent::selectedRowsChanged (int lastRowSelected)
{
    if (refreshingPlaylist) return;
    selectedQueueKeys.clear();
    const auto selected = playlistTable.getSelectedRows();
    for (int i = 0; i < selected.size(); ++i)
        if (const auto* entry = queueEntryAtRow (selected[i])) selectedQueueKeys.add (entry->key);
    if (const auto* entry = queueEntryAtRow (lastRowSelected)) selectedQueueAnchorKey = entry->key;
    else selectedQueueAnchorKey.clear();
    // JUCE still dispatches the clicked column on this row after selection returns.
    updateQueueSelectionActions();
}

void MainComponent::updateQueueSelectionActions()
{
    const auto selected = playlistTable.getSelectedRows();
    bool removable = false;
    for (int i = 0; i < selected.size(); ++i)
        if (const auto* entry = queueEntryAtRow (selected[i]); entry && entry->track.id != controller.getLoadedTrackId())
        {
            removable = true;
            break;
        }
    removeTrackButton.setEnabled (removable);
    moveTrackUpButton.setEnabled (canMoveQueueSelection (-1));
    moveTrackDownButton.setEnabled (canMoveQueueSelection (1));
}

std::vector<TrackItem> MainComponent::selectedQueueTracks() const
{
    std::vector<TrackItem> tracks;
    const auto selected = playlistTable.getSelectedRows();
    for (int i = 0; i < selected.size(); ++i)
        if (const auto* entry = queueEntryAtRow (selected[i])) tracks.push_back (entry->track);
    return tracks;
}

void MainComponent::removeQueueSelection()
{
    std::vector<juce::String> ids;
    const auto selected = playlistTable.getSelectedRows();
    for (int i = 0; i < selected.size(); ++i)
        if (const auto* entry = queueEntryAtRow (selected[i])) ids.push_back (entry->track.id);
    if (ids.empty()) return;
    if (! controller.removeUpcomingQueueEntries (ids)) showStatus (controller.getLastStatusMessage(), true);
    refreshPlaylist();
    updateTransportState();
}

void MainComponent::deleteKeyPressed (int) { removeQueueSelection(); }

void MainComponent::cellClicked (int row, int, const juce::MouseEvent& event)
{
    if (! event.mods.isPopupMenu() || queueEntryAtRow (row) == nullptr) return;
    if (! playlistTable.isRowSelected (row)) playlistTable.selectRow (row);
    musicLibraryPanel.showQueueTrackActions (selectedQueueTracks(),
        juce::PopupMenu::Options().withTargetComponent (&playlistTable).withMousePosition());
}

void MainComponent::cellDoubleClicked (int row, int, const juce::MouseEvent& event)
{
    if (! event.mods.isPopupMenu()) playQueueRow (row);
}

void MainComponent::returnKeyPressed (int row) { playQueueRow (row); }

const PlaybackQueueEntry* MainComponent::queueEntryAtRow (int row) const
{
    const auto index = libraryFilter.playlistIndexForRow (row);
    return juce::isPositiveAndBelow (index, visibleQueue.size()) ? &visibleQueue[static_cast<size_t> (index)] : nullptr;
}

int MainComponent::queueSourceIndex (int row) const
{
    const auto* entry = queueEntryAtRow (row);
    return entry != nullptr ? controller.getPlaylist().indexOfId (entry->track.id) : -1;
}

bool MainComponent::canMoveQueueSelection (int direction) const
{
    if (playlistTable.getNumSelectedRows() != 1) return false;
    const auto row = playlistTable.getSelectedRow();
    const auto* from = queueEntryAtRow (row);
    const auto* to = queueEntryAtRow (row + direction);
    return from != nullptr && to != nullptr && ! from->current && ! to->current
        && ! controller.getPlaylist().isShuffleEnabled()
        && controller.getPlaylist().getRepeatMode() == RepeatMode::off && libraryFilter.query().isEmpty();
}

void MainComponent::playQueueRow (int row)
{
    if (const auto* entry = queueEntryAtRow (row); entry && entry->failed)
        setStatusError (StatusFeedback::ErrorSource::queueSkip, {});
    const auto index = queueSourceIndex (row);
    if (! controller.selectTrack (index, true))
        showStatus (controller.getLastStatusMessage(), true);
    refreshPlaylist();
    updateTransportState();
}

void MainComponent::chooseFiles()
{
    fileChooser = std::make_unique<juce::FileChooser> (I18n::tr ("player.addMusicFilesOrFolders"),
                                                       juce::File{},
                                                       LibraryImportService::audioFileWildcard() + ";" + PlaylistFile::importWildcard());

    fileChooser->launchAsync (juce::FileBrowserComponent::openMode
                                  | juce::FileBrowserComponent::canSelectFiles
                                  | juce::FileBrowserComponent::canSelectDirectories
                                  | juce::FileBrowserComponent::canSelectMultipleItems,
                              [safeThis = juce::Component::SafePointer<MainComponent> (this)]
                              (const juce::FileChooser& chooser)
                              {
                                  if (safeThis == nullptr)
                                      return;

                                  juce::Array<juce::File> files;
                                  for (const auto& url : chooser.getURLResults())
                                      if (url.isLocalFile())
                                          files.add (url.getLocalFile());

                                  safeThis->startLibraryImport (std::move (files));
                              });
}

void MainComponent::importFilesAndFolders (const juce::Array<juce::File>& files)
{
   #if JUCE_MAC && MOONWAKE_OBJECT_AUDIO
    if (files.size() == 1 && files.getFirst().hasFileExtension ("mkv;mp4;mov") && files.getFirst().existsAsFile())
        return startLibraryImport (files, LibraryImportService::InputPurpose::playback);
   #endif
    startLibraryImport (files);
}

bool MainComponent::isInterestedInFileDrag (const juce::StringArray& files)
{
    for (const auto& path : files)
    {
        const juce::File file (path);
        if (file.isDirectory() || LibraryImportService::isSupportedAudioFile (file) || PlaylistFile::supports (file))
            return true;
    }
    return false;
}

void MainComponent::filesDropped (const juce::StringArray& paths, int x, int y)
{
    juce::Array<juce::File> files;
    for (const auto& path : paths)
        files.add (juce::File (path));
    const auto* target = getComponentAt (x, y);
    const auto collection = controller.getLibraryCollectionId();
    const auto collectionDrop = musicLibraryPanel.isActive() && musicLibraryPanel.page() == MusicLibraryPanel::Page::collection
        && (collection == "favourites" || collection.startsWith ("playlist:"));
    bool play = ! collectionDrop || isQueueTarget (target);
    for (auto* component = target; ! play && component != nullptr; component = component->getParentComponent())
    {
        const auto id = component->getProperties()[SkinComponentBindings::componentIdProperty].toString();
        play = id.startsWith ("transport.") || id.startsWith ("nowPlaying.");
    }
    startLibraryImport (std::move (files), play ? LibraryImportService::InputPurpose::playback
                                               : LibraryImportService::InputPurpose::library);
}

#if JUCE_MAC && MOONWAKE_DISTRIBUTION_APPSTORE
void MainComponent::rememberFileAccess (const juce::File& file)
{
    if (auto result = libraryFileAccess.remember ({ file }); result.failed())
        showStatus (result.getErrorMessage(), true);
}
#endif

void MainComponent::chooseMusicDirectory()
{
    fileChooser = std::make_unique<juce::FileChooser> (
        I18n::tr ("player.addAMusicFolder"), juce::File::getSpecialLocation (juce::File::userMusicDirectory), juce::String {});
    const auto safe = juce::Component::SafePointer<MainComponent> (this);
    fileChooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories,
        [safe] (const juce::FileChooser& chooser)
        {
            if (safe == nullptr || chooser.getResult() == juce::File()) return;
            if (safe->controller.addMusicDirectory (chooser.getResult()).isEmpty())
                safe->showStatus (safe->controller.getLastStatusMessage(), true);
            else
            {
               #if JUCE_MAC && MOONWAKE_DISTRIBUTION_APPSTORE
                safe->rememberFileAccess (chooser.getResult());
               #endif
                safe->musicDirectoriesChanged (true);
            }
        });
}

void MainComponent::musicDirectoriesChanged (bool scanNow)
{
    musicDirectoryScanService.cancel();
    pendingMusicDirectoryScan.reset();
    nextDirectoryScanAt = juce::Time::getMillisecondCounterHiRes() / 1000.0 + 60.0;
    musicDirectoriesPanel.refresh (controller.getMusicDirectories());
    musicLibraryPanel.refresh();
    musicDirectoriesPanel.setScanStatusProvider (musicDirectoryScanService.isRunning(), controller.getMusicDirectoryStatus());
    if (scanNow) requestMusicDirectoryScan (true);
}

void MainComponent::requestMusicDirectoryScan (bool automaticOnly)
{
    if (! pendingMusicDirectoryScan || ! automaticOnly) pendingMusicDirectoryScan = automaticOnly;
    startMusicDirectoryScan();
}

void MainComponent::startMusicDirectoryScan()
{
    if (! pendingMusicDirectoryScan || restoreStatus != RestoreStatus::ready
        || musicDirectoryScanService.isRunning() || libraryImportService.isRunning()
        || ! pendingLibraryImports.empty()) return;
    const auto automaticOnly = *pendingMusicDirectoryScan;
    pendingMusicDirectoryScan.reset();
    const auto configuration = controller.getMusicDirectories();
    auto directories = configuration;
    if (automaticOnly) std::erase_if (directories, [] (const auto& directory) { return ! directory.automatic; });
    if (directories.empty()) return;
    activeDirectoryScanAutomatic = automaticOnly;
    nextDirectoryScanAt = juce::Time::getMillisecondCounterHiRes() / 1000.0 + 60.0;
    const auto safe = juce::Component::SafePointer<MainComponent> (this);
    const auto artworkRoot = ProductPaths::artworkCacheRoot();
    const auto started = musicDirectoryScanService.start (configuration, controller.getLibrary().getTracks(),
        [safe] (const MusicDirectoryScanProgress& progress)
        {
            if (safe == nullptr) return;
            safe->musicDirectoriesPanel.setScanStatusProvider (true, [progress]
            {
                return progress.stage == LibraryImportProgress::Stage::discovering
                    ? I18n::tr ("player.checkingMusicFolders")
                    : I18n::tr ("player.reading") + juce::String (progress.processed) + " / " + juce::String (progress.total)
                        + "  " + progress.currentFile;
            });
        },
        [safe, configuration, automaticOnly, artworkRoot] (MusicDirectoryScanResult result) mutable
        {
            if (safe == nullptr)
            {
                MusicDirectoryScanService::discardPreparedArtwork (result, artworkRoot);
                return;
            }
            const auto cancelled = result.cancelled;
            const auto stale = configuration != safe->controller.getMusicDirectories();
            const auto hasErrors = ! result.errors.isEmpty() || ! result.artworkWarnings.isEmpty();
            std::function<juce::String()> message;
            if (cancelled || stale)
            {
                MusicDirectoryScanService::discardPreparedArtwork (result, artworkRoot);
                if (stale) message = safe->controller.getMusicDirectoryStatus();
                if (! message) message = [] { return I18n::tr ("player.musicFolderScanCancelled"); };
            }
            else
            {
                const auto ok = safe->controller.applyMusicDirectoryScan (std::move (result));
                message = safe->controller.getMusicDirectoryStatus();
                safe->refreshPlaylist();
                safe->updateTransportState();
                if (! automaticOnly && (! ok || hasErrors)) safe->showFormattedStatus (message, true);
            }
            safe->musicDirectoriesPanel.refresh (safe->controller.getMusicDirectories());
            safe->musicDirectoriesPanel.setScanStatusProvider (false, std::move (message));
            safe->nextDirectoryScanAt = juce::Time::getMillisecondCounterHiRes() / 1000.0 + 60.0;
            juce::MessageManager::callAsync ([safe]
            {
                if (safe == nullptr) return;
                safe->startLibraryImport ({});
                safe->startMusicDirectoryScan();
            });
        }, automaticOnly);
    musicDirectoriesPanel.setScanStatusProvider (started, [started]
    {
        return started ? I18n::tr ("player.checkingMusicFolders") : I18n::tr ("player.couldNotStartTheMusicFolderScan");
    });
}

void MainComponent::showSmartPlaylistEditor (const juce::String& id)
{
    SmartPlaylistRules draft;
    draft.rules.push_back ({ SmartPlaylistField::genre, SmartPlaylistOperator::contains, {} });
    juce::String initialName;
    if (id.isNotEmpty())
    {
        const auto* saved = controller.getLibrary().getPlaylist (id);
        if (saved == nullptr || ! saved->smartRules) return;
        initialName = saved->name;
        draft = *saved->smartRules;
    }
    const auto safe = juce::Component::SafePointer<MainComponent> (this);
    smartPlaylistEditor->show (*this, initialName, std::move (draft),
        [safe] (const SmartPlaylistRules& rules)
        {
            if (safe == nullptr) return 0;
            const auto now = juce::Time::currentTimeMillis();
            const auto& library = safe->controller.getLibrary();
            return static_cast<int> (std::count_if (library.getTracks().begin(), library.getTracks().end(),
                [&] (const auto& track) { return matchesSmartPlaylistRules (rules, track, library.isFavourite (track.id), now); }));
        },
        [safe, id] (const juce::String& name, const SmartPlaylistRules& rules)
        {
            if (safe == nullptr) return juce::Result::fail (I18n::tr ("player.theLibraryIsNoLongerAvailable"));
            auto destination = id;
            if (id.isEmpty()) destination = safe->controller.createSmartPlaylist (name, rules);
            else if (! safe->controller.updateSmartPlaylist (id, name, rules))
                return juce::Result::fail (safe->controller.getLastStatusMessage());
            if (destination.isEmpty()) return juce::Result::fail (safe->controller.getLastStatusMessage());
            juce::MessageManager::callAsync ([safe, destination]
            {
                if (safe == nullptr) return;
                safe->refreshPlaylist();
                safe->musicLibraryPanel.selectCollection ("playlist:" + destination);
            });
            return juce::Result::ok();
        });
}

void MainComponent::startLibraryImport (juce::Array<juce::File> files, LibraryImportService::InputPurpose purpose)
{
    const bool hasNewFiles = ! files.isEmpty();
    if (hasNewFiles && purpose == LibraryImportService::InputPurpose::playback)
        pendingLibraryImports.push_back ({ std::move (files), {}, "queue", {}, purpose });
    else if (hasNewFiles)
    {
        const auto target = listeningHome.isShowing() ? juce::String ("all")
            : ! musicLibraryPanel.isActive() ? juce::String ("queue")
            : musicLibraryPanel.page() == MusicLibraryPanel::Page::overview ? juce::String ("all")
            : controller.getLibraryCollectionId();
        juce::Array<juce::File> audioFiles, playlists;
        for (const auto& file : files)
            if (PlaylistFile::supports (file) && ! file.isDirectory()) playlists.add (file);
            else audioFiles.add (file);
        if (! audioFiles.isEmpty()) pendingLibraryImports.push_back ({ std::move (audioFiles), {}, target, {} });
        for (const auto& playlist : playlists)
            pendingLibraryImports.push_back ({ {}, playlist, target, {} });
    }
    if (hasNewFiles && musicDirectoryScanService.isRunning())
    {
        musicDirectoryScanService.cancel();
        if (! pendingMusicDirectoryScan) pendingMusicDirectoryScan = activeDirectoryScanAutomatic;
    }
    if (pendingLibraryImports.empty() || playlistReview || restoreStatus == RestoreStatus::loading
        || libraryImportService.isRunning() || musicDirectoryScanService.isRunning()) return;

    auto request = std::move (pendingLibraryImports.front());
    pendingLibraryImports.erase (pendingLibraryImports.begin());
    const auto safeThis = juce::Component::SafePointer<MainComponent> (this);
    const auto progress = [safeThis] (const LibraryImportProgress& state)
    {
        if (safeThis == nullptr) return;
        safeThis->addFilesButton.setTooltip (state.stage == LibraryImportProgress::Stage::discovering
            ? I18n::tr ("player.discoveringMusic") : I18n::tr ("player.reading") + juce::String (state.processed)
                + " / " + juce::String (state.total) + "  " + state.currentFile);
    };
    const auto finish = [safeThis, request] (LibraryImportResult result)
    {
        if (safeThis == nullptr) return;
        if (safeThis->playlistReview)
        {
            safeThis->playlistReview.reset();
            if (result.cancelled) safeThis->libraryImportService.discardPlaylistReview (result);
            else result.applyPlaylistChoices();
        }
        if (! result.cancelled && result.error.isNotEmpty()) safeThis->showStatus (result.error, true);
        else if (! result.cancelled)
        {
            juce::String message;
            bool error = false;
            if (request.relocateTrackId.isNotEmpty())
            {
                const auto succeeded = ! result.tracks.empty()
                    && safeThis->controller.relocateLibraryTrack (request.relocateTrackId, std::move (result.tracks.front()));
                error = ! succeeded;
                if (error) message = I18n::tr ("player.couldNotUseTheReplacementAudioFile");
            }
            else if (request.purpose == LibraryImportService::InputPurpose::playback
                     || (request.collectionId == "queue" && request.files.size() == 1
                         && result.tracks.size() == 1 && result.tracks.front().track.hasVideo
                         && result.tracks.front().track.file == request.files.getFirst()))
            {
                error = ! safeThis->controller.playDroppedTracks (std::move (result.tracks), &message);
                if (error) message = safeThis->controller.getLastStatusMessage();
            }
            else if (result.playlistImport)
            {
                juce::String firstPlaylistId;
                if (result.playlistGroups.empty())
                    firstPlaylistId = safeThis->controller.importPreparedPlaylist (result.playlistName, std::move (result.tracks), &message);
                else
                {
                    std::vector<PlayerController::PreparedPlaylist> playlists;
                    playlists.reserve (result.playlistGroups.size());
                    for (auto& group : result.playlistGroups)
                    {
                        const auto first = result.tracks.begin() + static_cast<std::ptrdiff_t> (group.firstEntry);
                        const auto end = first + static_cast<std::ptrdiff_t> (group.count);
                        playlists.push_back ({ std::move (group.name), { std::make_move_iterator (first), std::make_move_iterator (end) } });
                    }
                    firstPlaylistId = safeThis->controller.importPreparedPlaylists (std::move (playlists), &message);
                }
                error = firstPlaylistId.isEmpty();
                if (error) message = safeThis->controller.getLastStatusMessage();
                if (! error && safeThis->musicLibraryPanel.isActive()
                    && safeThis->musicLibraryPanel.page() == MusicLibraryPanel::Page::collection
                    && safeThis->controller.getLibraryCollectionId() == request.collectionId)
                    safeThis->musicLibraryPanel.selectCollection ("playlist:" + firstPlaylistId);
            }
            else safeThis->controller.importPreparedTracks (std::move (result.tracks), request.collectionId, &message);
            for (const auto* warnings : { &result.skippedPaths, &result.artworkWarnings })
                for (const auto& warning : *warnings)
                    message += " " + I18n::libraryDiagnostic (warning);
            for (const auto& warning : result.playlistWarnings)
                message += " " + I18n::playlistDiagnostic (warning);
            if (message.isNotEmpty()) safeThis->showStatus (message.trim(), true);
            else if (result.playlistImport && ! error)
                safeThis->showStatus (safeThis->controller.getLastStatusMessage(), false);
            safeThis->refreshPlaylist();
            safeThis->updateTransportState();
        }
        safeThis->dispatchQueuedTransportCommands();
        juce::MessageManager::callAsync ([safeThis]
        {
            if (safeThis == nullptr) return;
            safeThis->startLibraryImport ({});
            safeThis->dispatchQueuedTransportCommands();
        });
    };
    const auto completion = [safeThis, finish] (LibraryImportResult result)
    {
        if (safeThis == nullptr) return;
        safeThis->setLibraryImportRunning (false);
        if (result.reviewRows.empty()) finish (std::move (result));
        else safeThis->playlistReview = showPlaylistImportReview (*safeThis, safeThis->skinAdapter, std::move (result), finish);
    };
    std::vector<TrackItem> playlistLibrary;
    if (PlaylistFile::usesLibraryMetadata (request.playlistFile)
        || std::any_of (request.files.begin(), request.files.end(), PlaylistFile::usesLibraryMetadata))
        playlistLibrary = controller.getLibrary().getTracks();
    const auto started = request.playlistFile != juce::File()
        ? libraryImportService.startPlaylist (request.playlistFile, progress, completion, std::move (playlistLibrary))
        : libraryImportService.start (request.files, progress, completion, request.purpose, std::move (playlistLibrary));
    if (! started)
    {
        setLibraryImportRunning (false);
        showStatus (I18n::tr ("player.couldNotStartTheMusicImport"), true);
        dispatchQueuedTransportCommands();
    }
    else
    {
        setLibraryImportRunning (true);
        updateTransportState();
    }
}

void MainComponent::choosePlaylistImport()
{
    fileChooser = std::make_unique<juce::FileChooser> (I18n::tr ("player.importPlaylist"), juce::File{}, PlaylistFile::importWildcard());
    fileChooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles
        | juce::FileBrowserComponent::canSelectMultipleItems,
        [safeThis = juce::Component::SafePointer<MainComponent> (this)] (const juce::FileChooser& chooser)
        {
            if (safeThis == nullptr) return;
            juce::Array<juce::File> files;
            for (const auto& url : chooser.getURLResults()) if (url.isLocalFile()) files.add (url.getLocalFile());
            safeThis->startLibraryImport (std::move (files));
        });
}

void MainComponent::choosePlaylistExport (std::vector<TrackItem> exportTracks, int format)
{
    if (format == 0)
    {
        const auto localOnly = std::all_of (exportTracks.begin(), exportTracks.end(), [] (const auto& track)
            { return ! track.source.isRemote() && ! track.cueRange && track.file != juce::File(); });
        juce::PopupMenu menu;
        menu.addItem (1, I18n::tr ("player.m3u8LocalFiles"), localOnly);
        menu.addItem (2, I18n::tr ("player.csvTitleArtistAlbum"));
        menu.addItem (3, I18n::tr ("player.txtTabSeparatedMetadata"));
        SkinMenu::show (std::move (menu), juce::PopupMenu::Options().withTargetComponent (this).withMousePosition(),
            [safe = juce::Component::SafePointer<MainComponent> (this), tracks = std::move (exportTracks)] (int choice) mutable
            {
                if (safe && choice > 0) safe->choosePlaylistExport (std::move (tracks), choice);
            });
        return;
    }
    const juce::String extension = format == 1 ? ".m3u8" : format == 2 ? ".csv" : ".txt";
    fileChooser = std::make_unique<juce::FileChooser> (I18n::tr ("player.exportPlaylist"), juce::File{}, "*" + extension);
    fileChooser->launchAsync (juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles
        | juce::FileBrowserComponent::warnAboutOverwriting,
        [safeThis = juce::Component::SafePointer<MainComponent> (this), format, extension,
         tracks = std::move (exportTracks)] (const juce::FileChooser& chooser) mutable
        {
            if (safeThis == nullptr || chooser.getResult() == juce::File{}) return;
            const auto requested = chooser.getResult();
            const auto output = requested.hasFileExtension (extension) ? requested : requested.withFileExtension (extension);
            if (requested != output && output.exists())
            {
                safeThis->showStatus (I18n::format ("player.confirmFileReplacement", {{ "extension", extension }}), true);
                return;
            }
            const auto started = juce::Thread::launch ([safeThis, output, format, rows = std::move (tracks)]
            {
                juce::String error;
                const auto success = format == 1 ? PlaylistFile::writeM3u8 (output, rows, true, error)
                    : PlaylistFile::writeTable (output, rows,
                        format == 2 ? PlaylistFile::TableFormat::csv : PlaylistFile::TableFormat::txt, error);
                juce::MessageManager::callAsync ([safeThis, output, success, error]
                {
                    if (safeThis == nullptr) return;
                    if (success) safeThis->showExportedFile (output);
                    else safeThis->showStatus (error, true);
                });
            });
            if (! started) safeThis->showStatus (I18n::tr ("player.couldNotStartPlaylistExport"), true);
        });
}

void MainComponent::repaintPlaybackIndicators()
{
    if (! playlistTable.isShowing()) return;
    const auto* viewport = playlistTable.getViewport();
    const auto first = viewport->getViewPositionY() / playlistTable.getRowHeight();
    const auto end = juce::jmin (getNumRows(), first + viewport->getHeight() / playlistTable.getRowHeight() + 2);
    for (int row = first; row < end; ++row)
        if (const auto* entry = queueEntryAtRow (row); entry != nullptr && entry->current)
            playlistTable.repaintRow (row);
}

bool MainComponent::isQueueTarget (const juce::Component* target) const
{
    const auto* drawer = skinLayoutHost.queueDrawer();
    for (auto* component = target; component != nullptr && component != this; component = component->getParentComponent())
    {
        if (component == drawer) return true;
        const auto id = component->getProperties()[SkinComponentBindings::componentIdProperty].toString();
        if (id.startsWith ("queue.") || id == "library.browseQueue") return true;
    }
    return false;
}

void MainComponent::setQueueOpen (bool open, bool updateLayout)
{
    if (controller.isLiveInputSelected()) open = false;
    if (queueOpen == open) return;
    const auto* focused = juce::Component::getCurrentlyFocusedComponent();
    bool restoreQueueFocus = false;
    if (! open && focused != nullptr)
        for (const auto& id : skinBindings.ids())
            if (id.startsWith ("queue.") && id != "queue.toggle")
                if (const auto* component = skinBindings.find (id))
                    restoreQueueFocus = restoreQueueFocus || component == focused || component->isParentOf (focused);
    queueOpen = open;
    hoveredQueueRow = -1;
    if (open) effectsBrowserOpen = false;
    queueToggleButton.setToggleState (open, juce::dontSendNotification);
    queueToggleButton.setTooltip (open ? I18n::tr ("player.hidePlayQueue") : I18n::tr ("player.showPlayQueue"));
    if (! updateLayout) return;
    resized();
    if (open && playlistTable.isShowing())
    {
        if (currentQueueRow >= 0) playlistTable.scrollToEnsureRowIsOnscreen (currentQueueRow);
        if (queueBrowseLibraryButton.isShowing()) queueBrowseLibraryButton.grabKeyboardFocus();
        else if (visibleQueue.empty() && queueActionsButton.isShowing()) queueActionsButton.grabKeyboardFocus();
        else playlistTable.grabKeyboardFocus();
    }
    if (restoreQueueFocus)
    {
        if (queueToggleButton.isShowing()) queueToggleButton.grabKeyboardFocus();
        else if (albumArtwork.displaysTape() && artworkActionsButton.isShowing()) artworkActionsButton.grabKeyboardFocus();
    }
}

void MainComponent::choosePlaylistArtwork (juce::String playlistId)
{
    fileChooser = std::make_unique<juce::FileChooser> (I18n::tr ("player.choosePlaylistCover"), juce::File {}, "*.png;*.jpg;*.jpeg");
    fileChooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
        [safe = juce::Component::SafePointer<MainComponent> (this), playlistId] (const auto& chooser)
        {
            if (safe == nullptr || chooser.getResult() == juce::File {}) return;
            safe->controller.choosePlaylistArtwork (playlistId, chooser.getResult(), [safe] (bool ok, const auto& message)
            {
                if (safe == nullptr) return;
                safe->refreshPlaylist();
                if (! ok) safe->showStatus (message, true);
            });
        });
}

void MainComponent::chooseTrackRelocation (juce::String trackId)
{
    const auto* track = controller.getLibrary().getTrack (trackId);
    if (track == nullptr) return;
    fileChooser = std::make_unique<juce::FileChooser> (I18n::tr ("player.locate") + track->title, track->file.getParentDirectory(),
        LibraryImportService::audioFileWildcard());
    fileChooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
        [safeThis = juce::Component::SafePointer<MainComponent> (this), trackId] (const juce::FileChooser& chooser)
        {
            if (safeThis == nullptr || ! chooser.getURLResult().isLocalFile()) return;
            const auto file = chooser.getURLResult().getLocalFile();
            if (file == juce::File{}) return;
            safeThis->pendingLibraryImports.push_back ({ { file }, {}, safeThis->controller.getLibraryCollectionId(), trackId });
            safeThis->startLibraryImport ({});
        });
}

void MainComponent::setLibraryImportRunning (bool running)
{
    addFilesButton.setEnabled (true);
    addFilesButton.setButtonText (running ? I18n::tr ("player.cancelImport") : I18n::tr ("player.music"));
    addFilesButton.setTooltip (running ? I18n::tr ("player.cancelTheCurrentMusicImport")
                                       : I18n::tr ("player.addMusicFilesOrFolders"));
    addFilesButton.getProperties().set (
        SkinComponentBindings::iconNameProperty,
        running ? "close" : "add");
    addFilesButton.repaint();
}

void MainComponent::choosePluginDirectory()
{
    fileChooser = std::make_unique<juce::FileChooser> (I18n::tr ("player.addVST3PlugInFolder"),
                                                       juce::File::getSpecialLocation (juce::File::userHomeDirectory),
                                                       "*");

    fileChooser->launchAsync (juce::FileBrowserComponent::openMode
                                  | juce::FileBrowserComponent::canSelectDirectories,
                              [safeThis = juce::Component::SafePointer<MainComponent> (this)]
                              (const juce::FileChooser& chooser)
                              {
                                  if (safeThis == nullptr)
                                      return;

                                  const auto directory = chooser.getResult();
                                  if (! directory.isDirectory())
                                      return;

                                 #if JUCE_MAC && MOONWAKE_DISTRIBUTION_APPSTORE
                                  safeThis->rememberFileAccess (directory);
                                 #endif
                                  auto directories = safeThis->controller.getPluginCustomVst3Directories();
                                  directories.addIfNotAlreadyThere (directory.getFullPathName());
                                  if (! safeThis->controller.setPluginCustomVst3Directories (directories))
                                      safeThis->showStatus (safeThis->controller.getLastStatusMessage(), true);
                                  safeThis->pluginSettingsPanel.refreshInventory();
                              });
}

void MainComponent::chooseSkinArchive()
{
    fileChooser = std::make_unique<juce::FileChooser> (
        I18n::tr ("player.importMoonwakeSkin"),
        juce::File::getSpecialLocation (juce::File::userHomeDirectory),
        "*.moonwake-skin");
    fileChooser->launchAsync (
        juce::FileBrowserComponent::openMode
            | juce::FileBrowserComponent::canSelectFiles,
        [safeThis = juce::Component::SafePointer<MainComponent> (this)]
        (const juce::FileChooser& chooser)
        {
            if (safeThis == nullptr)
                return;
            const auto file = chooser.getResult();
            if (file != juce::File())
                safeThis->skinLibraryPanel.importFile (file);
        });
}

void MainComponent::chooseDeveloperSkinDirectory()
{
    fileChooser = std::make_unique<juce::FileChooser> (
        I18n::tr ("player.chooseDeveloperSkinDirectory"),
        juce::File::getSpecialLocation (juce::File::userHomeDirectory),
        "*");
    fileChooser->launchAsync (
        juce::FileBrowserComponent::openMode
            | juce::FileBrowserComponent::canSelectDirectories,
        [safeThis = juce::Component::SafePointer<MainComponent> (this)]
        (const juce::FileChooser& chooser)
        {
            if (safeThis == nullptr)
                return;
            const auto directory = chooser.getResult();
            if (directory != juce::File())
               #if JUCE_MAC && MOONWAKE_DISTRIBUTION_APPSTORE
            safeThis->rememberFileAccess (directory);
           #endif
            safeThis->skinLibraryPanel.setDeveloperDirectory (directory);
        });
}

void MainComponent::refreshPlaylist()
{
    if (hasLibraryPages())
        libraryFilter.setQuery ({});
    const auto nextVersion = controller.getPlaybackQueueVersion();
    const bool currentChanged = std::get<3> (queueViewVersion) != std::get<3> (nextVersion);
    // The key can change on a handoff within the same generation, including a failed repeat.
    const bool remapEditedOccurrences = ! selectedQueueKeys.isEmpty();
    std::unordered_map<std::string, juce::String> previousIdentities;
    std::unordered_map<std::string, int> previousCounts;
    if (remapEditedOccurrences)
        for (const auto& entry : visibleQueue)
        {
            previousIdentities.emplace (entry.key.toStdString(), entry.track.id);
            ++previousCounts[entry.track.id.toStdString()];
        }
    queueViewVersion = nextVersion;
    visibleQueue = controller.getPlaybackQueue();
    if (std::ranges::none_of (visibleQueue, &PlaybackQueueEntry::failed))
        setStatusError (StatusFeedback::ErrorSource::queueSkip, {});
    auto current = visibleQueue.size();
    std::vector<TrackItem> rows;
    std::unordered_map<std::string, int> indexByKey, uniqueIndexByIdentity;
    rows.reserve (visibleQueue.size());
    for (size_t i = 0; i < visibleQueue.size(); ++i)
    {
        const auto& item = visibleQueue[i];
        if (item.current) current = i;
        rows.push_back (item.track);
        indexByKey.emplace (item.key.toStdString(), static_cast<int> (i));
        if (remapEditedOccurrences)
        {
            const auto [identity, inserted] = uniqueIndexByIdentity.emplace (item.track.id.toStdString(), static_cast<int> (i));
            if (! inserted) identity->second = -1;
        }
    }
    const auto repeat = controller.getPlaylist().getRepeatMode();
    if (current < rows.size() && rows.size() > 1 && repeat != RepeatMode::one
        && (current + 1 < rows.size() || repeat == RepeatMode::all))
    {
        const auto& key = rows[(current + 1) % rows.size()].artworkCacheKey;
        if (key.isNotEmpty()) musicLibraryPanel.prepareArtwork (controller.resolveArtworkFile (key));
    }
    libraryFilter.rebuild (rows);
    std::vector<int> visibleRowByIndex (visibleQueue.size(), -1);
    for (int row = 0; row < libraryFilter.visibleCount(); ++row)
        visibleRowByIndex[static_cast<size_t> (libraryFilter.playlistIndexForRow (row))] = row;
    currentQueueRow = current < visibleRowByIndex.size() ? visibleRowByIndex[current] : -1;
    const juce::ScopedValueSetter<bool> guard (refreshingPlaylist, true);
    playlistTable.updateContent();
    juce::SparseSet<int> selection;
    juce::StringArray retainedKeys;
    juce::String retainedAnchor;
    int anchorRow = -1;
    for (const auto& key : selectedQueueKeys)
    {
        int index = -1;
        if (const auto found = indexByKey.find (key.toStdString()); found != indexByKey.end()) index = found->second;
        else if (const auto old = previousIdentities.find (key.toStdString()); old != previousIdentities.end())
        {
            const auto id = old->second.toStdString();
            if (previousCounts.at (id) == 1)
                if (const auto replacement = uniqueIndexByIdentity.find (id); replacement != uniqueIndexByIdentity.end())
                    index = replacement->second;
        }
        if (index < 0) continue;
        const auto& retainedKey = visibleQueue[static_cast<size_t> (index)].key;
        retainedKeys.add (retainedKey);
        const auto visibleRow = visibleRowByIndex[static_cast<size_t> (index)];
        if (visibleRow >= 0) selection.addRange ({ visibleRow, visibleRow + 1 });
        if (key == selectedQueueAnchorKey) { retainedAnchor = retainedKey; anchorRow = visibleRow; }
    }
    selectedQueueKeys = std::move (retainedKeys);
    selectedQueueAnchorKey = std::move (retainedAnchor);
    if (anchorRow >= 0) selection.removeRange ({ anchorRow, anchorRow + 1 });
    playlistTable.setSelectedRows (selection, juce::dontSendNotification);
    if (anchorRow >= 0) playlistTable.selectRow (anchorRow, true, false);
    if (currentChanged && currentQueueRow >= 0 && playlistTable.isShowing())
        playlistTable.scrollToEnsureRowIsOnscreen (currentQueueRow);
    queueCountLabel.setText (
        libraryFilter.query().isEmpty()
            ? workCountText (static_cast<int> (visibleQueue.size()))
            : juce::String (libraryFilter.visibleCount()) + " / "
                + juce::String (visibleQueue.size()),
        juce::dontSendNotification);
    updateEmptyQueueState();
    musicLibraryPanel.refresh();
    listeningHome.refresh();
    if (smartPlaylistEditor && smartPlaylistEditor->isVisible()) smartPlaylistEditor->refreshPreview();
    repaint();
}

void MainComponent::updateEmptyQueueState()
{
    const auto placedBySkin = emptyQueueLabel.getParentComponent() != this;
    const auto hasNoVisibleWorks = libraryFilter.visibleCount() == 0;
    emptyQueueLabel.setText (
        visibleQueue.empty()
            ? I18n::tr ("player.noTracksYetDropMusicOrFolders")
            : I18n::tr ("player.noMatchingTracksTryAnotherSearch"),
        juce::dontSendNotification);
    emptyQueueLabel.setVisible (placedBySkin && playlistTable.isVisible()
                                && hasNoVisibleWorks);
    queueBrowseLibraryButton.setVisible (playlistTable.isVisible() && visibleQueue.empty()
        && queueBrowseLibraryButton.getParentComponent() != this
        && queueBrowseLibraryButton.getParentComponent() != nullptr
        && ! queueBrowseLibraryButton.getBounds().isEmpty() && hasLibraryPages());
}

bool MainComponent::hasLibraryPages() const
{
    const auto session = skinManager.activeSession();
    return session != nullptr && session->compiledSkin()->layouts.contains (SkinLayoutEntry::library)
                              && session->compiledSkin()->layouts.contains (SkinLayoutEntry::collection);
}

void MainComponent::refreshPlugins()
{
    const auto oldIndex = pluginCombo.getSelectedId() - 1;
    const auto previous = juce::isPositiveAndBelow (oldIndex, catalogPluginIdentifiers.size())
        ? catalogPluginIdentifiers[oldIndex] : juce::String {};
    pluginCombo.clear (juce::dontSendNotification);
    catalogPluginIdentifiers.clear();
    const auto plugins = controller.getInsertEffectPlugins();
    auto info = std::make_shared<ConsolePalette::PluginMap>();
    pluginFilters.setPlugins (plugins);
    const auto filter = pluginFilters.filter();
    int selectedId = 0;
    juce::Array<juce::PluginDescription> choices;
    chooserPluginIds.clear();
    for (int i = 0; i < plugins.size(); ++i)
    {
        const auto& plugin = plugins.getReference (i);
        const auto identifier = plugin.createIdentifierString();
        catalogPluginIdentifiers.add (identifier);
        info->emplace (identifier, ConsolePalette::PluginInfo { plugin.category.toLowerCase(), plugin.manufacturerName.trim(), plugin.pluginFormatName });
        if (! filter.matches (plugin)) continue;
        choices.add (plugin);
        chooserPluginIds.add (i + 1);
        const auto format = plugin.pluginFormatName == "AudioUnit" ? "AU" : plugin.pluginFormatName;
        const auto maker = plugin.manufacturerName.trim();
        pluginCombo.addItem ("[" + format + "] " + plugin.name + " - "
            + (maker.isEmpty() ? I18n::tr ("studio.pluginUnknownManufacturer") : maker), i + 1);
        if (identifier == previous) selectedId = i + 1;
    }
    consolePalette.plugins = std::move (info);
    refreshPluginLabels();
    pluginCombo.setSelectedId (selectedId > 0 ? selectedId : pluginCombo.getItemId (0), juce::dontSendNotification);
    pluginChooser.setPlugins (std::move (choices), controller.getPluginFormatPreferences(),
                              pluginCombo.getNumItems() != plugins.size());
    pluginChooser.setSelectedPlugin (chooserPluginIds.indexOf (pluginCombo.getSelectedId()));
    addEffectButton.setEnabled (canInsertEffect());
}

void MainComponent::refreshPluginLabels()
{
    const auto empty = catalogPluginIdentifiers.isEmpty();
    pluginCombo.setTextWhenNothingSelected (empty
        ? I18n::tr ("player.noEnabledEffectPlugIns") : I18n::tr ("player.noMatchingPlugIns"));
    pluginCombo.setTextWhenNoChoicesAvailable (pluginCombo.getTextWhenNothingSelected());
    emptyRackLabel.setText (empty
        ? I18n::tr ("player.noEffectsYetEnableAFormatAnd")
        : I18n::tr ("player.noEffectsYetChooseAPlugIn"), juce::dontSendNotification);
}

void MainComponent::selectConsoleStrip (const ConsoleChannelId& id, ConsoleMixerComponent::Section section)
{
    if (! controller.selectConsoleChannel (id)) return;
    if (effectsBrowserOpen && browserChannel != id) setEffectsBrowserOpen (false);
    if (section == ConsoleMixerComponent::Section::preamp) consoleInspector.showPreamp();
    if (section == ConsoleMixerComponent::Section::inserts) consoleInspector.showInserts();
    if (section == ConsoleMixerComponent::Section::equalizer) consoleInspector.showEqualizer();
    refreshConsole(); refreshChangedEffects(); refreshPresetControls();
}

void MainComponent::openConsoleBrowser (const ConsoleChannelId& id, int replaceSlot, juce::Component& anchor)
{
    if (! controller.getConsoleState().findChannel (id)) return;
    if (skinLayoutHost.effectPopover() && browserAnchor == &anchor) return setEffectsBrowserOpen (false);
    const juce::Component::SafePointer<juce::Component> source (&anchor);
    selectConsoleStrip (id);
    browserAnchor = source;
    browserChannel = id;
    browserReplaceSlot = replaceSlot;
    if (! effectsBrowserOpen) return setEffectsBrowserOpen (true);
    resized();
    updateInsertAction();
    pluginFilters.search.focusQuery();
}

void MainComponent::insertSelectedEffect (bool keepBrowserOpen)
{
    if (! canInsertEffect()) return;

    const auto targetChannel = effectsBrowserOpen && browserChannel.isNotEmpty() ? browserChannel : controller.getConsoleState().selectedChannelId;
    const auto replacing = effectsBrowserOpen ? browserReplaceSlot : 0;
    keepBrowserOpen = keepBrowserOpen && effectsBrowserOpen && replacing == 0;
    if (keepBrowserOpen) pluginFilters.search.focusQuery();
    const auto identifier = catalogPluginIdentifiers[pluginCombo.getSelectedId() - 1];
    pluginInsertionInProgress = true;
    updateInsertAction();
    auto completed = [safeThis = juce::Component::SafePointer<MainComponent> (this), targetChannel, replacing, keepBrowserOpen]
                     (bool inserted, const juce::String& message)
    {
        if (! safeThis) return;
        safeThis->pluginInsertionInProgress = false;
        if (inserted && ! keepBrowserOpen && safeThis->effectsBrowserOpen && safeThis->browserChannel == targetChannel
            && safeThis->browserReplaceSlot == replacing)
            safeThis->setEffectsBrowserOpen (false);
        else
            safeThis->updateInsertAction();
        safeThis->refreshEffects();
        safeThis->refreshConsole();
        if (! inserted) return safeThis->showStatus (message, true);

        const auto& console = safeThis->controller.getConsoleState();
        const auto* channel = console.findChannel (targetChannel);
        if (! channel) return;
        const bool selected = console.selectedChannelId == targetChannel;
        if (! selected || ! safeThis->consoleMixer.isVisible() || ! console.showInsertsRack)
            safeThis->showStatus (consoleChannelTargetName (console, *channel) + juce::String::fromUTF8 (" · ") + message);
        if (! selected) return;
        const int slotId = replacing != 0 ? replacing : channel->inserts.getSlots().back().id;
        if (safeThis->consoleMixer.isVisible()) safeThis->consoleMixer.revealInsert (targetChannel, slotId);
        if (safeThis->consoleInspector.isVisible()) safeThis->consoleInspector.revealInsert (slotId);
    };
    if (replacing != 0)
        controller.replacePluginInChannelAsync (targetChannel, replacing, identifier, std::move (completed));
    else
        controller.addPluginToChannelAsync (targetChannel, identifier, std::move (completed),
            targetChannel == "master" && effectScopeBox.isVisible()
                ? effectScopeChoices[static_cast<size_t> (effectScopeBox.getSelectedId() - 1)] : EffectScope {});
}

void MainComponent::updateInsertAction()
{
    juce::String action = I18n::tr ("player.addEffect");
    juce::String tip;
    if (effectsBrowserOpen)
        if (const auto* channel = controller.getConsoleState().findChannel (browserChannel))
        {
            const auto name = consoleChannelTargetName (controller.getConsoleState(), *channel);
            action = I18n::format (browserReplaceSlot ? "player.replaceOn" : "player.addOn", {{ "channel", name }});
            if (const auto* old = channel->inserts.getSlotById (browserReplaceSlot))
                tip = I18n::format ("player.replaceTip", {{ "channel", name }, { "plugin", old->pluginName }});
            else if (browserReplaceSlot == 0)
                tip = I18n::format ("player.addTip", {{ "action", action }});
        }
    addEffectButton.setTooltip (tip.isEmpty() ? action : tip);
    pluginFilters.search.setTooltip (tip.isEmpty() ? I18n::tr ("player.searchPlugIns") : I18n::format ("player.closeBrowserTip", {{ "tip", tip }}));
    addEffectButton.setButtonText (pluginInsertionInProgress ? I18n::tr ("studio.loading") : action);
    addEffectButton.setEnabled (canInsertEffect());
}

void MainComponent::refreshConsole()
{
    const auto state = controller.getViewState();
    const auto& console = controller.getConsoleState();
    if (consoleMixer.isVisible())
    {
        if (activeLayoutState.consoleSmallBank != controller.hasSmallConsoleBank()
            || activeLayoutState.consoleInspectorExpanded != console.inspectorExpanded)
        {
            resized();
            return;
        }
        mixLabel.setText (consoleViews.getHeight() >= ConsoleLayout::sideHeader ? I18n::tr ("player.layoutCompact") : I18n::tr ("player.mix"), juce::dontSendNotification);
        consoleMixer.setViewBar (consoleViews, { &addConsoleChannel, &consoleRacks, &bypassAllEffectsButton,
                                                &clearEffectTailsButton, &effectsButton, &meterModeBox, &resetMeterButton });
        consoleMixer.refresh (state.outputLayout, state.audioSampleRate);
    }
    if (consoleInspector.isVisible()) consoleInspector.refresh();
    if (effectsChannel.isVisible())
    {
        std::vector<ConsoleChannelId> ids;
        juce::StringArray labels;
        const auto speakers = toAudioChannelSet (state.outputLayout);
        for (const auto& ch : console.channels)
            if (ch.kind != ConsoleChannelKind::speaker || speakers.getChannelIndexForType (ch.speaker) >= 0)
            {
                ids.push_back (ch.id);
                const auto width = consoleChannelWidth (ch, state.outputLayout);
                const auto format = width == 1 ? I18n::tr ("studio.mono") : width == 2 ? I18n::tr ("studio.stereo") : localisedOutputLayoutName (state.outputLayout);
                labels.add (consoleChannelTargetName (console, ch) + juce::String::fromUTF8 (" · ") + format);
            }
        if (ids != selectableChannels || labels != selectableChannelLabels)
        {
            selectableChannels = std::move (ids);
            selectableChannelLabels = labels;
            effectsChannel.clear (juce::dontSendNotification);
            effectsChannel.addItemList (labels,1);
        }
        auto it = std::find (selectableChannels.begin(), selectableChannels.end(), console.selectedChannelId);
        effectsChannel.setSelectedId (it == selectableChannels.end() ? 0 : 1+static_cast<int>(it-selectableChannels.begin()), juce::dontSendNotification);
    }
}

void MainComponent::refreshEffectScopes()
{
    EffectScope selected;
    if (juce::isPositiveAndBelow (effectScopeBox.getSelectedId() - 1, static_cast<int> (effectScopeChoices.size())))
        selected = effectScopeChoices[static_cast<size_t> (effectScopeBox.getSelectedId() - 1)];
    auto choices = EffectScopeMenu (toAudioChannelSet (controller.getViewState().outputLayout));
    effectScopeBox.clear (juce::dontSendNotification);
    *effectScopeBox.getRootMenu() = choices.menu;
    const auto selectedId = choices.idFor (selected);
    effectScopeChoices = std::move (choices.scopes);
    effectScopeBox.setSelectedId (selectedId > 0 ? selectedId : 1, juce::dontSendNotification);
    effectScopeBox.setTooltip (I18n::tr ("player.channelsForTheNextEffectExistingEffects"));
}

void MainComponent::refreshChangedEffects()
{
    if (controller.getEffectChainRevision() != lastEffectChainRevision
        || displayedEffectChannel != controller.getConsoleState().selectedChannelId)
        refreshEffects();
}

void MainComponent::refreshEffects()
{
    const PluginControlScope control;
    const auto& chain = controller.getEffectChain();
    displayedEffectChannel = controller.getConsoleState().selectedChannelId;
    std::erase_if (floatingRows, [] (const auto& row) { return !row->keepFloating(); });
    for (auto& floating : floatingRows) effectRows.push_back (std::move (floating));
    floatingRows.clear();
    juce::StringPairArray manufacturers;
    for (const auto& plugin : controller.getKnownPlugins())
        manufacturers.set (plugin.createIdentifierString(), plugin.manufacturerName);
    std::vector<std::unique_ptr<EffectSlotRow>> nextRows;
    nextRows.reserve (static_cast<size_t> (chain.size()));
    effectRackViewport.setSlotCount (chain.size());
    for (int i = 0; i < chain.size(); ++i)
    {
        if (const auto* slot = chain.getSlot (i))
        {
            const auto existing = std::find_if (effectRows.begin(), effectRows.end(), [this, slot] (const auto& row)
            {
                return row != nullptr && row->matches (displayedEffectChannel, slot->id);
            });
            // Stable slot identity preserves each row's focus and local control state.
            auto row = existing != effectRows.end() ? std::move (*existing)
                : std::make_unique<EffectSlotRow> (*this, displayedEffectChannel, slot->id);
            effectRackContent.addAndMakeVisible (*row);
            row->updateState (i, chain.size(), *slot, manufacturers[slot->pluginIdentifier]);
            nextRows.push_back (std::move (row));
        }
    }
    for (auto& row : effectRows)
        if (row && row->keepFloating())
        {
            effectRackContent.removeChildComponent (row.get());
            floatingRows.push_back (std::move (row));
        }
    effectRows = std::move (nextRows);
    lastEffectChainRevision = controller.getEffectChainRevision();
    layoutEffects();
}

void MainComponent::layoutEffects (bool animationFrame)
{
    const PluginControlScope control;
    const auto& chain = controller.getEffectChain();
    const auto systemPlayback = controller.isSystemPlaybackActive();
    const auto rackPlaced = effectRackViewport.getParentComponent() != nullptr
        && effectRackViewport.getParentComponent() != this;
    const auto emptyLabelPlaced = emptyRackLabel.getParentComponent() != nullptr
        && emptyRackLabel.getParentComponent() != this;
    effectRackViewport.setVisible (rackPlaced && ! systemPlayback);
    const auto systemPlaybackLabelPlaced = effectsSystemPlaybackLabel.getParentComponent() != nullptr
        && effectsSystemPlaybackLabel.getParentComponent() != this;
    emptyRackLabel.setVisible (emptyLabelPlaced && rackPlaced && ! systemPlayback && chain.size() == 0);
    effectsSystemPlaybackLabel.setVisible (systemPlaybackLabelPlaced && systemPlayback);

    if (! rackPlaced || systemPlayback || effectRackViewport.getLocalBounds().isEmpty()) return;
    const auto rowsHeightFor = [&] (int width)
    {
        int height = 0;
        for (const auto& row : effectRows)
            height += row->rowHeight (width) + effectRowGap;
        return juce::jmax (0, height - (effectRows.empty() ? 0 : effectRowGap));
    };
    // Keep the scroll-bar gutter reserved through expansion, collapse and native editor resizing.
    const auto contentWidth = juce::jmax (1, effectRackViewport.getWidth()
        - effectRackViewport.getScrollBarThickness());
    if (! animationFrame)
    {
        SkinRenderContext layoutContext;
        layoutContext.bounds = effectRackViewport.getLocalBounds().toFloat();
        layoutContext.bounds.setWidth (static_cast<float> (contentWidth));
        layoutContext.repeatItemCount = chain.size();
        layoutContext.extraLookup = [count = chain.size()] (std::string_view key) -> std::optional<SkinExpressionValue>
        {
            if (key == "chain.slotCount") return SkinExpressionValue (static_cast<double> (count));
            return std::nullopt;
        };
        const auto layout = skinAdapter.rowLayoutFor (effectRackViewport, SkinRenderTarget::effectChain, layoutContext);
        if (! layout) return;
        effectRowLayout = *layout;
        effectRowHeight = juce::jmax (1, juce::roundToInt (effectRowLayout.rowHeight));
        effectRowGap = juce::jmax (0, juce::roundToInt (effectRowLayout.rowGap));
        for (auto& row : effectRows) row->prepareEditorWidth (contentWidth, control);
    }
    const auto rowsHeight = rowsHeightFor (contentWidth);
    effectRackContent.setSize (contentWidth, juce::jmax (effectRackViewport.getHeight(),
        rowsHeight + effectRackViewport.footerExtent (effectRowLayout)));
    effectRackViewport.layoutFooter (effectRowLayout, rowsHeight);
    auto* overlay = skinLayoutHost.occludingOverlay();
    int y = 0, focusOrder = 1;
    for (auto& row : effectRows)
    {
        const auto height = row->rowHeight (contentWidth);
        row->setExplicitFocusOrder (focusOrder++);
        const auto bounds = juce::Rectangle<int> (0, y, contentWidth, height);
        const auto unchanged = row->getBounds() == bounds;
        row->setBounds (bounds);
        if (unchanged && ! animationFrame) row->resized();
        row->setOccludingOverlay (overlay);
        y += height + effectRowGap;
    }

    if (! animationFrame) effectRackContent.repaint();
}

void MainComponent::updateOutputView()
{
    // A bound component lives inside the active skin's placement wrapper.
    const auto mixerPlaced = outputMixer.getParentComponent() != nullptr
        && outputMixer.getParentComponent() != this;
    const auto stagePlaced = outputStage.getParentComponent() != nullptr
        && outputStage.getParentComponent() != this;
    const auto calibrationPlaced = outputCalibration.getParentComponent() != nullptr
        && outputCalibration.getParentComponent() != this;
    meterModeBox.setItemEnabled (4, mixerPlaced);
    const bool consolePlaced = consoleMixer.getParentComponent() != nullptr && consoleMixer.getParentComponent() != this;
    meterModeBox.setItemEnabled (vuViewId, consolePlaced);
    if (((! mixerPlaced && meterModeBox.getSelectedId() == 4)
         || (! consolePlaced && meterModeBox.getSelectedId() == vuViewId))
        && meterModeBox.getParentComponent() != nullptr && meterModeBox.getParentComponent() != this)
        meterModeBox.setSelectedId (2, juce::dontSendNotification);
    const auto mixing = meterModeBox.getSelectedId() == 4 && mixerPlaced;
    const auto calibrating = calibrationPlaced;
    const auto systemPlayback = controller.isSystemPlaybackActive();
    const auto unavailablePlaced = outputUnavailableLabel.getParentComponent() != nullptr
        && outputUnavailableLabel.getParentComponent() != this;
    outputUnavailableLabel.setVisible (unavailablePlaced && systemPlayback);
    outputMixer.setVisible (mixing && ! systemPlayback);
    if (! mixing || systemPlayback) outputMixer.closeStripEditor();
    outputCalibration.setVisible (calibrating && ! systemPlayback);
    outputStage.setVisible (stagePlaced && ! mixing && ! calibrating && ! systemPlayback);
    meterModeBox.setEnabled (! systemPlayback);
    vuReferenceSlider.setEnabled (! systemPlayback && restoreStatus != RestoreStatus::loading);
    for (size_t index = 0; index < vuReferenceLevelsDb.size(); ++index)
        if (controller.getVuReferenceDb() == vuReferenceLevelsDb[index])
            vuReferenceSlider.setValue (static_cast<double> (2 - index), juce::dontSendNotification);
    vuReferenceSlider.setTooltip (I18n::tr ("player.vuReference0VU") + juce::String (controller.getVuReferenceDb()) + " dBFS");
    outputStage.setVuReferenceDb (controller.getVuReferenceDb());
    consoleMixer.masterMeter().setVuReferenceDb (controller.getVuReferenceDb());
    if ((! calibrating && ! outputMixer.channelStripEditor().isShowing()) || systemPlayback)
        controller.stopCalibrationTestSignal();
    if (meterModeBox.getSelectedId() >= 1 && meterModeBox.getSelectedId() <= 3)
    {
        const auto mode = static_cast<OutputStageComponent::MeterMode> (meterModeBox.getSelectedId() - 1);
        outputStage.setMeterMode (mode);
    }
    updateConsoleMeters (consoleMixer, meterModeBox.getSelectedId());
    updateOutputResetButton();
}

void MainComponent::updateOutputResetButton()
{
    const auto editing = outputMixer.channelStripEditor().isShowing();
    const auto calibrating = outputCalibration.isVisible();
    const auto mixing = outputMixer.isVisible();
    resetMeterButton.setButtonText (I18n::tr ("player.reset"));
    resetMeterButton.setEnabled (restoreStatus != RestoreStatus::loading && ! controller.isPresetApplyRunning()
        && ! controller.isSystemPlaybackActive() && (! editing || controller.getMonitorMode() == MonitorMode::speakers));
    if (editing)
    {
        resetMeterButton.setTitle (I18n::tr ("player.resetSelectedChannelStrip"));
        resetMeterButton.setTooltip (I18n::tr ("player.stopTheTestAndResetTrimDelay"));
    }
    else if (calibrating && controller.getMonitorMode() != MonitorMode::speakers)
    {
        resetMeterButton.setTitle (I18n::tr ("player.resetHeadphoneEQ"));
        resetMeterButton.setTooltip (I18n::tr ("player.resetBothEarsForThisOutputDevice"));
    }
    else
    {
        resetMeterButton.setTitle (calibrating ? I18n::tr ("player.resetRoomCalibration") : mixing ? I18n::tr ("player.resetChannelMix") : I18n::tr ("player.resetOutputMeters"));
        resetMeterButton.setTooltip (calibrating ? I18n::tr ("player.stopTheTestAndResetRoomCalibration")
            : mixing ? I18n::tr ("player.resetAllChannelGainsMutesAndSolos") : I18n::tr ("player.resetMoonwakeLoudnessAndPeakHistoryPlug"));
    }
}

void MainComponent::refreshPresetControls()
{
    const auto& library = controller.getPresetLibrary();
    std::vector<PresetControls::Entry> listening, effects;
    for (const auto& preset : library.getListeningPresets()) listening.push_back ({ preset.id, preset.name });
    for (const auto& preset : library.getEffectChainPresets()) effects.push_back ({ preset.id, preset.name });
    listeningPresetControls.setState (std::move (listening), controller.getActiveListeningPresetId(),
                                      controller.isListeningPresetModified());
    effectPresetControls.setState (std::move (effects), controller.getActiveEffectPresetId(),
                                   controller.isEffectPresetModified());
    const auto ready = restoreStatus != RestoreStatus::loading && ! controller.isPresetApplyRunning();
    const auto processingReady = ready && ! controller.isSystemPlaybackActive();
    listeningPresetControls.setEnabled (processingReady && ! pluginInsertionInProgress);
    effectPresetControls.setEnabled (processingReady && ! pluginInsertionInProgress);
    pluginChooser.setEnabled (processingReady && ! pluginInsertionInProgress);
    for (auto* control : std::initializer_list<juce::Component*> {
             &pluginCombo, &pluginFilters.search, &pluginFilters.type, &pluginFilters.manufacturer,
             &pluginFilters.format, &effectScopeBox, &effectsBrowserOpenButton,
             &outputMixer, &consoleMixer, &consoleInspector, &addConsoleChannel, &consoleRacks, &effectsChannel, &effectRackContent, &outputLayoutBox, &monitoringBox, &consoleViews, &meterModeBox })
        control->setEnabled (processingReady);
    updateOutputResetButton();
    effectScopeBox.setEnabled (processingReady && controller.getConsoleState().selectedChannelId == "master"
                               && ! (effectsBrowserOpen && browserReplaceSlot != 0));
    addEffectButton.setEnabled (canInsertEffect());
    if (! processingReady)
    {
        clearEffectTailsButton.setEnabled (false);
        bypassAllEffectsButton.setEnabled (false);
    }
}

bool MainComponent::canInsertEffect() const
{
    return restoreStatus != RestoreStatus::loading && ! controller.isPresetApplyRunning()
        && ! controller.isSystemPlaybackActive() && ! pluginInsertionInProgress
        && pluginCombo.getSelectedId() > 0;
}

juce::Result MainComponent::handlePresetAction (PlayerController::PresetKind kind, PresetControls::Action action,
                                               const juce::String& id, const juce::String& name)
{
    auto result = juce::Result::ok();
    switch (action)
    {
        case PresetControls::Action::saveAs: result = controller.savePreset (kind, name); break;
        case PresetControls::Action::update:
        {
            const auto& library = controller.getPresetLibrary();
            const auto* effect = kind == PlayerController::PresetKind::effectChain ? library.findEffectChain (id) : nullptr;
            const auto* listening = kind == PlayerController::PresetKind::listening ? library.findListening (id) : nullptr;
            result = controller.savePreset (kind, effect != nullptr ? effect->name
                : listening != nullptr ? listening->name : juce::String{}, id);
            break;
        }
        case PresetControls::Action::rename: result = controller.renamePreset (kind, id, name); break;
        case PresetControls::Action::duplicate: result = controller.duplicatePreset (kind, id, name); break;
        case PresetControls::Action::remove: result = controller.deletePreset (kind, id); break;
        case PresetControls::Action::importFile: choosePresetFile (kind, id, true); break;
        case PresetControls::Action::exportFile: choosePresetFile (kind, id, false); break;
    }
    refreshPresetControls();
    return result;
}

void MainComponent::choosePresetFile (PlayerController::PresetKind kind, const juce::String& id, bool importing)
{
    fileChooser = std::make_unique<juce::FileChooser> (importing ? I18n::tr ("player.importPreset") : I18n::tr ("player.exportPreset"),
        importing ? juce::File{} : juce::File::getSpecialLocation (juce::File::userDocumentsDirectory)
            .getChildFile ("Preset.moonwake-preset"), "*.moonwake-preset");
    const auto flags = juce::FileBrowserComponent::canSelectFiles
        | (importing ? juce::FileBrowserComponent::openMode
                     : juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::warnAboutOverwriting);
    fileChooser->launchAsync (flags,
        [safe = juce::Component::SafePointer<MainComponent> (this), kind, id, importing] (const juce::FileChooser& chooser)
        {
            if (safe == nullptr || chooser.getResult() == juce::File{}) return;
            const auto result = importing ? safe->controller.importPreset (chooser.getResult())
                : safe->controller.exportPreset (kind, id, chooser.getResult());
            safe->refreshPresetControls();
            if (result.failed()) safe->showStatus (result.getErrorMessage(), true);
            else if (! importing) safe->showExportedFile (chooser.getResult());
        });
}

void MainComponent::updateTransportState()
{
    loudnessControls.refresh (restoreStatus != RestoreStatus::loading && ! pluginInsertionInProgress);
    if (queueViewVersion != controller.getPlaybackQueueVersion()) refreshPlaylist();
    auto state = controller.getViewState();
    const auto dop = pollDop (state);
    const bool dopActive = dop.carrierRate > 0;
    dailyListeningState = state;
    if (dailySettings && settingsDrawerOpen) dailySettings->refresh();
    if (showingSystemPlayback != state.systemPlaybackActive)
    {
        showingSystemPlayback = state.systemPlaybackActive;
        if (showingSystemPlayback)
        {
            const PluginControlScope control;
            floatingRows.clear();
            for (auto& row : effectRows) row->suspendEditor();
            visualizerWindows.closeAll();
            effectsBrowserOpen = false;
        }
        resized();
    }
    const auto revision = controller.musicSources().view().revision;
    const auto sourcesChanged = revision != sourceViewRevision;
    if (sourcesChanged)
    {
        sourceViewRevision = revision;
        musicSourcesPanel.refresh();
        if (MusicSourceRuntime::available)
        {
            onlineMusicPanel.refresh();
            if (onlineMusicPanel.isShowing()) musicLibraryPanel.updateNavigation (true);
        }
    }
    const auto display = controller.displayPlayback();
    const auto* displayTrack = display.track();
    const auto showingIncoming = ! dopActive && displayTrack
        && (displayTrack == display.incoming || displayTrack->id != state.selectedTrackId);
    refreshSourceContent (displayTrack, sourcesChanged);
    setStatusError (StatusFeedback::ErrorSource::searchHistory, controller.musicSources().searchHistory().storageError());
    const auto remoteFailure = state.remotePlaybackError.isEmpty() ? juce::String {} : juce::String (state.remotePlaybackErrorId);
    setStatusError (StatusFeedback::ErrorSource::remotePlayback, remoteFailure,
                    remoteFailure.isEmpty() ? StatusFeedback::Formatter {}
                                            : [this] { return controller.remotePlaybackErrorText(); });
    const auto systemAudioSelected = state.liveInputSelected
        && controller.getSelectedAudioInputId() == moonwake::live::systemAudioDeviceID;
    if (state.liveInputSelected) queuedTransportCommands.clear();
    if (settingsDrawerOpen) audioSettingsPanel.refreshLiveInputStatus();
    const auto* peer = getTopLevelComponent()->getPeer();
    nowPlayingCoordinator.setNativeWindowHandle (peer != nullptr ? peer->getNativeHandle() : nullptr);
    nowPlayingCoordinator.update (
        state, juce::Time::getMillisecondCounterHiRes() / 1000.0,
        shouldDeferTransportCommands());
    setStatusError (StatusFeedback::ErrorSource::nowPlaying, nowPlayingCoordinator.getLastError());

    systemNowPlayingService.setEnabled (systemAudioSelected);
    const auto systemMedia = systemNowPlayingService.snapshot();
    const auto hasSystemMedia = state.liveInputSelected && systemMedia->hasMedia();
    const auto mediaPending = systemAudioSelected && ! systemMedia->availabilityResolved;
    if (! mediaPending)
        setStatusError (StatusFeedback::ErrorSource::systemNowPlaying,
                        systemAudioSelected ? systemMedia->error : juce::String {});
    const bool artworkPlaying = hasSystemMedia ? systemMedia->playing
        : ! state.liveInputSelected && state.isPlaying && ! state.loading;
    updateSourceEffects();
    albumArtwork.setPlaybackActive (artworkPlaying);
    lyricsAmbience.setPlaybackActive (artworkPlaying);
    updateDeckClock (display);
    if (hasSystemMedia)
        albumArtwork.setPlaybackPosition ("system:" + systemMedia->source + ":" + systemMedia->identity,
                                           systemPlaybackPosition (*systemMedia), systemMedia->durationSeconds);
    else if (dopActive)
        albumArtwork.setPlaybackPosition (state.selectedTrackId, state.positionSeconds, state.lengthSeconds);
    else if (! displayTrack && ! mediaPending)
        albumArtwork.setPlaybackPosition ({}, 0.0, 0.0);
    if (! mediaPending)
    {
        systemPreviousButton.setEnabled (hasSystemMedia && systemMedia->canSkip);
        systemPlayPauseButton.setEnabled (hasSystemMedia && systemMedia->canPlayPause);
        systemNextButton.setEnabled (hasSystemMedia && systemMedia->canSkip);
        systemSeekSlider.setEnabled (hasSystemMedia && systemMedia->canSeek);
        systemShuffleButton.setEnabled (hasSystemMedia && systemMedia->canShuffle);
        systemRepeatButton.setEnabled (hasSystemMedia && systemMedia->canRepeat);
        const auto systemShuffleOn = systemMedia->shuffleMode == 2 || systemMedia->shuffleMode == 3;
        systemShuffleButton.setToggleState (systemShuffleOn, juce::dontSendNotification);
        systemShuffleButton.setTitle (! systemShuffleButton.isEnabled() ? I18n::tr ("player.noSourceShuffle")
            : systemShuffleOn ? I18n::tr ("player.shuffleOnInSourcePlayer") : I18n::tr ("player.shuffleOffInSourcePlayer"));
        systemShuffleButton.setTooltip (! systemShuffleButton.isEnabled() ? I18n::tr ("player.sourcePlayerDoesNotProvideShuffleControl")
            : systemShuffleOn ? I18n::tr ("player.sourceShuffleOnHint")
                              : I18n::tr ("player.sourceShuffleOffHint"));
        const auto systemRepeat = systemMedia->repeatMode == 2 ? RepeatMode::one
                                : systemMedia->repeatMode == 3 ? RepeatMode::all : RepeatMode::off;
        updateRepeatButton (systemRepeatButton, systemRepeat, true);
        const auto displayedSystemPosition = systemPlaybackPosition (*systemMedia);
        if (! systemSeekGestureInProgress)
            systemSeekSlider.setValue (systemMedia->durationSeconds > 0.0
                ? displayedSystemPosition / systemMedia->durationSeconds : 0.0, juce::dontSendNotification);
        const auto systemPlaybackAction = systemMedia->playing ? I18n::tr ("player.pauseSourcePlayer") : I18n::tr ("player.playSourcePlayer");
        systemPlayPauseButton.setButtonText (systemPlaybackAction);
        systemPlayPauseButton.setTitle (systemPlaybackAction);
        systemPlayPauseButton.setTooltip (systemPlaybackAction);
        systemPlayPauseButton.getProperties().set (SkinComponentBindings::iconNameProperty,
                                                   systemMedia->playing ? "pause" : "play");
        queueToggleButton.setEnabled (! state.liveInputSelected);
        queueOpenButton.setEnabled (! state.liveInputSelected);
        if (! seekGestureInProgress)
            seekSlider.setValue (showingIncoming && display.duration > 0 ? display.position / display.duration : state.seekRatio,
                                 juce::dontSendNotification);

        if (activeLayoutState.liveInput != state.liveInputSelected
            || activeLayoutState.systemAudio != systemAudioSelected
            || activeLayoutState.systemMediaAvailable != hasSystemMedia)
        {
            if (state.liveInputSelected) setQueueOpen (false, false);
            resized();
        }
        const auto pauseAction = state.isPlaying || (state.loading && state.transportIntent == TransportIntent::playing);
        const auto transportAction = state.liveInputSelected
            ? (state.isPlaying ? I18n::tr ("player.stopMonitoring") : I18n::tr ("player.startMonitoring"))
            : (pauseAction ? I18n::tr ("player.pause") : I18n::tr ("player.play"));
        playPauseButton.setButtonText (transportAction);
        playPauseButton.setTooltip (systemAudioSelected
            ? (state.isPlaying ? I18n::tr ("player.stopMonitoringAndReturnAudioToThe")
                               : I18n::tr ("player.startMonitoringSystemAudioThroughMoonwake"))
            : transportAction);
        playPauseButton.setTitle (transportAction);
        playPauseButton.setDescription (state.liveInputSelected ? state.selectedTrackTitle
                                        : state.loading ? state.statusMessage : juce::String {});
        playPauseButton.getProperties().set (
            SkinComponentBindings::iconNameProperty,
            pauseAction ? (state.liveInputSelected ? "stop" : "pause") : "play");
        const auto formatSystemTime = [] (double seconds)
        {
            const auto total = static_cast<int64_t> (seconds);
            return juce::String (total / 60) + ":" + juce::String (total % 60).paddedLeft ('0', 2);
        };
        const auto playbackTime = dopActive
            ? PlaybackTimeText { formatSystemTime (dop.positionSeconds), formatSystemTime (dop.lengthSeconds) }
            : showingIncoming
            ? PlaybackTimeText { formatSystemTime (std::round (display.position)), formatSystemTime (std::round (display.duration)) }
            : state.liveInputSelected
            ? PlaybackTimeText { I18n::tr ("player.live"), {} } : controller.getPlaybackTimeParts();
        timeLabel.getProperties().set (SkinComponentBindings::elapsedTimeProperty, playbackTime.elapsed);
        timeLabel.getProperties().set (SkinComponentBindings::totalTimeProperty, playbackTime.total);
        timeLabel.setText (state.liveInputSelected ? I18n::tr ("player.liveInput") : playbackTime.elapsed + " / " + playbackTime.total,
                           juce::dontSendNotification);
        seekSlider.setEnabled (! state.liveInputSelected && state.lengthSeconds > 0.0);
        shuffleButton.setEnabled (! state.liveInputSelected);
        repeatButton.setEnabled (! state.liveInputSelected);
        repeatModeBox.setEnabled (! state.liveInputSelected);
        const auto systemElapsed = hasSystemMedia && systemMedia->hasPosition ? formatSystemTime (systemSeekGestureInProgress
            ? systemSeekSlider.getValue() * systemMedia->durationSeconds : displayedSystemPosition) : juce::String ("--:--");
        const auto systemTotal = hasSystemMedia && systemMedia->durationSeconds > 0.0
            ? formatSystemTime (systemMedia->durationSeconds) : juce::String ("--:--");
        systemTimeLabel.getProperties().set (SkinComponentBindings::elapsedTimeProperty, systemElapsed);
        systemTimeLabel.getProperties().set (SkinComponentBindings::totalTimeProperty, systemTotal);
        systemTimeLabel.setText (systemElapsed + " / " + systemTotal, juce::dontSendNotification);
        nowPlayingPositionLabel.setText (hasSystemMedia
            ? systemElapsed + " / " + systemTotal
            : displayTrack
                ? juce::String ((showingIncoming ? controller.getPlaylist().indexOfId (displayTrack->id) : state.selectedIndex) + 1).paddedLeft ('0', 2)
                    + " / " + juce::String (controller.getPlaylist().size()).paddedLeft ('0', 2) : juce::String {},
            juce::dontSendNotification);
        nowPlayingPositionLabel.setTooltip (hasSystemMedia ? I18n::tr ("player.playbackPositionReportedByTheSourcePlayer") : juce::String {});
        shuffleButton.setToggleState (state.shuffleEnabled, juce::dontSendNotification);
        shuffleButton.setTitle (state.shuffleEnabled ? I18n::tr ("player.shuffleOn") : I18n::tr ("player.shuffleOff"));
        shuffleButton.setTooltip (state.shuffleEnabled ? I18n::tr ("player.shuffleOnHint")
                                                       : I18n::tr ("player.shuffleOffHint"));
        updateRepeatButton (repeatButton, state.repeatMode, false);

        // Polling must not overwrite a choice before ComboBox delivers its asynchronous notification.
        if (lastSyncedRepeatMode != state.repeatMode)
        {
            switch (state.repeatMode)
            {
                case RepeatMode::all: repeatModeBox.setSelectedId (2, juce::dontSendNotification); break;
                case RepeatMode::one: repeatModeBox.setSelectedId (3, juce::dontSendNotification); break;
                case RepeatMode::off: repeatModeBox.setSelectedId (1, juce::dontSendNotification); break;
            }
            lastSyncedRepeatMode = state.repeatMode;
        }
    }
    else
    {
        for (auto* component : std::initializer_list<juce::Component*> {
                 &playPauseButton, &previousButton, &nextButton, &seekSlider,
                 &shuffleButton, &repeatButton, &repeatModeBox,
                 &systemPreviousButton, &systemPlayPauseButton, &systemNextButton,
                 &systemSeekSlider, &systemShuffleButton, &systemRepeatButton,
                 &queueToggleButton, &queueOpenButton, &nowPlayingFavourite })
            component->setEnabled (false);
    }
    volumeSlider.setValue (state.volume, juce::dontSendNotification);
    volumeSlider.setEnabled (restoreStatus != RestoreStatus::loading && ! dopActive);
    volumeSlider.setTooltip (dopActive ? I18n::tr ("player.dopUsesTheDACHardwareVolume") : I18n::tr ("player.outputVolume"));

    const bool monitorBypass = controller.getSpatialSettings().monitorBypassed && state.monitorMode != MonitorMode::speakers;
    const auto monitorSignal = OutputStageComponent::monitorDescription (state, monitorBypass);
    const bool hardwareInput = state.liveInputSelected && ! controller.isSpatialSourceAvailable();
    monitoringBox.setTooltip (monitorBypass ? I18n::tr ("player.monitorBypassedResumeHeadphoneRenderingInSpatial")
                                            : monitoringDescription (state.monitorMode));
    const auto outputLayoutsChanged = updateWorkspaceLayoutMenu (outputLayoutBox, mixLayoutCapacity (state.availableOutputChannels, state.monitorMode));
    if (lastSyncedOutputLayout != state.outputLayout || lastMonitorMode != state.monitorMode
        || lastMonitorCapacity != state.availableOutputChannels || lastMonitorBypass != monitorBypass
        || lastHardwareInput != hardwareInput)
    {
        monitoringBox.hidePopup();
        monitoringBox.clear (juce::dontSendNotification);
        addMonitoringChoices (*monitoringBox.getRootMenu(), state.outputLayout, state.monitorMode,
                              state.availableOutputChannels, 1, monitorBypass, hardwareInput);
        lastHardwareInput = hardwareInput;
        const juce::String destination = state.monitorMode == MonitorMode::speakers ? I18n::tr ("player.speakers") : I18n::tr ("player.headphones");
        monitorLabel.setText (destination, juce::dontSendNotification);
        monitoringBox.setTitle (monitorBypass ? SignalPath::monitorBypassText() : destination + I18n::tr ("player.monitoring"));
        lastMonitorBypass = monitorBypass;
        monitoringBox.setSelectedId (static_cast<int> (state.monitorMode) + 1, juce::dontSendNotification);
        lastMonitorMode = state.monitorMode;
        lastMonitorCapacity = state.availableOutputChannels;
    }
    if (outputLayoutsChanged || lastSyncedOutputLayout != state.outputLayout)
    {
        outputLayoutBox.setSelectedId (static_cast<int> (state.outputLayout) + 1, juce::dontSendNotification);
        lastSyncedOutputLayout = state.outputLayout;
    }
    outputLayoutBox.setTooltip (monitorSignal + "\n" + juce::String (getChannelCount (state.outputLayout)) + I18n::tr ("player.mixChannels"));

    if (! mediaPending)
    {
        if (state.liveInputSelected)
        {
            const auto input = controller.getLiveInputStatus();
            const auto presentation = buildLiveInputTechnicalPresentation (input, systemMedia.get());
            nowPlayingLabel.setText (hasSystemMedia ? systemMedia->title : state.selectedTrackTitle, juce::dontSendNotification);
            nowPlayingLabel.setTooltip (nowPlayingLabel.getText());
            const auto byline = hasSystemMedia ? systemMedia->artist
                + (systemMedia->album.isNotEmpty() ? juce::String::fromUTF8 (" \xc2\xb7 ") + systemMedia->album : juce::String {})
                : I18n::tr ("player.liveInput");
            trackMetaLabel.setText (byline, juce::dontSendNotification);
            trackMetaLabel.setTooltip (combineNowPlayingTooltip (hasSystemMedia ? byline : juce::String {},
                                                                 presentation.tooltip));
            artworkMetaLabel.setText (presentation.text, juce::dontSendNotification);
            artworkMetaLabel.setTooltip (presentation.tooltip);
            nowPlayingFormatLabel.setText (presentation.text, juce::dontSendNotification);
            nowPlayingFormatLabel.setTooltip (presentation.tooltip);
            if (hasSystemMedia)
            {
                currentArtwork.setImage (systemMedia->identity, systemMedia->title, systemMedia->artwork);
            }
            else
            {
                currentArtwork.setImage ({}, {}, {});
            }
        }
        else if (state.selectedIndex >= 0)
        {
            nowPlayingLabel.setText (displayTrack ? displayTrack->title : state.selectedTrackTitle, juce::dontSendNotification);

            if (const auto* track = displayTrack)
            {
                const auto separator = juce::String::fromUTF8 (" \xc2\xb7 ");
                const auto presentation = buildTrackTechnicalPresentation (*track, &state);
                const auto workByline = track->artist.isNotEmpty() || track->album.isNotEmpty()
                    ? (track->artist.isNotEmpty() ? track->artist : I18n::tr ("player.unknownArtist"))
                        + (track->album.isNotEmpty() && track->album != track->title
                               ? separator + track->album : juce::String{})
                    : track->file.getParentDirectory().getFileName();
                trackMetaLabel.setText (workspaceMode == WorkspaceMode::studio
                                            ? presentation.text
                                            : workByline,
                                        juce::dontSendNotification);
                artworkMetaLabel.setText (presentation.text, juce::dontSendNotification);
                artworkMetaLabel.setTooltip (presentation.tooltip);
                nowPlayingFormatLabel.setText (presentation.text, juce::dontSendNotification);
                nowPlayingFormatLabel.setTooltip (presentation.tooltip);
                nowPlayingLabel.setTooltip (track->title);
                trackMetaLabel.setTooltip (combineNowPlayingTooltip (workByline, presentation.tooltip));
                currentArtwork.setFile (track->id, track->title, currentCoverFile, currentCoverPreview);
            }
        }
        else
        {
            const auto emptyFormat = buildEmptyFormatPresentation();
            nowPlayingLabel.setText (I18n::tr ("player.noTrackLoaded"), juce::dontSendNotification);
            nowPlayingLabel.setTooltip ({});
            trackMetaLabel.setText (controller.getLibrary().getSavedTrackCount() == 0 && controller.getPlaylist().isEmpty()
                ? I18n::tr ("player.useMusicToAddAudio") : I18n::tr ("player.doubleClickASongOrPressPlay"), juce::dontSendNotification);
            trackMetaLabel.setTooltip ({});
            auto formats = controller.getRegisteredPluginFormats();
            for (auto& format : formats) if (format == "AudioUnit") format = "AU";
            artworkMetaLabel.setText (I18n::tr ("player.localAudio") + formats.joinIntoString (" + "), juce::dontSendNotification);
            artworkMetaLabel.setTooltip ({});
            currentArtwork.setImage ({}, {}, {});
            nowPlayingFormatLabel.setText (emptyFormat.text, juce::dontSendNotification);
            nowPlayingFormatLabel.setTooltip (emptyFormat.tooltip);
        }

        transportTitleLabel.setText (nowPlayingLabel.getText(), juce::dontSendNotification);
        transportTitleLabel.setTooltip (nowPlayingLabel.getText());
    }
    prepareQueueArtwork (display);

    const auto gain = static_cast<float> (state.volume);
    const auto decibels = gain > 0.00001f ? juce::Decibels::gainToDecibels (gain) : -100.0f;
    volumeValueLabel.setText (dopActive ? "DAC" : gain > 0.00001f ? I18n::decimal (decibels, 1) + " dB" : "-inf dB",
                              juce::dontSendNotification);

    const auto& chain = controller.getEffectChain();
    juce::StringArray activeEffects;
    for (const auto& slot : chain.getSlots())
        if (slot.available && ! slot.bypassed)
            activeEffects.add (slot.pluginName);
    effectsSummaryLabel.setText (dopActive || state.systemPlaybackActive ? I18n::tr ("player.effectsBypassed")
        : I18n::format ("player.activeEffects", {{ "active", juce::String (state.allEffectsBypassed ? 0 : activeEffects.size()) },
                                                  { "total", juce::String (chain.size()) }}), juce::dontSendNotification);
    effectsSummaryLabel.setTooltip (dopActive ? I18n::tr ("player.dopBypassesAllProcessing") : state.systemPlaybackActive ? I18n::tr ("player.effectsAreBypassedDuringSystemPlayback")
        : state.allEffectsBypassed ? I18n::tr ("player.allEffectsBypassed") : activeEffects.joinIntoString ("\n"));
    const auto hasLoadedEffects = controller.hasActiveConsoleInserts();
    clearEffectTailsButton.setEnabled (restoreStatus != RestoreStatus::loading && hasLoadedEffects);
    bypassAllEffectsButton.setEnabled (restoreStatus != RestoreStatus::loading && (hasLoadedEffects || state.allEffectsBypassed));
    bypassAllEffectsButton.setToggleState (state.allEffectsBypassed, juce::dontSendNotification);
    bypassAllEffectsButton.setButtonText (consoleMixer.isVisible() ? I18n::tr ("player.bypassInserts")
        : state.allEffectsBypassed ? I18n::tr ("player.allBypassed") : I18n::tr ("player.bypassAllShort"));
    bypassAllEffectsButton.setTitle (state.allEffectsBypassed ? I18n::tr ("player.restoreAll") : I18n::tr ("player.bypassAllInserts"));
    bypassAllEffectsButton.setTooltip (state.allEffectsBypassed
        ? I18n::tr ("player.bypassRestore")
        : hasLoadedEffects ? I18n::tr ("player.bypassScope")
                           : I18n::tr ("player.noInsertsLoaded"));
    clearEffectTailsButton.setTooltip (clearEffectTailsButton.getToggleState() ? I18n::tr ("player.tailsCleared")
        : hasLoadedEffects ? I18n::tr ("player.clearChannelTails") : I18n::tr ("player.noInsertsLoaded"));
    effectsButton.setButtonText (I18n::tr ("player.effectsPrefix") + juce::String (chain.size()));

    auto signal = signalInputs (state);
    signal.dop = dop;
    int objectCount = -1;
    if (consoleMixer.isVisible() && signal.monitor.input == Spatial::Input::objects && state.isPlaying)
    {
        const auto scene = controller.getObjectScene();
        if (scene.available) objectCount = static_cast<int> (scene.points.size());
    }
    const auto path = SignalPath::overview (signal, controller.getSourceMonitor(), objectCount);
    const auto& deviceName = path.device.name;
    if (state.liveInputSelected)
    {
        const auto& input = signal.live;
        const auto processing = input.active && state.isPlaying;
        liveProcessing = processing;
        liveOutputLayout = state.outputLayout;
        liveOutputChannels = state.availableOutputChannels;
        float peak = 0.0f;
        for (const auto level : state.outputPeakLevels) peak = juce::jmax (peak, level);
        const auto status = input.error.isNotEmpty() ? I18n::tr ("player.inputError")
            : ! processing ? I18n::tr ("player.stopped")
            : input.waitingForInput ? I18n::tr ("player.waitingForInput")
            : juce::String (state.allEffectsBypassed ? I18n::tr ("player.fxBypassed") : I18n::tr ("player.live"));
        const auto livePath = state.selectedTrackTitle + juce::String::fromUTF8 (" → ") + status
            + juce::String::fromUTF8 (" → ") + deviceName;
        liveSignalLabel.setText (state.selectedTrackTitle, juce::dontSendNotification);
        liveStatusLabel.setText (status, juce::dontSendNotification);
        liveOutputLabel.setText (deviceName, juce::dontSendNotification);
        liveStatusLabel.setTooltip (livePath);
        liveOutputLabel.setTooltip (deviceName);
        liveStatusLabel.setTitle (I18n::tr ("player.inputMonitoring") + status);
        liveOutputLabel.setTitle (I18n::tr ("player.output") + deviceName);
        liveSignalLabel.setTooltip (livePath + (processing
            ? I18n::tr ("player.outputPeak") + I18n::decimal (juce::Decibels::gainToDecibels (peak, -100.0f), 1) + " dBFS"
            : "") + (input.error.isNotEmpty() ? "\n" + input.error : ""));
        liveSignalLabel.setTitle (I18n::tr ("player.input") + state.selectedTrackTitle);
    }
   #if JUCE_MAC
    const auto outputBackend = "CoreAudio";
   #else
    const auto outputBackend = I18n::tr ("player.audioOutput");
   #endif
    if (consoleMixer.isVisible()) consoleMixer.updateSignalPath (path);
    visualizerFeed.setSignalPath (path, state.deviceOutputLayout);
    if (dopActive)
    {
        deviceStatusLabel.setText (I18n::tr ("player.signalPathDoP")
            + (dop.playing ? I18n::tr ("player.playing") : I18n::tr ("player.paused")), juce::dontSendNotification);
        deviceStatusLabel.setTooltip (dopDeviceName + " / " + juce::String (dop.carrierRate) + " Hz DoP");
    }
    else if (state.systemPlaybackActive)
    {
        deviceStatusLabel.setText (I18n::tr ("player.signalPathSystemPlayback"), juce::dontSendNotification);
        deviceStatusLabel.setTooltip (state.audioDeviceName.isNotEmpty() ? state.audioDeviceName : I18n::tr ("player.systemPlaybackOutput"));
    }
    else
    {
        const auto deviceFormat = OutputStageComponent::deviceFormat (state);
        const auto& format = path.listeningFormat;
        const auto chevron = juce::String::fromUTF8 ("  ›");
        auto shortName = deviceName;
        if (const auto text = skinAdapter.textStyleFor (deviceStatusLabel, SkinRenderTarget::label, {}))
        {
            const auto width = text->bounds.getWidth();
            const auto fits = [&] (const auto& name) { return juce::GlyphArrangement::getStringWidth (text->font, name + chevron) <= width; };
            if (width > 0 && ! fits (shortName))
            {
                const auto end = juce::String::charToString (0x2026);
                while (shortName.isNotEmpty() && ! fits (shortName + end)) shortName = shortName.dropLastCharacters (1);
                shortName = shortName.trimEnd() + end;
            }
        }
        deviceStatusLabel.setText (shortName + chevron + (deviceFormat.isEmpty() ? juce::String() : "\n" + deviceFormat),
                                   juce::dontSendNotification);
        deviceStatusLabel.setTooltip (juce::String (outputBackend) + "\n" + deviceName
                                      + (format.isEmpty() ? juce::String {} : "\n" + format));
        outputStage.setState (state.outputLayout, workspaceMode, state.isPlaying, state.selectedTrackTitle,
                              deviceName, state.availableOutputChannels, state.outputPeakLevels, format);
        const auto meterReadings = controller.getOutputMeterReadings();
        outputStage.setMeterReadings (meterReadings);
        if (consoleMixer.isVisible())
        {
            auto& masterVu = consoleMixer.masterMeter();
            masterVu.setState (state.outputLayout, workspaceMode, state.isPlaying, state.selectedTrackTitle, deviceName,
                               state.availableOutputChannels, state.outputPeakLevels, format);
            masterVu.setMeterReadings (meterReadings);
            masterVu.setVuReferenceDb (controller.getVuReferenceDb());
            updateConsoleMeters (consoleMixer, meterModeBox.getSelectedId());
        }
        refreshConsole();
        if (consoleMixer.isVisible() && speakerRoom.isVisible()) speakerRoom.refreshMeters();
        outputMixer.setState (state.outputLayout, controller.getOutputChannelMix(), meterReadings.samplePeak);
        const bool headphones = state.monitorMode != MonitorMode::speakers;
        const bool calibrate = restoreStatus != RestoreStatus::loading && ! controller.isPresetApplyRunning();
        outputCalibration.setEnabled (calibrate);
        outputMixer.channelStripEditor().setEnabled (calibrate && ! headphones);
        const juce::String calibrationTitle = headphones ? I18n::tr ("player.headphoneEQ") : I18n::tr ("player.roomCalibration");
        auto& calibrationSection = settingsSectionButtons[static_cast<size_t> (SettingsSection::calibration)];
        if (calibrationSection.getButtonText() != calibrationTitle)
        {
            calibrationSection.setButtonText (calibrationTitle);
            calibrationSection.setTooltip (I18n::tr ("player.audio") + calibrationTitle);
        }
        calibrationTitleLabel.setText (calibrationTitle, juce::dontSendNotification);
        calibrationTitleLabel.setTooltip (headphones ? I18n::tr ("player.stereoCorrectionAfterTheMixAndHeadphone")
                                                     : I18n::tr ("player.speakerTrimDelayPolarityAndRoomEQ"));
        const auto& calibration = signal.calibration;
        const auto testSignal = signal.testSignal;
        if (headphones) outputCalibration.setHeadphoneState (signal.headphoneEq, state.audioSampleRate);
        else outputCalibration.setState (state.outputLayout, calibration, testSignal, state.audioSampleRate);
        if (outputMixer.isVisible())
        {
            outputMixer.channelStripEditor().setState (state.outputLayout, calibration, testSignal, state.audioSampleRate);
            outputMixer.refreshStripIndicators();
        }
    }
    if (! outputCalibration.isShowing() && ! outputMixer.channelStripEditor().isShowing())
        controller.stopCalibrationTestSignal();
    refreshLyricsTrack();
    if (! mediaPending)
    {
        transportArtistLabel.setText (nowPlayingArtistLabel.getText(), juce::dontSendNotification);
        transportArtistLabel.setTooltip (nowPlayingArtistLabel.getText());
    }
    visualizerFeed.setTrack (transportTitleLabel.getText(), nowPlayingArtistLabel.getText());
    refreshPresetControls();

    updateQueueSelectionActions();
    clearPlaylistButton.setEnabled (state.playlistSize > 0);
    musicLibraryPanel.updatePlayback();
    refreshDiscovery();
    if (indicatorPlaybackActive != state.isPlaying)
    {
        indicatorPlaybackActive = state.isPlaying;
        repaintPlaybackIndicators();
    }
    queueToggleButton.setToggleState (queueOpen, juce::dontSendNotification);
    queueToggleButton.setTooltip (queueOpen ? I18n::tr ("player.hidePlayQueue") : I18n::tr ("player.showPlayQueue"));
    const auto transportReady = restoreStatus != RestoreStatus::loading && ! mediaPending;
    playPauseButton.setEnabled (transportReady && (state.canPlay
        || (musicLibraryPanel.isActive() && musicLibraryPanel.canStartPlayback())));
    previousButton.setEnabled (transportReady && state.canGoPrevious);
    nextButton.setEnabled (transportReady && state.canGoNext);
    if (! transportReady || (state.liveInputSelected && ! hasSystemMedia))
        albumArtwork.setTransport ({});
    else if (hasSystemMedia)
        albumArtwork.setTransport ({ &systemPreviousButton, &systemPlayPauseButton, &systemNextButton,
                                     &systemSeekSlider, &volumeSlider, &systemShuffleButton, &systemRepeatButton,
                                     nullptr, &playPauseButton, &vuReferenceSlider });
    else
        albumArtwork.setTransport ({ &previousButton, &playPauseButton, &nextButton, &seekSlider, &volumeSlider,
                                     &shuffleButton, &repeatButton, &queueToggleButton, nullptr, &vuReferenceSlider });
}

bool MainComponent::shouldDeferTransportCommands() const
{
    return restoreStatus == RestoreStatus::loading
        || (! controller.isLiveInputSelected() && controller.getPlaylist().isEmpty()
            && (libraryImportService.isRunning() || ! pendingLibraryImports.empty()));
}

void MainComponent::dispatchQueuedTransportCommands()
{
    if (shouldDeferTransportCommands()) return;
    auto commands = std::move (queuedTransportCommands);
    queuedTransportCommands.clear();
    for (const auto& command : commands) handleRemoteTransportCommand (command);
    updateTransportState();
}

bool MainComponent::performPlayCommand (bool toggle)
{
    auto& dop = controller.singleTrackDop();
    if (const auto progress = dop.progress(); progress.carrierRate > 0)
    {
        if (toggle || ! progress.playing) reportDopAction (progress.playing ? dop.pause() : dop.resume());
        return true;
    }
    if (! controller.isLiveInputSelected() && controller.getLoadedTrackId().isEmpty())
    {
        if (musicLibraryPanel.isActive() && musicLibraryPanel.canStartPlayback())
            return musicLibraryPanel.startPlayback();
        const auto selected = queueSourceIndex (playlistTable.getSelectedRow());
        if (! musicLibraryPanel.isActive() && selected >= 0
            && (activeSkinLayoutEntry != SkinLayoutEntry::online || playlistTable.isShowing()))
            return controller.selectTrack (selected, true);
    }
    return toggle ? controller.playOrPause() : controller.setPlaying (true);
}

void MainComponent::handleRemoteTransportCommand (
    const RemoteTransportCommand& command)
{
    if (shouldDeferTransportCommands() || ! queuedTransportCommands.empty())
    {
        queuedTransportCommands.push_back (command);
        dispatchQueuedTransportCommands();
        return;
    }
    bool succeeded = true;
    switch (command.type)
    {
        case RemoteTransportCommandType::play:
            succeeded = performPlayCommand (false);
            break;
        case RemoteTransportCommandType::pause:
            if (auto& dop = controller.singleTrackDop(); dop.progress().carrierRate > 0)
                reportDopAction (dop.pause());
            else succeeded = controller.setPlaying (false);
            break;
        case RemoteTransportCommandType::togglePlayPause:
            succeeded = performPlayCommand (true);
            break;
        case RemoteTransportCommandType::next:
            succeeded = controller.nextTrack();
            refreshPlaylist();
            break;
        case RemoteTransportCommandType::previous:
            succeeded = controller.previousTrack();
            refreshPlaylist();
            break;
        case RemoteTransportCommandType::seekToSeconds:
            if (auto& dop = controller.singleTrackDop(); dop.progress().carrierRate > 0)
                reportDopAction (dop.seek (command.positionSeconds));
            else succeeded = controller.seekToSeconds (command.positionSeconds);
            break;
    }

    if (! succeeded) showStatus (controller.getLastStatusMessage(), true);
    updateTransportState();
}

void MainComponent::openPluginEditor (int effectIndex)
{
    if (juce::isPositiveAndBelow (effectIndex, static_cast<int> (effectRows.size())))
        effectRows[static_cast<size_t> (effectIndex)]->showEditorWindow();
}

void MainComponent::removeEffect (int effectIndex)
{
    const PluginControlScope control;
    if (juce::isPositiveAndBelow (effectIndex, static_cast<int> (effectRows.size())))
        effectRows[static_cast<size_t> (effectIndex)]->closeEditor();

    if (! controller.removeEffectAtIndex (effectIndex))
        showStatus (I18n::tr ("player.couldNotRemoveEffect"), true);

    refreshEffects();
}

void MainComponent::moveEffectFromDrag (int fromIndex, int yInRackContent)
{
    std::vector<int> heights;
    for (const auto& row : effectRows) heights.push_back (row->getHeight());
    const auto toIndex = calculateEffectDropIndex (yInRackContent, heights, effectRowGap);
    if (toIndex < 0 || toIndex == fromIndex)
        return;

    if (! controller.moveEffect (fromIndex, toIndex))
    {
        showStatus (I18n::tr ("player.couldNotReorderEffect"), true);
        return;
    }

    refreshEffects();
}

void MainComponent::closePluginEditors()
{
    const PluginControlScope control;
    floatingRows.clear();
    for (auto& row : effectRows) row->closeEditor();
    layoutEffects();
}

juce::File MainComponent::getStateDirectory() const
{
    return ProductPaths::applicationDataRoot();
}

juce::File MainComponent::getStateFile() const
{
    return getStateDirectory().getChildFile ("state.xml");
}

juce::File MainComponent::getPluginListFile() const
{
    return getStateDirectory().getChildFile ("plugins.xml");
}

#if JUCE_MAC
void MainComponent::chooseSessionBackup (bool importing, SessionBackup::Scope scope)
{
    const bool workspace = scope == SessionBackup::Scope::workspace;
    if (backupBusy || restoreStatus == RestoreStatus::loading || controller.isPresetApplyRunning())
    {
        showStatus (I18n::tr ("player.waitForTheCurrentBackupSessionOr"), true);
        return;
    }
    if ((! importing || workspace) && restoreStatus == RestoreStatus::failed)
    {
        showStatus (I18n::tr ("player.theSavedSessionCouldNotBeOpened"), true);
        return;
    }
    const juce::String extension = workspace ? ".moonwake-workspace" : ".moonwake-backup";
    const auto name = juce::Time::getCurrentTime().formatted ("Moonwake %Y-%m-%d") + extension;
    const auto suggested = juce::File::getSpecialLocation (juce::File::userDocumentsDirectory).getChildFile (name);
    backupChooser = std::make_unique<juce::FileChooser> (
        workspace ? (importing ? I18n::tr ("player.importWorkspaceLabel") : I18n::tr ("player.exportWorkspaceLabel"))
                  : (importing ? I18n::tr ("player.restoreFromBackupLabel") : I18n::tr ("player.exportEncryptedBackupLabel")),
        importing ? juce::File{} : suggested, "*" + extension);
    using Browser = juce::FileBrowserComponent;
    backupBusy = true;
    backupChooser->launchAsync (Browser::canSelectFiles | (importing ? Browser::openMode
        : Browser::saveMode | Browser::warnAboutOverwriting),
        [safe = juce::Component::SafePointer<MainComponent> (this), importing, scope, extension] (const juce::FileChooser& chooser)
        {
            if (! safe) return;
            const auto file = chooser.getResult();
            if (file == juce::File{}) { safe->backupBusy = false; return; }
            if (! importing && ! file.hasFileExtension (extension))
            {
                safe->backupBusy = false;
                safe->showStatus (I18n::format ("player.saveWithExtension", {{ "extension", extension }}), true);
                return;
            }
            safe->promptForBackupPassword (importing, file, scope);
        });
}

void MainComponent::runSessionBackup (bool importing, const juce::File& file, const juce::String& password, SessionBackup::Scope scope)
{
    std::unique_ptr<SessionBackup::Snapshot> snapshot;
    if (! importing)
    {
        snapshot = std::make_unique<SessionBackup::Snapshot>();
        lyricsAppearancePanel.commitPendingChanges();
        updateSkinPersistenceStateFromManager();
        juce::String error;
        if (! controller.captureStateSnapshot (snapshot->state, error, true))
        {
            backupBusy = false;
            showStatus (error, true);
            return;
        }
        if (scope == SessionBackup::Scope::session) snapshot->presets = controller.getPresetLibrary();
        snapshot->desktop = desktopIntegration->preferences();
    }
    const bool workspace = scope == SessionBackup::Scope::workspace;
    showStatus (workspace ? (importing ? I18n::tr ("player.checkingWorkspace") : I18n::tr ("player.encryptingWorkspace"))
                          : (importing ? I18n::tr ("player.checkingBackup") : I18n::tr ("player.encryptingBackup")));
    backupJob = std::async (std::launch::async,
        [safe = juce::Component::SafePointer<MainComponent> (this), importing, file, password, scope, workspace,
         backup = std::move (snapshot), root = getStateDirectory()]
        {
            std::optional<juce::Result> result;
            juce::String exceptionDetail;
            bool missingHome = false;
            try
            {
                const auto home = workspace ? root : backupPathBase();
                missingHome = home == juce::File {};
                if (! missingHome)
                    result = importing ? SessionBackup::stageImport (file, password, root, home, scope)
                                       : SessionBackup::exportFile (*backup, file, password, home, scope);
            }
            catch (const std::exception& error) { exceptionDetail = juce::String::fromUTF8 (error.what()); }
            catch (...) {} // An absent result shows the localized operation failure below.
            juce::MessageManager::callAsync ([safe, result, importing, workspace, missingHome, exceptionDetail]
            {
                if (! safe) return;
                safe->backupBusy = false;
                if (result && result->wasOk() && ! importing)
                {
                    safe->showStatus (workspace ? I18n::tr ("player.workspaceExported") : I18n::tr ("player.encryptedBackupExported"));
                    return;
                }
                juce::String failure;
                if (result) failure = I18n::diagnostic (result->getErrorMessage());
                else if (missingHome) failure = I18n::tr ("player.couldNotDetermineTheHomeDirectoryFor");
                else
                {
                    failure = workspace ? I18n::tr ("player.workspaceOperationFailed") : I18n::tr ("player.theBackupOperationCouldNotFinish");
                    if (exceptionDetail.isNotEmpty()) failure += " " + exceptionDetail;
                }
                juce::NativeMessageBox::showMessageBoxAsync (
                    failure.isNotEmpty() ? juce::MessageBoxIconType::WarningIcon : juce::MessageBoxIconType::InfoIcon,
                    workspace ? (importing ? I18n::tr ("player.importWorkspaceLabel") : I18n::tr ("player.exportWorkspaceLabel"))
                              : (importing ? I18n::tr ("player.restoreFromBackupLabel") : I18n::tr ("player.exportEncryptedBackupLabel")),
                    failure.isNotEmpty() ? failure
                                    : workspace ? I18n::tr ("player.quitAndReopenMoonwakeToApplyYour")
                                    : I18n::tr ("player.backupVerifiedQuitAndReopenMoonwakeTo")
                                     #if MOONWAKE_DISTRIBUTION_APPSTORE
                                      + I18n::tr ("player.selectMissingMusicFoldersAgainInSettings")
                                     #endif
                                      + I18n::tr ("player.changesMadeBeforeRestartingStayInThe"),
                    safe.getComponent());
            });
        });
}
#endif
