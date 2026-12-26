#include "ConsoleStripComponent.h"
#include "i18n/TranslationManager.h"
#include "OutputLayoutMenu.h"
#include "ConsoleChannelName.h"
#include "ui/SkinMenu.h"
#include "ConsoleKnob.h"
#include "ConsoleLayout.h"
#include "EqControls.h"
#include "JuceSkinAdapter.h"
#include <cmath>

namespace
{
constexpr auto target = SkinRenderTarget::channelMixer;
int stripHeaderHeight(int height)
{
    return height > 400 ? ConsoleLayout::sideHeader : height < 250 ? 24 : ConsoleLayout::compactHeader;
}

juce::String dbText(float value)
{
    return value <= -60.0f ? juce::String::fromUTF8("−∞") : juce::String(value, 1);
}

class StripInsertButton final : public juce::TextButton
{
  public:
    std::function<void()> drag, activate;
    void mouseDown(const juce::MouseEvent& event) override
    {
        dragged = false;
        juce::TextButton::mouseDown(event);
    }
    void mouseDrag(const juce::MouseEvent& event) override
    {
        if (!dragged && event.getDistanceFromDragStart() > 5 && drag)
        {
            dragged = true;
            drag();
        }
        juce::TextButton::mouseDrag(event);
    }
    void clicked() override
    {
        if (!dragged && activate)
            activate();
    }

  private:
    bool dragged = false;
};

class RoutePanControl final : public juce::PopupMenu::CustomComponent
{
public:
    RoutePanControl (float current, std::function<void (float)> changed) : CustomComponent (false)
    {
        title.setText (I18n::tr ("studio.pan"), juce::dontSendNotification);
        addAndMakeVisible (title);
        addAndMakeVisible (pan);
        pan.setRange (-1.0, 1.0, 0.01);
        pan.setTextBoxStyle (juce::Slider::TextBoxRight, false, 44, 20);
        pan.setDoubleClickReturnValue (true, 0.0);
        pan.setTitle (I18n::tr ("studio.sendOrRoutePan"));
        pan.setValue (current, juce::dontSendNotification);
        pan.onValueChange = [this, publish = std::move (changed)] { publish (static_cast<float> (pan.getValue())); };
    }
    ~RoutePanControl() override { setLookAndFeel (nullptr); }
    void getIdealSize (int& width, int& height) override { width = 190; height = 28; }
    void resized() override
    {
        auto area = getLocalBounds().reduced (3, 2);
        title.setBounds (area.removeFromLeft (36));
        pan.setBounds (area);
    }
private:
    juce::Label title;
    juce::Slider pan;
};

juce::PopupMenu::Options popupAt(juce::Component& targetComponent)
{
    return juce::PopupMenu::Options().withTargetComponent(&targetComponent);
}
} // namespace

class ConsoleStripComponent::Name final : public juce::Label
{
  public:
    explicit Name(ConsoleStripComponent& strip) : owner(strip)
    {
    }
    void mouseDown(const juce::MouseEvent& e) override
    {
        if (e.mods.isPopupMenu())
            owner.channelMenu();
        else
        {
            owner.select();
            juce::Label::mouseDown(e);
        }
    }

  private:
    ConsoleStripComponent& owner;
};

class ConsoleStripComponent::Fader final : public juce::Slider
{
  public:
    explicit Fader(ConsoleStripComponent& s) : strip(s)
    {
        setNormalisableRange(ConsoleStripComponent::meterRange());
        setSliderStyle(LinearVertical);
        setTextBoxStyle(NoTextBox, false, 0, 0);
        setDoubleClickReturnValue(true, 0);
        setScrollWheelEnabled(false);
        setViewportIgnoreDragFlag(true);
        setWantsKeyboardFocus(true);
    }
    void mouseDown(const juce::MouseEvent& e) override
    {
        strip.select();
        grabKeyboardFocus();
        fine = e.mods.isShiftDown();
        initial = getValue();
        const double thumbY = getHeight() - 17 - valueToProportionOfLength(initial) * travel();
        if (!fine && std::abs(thumbY - e.position.y) > 17.0)
        {
            setValue(
                proportionOfLengthToValue(juce::jlimit(0.0, 1.0, (getHeight() - 17.0 - e.position.y) / travel())),
                juce::sendNotificationSync);
            initial = getValue();
        }
    }
    void mouseDrag(const juce::MouseEvent& e) override
    {
        if (fine)
            setValue(initial - std::round(e.getDistanceFromDragStartY() / 3.0) * 0.1, juce::sendNotificationSync);
        else
            setValue(proportionOfLengthToValue(juce::jlimit(
                         0.0, 1.0, valueToProportionOfLength(initial) - e.getDistanceFromDragStartY() / travel())),
                     juce::sendNotificationSync);
    }
    void mouseUp(const juce::MouseEvent&) override
    {
        fine = false;
    }
    void paint(juce::Graphics& g) override
    {
        if (auto* skin = dynamic_cast<JuceSkinAdapter*>(&getLookAndFeel()))
        {
            SkinRenderContext ctx;
            ctx.bounds = ctx.contentBounds = getLocalBounds().toFloat();
            ctx.normalisedValue = valueToProportionOfLength(getValue());
            ctx.minimum = -60;
            ctx.maximum = 6;
            ctx.state.focused = JuceSkinAdapter::hasVisibleKeyboardFocus(*this);
            ctx.state.hover = isMouseOver();
            ctx.state.pressed = isMouseButtonDown();
            skin->drawCustomSlot(g, strip.owner, target, "strip.fader", SkinRenderTarget::linearSlider, ctx,
                                 strip.id);
        }
    }

  private:
    ConsoleStripComponent& strip;
    double travel() const
    {
        return juce::jmax(1.0, getHeight() - 34.0);
    }
    double initial = 0;
    bool fine = false;
};

class ConsoleStripComponent::PeakReadout final : public juce::Button
{
  public:
    explicit PeakReadout(ConsoleStripComponent& s) : juce::Button(I18n::tr ("studio.clearPeak")), strip(s)
    {
    }
    void paintButton(juce::Graphics& g, bool over, bool down) override
    {
        if (auto* skin = dynamic_cast<JuceSkinAdapter*>(&getLookAndFeel()))
        {
            SkinRenderContext ctx;
            ctx.bounds = ctx.contentBounds = getLocalBounds().toFloat();
            ctx.primaryText = getButtonText();
            ctx.state.hover = over;
            ctx.state.pressed = down;
            ctx.state.selected = strip.meter.clipped;
            ctx.state.focused = JuceSkinAdapter::hasVisibleKeyboardFocus(*this);
            skin->drawCustomSlot(g, strip.owner, target, "strip.peak", SkinRenderTarget::label, ctx, strip.id);
        }
    }

  private:
    ConsoleStripComponent& strip;
};

