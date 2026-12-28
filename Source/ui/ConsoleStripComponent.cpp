#include "ConsoleStripComponent.h"
#include "i18n/NumberFormat.h"
#include "i18n/TranslationManager.h"
#include "OutputLayoutMenu.h"
#include "ConsoleChannelName.h"
#include "ui/SkinMenu.h"
#include "ConsoleKnob.h"
#include "ConsoleLayout.h"
#include "ConsolePalette.h"
#include "skin/PlayerComponentCatalog.h"
#include "EqControls.h"
#include "InteractiveEqDisplay.h"
#include "SkinFader.h"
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
    return value <= -60.0f ? juce::String::fromUTF8("−∞") : I18n::decimal (value, 1);
}

constexpr int labelledTicks[] {6, 0, -6, -12, -24, -36, -60};

int meterY(juce::Rectangle<int> travel, int db)
{
    const auto position = ConsoleStripComponent::meterRange().convertTo0to1(db);
    return travel.getBottom() - juce::roundToInt(travel.getHeight() * position);
}

void drawVuDial(juce::Graphics& g, juce::Rectangle<float> bounds, float deflection,
                const juce::String& label, const juce::Font& caption, const ConsolePalette& palette)
{
    constexpr float halfSweep = juce::degreesToRadians(51.f);
    const auto h = bounds.getHeight();
    const auto font = caption.withHeight(juce::jmin(caption.getHeight(), juce::jlimit(10.f, 12.f, h * 0.21f)));
    const auto legend = bounds.removeFromBottom(font.getHeight());
    // Pin the hub to the legend so narrow and wide dials share the same axis.
    const auto pivot = juce::Point<float>(bounds.getCentreX(), legend.getY() - 4.f);
    const bool numbers = h >= 40.f;
    const float radius = juce::jmin(pivot.y - bounds.getY() - 2.f - (numbers ? font.getHeight() : 0.f),
                                    (bounds.getWidth() * 0.5f - 3.f) / std::sin(halfSweep));
    if (radius <= 0) return;
    const auto angle = [](float position) { return (position * 2 - 1) * halfSweep; };
    const auto position = [](float db) { return juce::Decibels::decibelsToGain(db - 3.0f); };
    const auto point = [&](float a, float offset)
    {
        return pivot.getPointOnCircumference(radius + offset, a);
    };
    const auto arc = [&](float start, float finish, juce::Colour colour, float thickness)
    {
        juce::Path path;
        const auto r = radius - thickness * 0.5f;
        path.addCentredArc(pivot.x, pivot.y, r, r, 0, angle(start), angle(finish), true);
        g.setColour(colour);
        g.strokePath(path, juce::PathStrokeType(thickness));
    };
    const float zero = position(0);
    arc(0, zero, palette.ink2, 1.0f);
    arc(zero, 1, palette.clip, 2.0f);
    g.setFont(font);
    const auto offset = font.getHeight() * 0.7f;
    const bool outerLabels = point(halfSweep, offset).x + 10.f <= bounds.getRight();
    for (const int db : {-20, -10, -7, -5, -3, -2, -1, 0, 1, 2, 3})
    {
        const bool inner = db == -5 || db == 0;
        const bool outer = db == -20 || db == 3;
        const bool tick = inner || outer || db == -10;
        const auto a = angle(position(static_cast<float>(db)));
        g.setColour(db >= 0 ? palette.clip : tick ? palette.ink : palette.ink2);
        g.drawLine({point(a, 0), point(a, tick ? -4.5f : -2.5f)}, db == 0 ? 1.6f : 1.0f);
        if (!numbers || !tick || (!inner && !outerLabels)) continue;
        auto centre = point(a, offset);
        if (db == -10 && centre.x - point(angle(position(-20)), offset).x
                             < juce::GlyphArrangement::getStringWidth(font, "-20") + 1.f) continue;
        if (!outerLabels) centre.y = pivot.y - radius - font.getHeight() * 0.55f;
        const auto value = db > 0 ? "+3" : juce::String(db);
        g.drawText(value, juce::Rectangle<float>(20.f, font.getHeight()).withCentre(centre), juce::Justification::centred);
    }
    g.setColour(palette.ink2);
    g.drawText(label, legend, juce::Justification::centred);
    const auto tip = point(angle(deflection), 0);
    g.setColour(palette.accentInk);
    g.drawLine({pivot, tip}, 1.6f);
    g.fillEllipse(pivot.x - 3, pivot.y - 3, 6, 6);
    g.setColour(palette.well);
    g.fillEllipse(pivot.x - 1.25f, pivot.y - 1.25f, 2.5f, 2.5f);
}