class ConsoleStripComponent::Thumbnail final : public juce::Button
{
  public:
    explicit Thumbnail(ConsoleStripComponent& s) : juce::Button(I18n::tr ("studio.parametricEq")), strip(s)
    {
    }
    void update(const OutputEqualizer& eq, double sampleRate)
    {
        response = calculateOutputEqualizerResponse(eq, sampleRate);
        bypassed = eq.bypassed;
        shaped = std::any_of(eq.bands.begin(), eq.bands.end(), [](const auto& band)
        {
            return band.isActive();
        });
        repaint();
    }
    void paintButton(juce::Graphics& g, bool over, bool down) override
    {
        auto bounds = getLocalBounds().toFloat().reduced(1.0f, 1.5f);
        auto ink = findColour(juce::Label::textColourId);
        if (auto* adapter = dynamic_cast<const JuceSkinAdapter*>(&getLookAndFeel()))
            if (const auto style = adapter->slotTextStyleFor(strip.owner, target, "strip.name", {}))
                if (!style->colour.isTransparent())
                    ink = style->colour;
        const bool isDark = ink.getPerceivedBrightness() > 0.5f;
        const auto wellFill = strip.owner.ink(isDark ? "colors.studio.strip.display" : "colors.listening.strip.display",
                                              isDark ? juce::Colour(0xff1d1e21) : juce::Colour(0xffe5e4df));
        if (over || JuceSkinAdapter::hasVisibleKeyboardFocus(*this))
        {
            g.setColour(wellFill.interpolatedWith(ink, down ? 0.14f : 0.07f));
            g.fillRoundedRectangle(bounds, 4.0f);
        }
        bounds.reduce(6.0f, 4.0f);
        if (!shaped)
        {
            const auto line = bounds.withSizeKeepingCentre(juce::jmin(46.0f, bounds.getWidth()), 1.0f);
            g.setColour(ink.withAlpha(over ? 0.65f : 0.28f));
            g.fillRect(line);
            g.setColour(ink.withAlpha(bypassed ? 0.32f : over ? 1.0f : 0.65f));
            for (float x : {0.15f, 0.5f, 0.85f})
                g.fillEllipse(line.getX() + x * line.getWidth() - 1.8f, line.getCentreY() - 1.8f, 3.6f, 3.6f);
            return;
        }
        g.setColour(ink.withMultipliedAlpha(0.14f));
        g.drawHorizontalLine(juce::roundToInt(bounds.getCentreY()), bounds.getX(), bounds.getRight());
        juce::Path curve;
        bool first = true;
        for (auto pt : response.points)
        {
            if (pt.frequencyHz > 20000)
                break;
            const float x =
                bounds.getX() + bounds.getWidth() * static_cast<float>(std::log10(pt.frequencyHz / 20.0) / 3.0);
            const float y = bounds.getCentreY() - bounds.getHeight() * juce::jlimit(-18.0f, 18.0f, pt.gainDb) / 36.0f;
            if (first)
                curve.startNewSubPath(x, y);
            else
                curve.lineTo(x, y);
            first = false;
        }
        const auto accent = strip.owner.ink(isDark ? "colors.console.focus" : "colors.console.eqLightPeak3", ink);
        if (shaped && !bypassed && !curve.isEmpty())
        {
            auto fill = curve;
            fill.lineTo(curve.getCurrentPosition().x, bounds.getCentreY());
            fill.lineTo(bounds.getX(), bounds.getCentreY());
            fill.closeSubPath();
            g.setColour(accent.withAlpha(0.18f));
            g.fillPath(fill);
        }
        g.setColour(bypassed ? ink.withAlpha(0.26f) : shaped ? accent : ink.withAlpha(0.48f));
        g.strokePath(curve, juce::PathStrokeType(1.35f, juce::PathStrokeType::curved));
    }

  private:
    ConsoleStripComponent& strip;
    OutputEqualizerResponse response;
    bool bypassed = false, shaped = false;
};

class ConsoleStripComponent::SoloSwitch final : public juce::ToggleButton
{
  public:
    explicit SoloSwitch(ConsoleStripComponent& s) : juce::ToggleButton("S"), strip(s)
    {
    }
    void clicked(const juce::ModifierKeys& mods) override
    {
        if (const auto* c = strip.state())
        {
            const bool safeClick = c->kind == ConsoleChannelKind::virtualBus && mods.isCommandDown();
            strip.mix(c->faderDb, c->muted, safeClick ? c->solo : !c->solo, safeClick ? !c->soloSafe : c->soloSafe);
        }
    }

  private:
    ConsoleStripComponent& strip;
};

class ConsoleStripComponent::InsertRow final : public juce::Component
{
  public:
    InsertRow(ConsoleStripComponent& ownerStrip, int stableId) : strip(ownerStrip), slotId(stableId)
    {
        addAndMakeVisible(power);
        addAndMakeVisible(open);
        addAndMakeVisible(more);
        more.setButtonText(juce::String::fromUTF8("⋮"));
        open.activate = [this]
        {
            if (strip.owner.onOpenInsert)
                strip.owner.onOpenInsert(strip.id, slotId);
        };
        open.drag = [this]
        {
            auto* dnd = juce::DragAndDropContainer::findParentDragContainerFor(this);
            if (dnd == nullptr)
                return;
            auto* data = new juce::DynamicObject();
            data->setProperty("type", "consoleInsert");
            data->setProperty("channel", strip.id);
            data->setProperty("slot", slotId);
            dnd->startDragging(juce::var(data), this);
        };
        power.onClick = [this]
        {
            const int i = strip.indexOf(slotId);
            if (i < 0)
                return;
            const bool bypass = !strip.state()->inserts.getSlot(i)->bypassed;
            strip.owner.changed(strip.owner.controller.setPluginBypassedInChannel(strip.id, i, bypass)
                                    ? juce::Result::ok()
                                    : juce::Result::fail(I18n::tr ("studio.couldNotChangeInsertBypass")));
        };
        more.onClick = [this]
        {
            juce::PopupMenu menu;
            menu.addItem(1, I18n::tr ("studio.replace"));
            menu.addItem(2, I18n::tr ("studio.removeLabel"));
            SkinMenu::show (std::move (menu), popupAt(more),
                               [safe = juce::Component::SafePointer<InsertRow>(this)](int item)
                               {
                                   if (!safe)
                                       return;
                                   auto& s = safe->strip;
                                   if (item == 1)
                                       s.addInsert(safe->slotId);
                                   if (item == 2 && s.indexOf(safe->slotId) >= 0)
                                   {
                                       const auto removed =
                                           s.owner.controller.removePluginFromChannel(s.id, s.indexOf(safe->slotId));
                                       s.owner.changed(removed ? juce::Result::ok()
                                                               : juce::Result::fail(s.owner.controller.getLastStatusMessage()));
                                   }
                               });
        };
    }
    void update(const EffectSlotState& slot)
    {
        open.setButtonText(slot.pluginName);
        const auto status = slot.pluginName + (slot.bypassed ? I18n::tr ("studio.bypassedSuffix") : "");
        open.setTitle(status);
        open.setEnabled(slot.available);
        open.setAlpha(slot.bypassed && slot.available ? 0.6f : 1.0f);
        open.setTooltip(slot.errorMessage.isNotEmpty() ? status + ": " + I18n::effectError (slot.errorMessage) : I18n::tr ("studio.open") + status);
        EqControls::setPower(power, !slot.bypassed);
        power.setTitle((slot.bypassed ? I18n::tr ("studio.enable") : I18n::tr ("studio.bypass")) + slot.pluginName);
        power.setTooltip(power.getTitle());
        more.setTitle(I18n::tr ("studio.insertOptionsFor") + slot.pluginName);
        more.setTooltip(I18n::tr ("studio.replaceOrRemove") + slot.pluginName);
        if (auto* skin = dynamic_cast<JuceSkinAdapter*>(&getLookAndFeel()))
            for (auto* child : std::array<juce::Component*, 3>{&power, &open, &more})
                skin->applySlotStyle(*child, strip.owner, target, "strip.insertSlot");
    }
    void resized() override
    {
        auto a = getLocalBounds();
        if (getWidth() < compactWidth)
        {
            open.setBounds(a.removeFromTop(a.getHeight() / 2));
            power.setBounds(a.removeFromLeft(a.getWidth() / 2));
            more.setBounds(a);
            return;
        }
        power.setBounds(a.removeFromLeft(29));
        more.setBounds(a.removeFromRight(19));
        open.setBounds(a);
    }
    static constexpr int compactWidth = 90;
    ConsoleStripComponent& strip;
    int slotId;

  private:
    juce::TextButton power, more;
    StripInsertButton open;
};

class ConsoleStripComponent::SendRow final : public juce::Component
{
  public:
    class SendSlider final : public juce::Slider
    {
      public:
        explicit SendSlider(ConsoleStripComponent& s) : strip(s) {}
        void paint(juce::Graphics& g) override
        {
            const auto start = getPositionOfValue(getMinimum());
            const auto end = getPositionOfValue(getMaximum());
            const auto handleX = getPositionOfValue(getValue());
            auto ink = findColour(juce::Label::textColourId);
            if (auto* adapter = dynamic_cast<const JuceSkinAdapter*>(&getLookAndFeel()))
                if (const auto style = adapter->slotTextStyleFor(strip.owner, target, "strip.name", {}))
                    if (!style->colour.isTransparent()) ink = style->colour;
            const auto centreY = getLocalBounds().toFloat().getCentreY();
            const juce::Rectangle<float> track(start, centreY - 1.5f, end - start, 3.0f);
            g.setColour(ink.withMultipliedAlpha(0.14f));
            g.fillRoundedRectangle(track, 1.5f);
            if (handleX > start)
            {
                g.setColour(strip.owner.ink("colors.console.amber", ink).withMultipliedAlpha(isEnabled() ? 0.85f : 0.25f));
                g.fillRoundedRectangle(track.withRight(handleX), 1.5f);
            }
            const bool highlighted = isMouseOverOrDragging() || JuceSkinAdapter::hasVisibleKeyboardFocus(*this);
            g.setColour(ink.withMultipliedAlpha(!isEnabled() ? 0.3f : highlighted ? 1.0f : 0.72f));
            g.fillEllipse(handleX - 2.5f, track.getCentreY() - 2.5f, 5.0f, 5.0f);
        }
      private:
        ConsoleStripComponent& strip;
    };

    SendRow(ConsoleStripComponent& s, juce::String sendId) : strip(s), id(std::move(sendId)), gain(s)
    {
        addAndMakeVisible(dest);
        addAndMakeVisible(tap);
        addAndMakeVisible(gain);
        addAndMakeVisible(level);
        level.setInterceptsMouseClicks(false, false);
        level.setJustificationType(juce::Justification::centred);
        dest.onClick = [this] { strip.routeMenu(id, false); };
        tap.onClick = [this]
        {
            if (auto v = value())
            {
                v->tap = v->tap == ConsoleSendTap::preFader ? ConsoleSendTap::postFader : ConsoleSendTap::preFader;
                apply(*v);
            }
        };
        gain.setRange(-60, 6, .1);
        gain.setDoubleClickReturnValue(true, 0);
        gain.setSliderStyle(juce::Slider::LinearHorizontal);
        gain.setTextBoxStyle(juce::Slider::NoTextBox, false, 0, 0);
        gain.setTextValueSuffix(" dB");
        gain.setScrollWheelEnabled(false);
        gain.setViewportIgnoreDragFlag(true);
        gain.onValueChange = [this]
        {
            if (auto v = value())
            {
                v->gainDb = static_cast<float>(gain.getValue());
                apply(*v);
            }
        };
    }
    void update(const ConsoleSendState& v)
    {
        const auto* destination = strip.owner.controller.getConsoleState().findChannel(v.targetChannelId);
        dest.setButtonText(destination ? consoleChannelDisplayName (*destination) : v.targetChannelId);
        dest.setAlpha(v.enabled ? 1.0f : 0.65f);
        const bool preFader = v.tap == ConsoleSendTap::preFader;
        tap.setButtonText(preFader ? I18n::tr ("studio.preFader") : I18n::tr ("studio.postFader"));
        tap.setTitle(I18n::tr ("studio.sendTo") + dest.getButtonText() + (preFader ? I18n::tr ("studio.beforeFader") : I18n::tr ("studio.afterFader")));
        tap.setTooltip(preFader ? I18n::tr ("studio.switchToPostFader") : I18n::tr ("studio.switchToPreFader"));
        gain.setValue(v.gainDb, juce::dontSendNotification);
        gain.setEnabled(v.enabled);
        gain.setTitle(I18n::tr ("studio.sendLevelTo") + dest.getButtonText());
        level.setText(v.enabled ? dbText(v.gainDb) : I18n::tr ("studio.off"), juce::dontSendNotification);
        const auto tip = I18n::tr ("studio.sendTo") + dest.getButtonText() + "  " + dbText(v.gainDb) + " dB"
                         + (v.enabled ? "" : I18n::tr ("studio.disabledSuffix"));
        dest.setTitle(tip);
        dest.setTooltip(tip + I18n::tr ("studio.changeDestinationEnableOrRemoveSend"));
        gain.setTooltip(tip + I18n::tr ("studio.doubleClickFor0Db"));
        if (auto* skin = dynamic_cast<JuceSkinAdapter*>(&getLookAndFeel()))
        {
            skin->applySlotStyle(dest, strip.owner, target, "strip.sendSlot");
            skin->applySlotStyle(tap, strip.owner, target, "strip.sendSlot");
            skin->applySlotStyle(level, strip.owner, target, "strip.gain");
        }
    }
    void resized() override
    {
        auto a = getLocalBounds();
        if (getWidth() < 92)
        {
            dest.setBounds(a.removeFromTop(16));
            gain.setBounds(a.removeFromBottom(10));
            tap.setBounds(a.removeFromLeft(juce::jmin(34, a.getWidth() / 2)));
            level.setBounds(a);
        }
        else
        {
            auto top = a.removeFromTop(20);
            tap.setBounds(top.removeFromRight(36));
            dest.setBounds(top);
            level.setBounds(a.removeFromRight(37));
            gain.setBounds(a);
        }
    }
    ConsoleStripComponent& strip;
    juce::String id;

  private:
    std::optional<ConsoleSendState> value() const
    {
        if (const auto* c = strip.state())
            for (const auto& send : c->sends)
                if (send.id == id)
                    return send;
        return std::nullopt;
    }
    void apply(const ConsoleSendState& v)
    {
        strip.owner.changed(strip.owner.controller.updateChannelSend(strip.id, v));
    }
    juce::TextButton dest, tap;
    SendSlider gain;
    juce::Label level;
};

ConsoleStripComponent::ConsoleStripComponent(ConsoleMixerComponent& m, ConsoleChannelId key)
    : id(std::move(key)), owner(m), name(std::make_unique<Name>(*this)), fader(std::make_unique<Fader>(*this)),
      miniEq(std::make_unique<Thumbnail>(*this)), solo(std::make_unique<SoloSwitch>(*this)),
      peak(std::make_unique<PeakReadout>(*this))
{
    for (auto* child : std::array<juce::Component*, 16>{name.get(), &reference, &pre, miniEq.get(), &rack,
                                                        &addEffect, &addSend, &route, &rackActions, fader.get(),
                                                        peak.get(), &gain, &mute, solo.get(), &dim, &mono})
        addAndMakeVisible(*child);
    reference.onClick = [this]
    {
        juce::PopupMenu choices;
        for (auto level : vuReferenceLevelsDb)
            choices.addItem(juce::String(level) + " dBFS", true, level == owner.controller.getVuReferenceDb(),
                            [safe = juce::Component::SafePointer<ConsoleStripComponent>(this), level]
                            {
                                if (safe)
                                {
                                    safe->owner.controller.setVuReferenceDb(level);
                                    safe->refresh();
                                }
                            });
        SkinMenu::show (std::move (choices), popupAt(reference));
    };
    rack.setViewedComponent(&rackContent, false);
    rack.setScrollBarsShown(true, false);
    rack.setScrollBarThickness(5);
    name->setJustificationType(juce::Justification::centred);
    name->onTextChange = [this]
    {
        if (const auto* c = state(); c && c->kind == ConsoleChannelKind::virtualBus)
            owner.changed(owner.controller.renameVirtualChannel(id, name->getText()));
    };
    miniEq->onClick = [this] { select(true); };
    pre.onClick = [this] { select(true); };
    route.onClick = [this] { routeMenu({}, false); };
    addEffect.onClick = [this] { addInsert(); };
    addSend.onClick = [this] { routeMenu({}, true); };
    rackActions.onClick = [this] { showRackActions(); };
    fader->onValueChange = [this]
    {
        if (auto* c = state())
            mix(static_cast<float>(fader->getValue()), c->muted, c->solo, c->soloSafe);
    };
    gain.setEditable(true, true, false);
    gain.setJustificationType(juce::Justification::centred);
    gain.onTextChange = [this]
    {
        if (auto* c = state())
        {
            if (const auto value = ConsoleKnob::parseValue(gain.getText(), "dB", *fader))
                mix(static_cast<float>(*value), c->muted, c->solo, c->soloSafe);
            else
                gain.setText(gainText(c->faderDb), juce::dontSendNotification);
        }
    };
    peak->onClick = [this] { owner.controller.clearConsoleMeter(id); };
    mute.onClick = [this]
    {
        if (auto* c = state())
            mix(c->faderDb, !c->muted, c->solo, c->soloSafe);
    };

    dim.onClick = [this]
    {
        owner.controller.setMasterDim(!owner.controller.isMasterDim());
        refresh();
    };
    mono.onClick = [this]
    {
        owner.controller.setMasterMonoCheck(!owner.controller.isMasterMonoCheck());
        refresh();
    };
    I18n::bind (*this, [this]
    {
        dim.setButtonText (I18n::tr ("studio.dim"));
        mono.setButtonText (I18n::tr ("studio.mono"));
        rack.setName (I18n::tr ("studio.insertsAndSends"));
        reference.setTooltip(I18n::tr ("studio.vuReferenceLevel"));
        miniEq->setTitle(I18n::tr ("studio.parametricEq"));
        miniEq->setTooltip(I18n::tr ("studio.editChannelEq"));
        pre.setTitle(I18n::tr ("studio.inputTrimAndPolarity"));
        addEffect.setTitle(I18n::tr ("studio.addInsert"));
        addEffect.setTooltip(I18n::tr ("studio.addAnInsert"));
        addSend.setTitle(I18n::tr ("studio.addSend"));
        addSend.setTooltip(I18n::tr ("studio.addASend"));
        rackActions.setTitle(I18n::tr ("studio.channelRackActions"));
        fader->setTooltip(I18n::tr ("studio.channelFaderShiftDragFor01"));
        gain.setTitle(I18n::tr ("studio.faderGainInDb"));
        peak->setTooltip(I18n::tr ("studio.clearPeakAndOverloadIndicator"));
        peak->setTitle(I18n::tr ("studio.clearPeak"));
        dim.setTooltip(I18n::tr ("studio.dimMonitorBy20Db"));
        mono.setTooltip(I18n::tr ("studio.monoMonitorCheck"));
        if (! getLocalBounds().isEmpty()) refresh();
    });
    setFocusContainerType(FocusContainerType::focusContainer);
    int order = 1;
    for (auto* control : getChildren())
        control->setExplicitFocusOrder(order++);
}