class RoutePanControl final : public juce::PopupMenu::CustomComponent
{
public:
    RoutePanControl (float current, std::function<void (float)> changed) : CustomComponent (false)
    {
        title.setText (I18n::tr ("studio.pan"), juce::dontSendNotification);
        addAndMakeVisible (title);
        addAndMakeVisible (pan);
        pan.setRange (-1.0, 1.0, 0.01);
        ConsoleKnob::configureInput (pan, {});
        pan.textFromValueFunction = [] (double value) { return I18n::decimal (value, 2); };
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

ConsoleStripComponent::StripLabel::StripLabel(ConsoleStripComponent& ownerStrip, const char* slotName,
                                               const char* partName, const juce::String& key)
    : strip(ownerStrip), slot(slotName), part(partName), instance(key)
{
    setJustificationType(juce::Justification::centred);
    setRepaintsOnMouseActivity(true);
}

juce::TextEditor* ConsoleStripComponent::StripLabel::createEditorComponent()
{
    if (!dynamic_cast<JuceSkinAdapter*>(&getLookAndFeel())) return juce::Label::createEditorComponent();
    // The label draws the slot once. JUCE draws the editable glyphs, selection and caret in its child viewport.
    struct Editor final : juce::TextEditor
    {
        void paint(juce::Graphics&) override {}
    };
    auto* editor = new Editor();
    editor->setName(getName());
    return editor;
}

void ConsoleStripComponent::StripLabel::editorShown(juce::TextEditor* editor)
{
    if (auto* skin = dynamic_cast<JuceSkinAdapter*>(&getLookAndFeel()))
        skin->configureTextEditor(*editor);
    juce::Label::editorShown(editor);
}

void ConsoleStripComponent::StripLabel::paint(juce::Graphics& g)
{
    auto* skin = dynamic_cast<JuceSkinAdapter*>(&getLookAndFeel());
    if (!skin) return juce::Label::paint(g);
    SkinRenderContext ctx;
    strip.setSlotContext(ctx, *this, part, isBeingEdited());
    const bool selected = std::string_view(part) == "name" && strip.owner.controller.getConsoleState().selectedChannelId == strip.id;
    ctx.state = JuceSkinAdapter::stateFor(*this, isMouseOver(true), isMouseButtonDown(), selected);
    ctx.textAlignment = this == &strip.pre && !strip.owner.rowLabels.isEmpty() ? "left" : "center";
    ctx.primaryText = getText();
    if (auto* editor = getCurrentTextEditor())
    {
        if (const auto style = skin->slotTextStyleFor(strip.owner, target, slot, ctx))
        {
            if (editor->getFont() != style->font) editor->applyFontToAllText(style->font, true);
            if (editor->findColour(juce::TextEditor::textColourId) != style->colour)
                editor->applyColourToAllText(style->colour, true);
            const auto frame = style->bounds.getSmallestIntegerContainer().getIntersection(editor->getLocalBounds());
            const juce::BorderSize<int> border(frame.getY(), frame.getX(), editor->getHeight() - frame.getBottom(),
                                               editor->getWidth() - frame.getRight());
            if (editor->getBorder() != border) editor->setBorder(border);
            editor->setJustification(style->alignment);
        }
        ctx.primaryText.clear();
    }
    strip.drawLabelSlot(g, *skin, slot, std::move(ctx), strip.id + ":" + part + instance, isBeingEdited());
}

void ConsoleStripComponent::drawLabelSlot(juce::Graphics& g, JuceSkinAdapter& skin, const char* slot,
                                          SkinRenderContext ctx, const juce::String& key, bool editing) const
{
    const bool focused = ctx.state.focused;
    const auto bounds = ctx.bounds;
    skin.drawCustomSlot(g, owner, target, slot, SkinRenderTarget::label, std::move(ctx), key);
    if ((!focused && !editing)
        || (focused && skin.slotUsesContext(owner, target, slot, SkinRenderTarget::label, "state.focused"))
        || (editing && skin.slotUsesContext(owner, target, slot, SkinRenderTarget::label, "strip.editing")))
        return;
    const auto radius = skin.metricTokenFor(owner, target, "metrics.radius", 3.f);
    g.setColour(skin.colourTokenFor(owner, target, "colors.focus", findColour(juce::Label::textColourId)));
    g.drawRoundedRectangle(bounds.reduced(1.25f), radius, 1.5f);
}

class ConsoleStripComponent::Name final : public StripLabel
{
  public:
    explicit Name(ConsoleStripComponent& ownerStrip) : StripLabel(ownerStrip, "strip.name", "name") {}
    void mouseDown(const juce::MouseEvent& e) override
    {
        if (e.mods.isPopupMenu())
            strip.mouseDown(e);
        else
        {
            strip.select();
            juce::Label::mouseDown(e);
        }
    }
};

ConsoleStripComponent::Field::Field(ConsoleStripComponent& ownerStrip, const char* partName, const juce::String& key)
    : StripLabel(ownerStrip, "strip.gain", partName, key)
{
    setViewportIgnoreDragFlag(true);
}

void ConsoleStripComponent::Field::mouseDown(const juce::MouseEvent& e)
{
    if (value) initial = value();
    juce::Label::mouseDown(e);
}

void ConsoleStripComponent::Field::mouseDrag(const juce::MouseEvent& e)
{
    if (change && e.mouseWasDraggedSinceMouseDown())
    {
        const double delta = -e.getDistanceFromDragStartY() * (e.mods.isShiftDown() ? 0.1 : 0.4);
        change(initial + delta);
    }
}

void ConsoleStripComponent::Field::mouseUp(const juce::MouseEvent& e)
{
    if (e.mouseWasDraggedSinceMouseDown()) return;
    juce::Label::mouseUp(e);
    if (click && e.getNumberOfClicks() == 1) click();
}

void ConsoleStripComponent::Action::paintButton(juce::Graphics& g, bool over, bool down)
{
    auto* skin = dynamic_cast<JuceSkinAdapter*>(&getLookAndFeel());
    if (!skin) return juce::TextButton::paintButton(g, over, down);
    const bool overview = !strip.owner.rowLabels.isEmpty();
    const bool add = this == &strip.addEffect;
    SkinRenderContext ctx;
    strip.setSlotContext(ctx, *this, part);
    ctx.state = JuceSkinAdapter::stateFor(*this, over, down, getToggleState());
    ctx.primaryText = getButtonText();
    ctx.textAlignment = "center";
    if (add)
    {
        ctx.iconName = "add";
        ctx.iconPathData = PlayerComponentCatalog::fallbackIconPathData(ctx.iconName);
        ctx.iconPath = PlayerComponentCatalog::fallbackIconPath(ctx.iconName);
        ctx.primaryText = ctx.primaryText.isEmpty() ? "+" : "+ " + ctx.primaryText;
    }
    if (this == &strip.route && strip.id == "master")
        ctx.primaryText = juce::String::fromUTF8("→ ") + strip.owner.outputDestination;
    skin->drawCustomSlot(g, strip.owner, target, add && !overview ? "strip.action" : slot,
                         SkinRenderTarget::textButton, std::move(ctx), strip.id + ":" + part + instance);
}

class ConsoleStripComponent::Fader final : public juce::Slider
{
  public:
    explicit Fader(ConsoleStripComponent& s) : strip(s)
    {
        setNormalisableRange(ConsoleStripComponent::meterRange());
        ConsoleKnob::configureInput (*this, "dB");
        textFromValueFunction = [] (double value) { return I18n::decimal (value, 1) + " dB"; };
        setSliderStyle(LinearVertical);
        setTextBoxStyle(NoTextBox, false, 0, 0);
        setDoubleClickReturnValue(true, 0);
        setScrollWheelEnabled(false);
        setViewportIgnoreDragFlag(true);
        setWantsKeyboardFocus(true);
    }
    void mouseDown(const juce::MouseEvent& e) override
    {
        if (!isEnabled()) return;
        gesture.begin();
        strip.select();
        if (isShowing()) grabKeyboardFocus();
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
        if (!isEnabled()) return;
        gesture.drag(e);
        if (fine)
            setValue(initial - std::round(e.getDistanceFromDragStartY() / 3.0) * 0.1, juce::sendNotificationSync);
        else
            setValue(proportionOfLengthToValue(juce::jlimit(
                         0.0, 1.0, valueToProportionOfLength(initial) - e.getDistanceFromDragStartY() / travel())),
                     juce::sendNotificationSync);
    }
    void mouseUp(const juce::MouseEvent&) override
    {
        gesture.end();
        fine = false;
    }
    void enablementChanged() override
    {
        if (!isEnabled()) gesture.end();
        juce::Slider::enablementChanged();
    }
    void paint(juce::Graphics& g) override
    {
        if (auto* skin = dynamic_cast<JuceSkinAdapter*>(&getLookAndFeel()))
        {
            if (!strip.owner.rowLabels.isEmpty())
            {
                const ConsolePalette palette(*this);
                const auto track = getLocalBounds().reduced(0, 17);
                const int axis = track.getCentreX();
                const ConsoleLayout::StripMetrics metrics(strip.owner);
                const int thickness = metrics.pixels("faderTickWidth", 1, 0, 3);
                const auto unity = strip.owner.ink("colors.console.faderUnity", palette.ink2);
                const auto majorTick = strip.owner.ink("colors.console.faderMajor", palette.tick);
                const auto minorTick = strip.owner.ink("colors.console.faderMinor", palette.grid);
                const auto tick = [&](int db, bool major)
                {
                    const int end = juce::jmin(axis, db == 0 ? 16 : major ? 14 : 11);
                    const int y = meterY(track, db);
                    g.setColour(db == 0 ? unity : major ? majorTick : minorTick);
                    g.fillRect(axis - end, y - thickness / 2, end - 6, thickness);
                };
                for (int db : labelledTicks) tick(db, true);
                for (int db : {3, -3, -9, -18, -30, -48}) tick(db, false);
            }
            auto ctx = gesture.context();
            strip.setSlotContext(ctx, *this, "fader");
            ctx.displayValue = dbText(static_cast<float>(getValue())) + " dB";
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
    SkinFaderGesture gesture{*this};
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
            strip.setSlotContext(ctx, *this, "peak");
            ctx.primaryText = getButtonText();
            ctx.textAlignment = "center";
            ctx.state = JuceSkinAdapter::stateFor(*this, over, down, strip.meter.clipped);
            strip.drawLabelSlot(g, *skin, "strip.peak", std::move(ctx), strip.id);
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
        auto active = eq;
        active.bypassed = false;
        response = calculateOutputEqualizerResponse(active, sampleRate);
        bypassed = eq.bypassed;
        shaped = std::any_of(eq.bands.begin(), eq.bands.end(), [](const auto& band)
        {
            return band.isActive();
        });
        repaint();
    }
    void paintButton(juce::Graphics& g, bool over, bool down) override
    {
        const EqPlotStyle plot(strip.owner, target);
        const auto inset = plot.metric("thumbnailInset", 1.f);
        auto bounds = getLocalBounds().toFloat().reduced(inset, inset * 1.5f);
        auto ink = findColour(juce::Label::textColourId);
        if (auto* adapter = dynamic_cast<const JuceSkinAdapter*>(&getLookAndFeel()))
            if (const auto style = adapter->slotTextStyleFor(strip.owner, target, "strip.name", {}))
                if (!style->colour.isTransparent())
                    ink = style->colour;
        const bool isDark = ink.getPerceivedBrightness() > 0.5f;
        const ConsolePalette p(*this);
        const bool overview = !strip.owner.rowLabels.isEmpty();
        const auto wellFill = plot.colour("thumbnail", overview ? p.sink : strip.owner.ink(isDark ? "colors.studio.strip.display" : "colors.listening.strip.display",
                                              isDark ? juce::Colour(0xff1d1e21) : juce::Colour(0xffe5e4df)));
        const bool highlight = over || JuceSkinAdapter::hasVisibleKeyboardFocus(*this);
        g.setColour(highlight ? wellFill.interpolatedWith(ink, down ? 0.14f : 0.07f) : wellFill);
        g.fillRoundedRectangle(bounds, plot.metric("thumbnailRadius", 3.f));
        if (!overview)
        {
            g.setColour(plot.colour("grid", ink.withMultipliedAlpha(0.085f)));
            const float gridWidth = plot.metric("gridWidth", 1.f);
            for (const float position : {0.233f, 0.566f, 0.9f})
                plot.drawVerticalLine(g, bounds.getX() + position * bounds.getWidth(), bounds.getY(),
                                      bounds.getBottom(), gridWidth);
        }
        g.setColour(plot.colour("axis", overview ? (bypassed || shaped ? p.tick : p.accentInk)
                                                  : ink.withMultipliedAlpha(shaped ? 0.22f : 0.42f)));
        plot.drawHorizontalLine(g, bounds.getCentreY(), bounds.getX(), bounds.getRight(), plot.metric("axisWidth", 1.f));
        if (!shaped) return;
        bounds.reduce(0.0f, 3.0f);
        juce::Graphics::ScopedSaveState clip(g);
        g.reduceClipRegion(bounds.toNearestInt());
        const auto curve = EqPlotStyle::responsePath(bounds, response);
        const auto accent = plot.colour("trace", overview ? p.accentInk :
                                        strip.owner.ink(isDark ? "colors.console.focus" : "colors.console.eqLightPeak2", ink));
        if (!bypassed && !curve.isEmpty())
        {
            auto fill = curve;
            fill.lineTo(curve.getCurrentPosition().x, bounds.getCentreY());
            fill.lineTo(bounds.getX(), bounds.getCentreY());
            fill.closeSubPath();
            g.setColour(accent.withAlpha(0.18f));
            g.fillPath(fill);
        }
        g.setColour(bypassed ? plot.colour("bypassTrace", ink.withAlpha(0.26f)) : accent);
        g.strokePath(curve, juce::PathStrokeType(plot.metric(bypassed ? "bypassWidth" : "traceWidth", 1.35f),
                                                juce::PathStrokeType::curved));
    }

  private:
    ConsoleStripComponent& strip;
    OutputEqualizerResponse response;
    bool bypassed = false, shaped = false;
};

void ConsoleStripComponent::Switch::paintButton(juce::Graphics& g, bool over, bool down)
{
    auto* skin = dynamic_cast<JuceSkinAdapter*>(&getLookAndFeel());
    if (!skin) return juce::ToggleButton::paintButton(g, over, down);
    SkinRenderContext ctx;
    const bool muteButton = this == &strip.mute;
    strip.setSlotContext(ctx, *this, muteButton ? "mute" : "solo");
    ctx.primaryText = getButtonText();
    ctx.textAlignment = "center";
    ctx.state = JuceSkinAdapter::stateFor(*this, over, down, getToggleState());
    skin->drawCustomSlot(g, strip.owner, target, muteButton ? "strip.mute" : "strip.solo",
                         SkinRenderTarget::toggleButton, std::move(ctx), strip.id + (muteButton ? ":mute" : ":solo"));
}

void ConsoleStripComponent::Switch::clicked(const juce::ModifierKeys& mods)
{
    if (const auto* c = strip.state())
    {
        if (this == &strip.mute)
            return strip.mix(c->faderDb, !c->muted, c->solo, c->soloSafe);
        const bool safeClick = c->kind == ConsoleChannelKind::virtualBus && mods.isCommandDown();
        strip.mix(c->faderDb, c->muted, safeClick ? c->solo : !c->solo, safeClick ? !c->soloSafe : c->soloSafe);
    }
}

class ConsoleStripComponent::InsertRow final : public juce::Component
{
  public:
    class Button final : public juce::TextButton
    {
      public:
        std::function<void()> activate, options, floatEditor, bypass;
        std::function<void(bool)> drag;
        Button(InsertRow& row, const char* partName) : parent(row), part(partName) {}
        void paintButton(juce::Graphics& g, bool over, bool down) override
        {
            if (auto* skin = dynamic_cast<JuceSkinAdapter*>(&getLookAndFeel()))
                parent.paintControl(*skin, g, *this, part, over, down);
            else
                juce::TextButton::paintButton(g, over, down);
        }
        bool keyPressed(const juce::KeyPress& key) override
        {
            if (parent.overview() && bypass && !key.getModifiers().isAnyModifierKeyDown() &&
                (key.getTextCharacter() == 'b' || key.getTextCharacter() == 'B'))
            {
                bypass();
                return true;
            }
            if (parent.overview() && options && key.getKeyCode() == juce::KeyPress::F10Key && key.getModifiers().isShiftDown())
            {
                options();
                return true;
            }
            return juce::TextButton::keyPressed(key);
        }
        void mouseDown(const juce::MouseEvent& event) override
        {
            dragged = false;
            if (event.mods.isPopupMenu() && options)
            {
                dragged = true;
                return options();
            }
            if (floatEditor && event.getNumberOfClicks() > 1)
            {
                dragged = true;
                return floatEditor();
            }
            juce::TextButton::mouseDown(event);
        }
        void mouseDrag(const juce::MouseEvent& event) override
        {
            if (!dragged && event.getDistanceFromDragStart() > 5 && drag)
            {
                dragged = true;
                drag(event.mods.isAltDown());
            }
            juce::TextButton::mouseDrag(event);
        }
        void mouseUp(const juce::MouseEvent& event) override
        {
            if (!std::exchange(dragged, false))
                juce::TextButton::mouseUp(event);
            else
                setState(juce::Button::buttonNormal);
        }
        void clicked(const juce::ModifierKeys& mods) override
        {
            if (floatEditor && mods.isAltDown()) return floatEditor();
            if (activate) activate();
        }

      private:
        bool dragged = false;
        InsertRow& parent;
        const char* part;
    };

    static constexpr int rowHeight = 22;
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
        open.floatEditor = [this]
        {
            if (strip.owner.onFloatInsert) strip.owner.onFloatInsert(strip.id, slotId);
            else open.activate();
        };
        open.options = power.options = [this] { more.onClick(); };
        open.drag = [this](bool copy)
        {
            auto* dnd = juce::DragAndDropContainer::findParentDragContainerFor(this);
            if (dnd == nullptr)
                return;
            auto* data = new juce::DynamicObject();
            data->setProperty("type", "consoleInsert");
            data->setProperty("channel", strip.id);
            data->setProperty("slot", slotId);
            data->setProperty("copy", copy);
            dnd->startDragging(juce::var(data), this);
        };
        power.onClick = [this]
        {
            const int i = strip.indexOf(slotId);
            if (i < 0)
                return;
            strip.owner.changed(strip.owner.controller.toggleInsertBypass(strip.id, i)
                                    ? juce::Result::ok()
                                    : juce::Result::fail(I18n::tr ("studio.couldNotChangeInsertBypass")));
        };
        open.bypass = power.onClick;
        more.onClick = [this]
        {
            juce::PopupMenu menu;
            const bool globalBypass = strip.owner.controller.areAllEffectsBypassed();
            if (!open.isEnabled())
                SkinMenu::add (menu, "reload", 6, I18n::tr ("studio.retry"), !strip.owner.controller.isPresetApplyRunning());
            SkinMenu::add (menu, "openWindow", 3, I18n::tr ("studio.openInWindow"), open.isEnabled());
            SkinMenu::add (menu, "power", 4, globalBypass ? I18n::format ("studio.enableAndEndGlobalBypass", {{ "name", open.getButtonText() }})
                            : power.getToggleState() ? I18n::tr ("library.enable") : I18n::tr ("player.bypass"), open.isEnabled());
            menu.addSeparator();
            SkinMenu::add (menu, "replace", 1, I18n::tr ("studio.consoleReplace"));
            SkinMenu::add (menu, "copy", 5, I18n::tr ("studio.duplicate"), open.isEnabled());
            SkinMenu::add (menu, "remove", 2, I18n::tr ("studio.removeLabel"));
            SkinMenu::show (std::move (menu), popupAt(*this),
                               [safe = juce::Component::SafePointer<InsertRow>(this), globalBypass](int item)
                               {
                                   if (!safe)
                                       return;
                                   auto& s = safe->strip;
                                   if (item == 6)
                                   {
                                       s.owner.changed(s.owner.controller.retryPluginInChannel(s.id, safe->slotId));
                                       return;
                                   }
                                   if (item == 3) return safe->open.floatEditor();
                                   if (item == 4 && globalBypass == s.owner.controller.areAllEffectsBypassed())
                                       return safe->power.onClick();
                                   if (item == 5)
                                   {
                                       const int index = s.indexOf(safe->slotId);
                                       if (index >= 0)
                                           transfer(s, s.id, index, index + 1, PlayerController::InsertTransfer::copy);
                                       return;
                                   }
                                   if (item == 1)
                                       s.addInsert(*safe, safe->slotId);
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
    static void transfer(ConsoleStripComponent& dest, const ConsoleChannelId& from, int index, int position,
                         PlayerController::InsertTransfer mode)
    {
        dest.owner.controller.movePluginBetweenChannels(from, index, dest.id, position,
            [safe = juce::Component::SafePointer<ConsoleMixerComponent>(&dest.owner)](bool ok, const juce::String& error)
            {
                if (safe) safe->changed(ok ? juce::Result::ok() : juce::Result::fail(error));
            }, mode);
    }
    void update(const EffectSlotState& slot)
    {
        pluginIdentifier = slot.pluginIdentifier;
        available = slot.available;
        open.setButtonText(slot.pluginName);
        juce::StringArray words;
        words.addTokens(slot.pluginName, " /-_", "");
        words.removeEmptyStrings();
        monogram = words.size() > 1 ? words[0].substring(0, 1) + words[1].substring(0, 1).toUpperCase()
                                    : slot.pluginName.substring(0, 2);
        const bool globalBypass = strip.owner.controller.areAllEffectsBypassed();
        const bool bypassed = slot.bypassed || globalBypass;
        const auto status = slot.pluginName + (bypassed ? I18n::tr ("studio.bypassedSuffix") : "");
        open.setTitle(status);
        open.setEnabled(slot.available);
        open.setTooltip(slot.errorMessage.isNotEmpty() ? status + ": " + I18n::effectError (slot.errorMessage) :
                        I18n::format ("studio.consoleOpenInsertHint", {{ "name", status }}));
        EqControls::setPower(power, !bypassed);
        power.setTitle(consoleInsertPowerTitle(slot, globalBypass));
        power.setTooltip(power.getTitle());
        if (slot.available && overview())
            open.setTooltip(open.getTooltip() + juce::String::fromUTF8 ("\nB · ") + power.getTitle());
        more.setTitle(I18n::tr ("studio.insertOptionsFor") + slot.pluginName);
        more.setTooltip(I18n::format ("studio.consoleOptionsFor", {{ "name", slot.pluginName }}));
        repaint();
    }
    void paintControl(JuceSkinAdapter& skin, juce::Graphics& g, const juce::TextButton& child,
                      const char* part, bool over, bool down)
    {
        SkinRenderContext ctx;
        const bool editing = strip.owner.isEditingInsert && strip.owner.isEditingInsert(strip.id, slotId);
        strip.setSlotContext(ctx, child, part, editing, this);
        ctx.state = JuceSkinAdapter::stateFor(child, over, down, child.getToggleState());
        ctx.primaryText = child.getButtonText();
        if (&child == &open)
        {
            if (tiled()) ctx.primaryText = monogram;
            else
            {
                const auto font = skin.fontForTokens(strip.owner, target,
                    available && !power.getToggleState() ? "fonts.workspaceSemibold" : "fonts.workspaceControl",
                    getWidth() < 78 ? "metrics.textCaption" : "metrics.textSecondary",
                    child.getLookAndFeel().getTextButtonFont(open, child.getHeight()));
                ctx.primaryText = ConsolePalette(*this).insertLabel(pluginIdentifier, open.getButtonText(), font, child.getWidth());
            }
        }
        ctx.textAlignment = "center";
        if (&child == &power)
        {
            ctx.iconName = "power";
            ctx.iconPathData = PlayerComponentCatalog::fallbackIconPathData(ctx.iconName);
            ctx.iconPath = PlayerComponentCatalog::fallbackIconPath(ctx.iconName);
        }
        skin.drawCustomSlot(g, strip.owner, target, "strip.insertSlot", SkinRenderTarget::textButton, std::move(ctx),
                            strip.id + ":" + part + ":" + juce::String(slotId));
    }
    bool overview() const { return !strip.owner.rowLabels.isEmpty(); }
    bool tiled() const { return overview() && strip.owner.insertTiles; }
    void focusOfChildComponentChanged(FocusChangeType) override { repaint(); }
    std::optional<SkinExpressionValue> lookup(std::string_view path, const juce::Component& child) const
    {
        if (path == "insert.width") return static_cast<double>(getWidth());
        if (path == "insert.x") return static_cast<double>(child.getX());
        if (path == "insert.hover") return isMouseOver(true) || JuceSkinAdapter::hasVisibleKeyboardFocus(*this, true);
        if (path == "insert.bypassed") return power.getToggleState();
        if (path == "insert.available") return available;
        if (path == "insert.name") return open.getButtonText();
        if (path == "insert.color")
        {
            const ConsolePalette palette(*this);
            return !available ? palette.warn : power.getToggleState() ? palette.ink3 : palette.plugin(pluginIdentifier);
        }
        if (path == "insert.category")
        {
            const ConsolePalette palette(*this);
            if (const auto* info = palette.pluginInfo(pluginIdentifier)) return info->category;
            return juce::String();
        }
        return std::nullopt;
    }
    void resized() override
    {
        auto a = getLocalBounds();
        const bool overview = !strip.owner.rowLabels.isEmpty();
        power.setVisible(!overview || !strip.owner.insertTiles);
        more.setVisible(!overview || (!strip.owner.insertTiles && getWidth() >= 78));
        if (overview)
        {
            if (power.isVisible()) power.setBounds(a.removeFromLeft(getWidth() < 52 ? 14 : 18));
            if (more.isVisible()) more.setBounds(a.removeFromRight(17));
            open.setBounds(a);
            return;
        }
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
    juce::String monogram, pluginIdentifier;
    bool available = false;
    Button power{*this, "insertPower"}, more{*this, "insertMenu"}, open{*this, "insert"};
};

class ConsoleStripComponent::SendRow final : public juce::Component
{
  public:
    class SendSlider final : public juce::Slider
    {
      public:
        explicit SendSlider(SendRow& row) : send(row) {}
        void paint(juce::Graphics& g) override
        {
            auto* skin = dynamic_cast<JuceSkinAdapter*>(&getLookAndFeel());
            if (!skin) return juce::Slider::paint(g);
            SkinRenderContext ctx;
            send.strip.setSlotContext(ctx, *this, "sendGain");
            ctx.state = JuceSkinAdapter::stateFor(*this, isMouseOver(true), isMouseButtonDown());
            ctx.minimum = getMinimum();
            ctx.maximum = getMaximum();
            ctx.normalisedValue = valueToProportionOfLength(getValue());
            ctx.displayValue = getTextFromValue(getValue());
            skin->drawCustomSlot(g, send.strip.owner, target, "strip.sendGain", SkinRenderTarget::linearSlider,
                                 std::move(ctx), send.strip.id + ":" + send.id);
        }
      private:
        SendRow& send;
    };

    SendRow(ConsoleStripComponent& s, juce::String sendId)
        : strip(s), id(std::move(sendId)), dest(s, "strip.sendSlot", "send", {}, id),
          tap(s, "strip.sendSlot", "sendTap", {}, id), level(s, "sendLevel", id)
    {
        addAndMakeVisible(dest);
        addAndMakeVisible(tap);
        addAndMakeVisible(gain);
        addAndMakeVisible(level);
        level.value = [this] { return gain.getValue(); };
        level.change = [this](double v) { gain.setValue(v, juce::sendNotificationSync); };
        level.onTextChange = [this]
        {
            if (const auto v = ConsoleKnob::parseValue(level.getText(), "dB", gain))
                gain.setValue(*v, juce::sendNotificationSync);
            else if (strip.owner.onError)
                strip.owner.onError (I18n::tr ("status.chooseAFaderLevelBetween60And6"));
            if (auto current = value()) level.setText(dbText(current->gainDb), juce::dontSendNotification);
        };
        dest.onClick = [this] { strip.routeMenu(id, false); };
        tap.onClick = [this] { setTap(tap.getToggleState() ? ConsoleSendTap::postFader : ConsoleSendTap::preFader); };
        gain.setRange(-60, 6, .1);
        ConsoleKnob::configureInput (gain, "dB");
        gain.setDoubleClickReturnValue(true, 0);
        gain.setSliderStyle(juce::Slider::LinearHorizontal);
        gain.setTextBoxStyle(juce::Slider::NoTextBox, false, 0, 0);
        gain.textFromValueFunction = [] (double value) { return I18n::decimal (value, 1) + " dB"; };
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
    void setTap(ConsoleSendTap next)
    {
        if (auto send = value(); send && send->tap != next)
        {
            send->tap = next;
            apply(*send);
        }
    }
    void update(const ConsoleSendState& v)
    {
        const auto* destination = strip.owner.controller.getConsoleState().findChannel(v.targetChannelId);
        const auto destinationName = destination ? consoleChannelTargetName (strip.owner.controller.getConsoleState(), *destination) : v.targetChannelId;
        dest.setButtonText(destinationName);
        dest.setAlpha(v.enabled ? 1.0f : 0.65f);
        const bool preFader = v.tap == ConsoleSendTap::preFader;
        tap.setButtonText(preFader ? I18n::tr ("studio.preFader") : I18n::tr ("studio.postFader"));
        tap.setToggleState(preFader, juce::dontSendNotification);
        tap.setTitle(I18n::tr ("studio.sendTo") + destinationName + (preFader ? I18n::tr ("studio.beforeFader") : I18n::tr ("studio.afterFader")));
        tap.setTooltip(preFader ? I18n::tr ("studio.consolePreHint")
                               : I18n::tr ("studio.consolePostHint"));
        gain.setValue(v.gainDb, juce::dontSendNotification);
        gain.setEnabled(v.enabled);
        gain.setTitle(I18n::tr ("studio.sendLevelTo") + destinationName);
        level.setEnabled(v.enabled);
        if (!level.isBeingEdited()) level.setText(v.enabled ? dbText(v.gainDb) : I18n::tr ("studio.off"), juce::dontSendNotification);
        const auto tip = I18n::format (preFader ? "studio.consolePreSend" : "studio.consolePostSend",
                                       {{ "name", destinationName }, { "gain", dbText(v.gainDb) }})
                       + (v.enabled ? "" : I18n::tr ("studio.disabledSuffix"));
        dest.setTitle(tip);
        dest.setTooltip(tip + I18n::tr ("studio.changeDestinationEnableOrRemoveSend"));
        gain.setTooltip(tip + I18n::tr ("studio.doubleClickFor0Db"));
        level.setTitle(gain.getTitle());
        level.setTooltip(tip + I18n::tr ("studio.consoleDragToType"));
        if (auto* skin = dynamic_cast<JuceSkinAdapter*>(&getLookAndFeel()))
            skin->applySlotStyle(gain, strip.owner, target, "strip.sendGain");
    }
    void paint(juce::Graphics& g) override
    {
        if (strip.owner.rowLabels.isEmpty()) return;
        g.setColour(ConsolePalette(strip).well);
        g.fillRoundedRectangle(getLocalBounds().reduced(0, 1).toFloat(), 4);
    }
    void resized() override
    {
        auto a = getLocalBounds();
        const bool summary = !strip.owner.rowLabels.isEmpty();
        tap.setVisible(true);
        gain.setVisible(!summary);
        level.setEditable(false, summary, false);
        level.setInterceptsMouseClicks(summary, summary);
        if (summary)
        {
            a.reduce(1, 0);
            const bool stacked = strip.owner.stripWidth < ConsoleLayout::StripRows::inlineSendWidth;
            if (stacked) dest.setBounds(a.removeFromTop(a.getHeight() - 18));
            tap.setBounds(a.removeFromLeft(stacked ? juce::jmin(32, a.getWidth() / 2) : 29));
            a.removeFromLeft(1);
            level.setBounds(a.removeFromRight(stacked ? a.getWidth() : 32));
            if (!stacked) dest.setBounds(a);
        }
        else if (getWidth() < 92)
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
    Action dest, tap;
    SendSlider gain{*this};
    Field level;
};

ConsoleStripComponent::ConsoleStripComponent(ConsoleMixerComponent& m, ConsoleChannelId key)
    : id(std::move(key)), owner(m), name(std::make_unique<Name>(*this)), fader(std::make_unique<Fader>(*this)),
      miniEq(std::make_unique<Thumbnail>(*this)),
      peak(std::make_unique<PeakReadout>(*this))
{
    for (auto* child : std::array<juce::Component*, 16>{name.get(), &reference, &pre, &phase, &insertRack, &addEffect, &rack,
                                                        &route, &rackActions, fader.get(),
                                                        peak.get(), &gain, &mute, &solo, &dim, &mono})
        addAndMakeVisible(*child);
    setRepaintsOnMouseActivity(true);
    addMouseListener(&hoverListener, true);
    reference.onClick = [this]
    {
        juce::PopupMenu choices;
        owner.appendVuSettings (choices);
        SkinMenu::show (std::move (choices), popupAt(reference));
    };
    insertRack.setViewedComponent(&insertContent, false);
    insertRack.setScrollBarsShown(true, false);
    rackContent.addChildComponent(*miniEq);
    rackContent.addChildComponent(addSend);
    rack.setViewedComponent(&rackContent, false);
    name->onTextChange = [this]
    {
        if (const auto* c = state(); c && c->kind == ConsoleChannelKind::virtualBus)
            owner.changed(owner.controller.renameVirtualChannel(id, name->getText()));
    };
    miniEq->onClick = [this] { select(Section::equalizer); };
    pre.value = [this] { return state() ? state()->trimDb : 0.0f; };
    pre.change = [this](double value)
    {
        if (const auto* c = state())
        {
            const float db = static_cast<float>(juce::jlimit(-24.0, 12.0, std::round(value * 10) / 10));
            if (!juce::exactlyEqual(db, c->trimDb)) owner.changed(owner.controller.setChannelPre(id, db, c->polarityInverted));
        }
    };
    pre.click = [this] { select(Section::preamp); };
    pre.onTextChange = [this]
    {
        juce::Slider range;
        range.setRange(-24, 12, .1);
        if (const auto v = ConsoleKnob::parseValue(pre.getText(), "dB", range)) pre.change(*v);
        else if (owner.onError) owner.onError (I18n::tr ("studio.trimEnter24To12Db"));
        resized();
    };
    phase.onClick = [this]
    {
        if (const auto* c = state()) owner.changed(owner.controller.setChannelPre(id, c->trimDb, !c->polarityInverted));
    };
    route.onClick = [this]
    {
        if (id != "master") return routeMenu({}, false);
        if (owner.onDevice) owner.onDevice();
    };
    addEffect.onClick = [this] { addInsert(addEffect); };
    addSend.onClick = [this] { routeMenu({}, true); };
    rackActions.setTitle(I18n::tr ("studio.consoleOptions"));
    rackActions.setTooltip(I18n::tr ("studio.consoleOptions"));
    rackActions.onClick = [this] { SkinMenu::show(channelMenu(), popupAt(rackActions)); };
    fader->onValueChange = [this]
    {
        if (auto* c = state())
            mix(static_cast<float>(fader->getValue()), c->muted, c->solo, c->soloSafe);
    };
    gain.value = [this] { return fader->getValue(); };
    gain.change = [this](double v) { fader->setValue(v, juce::sendNotificationSync); };
    gain.setEditable(false, true, false);
    gain.onTextChange = [this]
    {
        if (auto* c = state())
        {
            if (const auto value = ConsoleKnob::parseValue(gain.getText(), "dB", *fader))
                mix(static_cast<float>(*value), c->muted, c->solo, c->soloSafe);
            else
            {
                gain.setText(gainText(c->faderDb), juce::dontSendNotification);
                if (owner.onError) owner.onError (I18n::tr ("status.chooseAFaderLevelBetween60And6"));
            }
        }
    };
    peak->onClick = [this] { owner.controller.clearConsoleMeter(id); };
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
        reference.setTitle(I18n::tr ("studio.consoleVuSettings"));
        reference.setTooltip(reference.getTitle());
        insertRack.setName(I18n::tr ("studio.consoleSlots"));
        insertRack.setTitle(insertRack.getName());
        phase.setTitle(I18n::tr ("studio.invertPolarity"));
        miniEq->setTitle(I18n::tr ("studio.parametricEq"));
        miniEq->setTooltip(I18n::tr ("studio.editChannelEq"));
        pre.setTitle(I18n::tr ("studio.inputTrimAndPolarity"));
        addEffect.setTitle(I18n::tr ("studio.addInsert"));
        addEffect.setTooltip(I18n::tr ("studio.consoleAddEffect"));
        addSend.setTitle(I18n::tr ("studio.addSend"));
        addSend.setButtonText(addSend.getTitle());
        addSend.setTooltip(I18n::tr ("studio.addASend"));
        rackActions.setTitle(I18n::tr ("studio.consoleOptions"));
        rackActions.setTooltip(I18n::tr ("studio.consoleOptions"));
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
    removeMouseListener(&hoverListener);
    insertRack.setViewedComponent(nullptr, false);
    rack.setViewedComponent(nullptr, false);
}
const ConsoleChannelState* ConsoleStripComponent::state() const
{
    return owner.controller.getConsoleState().findChannel(id);
}
void ConsoleStripComponent::select(Section section)
{
    if (section != Section::none && owner.showingSource())
        owner.showBank (ConsoleMixerComponent::Bank::output);
    if (owner.onSelect)
        owner.onSelect(id, section);
}
void ConsoleStripComponent::mix(float value, bool m, bool s, bool safe)
{
    owner.changed(owner.controller.setChannelMix(id, value, m, s, safe));
}
void ConsoleStripComponent::addInsert(juce::Component& anchor, int replace)
{
    if (owner.onChooseInsert)
        owner.onChooseInsert(id, replace, anchor);
}
void ConsoleStripComponent::revealInsert(int slotId)
{
    if (!(owner.rowLabels.isEmpty() ? rack : insertRack).isVisible()) return;
    for (auto& row : inserts)
        if (row->slotId == slotId && row->isVisible())
            return SkinScrollViewport::revealInViewports(*row);
}
int ConsoleStripComponent::indexOf(int slotId) const
{
    if (const auto* c = state())
        for (int i = 0; i < c->inserts.size(); ++i)
            if (c->inserts.getSlot(i)->id == slotId)
                return i;
    return -1;
}

void ConsoleStripComponent::setSlotContext(SkinRenderContext& ctx, const juce::Component& child,
                                           const char* part, bool editing, const InsertRow* row) const
{
    ctx.bounds = ctx.contentBounds = child.getLocalBounds().toFloat();
    ctx.extraLookup = [this, &child, part, editing, row](std::string_view path) -> std::optional<SkinExpressionValue>
    {
        if (path == "strip.mode") return juce::String(!owner.rowLabels.isEmpty() ? "overview" : "compact");
        if (path == "strip.part") return juce::String(part);
        if (path == "strip.hover") return isMouseOver(true);
        if (path == "strip.selected") return owner.controller.getConsoleState().selectedChannelId == id;
        if (path == "strip.empty") return (&child == &addEffect && inserts.empty()) || (&child == &addSend && sends.empty());
        if (path == "strip.editing") return editing;
        if (path == "strip.dropTarget")
        {
            if (dropPosition < 0) return false;
            if (&child == this) return std::string_view(part) == "surface" || std::string_view(part) == "dropEdge";
            if (juce::isPositiveAndBelow(dropPosition, static_cast<int>(inserts.size())))
            {
                const auto& before = inserts[static_cast<size_t>(dropPosition)];
                return before.get() == row;
            }
            return &child == &addEffect;
        }
        if (path == "insert.tile") return !owner.rowLabels.isEmpty() && owner.insertTiles;
        if (row && path.starts_with("insert.")) return row->lookup(path, child);
        if (path == "strip.kind" || path.starts_with("channel."))
            if (const auto* channel = state())
            {
                if (path == "strip.kind")
                    return juce::String(channel->kind == ConsoleChannelKind::master ? "master" :
                                        channel->kind == ConsoleChannelKind::speaker ? "speaker" :
                                        channel->role == ConsoleBusRole::aux ? "aux" : "group");
                if (path == "channel.index")
                    return static_cast<double>(channel - owner.controller.getConsoleState().channels.data());
                if (path == "channel.sourceLabel") return consoleChannelDisplayName (*channel);
                const auto* dest = owner.controller.getConsoleState().findChannel(channel->outputRoute.targetChannelId);
                if (path == "channel.deviceLabel") return id == "master" ? owner.outputDestination : dest ? consoleChannelTargetName (owner.controller.getConsoleState(), *dest) : juce::String();
                if (path == "channel.connected") return id == "master" ? owner.outputDestination.isNotEmpty() : dest != nullptr;
            }
        return std::nullopt;
    };
}

void ConsoleStripComponent::skinChildren()
{
    if (auto* skin = dynamic_cast<JuceSkinAdapter*>(&getLookAndFeel()))
    {
        skin->applySlotStyle(addEffect, owner, target, owner.rowLabels.isEmpty() ? "strip.action" : "strip.insertSlot");
        skin->applySlotStyle(addSend, owner, target, "strip.sendSlot");
        skin->applySlotStyle(*fader, owner, target, "strip.fader");
    }
}

juce::String ConsoleStripComponent::gainText(float value) const
{
    return dbText(value) + (!owner.rowLabels.isEmpty() || gain.getWidth() < 60 || value <= -60.0f ? "" : " dB");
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
    const auto role = (c->role == ConsoleBusRole::aux ? I18n::tr ("studio.auxSuffix") : I18n::tr ("studio.groupSuffix"))
                    + " " + ConsoleLayout::busFormatName(c->busFormat, owner.layout);
    name->setTooltip(c->kind == ConsoleChannelKind::virtualBus
                         ? channelName + role + I18n::tr ("studio.channelOptionsRenameTip")
                         : channelName + I18n::tr ("studio.channelOptionsTip"));
    rackActions.setTooltip(channelName + I18n::tr ("studio.channelOptionsSuffix"));
    addEffect.setTooltip(I18n::format ("studio.consoleInsertTo", {{ "name", channelName }}));
    fader->setTitle(channelName + I18n::tr ("studio.faderSuffix"));
    fader->setValue(juce::jlimit(-60.0, 6.0, static_cast<double>(c->faderDb)), juce::dontSendNotification);
    mute.setToggleState(c->muted, juce::dontSendNotification);
    mute.setTitle(I18n::tr ("studio.mute") + channelName);
    solo.setToggleState(c->solo, juce::dontSendNotification);
    solo.setButtonText(c->soloSafe ? "S*" : "S");
    solo.setTitle(I18n::tr ("studio.solo") + channelName);
    solo.setTooltip(c->soloSafe ? I18n::tr ("studio.soloSafeCommandClickToDisable")
                                 : I18n::tr ("studio.soloCommandClickABusForSolo"));
    dim.setToggleState(owner.controller.isMasterDim(), juce::dontSendNotification);
    mono.setToggleState(owner.controller.isMasterMonoCheck(), juce::dontSendNotification);
    if (displayedEq != c->equalizer || !juce::exactlyEqual(displayedRate, owner.rate))
    {
        displayedEq = c->equalizer;
        displayedRate = owner.rate;
        miniEq->update(displayedEq, displayedRate);
    }
    phase.setToggleState(c->polarityInverted, juce::dontSendNotification);
    phase.setTooltip(c->polarityInverted ? I18n::tr ("studio.consoleRestorePolarity") : I18n::tr ("studio.invertPolarity"));
    pre.setTooltip(I18n::tr ("studio.editTrim") + I18n::decimal (c->trimDb, 1) + I18n::tr ("studio.dbAndPolarity")
                   + (c->polarityInverted ? I18n::tr ("studio.inverted") : ""));
    const auto* dest = owner.controller.getConsoleState().findChannel(c->outputRoute.targetChannelId);
    route.setTitle(id == "master" ? I18n::tr ("studio.consoleAudioDevices") :
                   I18n::tr ("studio.outputRoutingTo") + (dest ? consoleChannelTargetName (owner.controller.getConsoleState(), *dest) : I18n::tr ("studio.none")));
    route.setTooltip(route.getTitle());
    const auto previousInserts = inserts.size();
    const auto n = static_cast<size_t>(c->inserts.size());
    for (size_t i = 0; i < n; ++i)
    {
        const auto& slot = *c->inserts.getSlot(static_cast<int>(i));
        if (i >= inserts.size())
            inserts.emplace_back();
        if (!inserts[i] || inserts[i]->slotId != slot.id)
        {
            inserts[i] = std::make_unique<InsertRow>(*this, slot.id);
            (owner.rowLabels.isEmpty() ? rackContent : insertContent).addAndMakeVisible(*inserts[i]);
        }
        inserts[i]->setTitle(I18n::format ("studio.consoleNumberedInsert", {{ "number", juce::String(static_cast<int>(i) + 1) }}));
        inserts[i]->update(slot);
    }
    inserts.resize(n);
    const auto previousSendCount = sends.size();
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
    if (!owner.rowLabels.isEmpty())
    {
        const auto followEdit = [](juce::Viewport& view, const auto& items, size_t previous)
        {
            if (previous == items.size() || !view.isVisible()) return;
            const int end = items.empty() ? 0 : juce::jmax(0, items.back()->getBottom() - view.getHeight());
            const bool appended = previous > 0 && items.size() > previous;
            view.setViewPosition(0, appended ? end : juce::jmin(end, view.getViewPositionY()));
        };
        followEdit(insertRack, inserts, previousInserts);
        followEdit(rack, sends, previousSendCount);
    }
    refreshMeter();
    repaint();
}

void ConsoleStripComponent::refreshMeter()
{
    const bool wasSuppressed = meter.soloSuppressed;
    const bool wasClipped = meter.clipped;
    meter = owner.controller.getConsoleMeter(id);
    const auto heldDb = juce::Decibels::gainToDecibels(meter.hold, -60.0f);
    const auto suffix = owner.rowLabels.isEmpty() && peak->getWidth() >= 78 && heldDb > -60.0f ? " dBFS" : "";
    peak->setButtonText((heldDb > 0.0f ? "+" : "") + dbText(heldDb) + suffix);
    if (wasClipped != meter.clipped)
    {
        peak->setDescription(meter.clipped ? I18n::tr ("studio.overloadAbove0Dbfs") : "");
        peak->repaint();
    }
    fader->setAlpha(mute.getToggleState() || meter.soloSuppressed
                        ? ConsoleLayout::StripMetrics(owner).opacity("mutedOpacity", 0.45f) : 1.0f);
    if (wasSuppressed != meter.soloSuppressed)
    {
        setDescription(meter.soloSuppressed ? I18n::tr ("studio.silencedBySoloOnAnotherChannel") : "");
        fader->setDescription(getDescription());
        repaint();
    }
    else
    {
        repaint(meterBounds);
        if (!vuBounds.isEmpty()) repaint(vuBounds);
    }
}

void ConsoleStripComponent::layoutSlots(juce::Rectangle<int> bounds, bool showInserts, bool showSends)
{
    const int insertCount = showInserts ? static_cast<int>(inserts.size()) : 0;
    const int sendCount = showSends ? static_cast<int>(sends.size()) : 0;
    const bool populated = insertCount + sendCount > 0;
    const bool inlineEq = miniEq->isVisible() && miniEq->getParentComponent() == &rackContent;
    const int eqHeight = inlineEq ? (populated ? 24 : bounds.getHeight()) : 0;
    rack.setVisible(populated || inlineEq);
    rack.setBounds(bounds);
    const ConsoleLayout::StripMetrics metrics(owner);
    const int sendHeight = metrics.pixels("sendHeight", 40, 40, 60);
    const int insertHeight = metrics.pixels("insertHeight", InsertRow::rowHeight, 20, 26);
    const auto insertHeightFor = [insertHeight](int width) { return width < InsertRow::compactWidth ? 38 : insertHeight; };
    const auto heightFor = [&](int width) { return insertCount * insertHeightFor(width) + eqHeight + sendCount * sendHeight; };
    int width = bounds.getWidth();
    if (heightFor(width) > bounds.getHeight())
        width -= rack.getScrollBarThickness();
    width = juce::jmax(1, width);
    rackContent.setSize(width, juce::jmax(1, heightFor(width)));
    auto remaining = rackContent.getLocalBounds();
    for (auto& row : inserts)
    {
        if (row->getParentComponent() != &rackContent) rackContent.addChildComponent(*row);
        row->setVisible(showInserts);
        if (showInserts)
        {
            row->setBounds(remaining.removeFromTop(insertHeightFor(width)));
            row->resized();
        }
    }
    if (inlineEq)
        miniEq->setBounds(remaining.removeFromTop(eqHeight).reduced(0, 2));
    for (auto& row : sends)
    {
        row->setVisible(showSends);
        if (showSends)
        {
            row->setBounds(remaining.removeFromTop(sendHeight));
            row->resized();
        }
    }
}

bool ConsoleStripComponent::isNarrow() const
{
    // A page can contain strips that differ by one pixel. Use a common density for the bank.
    if (owner.rowLabels.isEmpty() || id == "master") return getWidth() < 90;
    return owner.viewport.getWidth() < 90 * owner.pageSize;
}

namespace
{
juce::Rectangle<int> layoutRack(juce::Viewport& view, juce::Component& content, juce::Rectangle<int> area,
                               int pitch, int totalRows, int rightEdge)
{
    const bool scroll = totalRows > ConsoleLayout::StripRows::maxRackRows;
    if (scroll) area.setRight(rightEdge);
    view.setBounds(area.withHeight(juce::jmin(totalRows, ConsoleLayout::StripRows::maxRackRows) * pitch));
    content.setSize(area.getWidth() - (scroll ? view.getScrollBarThickness() : 0), totalRows * pitch);
    return content.getLocalBounds();
}
}

void ConsoleStripComponent::layoutInserts(juce::Rectangle<int> area, int pitch)
{
    const bool show = !area.isEmpty();
    insertRack.setVisible(show);
    if (addEffect.getParentComponent() != &insertContent) insertContent.addChildComponent(addEffect);
    addEffect.setVisible(show);
    const bool tiles = owner.insertTiles;
    const int columns = ConsoleLayout::StripRows::insertColumns(tiles, id == "master" ? owner.masterWidth : owner.stripWidth, id == "master");
    const int count = static_cast<int>(inserts.size());
    const int rows = ConsoleLayout::StripRows::rackRows(count, columns);
    insertWell = show ? area.withHeight(rows * pitch + 2) : juce::Rectangle<int>();
    const auto bounds = show ? layoutRack(insertRack, insertContent, insertWell.reduced(0, 1),
                                         pitch, count / columns + 1, getWidth()) : juce::Rectangle<int>();
    const auto cell = [&](int index)
    {
        const int col = index % columns;
        const int x = col * bounds.getWidth() / columns;
        const int right = (col + 1) * bounds.getWidth() / columns;
        return juce::Rectangle<int>(x, (index / columns) * pitch, right - x, pitch).reduced(tiles ? 1 : 2, 1);
    };
    int index = 0;
    for (auto& row : inserts)
    {
        if (row->getParentComponent() != &insertContent) insertContent.addChildComponent(*row);
        row->setVisible(show);
        if (!show) continue;
        row->setBounds(cell(index++));
        row->setExplicitFocusOrder(index);
        row->resized();
    }
    if (!show) return;
    addEffect.setExplicitFocusOrder(count + 1);
    addEffect.setBounds(cell(count));
    addEffect.setButtonText(!tiles && count == 0 && addEffect.getWidth() >= 56 ? I18n::tr ("studio.insert") : "");
}

void ConsoleStripComponent::layoutSends(juce::Rectangle<int> area, int pitch)
{
    rack.setVisible(id != "master" && pitch > 0);
    if (!rack.isVisible()) return;

    const auto count = static_cast<int>(sends.size());
    const bool canAdd = count < maximumConsoleSends;
    auto space = layoutRack(rack, rackContent, area, pitch, count + (canAdd ? 1 : 0), getWidth());
    int order = 1;
    for (auto& row : sends)
    {
        row->setVisible(true);
        row->setExplicitFocusOrder(order++);
        row->setBounds(space.removeFromTop(pitch));
    }
    addSend.setVisible(canAdd);
    if (canAdd)
    {
        addSend.setBounds(space.reduced(0, 1));
        addSend.setButtonText(space.getWidth() < 48 ? "+" : "+ " + I18n::tr ("studio.send"));
        addSend.setExplicitFocusOrder(order);
    }
}

void ConsoleStripComponent::layoutSwitches(juce::Rectangle<int> area, int gap)
{
    const bool master = id == "master";
    const int count = master ? 3 : 2;
    const int width = juce::jlimit(0, 64, (area.getWidth() - gap * (count - 1)) / count);
    auto row = area.withSizeKeepingCentre(width * count + gap * (count - 1), area.getHeight());
    solo.setVisible(!master);
    dim.setVisible(master);
    mono.setVisible(master);
    mute.setBounds(row.removeFromLeft(width));
    row.removeFromLeft(gap);
    if (master)
    {
        dim.setBounds(row.removeFromLeft(width));
        mono.setBounds(row.removeFromRight(width));
    }
    else solo.setBounds(row);
}

void ConsoleStripComponent::layoutOverview()
{
    const auto* channel = state();
    if (!channel) return;
    const auto& config = owner.controller.getConsoleState();
    const bool master = id == "master";
    const int inset = master ? 8 : getWidth() < 66 ? 4 : 6;
    const ConsoleLayout::StripMetrics metrics(owner);
    const ConsoleLayout::StripRows rows(getLocalBounds(), config, owner.loudness, owner.vu, owner.speakerMap.isVisible(), owner.insertTiles,
                                        owner.stripWidth, owner.masterWidth, owner.layout, metrics);
    namePlate = rows.header;
    auto header = namePlate.withTrimmedTop(4).withHeight(19);
    const int margin = juce::jlimit(16, 24, header.getWidth() / 4);
    reference.setVisible(false);
    if (master && owner.speakerMap.isVisible())
    {
        auto selectors = namePlate.withTrimmedTop(21).reduced(4, 0);
        owner.speakerMap.setBounds(selectors.removeFromLeft(selectors.getWidth()/2));
        owner.speakerGroups.setBounds(selectors);
        header.setHeight(16);
    }
    name->setBounds(header.reduced(margin, 0));
    rackActions.setBounds(header.removeFromRight(margin));
    pre.setVisible(config.showPreRack);
    phase.setVisible(config.showPreRack);
    if (pre.isVisible())
    {
        auto trimRow = rows.pre.reduced(inset, 1);
        phase.setBounds(trimRow.removeFromRight(getWidth() < 66 ? 18 : 22));
        trimRow.removeFromRight(2);
        pre.setBounds(trimRow.withTrimmedLeft(getWidth() < 90 ? 1 : 4));
        if (!pre.isBeingEdited())
            pre.setText((channel->trimDb > 0 ? "+" : "") + I18n::decimal (channel->trimDb, 1), juce::dontSendNotification);
    }
    layoutInserts(rows.inserts.reduced(inset, 1), rows.slotHeight);
    miniEq->setVisible(config.showEqMiniRack && !(master && owner.speakerMap.isVisible()));
    if (miniEq->isVisible()) miniEq->setBounds(rows.eq.reduced(inset, rows.eq.getHeight() < 30 ? 1 : 3));
    layoutSends(rows.sends.reduced(inset, 0), rows.sendSlotHeight);

    auto values = rows.values.reduced(getWidth() >= 96 ? 10 : 2, 2);
    const auto switches = rows.switches.reduced(inset, juce::jlimit(1, 5, (rows.switches.getHeight() - 22) / 2));
    layoutSwitches(switches, 4);
    const int readout = juce::jmin(44, values.getWidth() / 2);
    if (!master && mute.getWidth() >= readout)
    {
        peak->setBounds(values.withWidth(readout).withCentre({mute.getBounds().getCentreX(), values.getCentreY()}));
        gain.setBounds(values.withWidth(readout).withCentre({solo.getBounds().getCentreX(), values.getCentreY()}));
    }
    else
    {
        peak->setBounds(values.removeFromLeft(readout));
        gain.setBounds(values.removeFromRight(readout));
    }
    if (!gain.isBeingEdited()) gain.setText(gainText(channel->faderDb), juce::dontSendNotification);
    route.setVisible(config.showRoutingRack);
    if (route.isVisible())
    {
        const auto* dest = config.findChannel(channel->outputRoute.targetChannelId);
        route.setBounds(rows.output.reduced(2, 1));
        route.setButtonText(master ? juce::String() :
                            (getWidth() < 66 ? juce::String() : juce::String::fromUTF8("→ ")) + (dest ? consoleChannelTargetName (config, *dest) : I18n::tr ("studio.none")));
    }

    vuBounds = rows.vu.reduced(inset, 2);
    const auto travel = rows.fader;
    const int channels = master ? getChannelCount(owner.layout) : 1;
    const bool multiLane = channels > 2;
    const int faderWidth = metrics.pixels("faderWidth", multiLane || getWidth() < 66 ? 30 : 34, 26,
                                          multiLane || getWidth() < 66 ? 34 : 42);
    const int gap = multiLane ? 4 : showSharedScale() ? 5 : 7;
    const int scaleWidth = showSharedScale() ? 0 : 20;
    const int controlsWidth = faderWidth + gap + (scaleWidth ? scaleWidth + gap : 0);
    // Stereo uses the same 14 px pitch as the skin's two VU reference indicators.
    const int barWidth = multiLane ? juce::jmin(channels * 4 + 5, getWidth() - controlsWidth - 6)
                                   : master ? 14 * channels - 4 : showSharedScale() ? 7 : 9;
    const int left = (getWidth() - barWidth - controlsWidth) / 2;
    meterBounds = travel.withX(left).withWidth(barWidth).reduced(0, 17);
    scaleBounds = meterBounds.withX(meterBounds.getRight() + gap).withWidth(scaleWidth);
    fader->setBounds(travel.withX(meterBounds.getRight() + controlsWidth - faderWidth).withWidth(faderWidth));
    if (master)
    {
        // The master has no sends. Its empty row fits all three loudness readings.
        owner.masterVu.setBounds(owner.speakerMap.isVisible() ? rows.eq.reduced(3, 1)
                               : owner.loudness ? rows.sends.reduced(3, 1)
                                                : travel.withRight(meterBounds.getRight() + 2));
    }
}

void ConsoleStripComponent::resized()
{
    hoverListener.parts.clearQuick();
    const bool overview = !owner.rowLabels.isEmpty();
    rack.setScrollBarsShown(true, false);
    auto& eqParent = overview ? static_cast<juce::Component&>(*this) : rackContent;
    if (miniEq->getParentComponent() != &eqParent) eqParent.addChildComponent(*miniEq);
    pre.setEditable(false, overview, false);
    if (overview) return layoutOverview();
    insertRack.setVisible(false);
    if (addEffect.getParentComponent() != this) addChildComponent(addEffect);
    phase.setVisible(false);
    const auto& config = owner.controller.getConsoleState();
    const auto* channel = state();
    const bool master = id == "master";
    const bool tall = getHeight() > 400;
    const bool compact = getHeight() < 250;
    const bool narrow = isNarrow();
    const bool showInserts = config.showInsertsRack;
    const bool showSends = !master && config.showSendsRack;
    const bool customRoute = channel && (channel->outputRoute.targetChannelId != "master"
        || channel->outputRoute.targetSlot != -1 || channel->outputRoute.targetRightSlot != -1);
    const bool routing = !master && getHeight() >= 200 && config.showRoutingRack && customRoute;
    const bool showPre = config.showPreRack && tall && owner.preampAdjusted;
    const bool populated = (showInserts && !inserts.empty()) || (showSends && !sends.empty());
    const bool wideDisplay = !owner.verticalMasterMeters && (!owner.vu || owner.speakerMap.isVisible());
    if (master && !wideDisplay && !owner.verticalMasterMeters) owner.masterVu.setBounds({});
    const bool showEq = config.showEqMiniRack && (!master || !wideDisplay) && (tall || !populated);

    auto area = getLocalBounds().reduced(narrow ? 3 : 6, 0);
    const auto header = area.removeFromTop(stripHeaderHeight(getHeight()));
    auto row = header.withSizeKeepingCentre(header.getWidth(), tall ? 28 : 24);
    const int actionWidth = narrow ? 17 : 24;
    const int referenceWidth = juce::jmin(54, row.getWidth() / 3);
    const int margin = master ? referenceWidth : actionWidth;
    const bool compactBus = channel && channel->kind == ConsoleChannelKind::virtualBus && getWidth() < 116;
    name->setBounds(compactBus ? row.withTrimmedRight(actionWidth) : row.reduced(margin, 0));
    reference.setVisible(master && !owner.vu && !owner.speakerMap.isVisible() && wideDisplay);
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
    layoutSwitches(switches, gap);

    // Keep fader travel aligned across the bank and scroll overflow within each rack.
    const int rackHeight = compact ? (wideDisplay ? 52 : 2 * InsertRow::rowHeight)
                                                      : ConsoleLayout::compactRack;
    const int preHeight = showPre ? 24 : 0;
    const int insertHeader = showInserts ? 24 : 0;
    // Reserve one scrollable row above the speaker map or a horizontal VU display.
    const int mapSpace = wideDisplay && showInserts ? InsertRow::rowHeight : 0;
    const int padding = compact ? 2 : ConsoleLayout::rackPadding;
    const int faderSpace = compact ? 90 : tall ? 174 : 98;
    const int preferred = rackHeight + 2 * padding + preHeight + insertHeader + mapSpace;
    auto upper = area.removeFromTop(juce::jmin(preferred, juce::jmax(0, area.getHeight() - faderSpace)))
                     .reduced(0, padding);
    pre.setVisible(showPre);
    if (showPre)
    {
        pre.setBounds(upper.removeFromTop(preHeight).reduced(0, 1));
        if (channel)
        {
            const auto value = I18n::decimal (channel->trimDb, 1);
            const auto polarity = channel->polarityInverted ? juce::String::fromUTF8(" Ø") : juce::String();
            const auto caption = pre.getWidth() >= 70 ? I18n::tr ("studio.trimPrefix") + value : value;
            pre.setText(caption + (pre.getWidth() >= 100 ? " dB" : "") + polarity, juce::dontSendNotification);
        }
    }
    addEffect.setVisible(showInserts);
    if (showInserts)
    {
        addEffect.setBounds(upper.removeFromTop(insertHeader).reduced(0, 1));
        const auto count = inserts.empty() ? juce::String() : " (" + juce::String(inserts.size()) + ")";
        const bool abbreviated = narrow || (count.isNotEmpty() && addEffect.getWidth() < 100);
        addEffect.setButtonText((abbreviated ? I18n::tr ("studio.ins") : I18n::tr ("studio.inserts")) + (narrow ? juce::String() : count));
    }
    if (master && wideDisplay)
    {
        const int available = upper.getHeight() - (showEq ? 24 : 0) - (populated ? mapSpace : 0);
        owner.masterVu.setBounds(upper.removeFromBottom(juce::jlimit(0, rackHeight, available)));
    }
    vuBounds = {};
    if (owner.vu)
    {
        const int height = juce::jlimit(0, tall ? 75 : 61, area.getHeight() - (tall ? 132 : 100));
        if (height >= 34) vuBounds = area.removeFromTop(height).reduced(0, 2);
    }
    const auto centre = area.getCentreX();
    const int offset = juce::jlimit(19, 40, (area.getWidth() + gap) / 4);
    if (!tall)
    {
        const int valueHeight = compact ? 20 : 24;
        auto values = area.removeFromBottom(valueHeight);
        const auto dx = juce::jmin(offset, values.getWidth() / 4);
        const auto valueWidth = dx * 2;
        peak->setBounds(values.withWidth(valueWidth).withCentre({centre - dx, values.getCentreY()}));
        gain.setBounds(values.withWidth(valueWidth).withCentre({centre + dx, values.getCentreY()}));
    }
    else
    {
        gain.setBounds(area.removeFromBottom(32));
        peak->setBounds(area.removeFromTop(24));
    }
    if (channel && !gain.isBeingEdited())
        gain.setText(gainText(channel->faderDb), juce::dontSendNotification);
    route.setVisible(routing);
    addSend.setVisible(false);
    miniEq->setVisible(showEq);
    if (routing && channel)
    {
        auto output = upper.removeFromBottom(20);
        const auto* dest = config.findChannel(channel->outputRoute.targetChannelId);
        const auto arrow = output.getWidth() >= 60 ? juce::String::fromUTF8("→ ") : juce::String();
        route.setButtonText(arrow + (dest ? consoleChannelTargetName (config, *dest) : I18n::tr ("studio.none")));
        route.setBounds(output.reduced(0, tall ? 2 : 0));
    }

    layoutSlots(upper, showInserts, showSends);

    const int halfFader = juce::jlimit(12, 19, area.getWidth() / 2 - offset);
    fader->setBounds(centre + offset - halfFader, area.getY(), halfFader * 2, area.getHeight());
    const int meterWidth = narrow ? 4 : 6;
    meterBounds = area.withX(centre - offset - meterWidth / 2).withWidth(meterWidth).reduced(0, 17);
    scaleBounds = area.withX(centre - offset).withWidth(offset * 2);
    if (master && owner.verticalMasterMeters)
    {
        const int channels = getChannelCount(owner.layout);
        const int axis = centre - offset + 5;
        meterBounds = area.withWidth(channels * 14 - 4).withCentre({axis, area.getCentreY()}).reduced(0, 17);
        owner.masterVu.setBounds(area.withRight(axis + 14));
    }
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

void ConsoleStripComponent::drawOverviewScale(juce::Graphics& g, juce::Rectangle<int> column,
                                              const juce::Font& font, juce::Colour ink, bool hideTop)
{
    if (column.isEmpty() || !g.clipRegionIntersects(column.expanded(0, 7))) return;
    g.setFont(font);
    int last = column.getY() - 14;
    for (int db : labelledTicks)
    {
        if (db == 6 && hideTop) continue;
        const int y = meterY(column, db);
        if (y - last < 13 || (db < 0 && db != -60 && column.getBottom() - y < 13)) continue;
        const auto label = db > 0 ? "+6" : db == -60 ? juce::String::fromUTF8("−∞")
                                                      : juce::String(db);
        g.setColour(ink.withMultipliedAlpha(db == 0 ? 1.0f : 0.63f));
        g.drawFittedText(label, column.withY(y - 7).withHeight(14), juce::Justification::centredRight, 1);
        last = y;
    }
}

void ConsoleStripComponent::drawMeterScale(juce::Graphics& g, juce::Rectangle<int> meterBounds,
                                           juce::Rectangle<int> scaleBounds, const juce::Font& font,
                                           juce::Colour ink, bool narrow)
{
    const auto travel = static_cast<float>(meterBounds.getHeight());
    const auto yForDb = [&](double db)
    {
        return static_cast<float>(meterBounds.getBottom()) - travel * static_cast<float>(meterRange().convertTo0to1(db));
    };
    if (g.clipRegionIntersects(scaleBounds))
    {
        g.setFont(font);
        const auto mark = [&](int db, bool major)
        {
            const auto y = yForDb(db);
            const bool unity = db == 0;
            const float length = narrow ? (major ? 3.0f : 2.0f) : (unity ? 8.0f : major ? 5.0f : 3.0f);
            g.setColour(ink.withAlpha(unity ? 0.91f : major ? 0.55f : 0.25f));
            g.fillRect(static_cast<float>(meterBounds.getRight() + 3), y - 0.5f, length, unity ? 1.6f : 1.0f);
            if (!major) return;
            g.setColour(ink.withAlpha(unity ? 1.0f : 0.66f));
            const auto label = db > 0 ? "+" + juce::String(db) : db == -60 ? juce::String::fromUTF8("−∞") : juce::String(db);
            g.drawFittedText(label, scaleBounds.getX(), juce::roundToInt(y) - 7, scaleBounds.getWidth(),
                             14, juce::Justification::centred, 1);
        };
        if (travel >= 84.0f)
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

bool ConsoleStripComponent::drawPart(juce::Graphics& g, JuceSkinAdapter& skin, const char* slot,
                                     SkinRenderTarget slotTarget, const char* part, juce::Rectangle<int> area,
                                     const juce::String& text)
{
    if (area.isEmpty() || !g.clipRegionIntersects(area)) return true;
    hoverListener.parts.addIfNotAlreadyThere(area);
    if (!skin.hasSlotStyle(owner, target, slot)) return false;
    juce::Graphics::ScopedSaveState local(g);
    g.reduceClipRegion(area);
    g.setOrigin(area.getPosition());
    SkinRenderContext ctx;
    setSlotContext(ctx, *this, part);
    ctx.bounds = ctx.contentBounds = area.withZeroOrigin().toFloat();
    ctx.state.enabled = isEnabled();
    ctx.state.selected = owner.controller.getConsoleState().selectedChannelId == id;
    ctx.state.hover = area.contains(hoverListener.position);
    ctx.primaryText = text;
    ctx.textAlignment = "center";
    return skin.drawCustomSlot(g, owner, target, slot, slotTarget, std::move(ctx), id + ":" + part);
}

void ConsoleStripComponent::paint(juce::Graphics& g)
{
    auto* skin = dynamic_cast<JuceSkinAdapter*>(&getLookAndFeel());
    const auto* c = state();
    if (!c || !skin) return;
    const bool selected = owner.controller.getConsoleState().selectedChannelId == id;
    const bool narrow = isNarrow();
    SkinRenderContext ctx;
    setSlotContext(ctx, *this, "surface");
    ctx.state = JuceSkinAdapter::stateFor(*this, isMouseOver(true), isMouseButtonDown(), selected);
    ctx.state.focused = JuceSkinAdapter::hasVisibleKeyboardFocus(*this);
    skin->drawCustomSlot(g, owner, target, id == "master" ? "master.surface" : "strip.surface",
                         SkinRenderTarget::surface, ctx, id);
    const ConsolePalette palette(*this);
    const auto style = skin->slotTextStyleFor(owner, target, "strip.name", {});
    const auto ink = style ? style->colour : findColour(juce::Label::textColourId);
    const auto font = style ? style->font : name->getFont();
    const auto caption = skin->fontForTokens(owner, target, "fonts.workspaceControl", "metrics.textCaption", font);
    const bool dark = ink.getPerceivedBrightness() > 0.5f;
    if (!owner.rowLabels.isEmpty())
    {
        const bool master = c->kind == ConsoleChannelKind::master;
        const bool bus = c->kind == ConsoleChannelKind::virtualBus;
        const bool aux = bus && c->role == ConsoleBusRole::aux;
        if (g.clipRegionIntersects(namePlate))
        {
            if (!drawPart(g, *skin, "strip.namePlate", SkinRenderTarget::surface, "namePlate", namePlate)
                && (selected || namePlate.contains(hoverListener.position)))
            {
                g.setColour(selected ? palette.accent : palette.hair);
                g.fillRoundedRectangle(namePlate.toFloat(), 6);
            }
            const auto format = c->busFormat == ConsoleBusFormat::outputLayout
                ? I18n::tr ("studio.mix") + juce::String(" ") + juce::String(consoleChannelWidth(*c, owner.layout))
                : c->busFormat == ConsoleBusFormat::mono ? I18n::tr ("studio.mono") : I18n::tr ("studio.stereo");
            const auto role = master ? localisedOutputLayoutName(owner.layout) + I18n::tr ("studio.outUnit")
                            : bus ? (getWidth() >= 92 ? (aux ? I18n::tr ("studio.aux") : I18n::tr ("studio.group")) + juce::String::fromUTF8(" · ") : juce::String()) + format
                                  : I18n::tr ("studio.mono");
            const auto label = namePlate.withTrimmedTop(20).withTrimmedBottom(2).reduced(2, 0);
            g.setFont(caption);
            g.setColour(selected ? palette.onAccent : master ? palette.accentInk :
                        aux ? palette.aux : bus ? palette.group : palette.ink3);
            const int extent = juce::roundToInt(juce::GlyphArrangement::getStringWidth(caption, role));
            const bool icon = (master || bus) && label.getWidth() >= extent + 16;
            const auto textArea = label.withTrimmedLeft(icon ? 15 : 0);
            const bool showRole = !master || !owner.speakerMap.isVisible();
            if (showRole && !drawPart(g, *skin, "strip.role", SkinRenderTarget::label, "role", textArea, role))
                g.drawFittedText(role, textArea, juce::Justification::centred, 1);
            if (icon && showRole)
            {
                const int x = label.getCentreX() - (extent + 15) / 2;
                const int y = label.getCentreY();
                if (!drawPart(g, *skin, "strip.role", SkinRenderTarget::label, "roleIcon", {x, y - 6, 12, 12}))
                {
                    if (master)
                    {
                        for (int i = 0; i < 4; ++i)
                        {
                            const int size = std::array{5, 9, 4, 7}[static_cast<size_t>(i)];
                            g.fillRect(x + i * 3, y - size / 2, 1, size);
                        }
                    }
                    else if (aux)
                        g.drawText(juce::String::fromUTF8("↩"), x, y - 7, 12, 14, juce::Justification::centred);
                    else
                    {
                        g.drawRect(x, y - 4, 4, 4);
                        g.drawRect(x, y + 1, 4, 4);
                        g.drawRect(x + 7, y - 1, 4, 4);
                        g.fillRect(x + 4, y, 3, 1);
                    }
                }
            }
        }
        if (!drawPart(g, *skin, "strip.insertWell", SkinRenderTarget::surface, "insertWell", insertWell))
        {
            g.setColour(palette.well);
            g.fillRoundedRectangle(insertWell.toFloat(), 6);
        }
    }
    else
    {
        const juce::Rectangle<int> mark(getWidth() / 2 - 12, 1, 24, 2);
        if (owner.showingMixer() && !drawPart(g, *skin, "strip.divider", SkinRenderTarget::surface, "selectionMark", mark) && selected)
        {
            g.setColour(owner.ink(dark ? "colors.studio.active" : "colors.listening.active", ink));
            g.fillRoundedRectangle(mark.toFloat(), 1.0f);
        }
        const auto divider = [&](const char* part, int y)
        {
            const juce::Rectangle<int> line(0, y, getWidth(), 1);
            if (drawPart(g, *skin, "strip.divider", SkinRenderTarget::surface, part, line)) return;
            g.setColour(ink.withAlpha(0.10f));
            g.fillRect(line);
        };
        divider("headerDivider", stripHeaderHeight(getHeight()));
        divider("faderDivider", juce::jmin(fader->getY(), peak->getY()) - 1);
    }
    if (meterBounds.isEmpty()) return;
    const bool meterOverview = !owner.rowLabels.isEmpty();
    const ConsoleLayout::StripMetrics metrics(owner);
    const auto clip = owner.ink("colors.console.meterClip", meterOverview ? palette.clip : owner.ink("colors.console.ledClip", ink));
    const auto warn = meterOverview ? palette.warn : owner.ink("colors.console.ledWarn", ink);
    const bool outputLevels = id == "master" && owner.verticalMasterMeters;
    const auto scaleColour = owner.ink("colors.console.meterScale", meterOverview ? palette.ink : ink);
    if (meterOverview)
        drawOverviewScale(g, scaleBounds, caption, scaleColour, false);
    else
        drawMeterScale(g, meterBounds, scaleBounds, caption, scaleColour, narrow);

    // A solo cut is independent of the channel's own mute switch.
    if (meter.soloSuppressed && !c->muted)
    {
        const auto badge = meterOverview ? juce::Rectangle<int>(0, fader->getY(), fader->getX(), 12)
                                         : scaleBounds.withY(fader->getY()).withHeight(13);
        g.setFont(caption);
        g.setColour(dark ? warn : ink);
        g.drawFittedText(badge.getWidth() < 56 ? I18n::tr ("studio.cut") : I18n::tr ("studio.soloCut"), badge, juce::Justification::centred, 1);
    }

    const auto levelPosition = [](float value)
    {
        const auto& range = meterRange();
        const auto db = juce::Decibels::gainToDecibels(static_cast<double>(value), range.start);
        return range.convertTo0to1(juce::jmin(db, range.end));
    };
    setSlotContext(ctx, *this, "meter");
    ctx.state = {};
    ctx.state.enabled = isEnabled();
    const bool dimmed = c->muted || meter.soloSuppressed;
    if (!vuBounds.isEmpty() && g.clipRegionIntersects(vuBounds))
    {
        const auto gainToStop = juce::Decibels::decibelsToGain(-3.f - static_cast<float>(owner.controller.getVuReferenceDb()));
        const auto dial = [&](juce::Rectangle<int> area, float value, const juce::String& label)
        {
            juce::Graphics::ScopedSaveState local(g);
            g.reduceClipRegion(area);
            g.setOrigin(area.getPosition());
            SkinRenderContext gauge;
            setSlotContext(gauge, *this, "vu");
            gauge.bounds = gauge.contentBounds = area.withZeroOrigin().toFloat();
            gauge.displayValue = label;
            gauge.normalisedValue = juce::jlimit(0.f, 1.f, value * gainToStop);
            gauge.state.enabled = isEnabled();
            if (skin->hasSlotStyle(owner, target, "strip.vu") &&
                skin->drawCustomSlot(g, owner, target, "strip.vu", SkinRenderTarget::progressBar, gauge, id + ":vu:" + label)) return;
            drawVuDial(g, gauge.bounds, static_cast<float>(gauge.normalisedValue), label, caption, palette);
        };
        g.setColour(palette.well);
        g.fillRoundedRectangle(vuBounds.toFloat(), 4);
        if (id == "master")
        {
            const bool post = owner.controller.getConsoleVuTap() == ConsoleVuTap::postFader;
            const auto& values = owner.masterVu.meterReadings().vu;
            const int count = getChannelCount(owner.layout);
            if (count == 2)
            {
                auto pair = vuBounds;
                dial(pair.removeFromLeft(pair.getWidth() / 2), post ? values[0] : meter.vu, "L");
                dial(pair, post ? values[1] : meter.vuRight, "R");
            }
            else dial(vuBounds, post ? *std::max_element(values.begin(), values.begin() + count) : meter.vu, count > 2 ? "MAX" : "VU");
        }
        else dial(vuBounds, meter.vu, "VU");
    }
    if (dimmed) g.beginTransparencyLayer(metrics.opacity("mutedOpacity", 0.45f));
    const int markerHeight = metrics.pixels("meterHoldHeight", 2, 0, 6);
    const auto hold = owner.ink("colors.console.meterHold", meterOverview ? palette.ink2 : owner.ink("colors.console.ledHold", warn));
    const auto fade = owner.ink("colors.console.meterCrest", palette.sink.withAlpha(0.58f));
    const auto drawRail = [&](juce::Rectangle<int> rail, float level, float crest, float marker,
                              bool clipped, const juce::String& key)
    {
        juce::Graphics::ScopedSaveState localMeter(g);
        g.reduceClipRegion(rail);
        g.setOrigin(rail.getPosition());
        ctx.bounds = ctx.contentBounds = rail.withZeroOrigin().toFloat();
        ctx.normalisedValue = levelPosition(meterOverview ? juce::jmax(level, crest) : level);
        skin->drawCustomSlot(g, owner, target, "strip.meter", SkinRenderTarget::progressBar, ctx, key);
        if (meterOverview && crest > level)
        {
            // Fade just the peak extension, keeping the renderer's colour boundaries at -6 and 0 dB.
            const auto top = juce::roundToInt((1.0 - ctx.normalisedValue) * rail.getHeight());
            const auto bottom = juce::roundToInt((1.0 - levelPosition(level)) * rail.getHeight());
            g.setColour(fade);
            g.fillRect(0, top, rail.getWidth(), bottom - top);
        }
        if (marker > 0)
        {
            g.setColour(clipped ? clip : hold);
            const auto top = juce::roundToInt((1.0 - levelPosition(marker)) * rail.getHeight());
            g.fillRect(0, juce::jlimit(0, juce::jmax(0, rail.getHeight() - markerHeight), top - markerHeight / 2),
                       rail.getWidth(), markerHeight);
        }
    };
    if (outputLevels)
    {
        const auto& stage = owner.masterVu;
        const auto& readings = stage.meterReadings();
        const bool rms = stage.showTruePeak();
        const auto channels = toAudioChannelSet(owner.layout).getChannelTypes();
        const bool surround = channels.size() > 2;
        const int gap = surround ? 1 : 4;
        std::array<int, maximumOutputChannels> spacing {};
        // Keep device order and separate the LFE and height groups.
        const auto& speakers = stage.speakerLayout().speakers;
        for (int i = 1; i < channels.size(); ++i)
        {
            const auto index = static_cast<size_t>(i);
            const bool group = channels[i] == juce::AudioChannelSet::LFE || channels[i - 1] == juce::AudioChannelSet::LFE
                            || speakers[index].bankRow != speakers[index - 1].bankRow;
            spacing[index] = spacing[index - 1] + (group ? 2 : 0);
        }
        const int span = meterBounds.getWidth() + gap - spacing[static_cast<size_t>(channels.size() - 1)];
        const auto edge = [&](int k) { return k * span / channels.size(); };
        g.setFont(caption);
        g.setColour(ink.withMultipliedAlpha(0.75f));
        for (int i = 0; i < channels.size(); ++i)
        {
            const auto index = static_cast<size_t>(i);
            const auto label = juce::AudioChannelSet::getAbbreviatedChannelTypeName(channels[i]);
            const auto rail = meterBounds.withWidth(edge(i + 1) - edge(i) - gap).translated(edge(i) + spacing[index], 0);
            const auto level = rms ? readings.rms[index] * juce::MathConstants<float>::sqrt2 : stage.samplePeak(index);
            const float marker = rms ? readings.truePeak[index] : 0.f;
            drawRail(rail, level, marker, marker, marker > 1.f, id + label);
            if (!surround)
                g.drawText(label, rail.getCentreX() - 7, meterOverview ? rail.getY() - 17 : rail.getBottom(),
                           14, meterOverview ? 12 : 15, juce::Justification::centred);
        }
        if (!meterOverview && surround)
        {
            const auto range = juce::String::fromUTF8("1 – ") + juce::String(channels.size());
            g.drawText(range, meterBounds.getX(), meterBounds.getBottom(), meterBounds.getWidth(), 15, juce::Justification::centred);
        }
    }
    else
    {
        const auto level = meterOverview && owner.masterVu.showTruePeak()
            ? meter.rms * juce::MathConstants<float>::sqrt2 : meter.peak;
        drawRail(meterBounds, level, meter.peak, meter.hold, meter.clipped, id);
    }
    if (dimmed) g.endTransparencyLayer();
}
void ConsoleStripComponent::paintOverChildren(juce::Graphics& g)
{
    if (!owner.rowLabels.isEmpty()) return;
    auto* adapter = dynamic_cast<JuceSkinAdapter*>(&getLookAndFeel());
    if (rack.isVisible() && juce::isPositiveAndBelow(dropPosition, static_cast<int>(inserts.size())))
    {
        auto visible = rack.getViewArea();
        const auto row = inserts[static_cast<size_t>(dropPosition)]->getBounds();
        if (!visible.intersects(row))
        {
            const auto edge = row.getY() >= visible.getBottom() ? visible.removeFromBottom(2) : visible.removeFromTop(2);
            const auto area = getLocalArea(&rackContent, edge);
            if (!adapter || !drawPart(g, *adapter, "strip.divider", SkinRenderTarget::surface, "dropEdge", area))
            {
                g.setColour(owner.ink("colors.focus", findColour(juce::Label::textColourId)));
                g.fillRect(area);
            }
        }
    }
    if (const auto* c = state(); c && c->kind == ConsoleChannelKind::virtualBus
        && getWidth() >= 116)
    {
        const juce::Rectangle<int> area(name->getX() - 24, name->getY(), 24, name->getHeight());
        const auto* text = c->role == ConsoleBusRole::aux ? "AUX" : "GRP";
        if (adapter && drawPart(g, *adapter, "strip.role", SkinRenderTarget::label, "busBadge", area, text)) return;
        SkinRenderContext context;
        context.bounds = context.contentBounds = name->getBounds().toFloat();
        const auto style = adapter ? adapter->slotTextStyleFor(owner, target, "strip.name", context) : std::nullopt;
        if (adapter) g.setFont(adapter->fontForTokens(owner, target, "fonts.workspaceControl", "metrics.textCaption", name->getFont()));
        const auto ink = style ? style->colour : findColour(juce::Label::textColourId);
        g.setColour(ink.withMultipliedAlpha(0.75f));
        g.drawFittedText(text, area, juce::Justification::centred, 1);
    }
}
void ConsoleStripComponent::mouseDown(const juce::MouseEvent& e)
{
    if (e.mods.isPopupMenu())
        SkinMenu::show(channelMenu(), popupAt(*this).withMousePosition());
    else if (meterBounds.contains(e.getPosition()))
        owner.controller.clearConsoleMeter(id);
    else
        select();
}
bool ConsoleStripComponent::isInterestedInDragSource(const SourceDetails& drag)
{
    return drag.description.isObject() && drag.description["type"].toString() == "consoleInsert" && drag.description.hasProperty("slot");
}
int ConsoleStripComponent::insertPosition(juce::Point<int> localPosition) const
{
    const bool overview = !owner.rowLabels.isEmpty();
    const auto point = (overview ? insertContent : rackContent).getLocalPoint(this, localPosition);
    const auto destination = std::find_if(inserts.begin(), inserts.end(), [&](const auto& row)
    {
        if (!row->isVisible() || point.y >= row->getBottom()) return false;
        if (overview && owner.insertTiles)
            return point.y < row->getY() || point.x < row->getRight();
        return true;
    });
    return static_cast<int>(std::distance(inserts.begin(), destination));
}

void ConsoleStripComponent::setDropPosition(int position)
{
    if (dropPosition == position) return;
    dropPosition = position;
    repaint();
}

void ConsoleStripComponent::itemDragEnter(const SourceDetails& drag) { itemDragMove(drag); }
void ConsoleStripComponent::itemDragMove(const SourceDetails& drag)
{
    auto& view = owner.rowLabels.isEmpty() ? rack : insertRack;
    if (view.isVisible() && view.getBounds().contains(drag.localPosition))
    {
        const auto point = view.getLocalPoint(this, drag.localPosition);
        view.autoScroll(point.x, point.y, 6, 5);
    }
    const auto drop = resolveDrop(drag);
    setDropPosition(drop ? drop->beforeRow : -1);
}
void ConsoleStripComponent::itemDragExit(const SourceDetails&) { setDropPosition(-1); }

std::optional<ConsoleStripComponent::InsertDrop> ConsoleStripComponent::resolveDrop(const SourceDetails& drag) const
{
    const auto source = drag.description["channel"].toString();
    const auto* channel = owner.controller.getConsoleState().findChannel(source);
    if (!channel || !state())
        return std::nullopt;
    int from = -1;
    for (int i = 0; i < channel->inserts.size(); ++i)
        if (channel->inserts.getSlot(i)->id == static_cast<int>(drag.description["slot"]))
            from = i;
    if (from < 0)
        return std::nullopt;
    const int to = insertPosition(drag.localPosition);
    const bool copy = drag.description.getProperty("copy", false) || juce::ModifierKeys::getCurrentModifiers().isAltDown();
    const bool reorder = !copy && source == id;
    const int position = reorder ? juce::jmin(to, channel->inserts.size() - 1) : to;
    if (reorder && from == position) return std::nullopt;
    // moveSlot removes the source before inserting. The preview still shows the original rows.
    const int beforeRow = reorder && from < position ? position + 1 : position;
    return InsertDrop{source, from, position, beforeRow,
                      copy ? PlayerController::InsertTransfer::copy : PlayerController::InsertTransfer::move};
}

void ConsoleStripComponent::itemDropped(const SourceDetails& drag)
{
    setDropPosition(-1);
    if (const auto drop = resolveDrop(drag))
        InsertRow::transfer(*this, drop->source, drop->from, drop->to, drop->transfer);
}
juce::PopupMenu ConsoleStripComponent::channelMenu()
{
    juce::PopupMenu menu;
    const auto* channel = state();
    if (!channel) return menu;

    const auto& config = owner.controller.getConsoleState();
    const bool master = channel->kind == ConsoleChannelKind::master;
    const bool bus = channel->kind == ConsoleChannelKind::virtualBus;
    const auto action = [safe = juce::Component::SafePointer<ConsoleStripComponent>(this)](auto run)
    {
        return [safe, run]
        {
            if (safe && safe->state()) run(*safe);
        };
    };

    if (bus)
    {
        SkinMenu::add(menu, "edit", I18n::tr ("studio.rename"), action([](auto& strip) { strip.name->showEditor(); }));
        SkinMenu::add(menu, "copy", I18n::tr ("studio.duplicate"), action([](auto& strip)
        {
            auto& mixer = strip.owner;
            const auto copy = mixer.controller.duplicateVirtualChannel(strip.id);
            if (copy.isEmpty()) mixer.changed(juce::Result::fail(mixer.controller.getLastStatusMessage()));
            else if (mixer.onSelect) mixer.onSelect(copy, Section::none);
        }));
        int position = 0, count = 0;
        for (const auto& other : config.channels)
            if (other.kind == ConsoleChannelKind::virtualBus)
            {
                if (other.id == id) position = count;
                ++count;
            }
        const auto move = [&](const char* icon, const juce::String& label, int destination)
        {
            SkinMenu::add(menu, icon, label, juce::isPositiveAndBelow(destination, count), false,
                action([destination](auto& strip)
                {
                    strip.owner.changed(strip.owner.controller.reorderVirtualChannel(strip.id, destination));
                }));
        };
        move("back", I18n::tr ("studio.moveLeft"), position - 1);
        move("forward", I18n::tr ("studio.moveRight"), position + 1);

        juce::PopupMenu formats, colours;
        for (const auto format : ConsoleLayout::busFormats)
            formats.addItem(ConsoleLayout::busFormatName(format, owner.layout), true, channel->busFormat == format,
                action([format](auto& strip)
                {
                    strip.owner.changed(strip.owner.controller.setVirtualChannelBusFormat(strip.id, format));
                }));
        menu.addSubMenu(I18n::tr ("studio.busWidth"), std::move(formats));
        const auto colour = [&](const juce::String& label, const char* token)
        {
            const auto ink = owner.ink(token, channel->colour);
            colours.addItem(label, true, ink == channel->colour, action([ink](auto& strip)
            {
                strip.owner.changed(strip.owner.controller.setVirtualChannelColour(strip.id, ink));
            }));
        };
        colour(I18n::tr ("studio.copper"), "colors.console.eqLowShelf");
        colour(I18n::tr ("studio.amber"), "colors.console.eqPeak1");
        colour(I18n::tr ("studio.emerald"), "colors.console.eqPeak2");
        colour(I18n::tr ("studio.blue"), "colors.console.eqPeak3");
        colour(I18n::tr ("studio.violet"), "colors.console.eqHighShelf");
        menu.addSubMenu(I18n::tr ("studio.channelColour"), std::move(colours));
        menu.addSeparator();
    }

    auto* skin = dynamic_cast<JuceSkinAdapter*>(&getLookAndFeel());
    if (master && getChannelCount(owner.layout) > 2 && !owner.rowLabels.isEmpty()
        && skin && skin->hasSlotStyle(owner, target, "master.surround"))
    {
        using View = OutputStageComponent::SpeakerView;
        const auto current = !owner.showSpeakerMeters ? View::standard : owner.grouped ? View::grouped : View::spatial;
        const auto view = [&](const juce::String& label, View mode)
        {
            menu.addItem(label, true, current == mode, action([mode](auto& strip) { strip.owner.setMasterSpeakerView(mode); }));
        };
        view(I18n::tr ("studio.consoleChannelLevels"), View::standard);
        view(I18n::tr ("studio.consoleSpeakerMap"), View::spatial);
        view(I18n::tr ("studio.groupedSpeakerLevels"), View::grouped);
        menu.addSeparator();
    }

    if (config.showPreRack && !pre.isVisible())
        SkinMenu::add(menu, "edit", pre.getTooltip(), action([](auto& strip) { strip.select(Section::preamp); }));
    if (owner.onChooseInsert)
        SkinMenu::add(menu, "add", I18n::tr ("studio.addInsert"), action([](auto& strip) { strip.addInsert(strip.rackActions); }));
    if (config.showInsertsRack && !inserts.empty())
        SkinMenu::add(menu, "effects", I18n::tr ("studio.consoleShowInserts"), action([](auto& strip) { strip.select(Section::inserts); }));
    if (config.showEqMiniRack && !miniEq->isVisible())
        SkinMenu::add(menu, "effects", I18n::tr ("studio.editParametricEq"), action([](auto& strip) { strip.select(Section::equalizer); }));
    if (config.showSendsRack && !master)
        SkinMenu::add(menu, "add", I18n::tr ("studio.addSend"), sends.size() < maximumConsoleSends, false,
                      action([](auto& strip) { strip.routeMenu({}, true); }));
    if (!master && config.showRoutingRack && !route.isVisible())
        SkinMenu::add(menu, "routing", route.getTitle(), action([](auto& strip) { strip.routeMenu({}, false); }));

    menu.addSeparator();
    SkinMenu::subMenu(menu, "reset", I18n::tr ("studio.resetChannel"), owner.channelResetMenu(id));
    if (bus)
        SkinMenu::add(menu, "remove", I18n::tr ("studio.deleteChannel"), action([](auto& strip)
        {
            auto& mixer = strip.owner;
            const auto key = strip.id;
            mixer.changed(mixer.controller.removeVirtualChannel(key));
        }));
    return menu;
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
    if (sendId.isNotEmpty() && !owner.rowLabels.isEmpty() && sends.size() > ConsoleLayout::StripRows::maxRackRows)
    {
        juce::PopupMenu list;
        int number = 0;
        for (const auto& send : c->sends)
        {
            const auto* targetBus = owner.controller.getConsoleState().findChannel(send.targetChannelId);
            const auto label = juce::String(++number) + "  " + (targetBus ? consoleChannelTargetName (owner.controller.getConsoleState(), *targetBus) : send.targetChannelId);
            list.addItem(label, true, send.id == sendId, [safe, key = send.id]
            {
                if (safe)
                    for (const auto& row : safe->sends)
                        if (row->id == key) return safe->rack.setViewPosition(0, row->getY());
            });
        }
        menu.addSubMenu(I18n::tr ("studio.consoleShowSend"), list);
        menu.addSeparator();
        menu.addSectionHeader(I18n::tr ("studio.consoleDestination"));
    }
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
            item.text = title + "  (" + I18n::diagnostic (r.getErrorMessage()) + ")";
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
    if (newSend)
    {
        juce::PopupMenu create;
        for (const auto format : ConsoleLayout::busFormats)
        {
            const auto width = consoleChannelWidth(*c, owner.layout);
            const bool fits = format == ConsoleBusFormat::outputLayout || width == 1
                           || (width == 2 && format == ConsoleBusFormat::stereo);
            create.addItem(ConsoleLayout::busFormatName(format, owner.layout), fits, false, [safe, format]
            {
                if (!safe) return;
                auto& mixer = safe->owner;
                const auto created = mixer.controller.createVirtualChannel(ConsoleBusRole::aux, format, {}, safe->id);
                if (created.isEmpty()) mixer.changed(juce::Result::fail(mixer.controller.getLastStatusMessage()));
                else if (mixer.onChanged) mixer.onChanged();
            });
        }
        SkinMenu::subMenu (menu, "add", I18n::tr ("studio.consoleNewAux"), create);
    }
    if (!isSend)
        addChoice(menu, "none", I18n::tr ("studio.noneSendsOnly"));
    for (const auto& dest : owner.controller.getConsoleState().channels)
    {
        if (dest.kind != ConsoleChannelKind::virtualBus && (isSend || dest.kind != ConsoleChannelKind::master))
            continue;
        if (dest.id == id) continue;
        const auto from = consoleChannelWidth(*c, owner.layout), to = consoleChannelWidth(dest, owner.layout);
        if (to > 1 && from <= 2 && from <= to)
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
            menu.addSubMenu(consoleChannelTargetName (owner.controller.getConsoleState(), dest), routes, routes.containsAnyActiveItems());
        }
        else
            addChoice(menu, dest.id, consoleChannelTargetName (owner.controller.getConsoleState(), dest));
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
            {
                menu.addSectionHeader(I18n::tr ("studio.consoleSendPosition"));
                for (const auto tap : {ConsoleSendTap::preFader, ConsoleSendTap::postFader})
                    menu.addItem(tap == ConsoleSendTap::preFader ? I18n::tr ("studio.consolePreFader") : I18n::tr ("studio.consolePostFader"),
                                 true, send.tap == tap, [safe, sendId, tap]
                    {
                        if (safe)
                            for (auto& row : safe->sends)
                                if (row->id == sendId) return row->setTap(tap);
                    });
                menu.addSeparator();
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
            }
        if (c->sends.size() < maximumConsoleSends)
            SkinMenu::add (menu, "add", I18n::tr ("studio.addSend"), [safe] { if (safe) safe->routeMenu({}, true); });
        SkinMenu::add (menu, "remove", I18n::tr ("studio.removeSend"),
                     [safe, sendId]
                     {
                         if (safe)
                             safe->owner.changed(safe->owner.controller.removeChannelSend(safe->id, sendId));
                     });
    }
    juce::Component* anchor = isSend ? &addSend : &route;
    if (sendId.isNotEmpty())
        for (const auto& send : sends)
            if (send->id == sendId) anchor = send.get();
    if (newSend && !rack.getViewArea().intersects(addSend.getBounds())) anchor = &rackActions;
    SkinMenu::show (std::move (menu), popupAt(anchor->isVisible() ? *anchor : rackActions));
}