ConsoleStripComponent::~ConsoleStripComponent()
{
    rack.setViewedComponent(nullptr, false);
}
const ConsoleChannelState* ConsoleStripComponent::state() const
{
    return owner.controller.getConsoleState().findChannel(id);
}
void ConsoleStripComponent::select(bool expand)
{
    if (expand && owner.showingSource())
        owner.showBank (ConsoleMixerComponent::Bank::output);
    if (owner.onSelect)
        owner.onSelect(id, expand);
}
void ConsoleStripComponent::mix(float value, bool m, bool s, bool safe)
{
    owner.changed(owner.controller.setChannelMix(id, value, m, s, safe));
}
void ConsoleStripComponent::addInsert(int replace)
{
    if (owner.onAddInsert)
        owner.onAddInsert(id, replace);
}
void ConsoleStripComponent::showRackActions()
{
    const auto& config = owner.controller.getConsoleState();
    juce::PopupMenu menu;
    if (config.showInsertsRack)
        menu.addItem(1, I18n::tr ("studio.addInsert"));
    if (config.showSendsRack && id != "master")
        menu.addItem(2, I18n::tr ("studio.addSend"));
    if (config.showPreRack && !pre.isVisible())
        menu.addItem(3, pre.getTooltip());
    if (config.showEqMiniRack && !miniEq->isVisible())
        menu.addItem(4, I18n::tr ("studio.editParametricEq"));
    if (id != "master" && config.showRoutingRack && !route.isVisible())
        menu.addItem(5, route.getTitle());
    menu.addSeparator();
    menu.addSubMenu(I18n::tr ("studio.resetChannel"), owner.channelResetMenu(id));
    SkinMenu::show (std::move (menu), popupAt(rackActions), [safe = juce::Component::SafePointer<ConsoleStripComponent>(this)](int item)
    {
        if (!safe || item <= 0)
            return;
        if (item == 1)
            safe->addInsert();
        else if (item == 2 || item == 5)
            safe->routeMenu({}, item == 2);
        else
            safe->select(true);
    });
}
int ConsoleStripComponent::indexOf(int slotId) const
{
    if (const auto* c = state())
        for (int i = 0; i < c->inserts.size(); ++i)
            if (c->inserts.getSlot(i)->id == slotId)
                return i;
    return -1;
}

void ConsoleStripComponent::skinChildren()
{
    if (auto* skin = dynamic_cast<JuceSkinAdapter*>(&getLookAndFeel()))
    {
        const auto apply = [&](juce::Component& c, const char* slot)
        { skin->applySlotStyle(c, owner, target, slot); };
        apply(reference, "strip.route");
        apply(*name, "strip.name");
        apply(gain, "strip.gain");
        apply(mute, "strip.mute");
        apply(*solo, "strip.solo");
        apply(pre, "strip.route");
        apply(route, "strip.route");
        apply(addEffect, "strip.insertSlot");
        apply(addSend, "strip.sendSlot");
        apply(rackActions, "strip.route");
        apply(dim, "strip.action");
        apply(mono, "strip.action");
        apply(*fader, "strip.fader");
    }
}

juce::String ConsoleStripComponent::gainText(float value) const
{
    return dbText(value) + (owner.detailedRacks || value <= -60.0f ? "" : " dB");
}

void ConsoleStripComponent::refresh()
{
    const auto* c = state();
    if (!c)
        return;
    const auto channelName = consoleChannelDisplayName (*c);
    if (!name->isBeingEdited())
        name->setText(channelName, juce::dontSendNotification);
    name->setEditable(false, c->kind == ConsoleChannelKind::virtualBus);
    const auto role = c->role == ConsoleBusRole::aux ? I18n::tr ("studio.auxSuffix") : I18n::tr ("studio.groupSuffix");
    name->setTooltip(c->kind == ConsoleChannelKind::virtualBus
                         ? channelName + role + I18n::tr ("studio.doubleClickToRenameRightClickFor")
                         : channelName + I18n::tr ("studio.rightClickForResetOptions"));
    rackActions.setTooltip(channelName + I18n::tr ("studio.channelControlsAndReset"));
    fader->setTitle(channelName + I18n::tr ("studio.faderSuffix"));
    fader->setValue(juce::jlimit(-60.0, 6.0, static_cast<double>(c->faderDb)), juce::dontSendNotification);
    if (!gain.isBeingEdited())
        gain.setText(gainText(c->faderDb), juce::dontSendNotification);
    mute.setToggleState(c->muted, juce::dontSendNotification);
    mute.setTitle(I18n::tr ("studio.mute") + channelName);
    solo->setToggleState(c->solo, juce::dontSendNotification);
    solo->setButtonText(c->soloSafe ? "S*" : "S");
    solo->setTitle(I18n::tr ("studio.solo") + channelName);
    solo->setTooltip(c->soloSafe ? I18n::tr ("studio.soloSafeCommandClickToDisable")
                                 : I18n::tr ("studio.soloCommandClickABusForSolo"));
    dim.setToggleState(owner.controller.isMasterDim(), juce::dontSendNotification);
    mono.setToggleState(owner.controller.isMasterMonoCheck(), juce::dontSendNotification);
    if (displayedEq != c->equalizer || !juce::exactlyEqual(displayedRate, owner.rate))
    {
        displayedEq = c->equalizer;
        displayedRate = owner.rate;
        miniEq->update(displayedEq, displayedRate);
    }
    pre.setTooltip(I18n::tr ("studio.editTrim") + juce::String(c->trimDb, 1) + I18n::tr ("studio.dbAndPolarity")
                   + (c->polarityInverted ? I18n::tr ("studio.inverted") : ""));
    const auto* dest = owner.controller.getConsoleState().findChannel(c->outputRoute.targetChannelId);
    route.setTitle(I18n::tr ("studio.outputRoutingTo") + (dest ? consoleChannelDisplayName (*dest) : I18n::tr ("studio.none")));
    route.setTooltip(route.getTitle());
    const auto n = static_cast<size_t>(c->inserts.size());
    for (size_t i = 0; i < n; ++i)
    {
        const auto& slot = *c->inserts.getSlot(static_cast<int>(i));
        if (i >= inserts.size())
            inserts.emplace_back();
        if (!inserts[i] || inserts[i]->slotId != slot.id)
        {
            inserts[i] = std::make_unique<InsertRow>(*this, slot.id);
            rackContent.addAndMakeVisible(*inserts[i]);
        }
        inserts[i]->update(slot);
    }
    inserts.resize(n);
    for (size_t i = 0; i < c->sends.size(); ++i)
    {
        if (i >= sends.size())
            sends.emplace_back();
        if (!sends[i] || sends[i]->id != c->sends[i].id)
        {
            sends[i] = std::make_unique<SendRow>(*this, c->sends[i].id);
            rackContent.addAndMakeVisible(*sends[i]);
        }
        sends[i]->update(c->sends[i]);
    }
    sends.resize(c->sends.size());
    skinChildren();
    resized();
    refreshMeter();
    repaint();
}

void ConsoleStripComponent::refreshMeter()
{
    const bool wasSuppressed = meter.soloSuppressed;
    const bool wasClipped = meter.clipped;
    meter = owner.controller.getConsoleMeter(id);
    const auto heldDb = juce::Decibels::gainToDecibels(meter.hold, -60.0f);
    const auto suffix = !owner.detailedRacks && peak->getWidth() >= 78 && heldDb > -60.0f ? " dBFS" : "";
    peak->setButtonText((heldDb > 0.0f ? "+" : "") + dbText(heldDb) + suffix);
    if (wasClipped != meter.clipped)
    {
        peak->setDescription(meter.clipped ? I18n::tr ("studio.overloadAbove0Dbfs") : "");
        peak->repaint();
    }
    fader->setAlpha(mute.getToggleState() || meter.soloSuppressed ? 0.45f : 1.0f);
    if (wasSuppressed != meter.soloSuppressed)
    {
        setDescription(meter.soloSuppressed ? I18n::tr ("studio.silencedBySoloOnAnotherChannel") : "");
        fader->setDescription(getDescription());
        repaint();
    }
    else
        repaint(meterBounds);
}

void ConsoleStripComponent::layoutSlots(juce::Rectangle<int> bounds, bool showInserts, bool showSends)
{
    const int insertCount = showInserts ? static_cast<int>(inserts.size()) : 0;
    const int sendCount = showSends ? static_cast<int>(sends.size()) : 0;
    rack.setVisible(insertCount + sendCount > 0);
    rack.setBounds(bounds);
    constexpr int sendHeight = 40;
    const auto insertHeightFor = [](int width) { return width < InsertRow::compactWidth ? 38 : 22; };
    const auto heightFor = [&](int width) { return insertCount * insertHeightFor(width) + sendCount * sendHeight; };
    int width = bounds.getWidth();
    if (heightFor(width) > bounds.getHeight())
        width -= rack.getScrollBarThickness();
    width = juce::jmax(1, width);
    rackContent.setSize(width, juce::jmax(1, heightFor(width)));
    auto remaining = rackContent.getLocalBounds();
    for (auto& row : inserts)
    {
        row->setVisible(showInserts);
        if (showInserts)
            row->setBounds(remaining.removeFromTop(insertHeightFor(width)));
    }
    for (auto& row : sends)
    {
        row->setVisible(showSends);
        if (showSends)
            row->setBounds(remaining.removeFromTop(sendHeight));
    }
}

void ConsoleStripComponent::resized()
{
    const auto& config = owner.controller.getConsoleState();
    const auto* channel = state();
    const bool master = id == "master";
    const bool tall = getHeight() > 400;
    const bool compact = getHeight() < 250;
    const bool narrow = getWidth() < 90;
    const bool showInserts = config.showInsertsRack;
    const bool showSends = !master && config.showSendsRack;
    const bool detailed = owner.detailedRacks;
    const bool customRoute = channel && (channel->outputRoute.targetChannelId != "master"
        || channel->outputRoute.targetSlot != -1 || channel->outputRoute.targetRightSlot != -1);
    const bool routing = !master && getHeight() >= 200 && config.showRoutingRack && (detailed || customRoute);
    const bool populated = (showInserts && !inserts.empty()) || (showSends && !sends.empty());
    const bool fullRack = detailed && tall && !(master && populated);
    const bool showEq = config.showEqMiniRack && (fullRack || (!master && !populated));
    const bool adjusted = channel && (!juce::exactlyEqual(channel->trimDb, 0.0f) || channel->polarityInverted);
    const bool showPre = config.showPreRack && (fullRack || (!master && !populated
        && ((detailed && !showEq) || (adjusted && tall))));
    const bool combineActions = !fullRack || narrow;

    auto area = getLocalBounds().reduced(narrow ? 3 : 6, 0);
    const auto header = area.removeFromTop(stripHeaderHeight(getHeight()));
    auto row = header.withSizeKeepingCentre(header.getWidth(), tall ? 28 : 24);
    const int actionWidth = narrow ? 17 : 24;
    const int referenceWidth = juce::jmin(54, row.getWidth() / 3);
    const int margin = master ? referenceWidth : actionWidth;
    name->setBounds(row.reduced(margin, 0));
    reference.setVisible(master && !owner.speakerMap.isVisible());
    if (master && owner.speakerMap.isVisible())
    {
        auto selectors = row.removeFromLeft(referenceWidth);
        owner.speakerMap.setBounds(selectors.removeFromLeft(referenceWidth / 2 - 1));
        selectors.removeFromLeft(2);
        owner.speakerGroups.setBounds(selectors);
    }
    else if (master)
    {
        reference.setBounds(row.removeFromLeft(referenceWidth));
        reference.setButtonText((referenceWidth >= 46 ? "VU " : "") + juce::String(owner.controller.getVuReferenceDb()));
    }
    rackActions.setBounds(row.removeFromRight(actionWidth).withWidth(narrow ? 19 : actionWidth));
    area.removeFromTop(1);
    area.removeFromBottom(compact ? 4 : 6);
    auto switches = area.removeFromBottom(tall ? 28 : compact ? 20 : 24);
    const int gap = narrow ? 3 : 4;
    const int switchWidth = (switches.getWidth() - gap * (master ? 2 : 1)) / (master ? 3 : 2);
    mute.setBounds(switches.removeFromLeft(switchWidth));
    switches.removeFromLeft(gap);
    solo->setVisible(!master);
    dim.setVisible(master);
    mono.setVisible(master);
    if (master)
    {
        mono.setBounds(switches.removeFromRight(switchWidth));
        switches.removeFromRight(gap);
        dim.setBounds(switches);
    }
    else
        solo->setBounds(switches);

    // Keep the end stops level across the bank, even with a scrolling rack.
    const int rackHeight = tall ? (detailed ? 128 : ConsoleLayout::compactRack) : compact ? 52 : 60;
    const int padding = compact ? 2 : ConsoleLayout::rackPadding;
    const int faderSpace = compact ? 76 : 90;
    auto upper = area.removeFromTop(juce::jmin(rackHeight + 2 * padding, juce::jmax(0, area.getHeight() - faderSpace)))
                     .reduced(0, padding);
    if (master)
    {
        owner.masterVu.setBounds(upper.removeFromTop(tall && detailed ? 94 : upper.getHeight()));
        if (populated && (!tall || !detailed))
        {
            upper = area.removeFromLeft(area.getWidth() * 2 / 5);
            area.removeFromLeft(4);
        }
    }
    const auto centre = area.getCentreX();
    const int offset = juce::jlimit(19, 40, (area.getWidth() + gap) / 4);
    if (detailed)
    {
        auto values = area.removeFromBottom(tall ? 40 : 33).withTrimmedTop(11);
        const auto dx = juce::jmin(offset, values.getWidth() / 4);
        const auto valueWidth = dx * 2;
        peak->setBounds(values.withWidth(valueWidth).withCentre({centre - dx, values.getCentreY()}));
        gain.setBounds(values.withWidth(valueWidth).withCentre({centre + dx, values.getCentreY()}));
    }
    else
    {
        gain.setBounds(area.removeFromBottom(tall ? 32 : compact ? 20 : 24));
        peak->setBounds(area.removeFromTop(tall ? 24 : compact ? 16 : 18));
    }
    route.setVisible(routing);
    addEffect.setVisible(showInserts && !combineActions);
    addSend.setVisible(showSends && !combineActions);
    pre.setVisible(showPre);
    miniEq->setVisible(showEq);
    if (routing && channel)
    {
        auto output = upper.removeFromBottom(tall && detailed ? 29 : 20);
        const auto* dest = config.findChannel(channel->outputRoute.targetChannelId);
        const auto arrow = output.getWidth() >= 60 ? juce::String::fromUTF8("→ ") : juce::String();
        route.setButtonText(arrow + (dest ? consoleChannelDisplayName (*dest) : I18n::tr ("studio.none")));
        route.setBounds(output.reduced(0, tall ? 2 : 0));
    }
    if (addEffect.isVisible() || addSend.isVisible())
    {
        auto actions = master ? upper.removeFromRight(62) : upper.removeFromBottom(30);
        const bool paired = addEffect.isVisible() && addSend.isVisible();
        const auto placeAction = [](juce::TextButton& button, juce::Rectangle<int> bounds,
                                    const juce::String& label, const juce::String& abbreviation)
        {
            button.setBounds(bounds.reduced(1, 2));
            auto text = button.getTitle();
            if (auto* skin = dynamic_cast<JuceSkinAdapter*>(&button.getLookAndFeel()))
                if (const auto style = skin->textStyleFor(button, SkinRenderTarget::textButton, {}))
                {
                    const auto fits = [&](const juce::String& candidate)
                    {
                        return juce::GlyphArrangement::getStringWidth(style->font, candidate) <= style->bounds.getWidth();
                    };
                    if (!fits(text)) text = fits(label) ? label : abbreviation;
                }
            button.setButtonText(text);
        };
        if (addEffect.isVisible())
            placeAction(addEffect, actions.removeFromLeft(actions.getWidth() / (paired ? 2 : 1)), I18n::tr ("studio.insert"), I18n::tr ("studio.ins"));
        if (addSend.isVisible())
            placeAction(addSend, actions, I18n::tr ("studio.send"), I18n::tr ("studio.snd"));
    }

    if (showPre || showEq)
    {
        auto controls = upper.removeFromTop(populated ? 24 : upper.getHeight());
        if (showPre)
        {
            auto input = controls;
            if (showEq)
            {
                if (master || populated)
                    input = controls.removeFromLeft(juce::jmin(80, controls.getWidth() / 2));
                else
                    input = controls.removeFromTop(25);
            }
            else
                input = input.withSizeKeepingCentre(input.getWidth(), juce::jmin(26, input.getHeight()));
            pre.setBounds(input.reduced(0, 1));
            if (channel)
            {
                const auto value = juce::String(channel->trimDb, 1);
                const auto polarity = channel->polarityInverted ? juce::String::fromUTF8(" Ø") : juce::String();
                const auto caption = input.getWidth() >= 54 ? I18n::tr ("studio.trimPrefix") + value : value;
                pre.setButtonText(caption + (input.getWidth() >= 78 ? " dB" : "") + polarity);
            }
        }
        if (showEq)
            miniEq->setBounds(controls.reduced(0, 2));
    }
    layoutSlots(upper, showInserts, showSends);

    const int halfFader = juce::jlimit(12, 19, area.getWidth() / 2 - offset);
    fader->setBounds(centre + offset - halfFader, area.getY(), halfFader * 2, area.getHeight());
    const int meterWidth = narrow ? 4 : 6;
    meterBounds = area.withX(centre - offset - meterWidth / 2).withWidth(meterWidth).reduced(0, 17);
    scaleBounds = area.withX(centre - offset).withWidth(offset * 2);
}

const juce::NormalisableRange<double>& ConsoleStripComponent::meterRange()
{
    static const auto range = []
    {
        juce::NormalisableRange<double> levels(-60, 6, 0.1);
        levels.setSkewForCentre(-12);
        return levels;
    }();
    return range;
}

void ConsoleStripComponent::drawMeterScale(juce::Graphics& g, juce::Rectangle<int> meterBounds,
                                           juce::Rectangle<int> scaleBounds, const juce::Font& font,
                                           juce::Colour ink, bool narrow, bool detailed)
{
    const auto travel = static_cast<float>(meterBounds.getHeight());
    const auto yForDb = [&](double db)
    {
        return static_cast<float>(meterBounds.getBottom()) - travel * static_cast<float>(meterRange().convertTo0to1(db));
    };
    if (g.clipRegionIntersects(scaleBounds))
    {
        const auto labelFont = font.withHeight(narrow ? 10.0f : 11.5f);
        const auto mark = [&](int db, bool major)
        {
            const auto y = yForDb(db);
            const bool unity = db == 0;
            const float length = narrow ? (major ? 3.0f : 2.0f) : (unity ? 8.0f : major ? 5.0f : 3.0f);
            g.setColour(ink.withAlpha(unity ? 0.91f : major ? 0.55f : 0.25f));
            g.fillRect(static_cast<float>(meterBounds.getRight() + 3), y - 0.5f, length, unity ? 1.6f : 1.0f);
            if (!major) return;
            g.setFont(unity ? labelFont.boldened() : labelFont.withStyle(juce::Font::plain));
            g.setColour(ink.withAlpha(unity ? 1.0f : 0.66f));
            const auto label = db > 0 ? "+" + juce::String(db) : db == -60 ? juce::String::fromUTF8("−∞") : juce::String(db);
            g.drawFittedText(label, scaleBounds.getX(), juce::roundToInt(y) - 7, scaleBounds.getWidth(),
                             14, juce::Justification::centred, 1);
        };
        if (travel >= 200.0f && detailed)
        {
            for (int i = -24; i <= 6; ++i)
                mark(i, i % (i < -12 ? 6 : 3) == 0);
            for (int i : {-27, -30, -33, -36, -42, -48, -60}) mark(i, i == -36 || i == -60);
        }
        else if (travel >= 84.0f)
        {
            for (int i : {6, 0, -6, -12, -24, -60}) mark(i, true);
            if (travel >= 180.0f)
            {
                mark(-36, true);
                for (int i : {3, -3, -9, -18, -30, -42, -48}) mark(i, false);
            }
        }
        else
        {
            if (travel >= 58.0f) mark(6, true);
            mark(0, true);
            if (travel >= 38.0f) mark(-12, true);
            if (travel >= 20.0f) mark(-60, true);
        }
    }
}

void ConsoleStripComponent::paint(juce::Graphics& g)
{
    auto* skin = dynamic_cast<JuceSkinAdapter*>(&getLookAndFeel());
    const auto* c = state();
    if (!c || !skin) return;
    const bool selected = owner.controller.getConsoleState().selectedChannelId == id;
    const bool narrow = getWidth() < 90;
    const auto width = static_cast<float>(getWidth());
    SkinRenderContext ctx;
    ctx.bounds = ctx.contentBounds = getLocalBounds().toFloat();
    ctx.state.selected = selected;
    skin->drawCustomSlot(g, owner, target, id == "master" ? "master.surface" : "strip.surface",
                         SkinRenderTarget::surface, ctx, id);
    const auto style = skin->slotTextStyleFor(owner, target, "strip.name", ctx);
    const auto ink = style ? style->colour : findColour(juce::Label::textColourId);
    const auto font = style ? style->font : name->getFont();
    const bool dark = ink.getPerceivedBrightness() > 0.5f;
    const auto accent = owner.ink(dark ? "colors.studio.active" : "colors.listening.active", ink);
    if (selected)
    {
        g.setColour(accent);
        g.fillRoundedRectangle(width * 0.5f - 12.0f, 1.0f, 24.0f, 2.0f, 1.0f);
    }
    g.setColour(ink.withAlpha(0.10f));
    g.drawHorizontalLine(stripHeaderHeight(getHeight()), 0.0f, width);
    g.drawHorizontalLine((owner.detailedRacks ? fader->getY() : peak->getY()) - 1, 0.0f, width);
    if (owner.detailedRacks)
    {
        g.setFont(font.withHeight(narrow ? 9.0f : 10.0f));
        g.setColour(ink.withAlpha(0.7f));
        g.drawText(I18n::tr ("studio.peak"), peak->getX(), peak->getY() - 10, peak->getWidth(), 12, juce::Justification::centred);
        g.drawText(I18n::tr ("studio.gain"), gain.getX(), gain.getY() - 10, gain.getWidth(), 12, juce::Justification::centred);
    }
    if (meterBounds.isEmpty()) return;
    const auto ledWell = owner.ink(dark ? "colors.console.ledWell" : "colors.listening.strip.well", ink.withAlpha(0.1f));
    const auto clip = owner.ink("colors.console.ledClip", ink);
    const auto warn = owner.ink("colors.console.ledWarn", ink);
    drawMeterScale(g, meterBounds, scaleBounds, font, ink, narrow, owner.detailedRacks);

    // A solo cut is independent of the channel's own mute switch.
    if (meter.soloSuppressed && !c->muted)
    {
        const auto badge = scaleBounds.withY(fader->getY()).withHeight(13);
        g.setFont(font.withHeight(narrow ? 9.5f : 10.0f).boldened());
        g.setColour(dark ? warn : ink);
        g.drawFittedText(narrow ? I18n::tr ("studio.cut") : I18n::tr ("studio.soloCut"), badge, juce::Justification::centred, 1);
    }

    g.setColour(ledWell);
    g.fillRoundedRectangle(meterBounds.toFloat(), 2.0f);
    const auto db = [](float value) { return juce::Decibels::gainToDecibels(value, -60.0f); };
    ctx.bounds = ctx.contentBounds = meterBounds.withZeroOrigin().toFloat();
    ctx.state.selected = false;
    ctx.normalisedValue = fader->valueToProportionOfLength(db(meter.peak));
    const bool dimmed = c->muted || meter.soloSuppressed;
    if (dimmed) g.beginTransparencyLayer(0.45f);
    {
        juce::Graphics::ScopedSaveState localMeter(g);
        g.reduceClipRegion(meterBounds);
        g.setOrigin(meterBounds.getPosition());
        skin->drawCustomSlot(g, owner, target, "strip.meter", SkinRenderTarget::progressBar, ctx, id);
        if (owner.detailedRacks)
        {
            g.setColour(ledWell);
            for (int y = meterBounds.getHeight() - 4; y >= 0; y -= 4)
                g.fillRect(0, y, meterBounds.getWidth(), 1);
        }
        if (meter.hold > 0)
        {
            g.setColour(meter.clipped ? clip : owner.ink("colors.console.ledHold", warn));
            const auto top = juce::roundToInt((1.0 - meterRange().convertTo0to1(db(meter.hold))) * meterBounds.getHeight());
            g.fillRect(0, juce::jlimit(0, juce::jmax(0, meterBounds.getHeight() - 2), top - 1), meterBounds.getWidth(), 2);
        }
    }
    if (dimmed) g.endTransparencyLayer();
}
void ConsoleStripComponent::paintOverChildren(juce::Graphics& g)
{
    if (const auto* c = state(); c && c->kind == ConsoleChannelKind::virtualBus
        && getWidth() >= 90)
    {
        g.setFont(name->getFont().withHeight(9.0f).boldened());
        SkinRenderContext context;
        context.bounds = context.contentBounds = name->getBounds().toFloat();
        const auto* adapter = dynamic_cast<const JuceSkinAdapter*>(&getLookAndFeel());
        const auto style = adapter ? adapter->slotTextStyleFor(owner, target, "strip.name", context) : std::nullopt;
        const auto ink = style ? style->colour : findColour(juce::Label::textColourId);
        g.setColour(ink.withMultipliedAlpha(0.75f));
        g.drawFittedText(c->role == ConsoleBusRole::aux ? "AUX" : "GRP", name->getX() - 24, name->getY(), 24, name->getHeight(),
                         juce::Justification::centred, 1);
    }
}
void ConsoleStripComponent::mouseDown(const juce::MouseEvent& e)
{
    if (e.mods.isPopupMenu())
        channelMenu();
    else if (meterBounds.contains(e.getPosition()))
        owner.controller.clearConsoleMeter(id);
    else
        select();
}
bool ConsoleStripComponent::isInterestedInDragSource(const SourceDetails& drag)
{
    return drag.description.isObject() && drag.description["type"].toString() == "consoleInsert" && drag.description.hasProperty("slot");
}
void ConsoleStripComponent::itemDropped(const SourceDetails& drag)
{
    const auto source = drag.description["channel"].toString();
    const auto* channel = owner.controller.getConsoleState().findChannel(source);
    if (!channel || !state())
        return;
    int from = -1;
    for (int i = 0; i < channel->inserts.size(); ++i)
        if (channel->inserts.getSlot(i)->id == static_cast<int>(drag.description["slot"]))
            from = i;
    if (from < 0)
        return;
    const auto y = rackContent.getLocalPoint(this, drag.localPosition).y;
    const auto destination = std::find_if(inserts.begin(), inserts.end(), [y](const auto& row)
    {
        return row->isVisible() && y < row->getBottom();
    });
    const int to = static_cast<int>(std::distance(inserts.begin(), destination));
    if (source == id)
    {
        if (owner.controller.movePluginInChannel(id, from, juce::jmin(to, state()->inserts.size() - 1)) &&
            owner.onChanged)
            owner.onChanged();
    }
    else
        owner.controller.movePluginBetweenChannels(
            source, from, id, to,
            [safe = juce::Component::SafePointer<ConsoleMixerComponent>(&owner)](bool ok, const juce::String& error)
            {
                if (safe)
                    safe->changed(ok ? juce::Result::ok() : juce::Result::fail(error));
            });
}
void ConsoleStripComponent::channelMenu()
{
    const auto* c = state();
    if (!c)
        return;
    if (c->kind != ConsoleChannelKind::virtualBus)
    {
        SkinMenu::show (owner.channelResetMenu(id), popupAt(*name));
        return;
    }
    juce::PopupMenu menu, formats, colours;
    menu.addItem(1, I18n::tr ("studio.rename"));
    menu.addItem(2, I18n::tr ("studio.duplicate"));
    menu.addItem(3, I18n::tr ("studio.moveLeft"));
    menu.addItem(4, I18n::tr ("studio.moveRight"));
    for (int n = 0; n < 3; ++n)
        formats.addItem(10 + n,
                        std::array<juce::String, 3>{I18n::tr ("studio.mono"), I18n::tr ("studio.stereo"), I18n::tr ("studio.followMixLayout")}[static_cast<size_t>(n)], true,
                        static_cast<int>(c->busFormat) == n);
    menu.addSubMenu(I18n::tr ("studio.busWidth"), formats);
    const std::array<juce::String, 5> names{I18n::tr ("studio.copper"), I18n::tr ("studio.amber"), I18n::tr ("studio.emerald"), I18n::tr ("studio.blue"), I18n::tr ("studio.violet")};
    const std::array<const char*, 5> keys{"colors.console.eqLowShelf", "colors.console.eqPeak1",
                                          "colors.console.eqPeak2", "colors.console.eqPeak3",
                                          "colors.console.eqHighShelf"};
    for (int i = 0; i < 5; ++i)
        colours.addItem(20 + i, names[static_cast<size_t>(i)]);
    menu.addSubMenu(I18n::tr ("studio.channelColour"), colours);
    menu.addSeparator();
    menu.addSubMenu(I18n::tr ("studio.resetChannel"), owner.channelResetMenu(id));
    menu.addItem(5, I18n::tr ("studio.deleteChannel"));
    SkinMenu::show (std::move (menu),
        popupAt(*name),
        [safe = juce::Component::SafePointer<ConsoleStripComponent>(this), keys](int item)
        {
            if (!safe || item <= 0 || !safe->state())
                return;
            auto& m = safe->owner;
            const auto key = safe->id;
            if (item == 1)
            {
                safe->name->showEditor();
                return;
            }
            if (item == 2)
            {
                const auto s = m.controller.duplicateVirtualChannel(key);
                if (s.isNotEmpty() && m.onSelect)
                    m.onSelect(s, false);
                else if (s.isEmpty())
                    m.changed(juce::Result::fail(m.controller.getLastStatusMessage()));
                return;
            }
            if (item == 5)
            {
                m.changed(m.controller.removeVirtualChannel(key));
                return;
            }
            if (item >= 10 && item < 13)
            {
                m.changed(m.controller.setVirtualChannelBusFormat(key, static_cast<ConsoleBusFormat>(item - 10)));
                return;
            }
            if (item >= 20 && item < 25)
            {
                m.changed(m.controller.setVirtualChannelColour(
                    key, m.ink(keys[static_cast<size_t>(item - 20)], safe->state()->colour)));
                return;
            }
            int index = 0;
            for (const auto& ch : m.controller.getConsoleState().channels)
                if (ch.kind == ConsoleChannelKind::virtualBus)
                {
                    if (ch.id == key)
                        break;
                    ++index;
                }
            m.changed(m.controller.reorderVirtualChannel(key, index + (item == 3 ? -1 : 1)));
        });
}
void ConsoleStripComponent::routeMenu(const juce::String& sendId, bool newSend)
{
    const auto* c = state();
    if (!c)
        return;
    const bool isSend = newSend || sendId.isNotEmpty();
    juce::PopupMenu menu;
    using Safe = juce::Component::SafePointer<ConsoleStripComponent>;
    const Safe safe(this);
    std::map<ConsoleChannelId, juce::Result> validTargets;
    const auto checkDestination = [&] (const ConsoleChannelId& dest) -> juce::Result
    {
        auto candidate = owner.controller.getConsoleState();
        auto* trial = candidate.findChannel(id);
        ConsoleOutputRouteState routeValue{dest};
        ConsoleSendState sendValue;
        if (isSend)
        {
            auto it = std::find_if(trial->sends.begin(), trial->sends.end(),
                                   [&](const auto& x) { return x.id == sendId; });
            if (it != trial->sends.end())
                sendValue = *it;
            else
            {
                sendValue.id = juce::Uuid().toString();
                sendValue.gainDb = 0;
            }
            sendValue.targetChannelId = dest;
            sendValue.targetSlot = -1;
            sendValue.targetRightSlot = -1;
            if (it == trial->sends.end())
                trial->sends.push_back(sendValue);
            else
                *it = sendValue;
        }
        else
            trial->outputRoute = routeValue;
        return validateConsoleState (candidate, owner.layout);
    };
    const auto addChoice = [&](juce::PopupMenu& sub, const ConsoleChannelId& dest, const juce::String& title,
                               int slot = -1, int right = -1)
    {
        auto existing = validTargets.find (dest);
        if (existing == validTargets.end())
            existing = validTargets.emplace (dest, checkDestination (dest)).first;
        const auto& r = existing->second;
        juce::PopupMenu::Item item(title);
        item.isEnabled = r.wasOk();
        if (r.failed())
            item.text = title + "  (" + r.getErrorMessage() + ")";
        item.action = [safe, dest, slot, right, isSend, newSend, sendId]
        {
            if (!safe || !safe->state())
                return;
            auto& m = safe->owner;
            if (!isSend)
            {
                m.changed(m.controller.setChannelOutputRoute(safe->id, {dest, slot, 0, right}));
                return;
            }
            if (newSend)
            {
                m.changed(m.controller.addChannelSend(
                    safe->id, {juce::Uuid().toString(), dest, 0, ConsoleSendTap::postFader, true, slot, 0, right}));
                return;
            }
            for (auto current : safe->state()->sends)
                if (current.id == sendId)
                {
                    current.targetChannelId = dest;
                    current.targetSlot = slot;
                    current.targetRightSlot = right;
                    m.changed(m.controller.updateChannelSend(safe->id, current));
                    return;
                }
        };
        sub.addItem(std::move(item));
    };
    if (!isSend)
        addChoice(menu, "none", I18n::tr ("studio.noneSendsOnly"));
    for (const auto& dest : owner.controller.getConsoleState().channels)
    {
        if (dest.kind != ConsoleChannelKind::virtualBus && (isSend || dest.kind != ConsoleChannelKind::master))
            continue;
        const auto from = consoleChannelWidth(*c, owner.layout), to = consoleChannelWidth(dest, owner.layout);
        if (to > 1 && from <= 2 && from <= to && dest.id != id)
        {
            juce::PopupMenu routes;
            addChoice(routes, dest.id, I18n::tr ("studio.automatic"));
            const auto speakers = to == 2 ? juce::AudioChannelSet::stereo() : toAudioChannelSet(owner.layout);
            if (from == 1)
            {
                for (int i = 0; i < to; ++i)
                    addChoice(routes, dest.id,
                              localisedSpeakerName(speakers.getTypeOfChannel(i)), i);
                if (to == 2)
                    addChoice(routes, dest.id, I18n::tr ("studio.centreLR"), 2);
            }
            if (from == 2 || to > 2)
            {
                for (int a = 0; a < to; ++a)
                {
                    juce::PopupMenu pairs;
                    for (int b = 0; b < to; ++b)
                        if (a != b)
                            addChoice(pairs, dest.id,
                                      localisedSpeakerName(speakers.getTypeOfChannel(b)), a, b);
                    routes.addSubMenu(I18n::tr ("studio.leftTo") + juce::AudioChannelSet::getAbbreviatedChannelTypeName(
                                                       speakers.getTypeOfChannel(a)),
                                      pairs);
                }
            }
            menu.addSubMenu(consoleChannelDisplayName (dest), routes, routes.containsAnyActiveItems());
        }
        else
            addChoice(menu, dest.id, consoleChannelDisplayName (dest));
    }
    if (!newSend && consoleChannelWidth (*c,owner.layout) == 1)
    {
        ConsoleOutputRouteState selected = c->outputRoute;
        for (const auto& send : c->sends)
            if (send.id == sendId)
                selected = {send.targetChannelId,send.targetSlot,send.pan,send.targetRightSlot};
        const auto* destination = owner.controller.getConsoleState().findChannel (selected.targetChannelId);
        if (destination && (selected.targetRightSlot != -1 || consoleChannelWidth (*destination,owner.layout) == 2))
        {
            menu.addSeparator();
            auto pan = std::make_unique<RoutePanControl> (selected.pan,[safe,sendId,selected] (float value) mutable
            {
                if (!safe || !safe->state()) return;
                auto& m = safe->owner;
                if (selected.targetRightSlot == -1) selected.targetSlot = 2;
                selected.pan = value;
                if (sendId.isEmpty())
                {
                    if (safe->state()->outputRoute.targetChannelId == selected.targetChannelId)
                        m.changed (m.controller.setChannelOutputRoute (safe->id,selected));
                    return;
                }
                for (auto send : safe->state()->sends)
                    if (send.id == sendId && send.targetChannelId == selected.targetChannelId)
                    {
                        send.pan = value;
                        send.targetSlot = selected.targetSlot;
                        m.changed (m.controller.updateChannelSend (safe->id,send));
                        return;
                    }
            });
            pan->setLookAndFeel (&getLookAndFeel());
            menu.addCustomItem (1,std::move(pan),nullptr,I18n::tr ("studio.pan"));
        }
    }
    if (!newSend && isSend)
    {
        menu.addSeparator();
        for (const auto& send : c->sends)
            if (send.id == sendId)
                menu.addItem(I18n::tr ("studio.sendEnabled"), true, send.enabled,
                             [safe, sendId]
                             {
                                 if (safe && safe->state())
                                     for (auto s : safe->state()->sends)
                                         if (s.id == sendId)
                                         {
                                             s.enabled = !s.enabled;
                                             safe->owner.changed(
                                                 safe->owner.controller.updateChannelSend(safe->id, s));
                                             return;
                                         }
                             });
        menu.addItem(I18n::tr ("studio.removeSend"),
                     [safe, sendId]
                     {
                         if (safe)
                             safe->owner.changed(safe->owner.controller.removeChannelSend(safe->id, sendId));
                     });
    }
    auto& button = isSend ? addSend : route;
    SkinMenu::show (std::move (menu), popupAt(button.isVisible() ? button : rackActions));
}
