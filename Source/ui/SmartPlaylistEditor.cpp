#include "i18n/NumberFormat.h"
#include "SmartPlaylistEditor.h"
#include "i18n/TranslationManager.h"
#include "UiMotionImage.h"

#include "skin/SkinComponentBindings.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <sstream>
#include <utility>

namespace
{
using Field = SmartPlaylistField;
using Operator = SmartPlaylistOperator;

juce::String ruleNumberText (double number)
{
    if (! std::isfinite (number)) return {};
    // The default six significant digits would round 44100.25 to 44100.2.
    std::ostringstream stream;
    stream.imbue (std::locale::classic());
    stream.precision (std::numeric_limits<double>::digits10);
    stream << number;
    return I18n::localiseDecimal (juce::String (stream.str()));
}

constexpr std::array<std::pair<Field, const char*>, 12> fields {{
    { Field::title, "library.title" }, { Field::artist, "library.artist" }, { Field::album, "library.album" },
    { Field::albumArtist, "library.albumArtist" }, { Field::genre, "library.genre" }, { Field::format, "library.format" },
    { Field::year, "library.year" }, { Field::channelCount, "library.channels" }, { Field::sampleRate, "library.sampleRateHz" },
    { Field::addedWithinDays, "library.addedRecently" }, { Field::favourite, "library.favourite" }, { Field::available, "library.available" }
}};
juce::String operatorLabel (Operator comparison)
{
    switch (comparison)
    {
        case Operator::contains: return I18n::tr ("library.contains");
        case Operator::notContains: return I18n::tr ("library.doesNotContain");
        case Operator::equals: return I18n::tr ("library.is");
        case Operator::notEquals: return I18n::tr ("library.isNot");
        case Operator::lessThan: return I18n::tr ("library.isLessThan");
        case Operator::lessOrEqual: return I18n::tr ("library.isAtMost");
        case Operator::greaterThan: return I18n::tr ("library.isGreaterThan");
        case Operator::greaterOrEqual: return I18n::tr ("library.isAtLeast");
        case Operator::withinLastDays: return I18n::tr ("library.withinLastDays");
    }
    return "";
}
void place (juce::Component& component, const SkinResolvedRowLayout& layout, const juce::String& slot)
{
    if (const auto frame = layout.slots.find (slot); frame != layout.slots.end())
        component.setBounds (frame->second.toNearestInt());
}
}

class SmartPlaylistEditor::RuleList final : public juce::Component
{
public:
    explicit RuleList (SmartPlaylistEditor& editor) : owner (editor)
    {
        getProperties().set (SkinComponentBindings::componentIdProperty, "library.smartPlaylistRules");
        setFocusContainerType (juce::Component::FocusContainerType::focusContainer);
        addAndMakeVisible (viewport);
        viewport.setViewedComponent (&content, false);
        viewport.setScrollBarsShown (true, false);
        viewport.setScrollOnDragMode (juce::Viewport::ScrollOnDragMode::never);
    }
    ~RuleList() override { viewport.setViewedComponent (nullptr, false); }
    bool commitEdits()
    {
        bool changed = false;
        for (const auto& row : rows)
            if (row->commitEdits()) changed = true;
        return changed;
    }
    void rebuild()
    {
        const auto scroll = viewport.getViewPosition();
        rows.clear();
        for (size_t i = 0; i < owner.draft.rules.size(); ++i)
        {
            auto row = std::make_unique<Row> (*this, i);
            content.addAndMakeVisible (*row);
            rows.push_back (std::move (row));
        }
        resized();
        viewport.setViewPosition (scroll);
    }
    void focusRule (size_t requested)
    {
        if (rows.empty()) { owner.add.grabKeyboardFocus(); return; }
        auto& row = *rows[juce::jmin (requested, rows.size() - 1)];
        row.focusField();
    }
    void reveal (const juce::Component& row)
    {
        const auto visible = viewport.getViewArea();
        if (row.getY() < visible.getY()) viewport.setViewPosition (0, row.getY());
        else if (row.getBottom() > visible.getBottom())
            viewport.setViewPosition (0, row.getBottom() - viewport.getMaximumVisibleHeight());
    }
    void paint (juce::Graphics& graphics) override
    {
        SkinRenderContext context;
        context.bounds = context.contentBounds = getLocalBounds().toFloat();
        owner.adapter.drawCustomComponent (graphics, *this, SkinRenderTarget::smartPlaylistRuleList, context);
    }
    void resized() override
    {
        viewport.setBounds (getLocalBounds());
        if (getWidth() <= 0 || getHeight() <= 0) return;
        const auto layoutRows = [this] (int width)
        {
            SkinRenderContext context;
            context.bounds = { 0, 0, static_cast<float> (width), static_cast<float> (getHeight()) };
            context.tableRowCount = static_cast<int> (rows.size());
            const auto layout = owner.adapter.rowLayoutFor (*this, SkinRenderTarget::smartPlaylistRuleList, context);
            if (! layout) return;
            const auto stride = juce::roundToInt (layout->rowHeight + layout->rowGap);
            content.setSize (width, stride * static_cast<int> (rows.size()));
            for (size_t i = 0; i < rows.size(); ++i)
            {
                rows[i]->setBounds (0, static_cast<int> (i) * stride, width, juce::roundToInt (layout->rowHeight));
                rows[i]->apply (*layout);
            }
        };
        layoutRows (viewport.getMaximumVisibleWidth());
        layoutRows (viewport.getMaximumVisibleWidth());
    }

private:
    class Row final : public juce::Component
    {
        template <typename Control>
        class FocusControl final : public Control
        {
        public:
            FocusControl (Row& row, const juce::String& controlName = {}) : Control (controlName), owner (row) {}
            void focusGained (FocusChangeType cause) override
            {
                Control::focusGained (cause);
                owner.list.reveal (owner);
            }
        private:
            Row& owner;
        };
    public:
        Row (RuleList& ownerList, size_t ruleIndex) : list (ownerList), index (ruleIndex)
        {
            I18n::bind (*this, [this]
            {
                // Relabel without rebuilding rows or discarding incomplete edits.
                const auto currentField = field.getSelectedId();
                const auto currentComparison = comparison.getSelectedId();
                const auto currentBoolean = boolean.getSelectedId();
                field.clear (juce::dontSendNotification);
                for (const auto& [fieldValue, labelKey] : fields)
                    field.addItem (I18n::tr (labelKey), static_cast<int> (fieldValue) + 1);
                field.setSelectedId (currentField, juce::dontSendNotification);
                field.setName (I18n::format ("library.ruleFieldIndex", {{ "index", juce::String (static_cast<int> (index + 1)) }}));
                comparison.setName (I18n::tr ("library.ruleComparison"));
                for (int i = 0; i < comparison.getNumItems(); ++i)
                {
                    const auto id = comparison.getItemId (i);
                    comparison.changeItemText (id, operatorLabel (static_cast<Operator> (id - 1)));
                }
                comparison.setSelectedId (currentComparison, juce::dontSendNotification);
                value.setName (I18n::tr ("library.ruleValue"));
                boolean.setName (I18n::tr ("library.ruleValue"));
                boolean.clear (juce::dontSendNotification);
                boolean.addItem (I18n::tr ("library.yes"), 1);
                boolean.addItem (I18n::tr ("library.no"), 2);
                boolean.setSelectedId (currentBoolean, juce::dontSendNotification);
                remove.setButtonText (I18n::tr ("library.remove"));
                remove.setName (remove.getButtonText());
                remove.setTooltip (I18n::tr ("library.removeThisRule"));
            });
            field.setSelectedId (static_cast<int> (rule().field) + 1, juce::dontSendNotification);
            int order = 1;
            for (auto* control : std::array<juce::Component*, 5> { &field, &comparison, &value, &boolean, &remove })
            {
                addAndMakeVisible (control);
                control->setExplicitFocusOrder (order++);
            }
            configure();
            field.onChange = comparison.onChange = boolean.onChange = value.onTextChange = [this]
            {
                if (commitEdits()) list.owner.updatePreview();
            };
            value.onEscapeKey = [this] { if (isCurrent()) list.owner.close(); };
            remove.onClick = [this]
            {
                if (! isCurrent()) return;
                list.owner.commitEdits();
                list.owner.draft.rules.erase (list.owner.draft.rules.begin() + static_cast<std::ptrdiff_t> (index));
                list.owner.focusRuleAfterRebuild = index;
                list.owner.triggerAsyncUpdate();
            };
        }
        bool commitEdits()
        {
            if (! isCurrent()) return false;
            // JUCE posts both text and selection changes. Read the value in
            // its original field and locale before applying a new field.
            const auto text = inputText.toString();
            bool changed = text != committedText;
            const auto kind = smartPlaylistValueKind (rule().field);
            if (changed)
            {
                committedText = text;
                if (kind == SmartPlaylistValueKind::text)
                    rule().textValue = text;
                else if (kind == SmartPlaylistValueKind::number)
                    rule().numberValue = I18n::parseRuleNumber (text, inputLanguage).value_or (
                        std::numeric_limits<double>::quiet_NaN());
            }
            const auto language = I18n::currentLanguage();
            if (std::exchange (inputLanguage, language) != language && kind == SmartPlaylistValueKind::number)
                refreshNumberFormat();
            const auto choice = boolean.getSelectedId();
            if (kind == SmartPlaylistValueKind::boolean && choice > 0 && (choice == 1) != rule().boolValue)
            {
                rule().boolValue = choice == 1;
                changed = true;
            }
            const auto op = comparison.getSelectedId();
            if (op > 0 && op != static_cast<int> (rule().comparison) + 1)
            {
                rule().comparison = static_cast<Operator> (op - 1);
                changed = true;
            }
            const auto selected = field.getSelectedId();
            if (selected > 0 && selected != static_cast<int> (rule().field) + 1)
            {
                rule().field = static_cast<Field> (selected - 1);
                const auto supported = smartPlaylistOperatorsForField (rule().field);
                if (std::find (supported.begin(), supported.end(), rule().comparison) == supported.end())
                    rule().comparison = supported.front();
                configure();
                changed = true;
            }
            return changed;
        }
        void focusField() { field.grabKeyboardFocus(); }
        void apply (const SkinResolvedRowLayout& layout)
        {
            for (const auto& [control, slot] : std::array<std::pair<juce::Component*, const char*>, 5> {{
                { &field, "rule.field" }, { &comparison, "rule.operator" }, { &value, "rule.value" },
                { &boolean, "rule.boolean" }, { &remove, "rule.remove" }
            }})
            {
                list.owner.adapter.applySlotStyle (*control, list, SkinRenderTarget::smartPlaylistRuleList, slot);
                place (*control, layout, slot);
            }
            list.owner.adapter.configureTextEditor (value);
        }
    private:
        bool isCurrent() const
        {
            // An erased row can still receive queued notifications before
            // the deferred rebuild. Other rows' indices may have shifted too.
            const auto& editor = list.owner;
            return editor.isVisible() && ! editor.closing && ! editor.focusRuleAfterRebuild
                && index < editor.draft.rules.size();
        }
        SmartPlaylistRule& rule() { return list.owner.draft.rules[index]; }
        void refreshNumberFormat()
        {
            // Spanish "44.100" means 44100 Hz. Keep subsequent edits in a
            // different language from silently changing its magnitude.
            const auto original = rule().numberValue;
            if (! std::isfinite (original)) return;
            const auto displayed = I18n::parseRuleNumber (committedText, inputLanguage);
            const auto text = committedText.trim();
            const auto pendingFraction = text.endsWithChar ('.') || text.endsWithChar (',');
            const auto point = I18n::usesDecimalComma (inputLanguage) ? ',' : '.';
            if (displayed && juce::exactlyEqual (*displayed, original)
                && (! pendingFraction || text.endsWithChar (point))) return;
            const auto selection = value.getHighlightedRegion();
            // Preserve the unfinished decimal and the exact digits of the
            // validated integer, even when formatting it would use an exponent.
            committedText = pendingFraction
                ? text.replaceCharacter (0x2212, '-').retainCharacters ("-0123456789") + juce::String::charToString (point)
                : ruleNumberText (original);
            value.setText (committedText, false);
            if (! selection.isEmpty()) value.setHighlightedRegion (selection);
        }
        void configure()
        {
            comparison.clear (juce::dontSendNotification);
            for (const auto op : smartPlaylistOperatorsForField (rule().field))
                comparison.addItem (operatorLabel (op), static_cast<int> (op) + 1);
            comparison.setSelectedId (static_cast<int> (rule().comparison) + 1, juce::dontSendNotification);
            const auto kind = smartPlaylistValueKind (rule().field);
            value.setVisible (kind != SmartPlaylistValueKind::boolean);
            boolean.setVisible (kind == SmartPlaylistValueKind::boolean);
            committedText = kind == SmartPlaylistValueKind::text ? rule().textValue : ruleNumberText (rule().numberValue);
            value.setText (committedText, false);
            boolean.setSelectedId (rule().boolValue ? 1 : 2, juce::dontSendNotification);
        }
        RuleList& list;
        size_t index;
        I18n::Language inputLanguage = I18n::currentLanguage();
        juce::String committedText;
        FocusControl<juce::ComboBox> field { *this }, comparison { *this }, boolean { *this };
        FocusControl<juce::TextEditor> value { *this };
        // Keep the editor's Value live so JUCE updates it on each keystroke.
        // Otherwise a queued setText notification can restore the pre-key text.
        const juce::Value inputText { value.getTextValue() };
        FocusControl<juce::TextButton> remove { *this };
    };
    SmartPlaylistEditor& owner;
    juce::Viewport viewport;
    juce::Component content;
    std::vector<std::unique_ptr<Row>> rows;
};

SmartPlaylistEditor::SmartPlaylistEditor (JuceSkinAdapter& skin, std::function<int(bool)> duration)
    : adapter (skin), transitionDuration (std::move (duration)), rules (std::make_unique<RuleList> (*this))
{
    getProperties().set (SkinComponentBindings::componentIdProperty, "library.smartPlaylistEditor");
    setLookAndFeel (&adapter);
    setFocusContainerType (juce::Component::FocusContainerType::keyboardFocusContainer);
    I18n::bind (*this, [this]
    {
        setName (I18n::tr ("library.smartPlaylistEditor"));
        rules->setName (I18n::tr ("library.smartPlaylistRules"));
        add.setButtonText (I18n::tr ("library.addRule"));
        save.setButtonText (I18n::tr ("library.savePlaylist"));
        cancel.setButtonText (I18n::tr ("library.cancel"));
        heading.setText (I18n::tr ("library.smartPlaylist"), juce::dontSendNotification);
        nameLabel.setText (I18n::tr ("library.name"), juce::dontSendNotification);
        name.setName (I18n::tr ("library.playlistName"));
        preview.setName (I18n::tr ("library.matchingTracksAndRuleValidation"));
        match.setName (I18n::tr ("library.matchRules"));
        const auto selected = match.getSelectedId();
        match.clear (juce::dontSendNotification);
        match.addItem (I18n::tr ("library.matchAllRules"), 1);
        match.addItem (I18n::tr ("library.matchAnyRule"), 2);
        match.setSelectedId (selected, juce::dontSendNotification);
        if (isVisible() && ! closing)
        {
            const auto edited = commitEdits();
            if (edited || ! showingSaveError) updatePreview (edited);
        }
    });
    int order = 1;
    for (auto* component : std::array<juce::Component*, 9> { &heading, &nameLabel, &name, &match, rules.get(), &add, &preview, &save, &cancel })
    {
        addAndMakeVisible (component);
        component->setExplicitFocusOrder (order++);
    }
    name.onTextChange = [this] { updatePreview(); };
    name.onEscapeKey = [this] { close(); };
    match.onChange = [this] { if (isVisible() && ! closing && commitEdits()) updatePreview(); };
    add.onClick = [this]
    {
        if (draft.rules.size() >= SmartPlaylistRules::maximumRules) return;
        commitEdits();
        draft.rules.emplace_back();
        focusRuleAfterRebuild = draft.rules.size() - 1;
        triggerAsyncUpdate();
    };
    save.onClick = [this] { saveDraft(); };
    cancel.onClick = [this] { close(); };
    setVisible (false);
}
SmartPlaylistEditor::~SmartPlaylistEditor()
{
    visibilityAnimation.cancel();
    cancelPendingUpdate();
    if (host != nullptr) host->removeComponentListener (this);
    if (isCurrentlyModal()) exitModalState (0);
    setLookAndFeel (nullptr);
}
void SmartPlaylistEditor::show (juce::Component& parent, juce::String title, SmartPlaylistRules initial,
                                PreviewCount count, Save persist)
{
    const auto fromAlpha = isVisible() ? getAlpha() : 0.0f;
    visibilityAnimation.cancel();
    closing = false;
    if (host != nullptr) host->removeComponentListener (this);
    cancelPendingUpdate();
    if (! isVisible()) returnFocus = juce::Component::getCurrentlyFocusedComponent();
    host = &parent;
    host->addComponentListener (this);
    focusRuleAfterRebuild.reset();
    draft = std::move (initial);
    if (draft.rules.empty()) draft.rules.emplace_back();
    previewCount = std::move (count);
    saveCallback = std::move (persist);
    name.setText (title, false);
    match.setSelectedId (draft.match == SmartPlaylistMatch::any ? 2 : 1, juce::dontSendNotification);
    parent.addAndMakeVisible (*this);
    setBounds (parent.getLocalBounds());
    rules->rebuild();
    resized();
    updatePreview();
    toFront (true);
    if (! isCurrentlyModal()) enterModalState (false);
    name.grabKeyboardFocus();
    UiMotionImage::buffer (*this);
    visibilityAnimation.start (fromAlpha, 1.0f, transitionDuration ? transitionDuration (true) : 220,
        [this] (float alpha)
        {
            const auto reduced = adapter.reduceMotionFor (*this, SkinRenderTarget::smartPlaylistEditor);
            setAlpha (reduced ? 1.0f : alpha);
            if (reduced || ! isShowing()) { visibilityAnimation.cancel(); setAlpha (1.0f); setBufferedToImage (false); }
        }, [this] { setBufferedToImage (false); });
}
void SmartPlaylistEditor::close()
{
    if (! isVisible() || closing) return;
    closing = true;
    cancelPendingUpdate();
    UiMotionImage::buffer (*this);
    const auto duration = transitionDuration ? transitionDuration (false) : 140;
    visibilityAnimation.start (getAlpha(), 0.0f, juce::roundToInt (static_cast<float> (duration) * getAlpha()),
        [this] (float alpha)
        {
            const auto reduced = adapter.reduceMotionFor (*this, SkinRenderTarget::smartPlaylistEditor);
            setAlpha (reduced ? 0.0f : alpha);
            if (reduced || ! isShowing()) { visibilityAnimation.cancel(); finishClose(); }
        }, [this] { finishClose(); });
}
void SmartPlaylistEditor::alphaChanged()
{
    if (getParentComponent() != nullptr) getParentComponent()->repaint (getBounds());
}
void SmartPlaylistEditor::finishClose()
{
    closing = false;
    setBufferedToImage (false);
    if (isCurrentlyModal()) exitModalState (0);
    setVisible (false);
    if (returnFocus != nullptr && returnFocus->isShowing() && returnFocus->isEnabled())
        returnFocus->grabKeyboardFocus();
    returnFocus = nullptr;
    if (onClosed) onClosed();
}
void SmartPlaylistEditor::paint (juce::Graphics& graphics)
{
    SkinRenderContext context;
    context.bounds = context.contentBounds = getLocalBounds().toFloat();
    adapter.drawCustomComponent (graphics, *this, SkinRenderTarget::smartPlaylistEditor, context);
}
void SmartPlaylistEditor::resized()
{
    SkinRenderContext context;
    context.bounds = context.contentBounds = getLocalBounds().toFloat();
    const auto layout = adapter.rowLayoutFor (*this, SkinRenderTarget::smartPlaylistEditor, context);
    if (! layout) return;
    for (const auto& [control, slot] : std::array<std::pair<juce::Component*, const char*>, 9> {{
        { &heading, "editor.heading" }, { &nameLabel, "editor.nameLabel" }, { &name, "editor.name" },
        { &match, "editor.match" }, { rules.get(), "editor.rules" }, { &add, "editor.add" },
        { &preview, "editor.preview" }, { &save, "editor.save" }, { &cancel, "editor.cancel" }
    }})
    {
        adapter.applySlotStyle (*control, *this, SkinRenderTarget::smartPlaylistEditor, slot);
        place (*control, *layout, slot);
    }
    adapter.configureTextEditor (name);
    rules->resized();
}
void SmartPlaylistEditor::componentMovedOrResized (juce::Component& component, bool, bool wasResized)
{
    if (wasResized && host == &component)
    {
        setBounds (component.getLocalBounds());
        if (isVisible()) toFront (false);
    }
}
void SmartPlaylistEditor::refreshPreview()
{
    // During the fade-out the editor is still visible, but close() has
    // cancelled pending work and the draft must no longer be evaluated.
    if (isVisible() && ! closing) triggerAsyncUpdate();
}
void SmartPlaylistEditor::handleAsyncUpdate()
{
    if (focusRuleAfterRebuild) rules->rebuild();
    updatePreview();
    if (focusRuleAfterRebuild)
    {
        rules->focusRule (*focusRuleAfterRebuild);
        focusRuleAfterRebuild.reset();
    }
}
bool SmartPlaylistEditor::keyPressed (const juce::KeyPress& key)
{
    if (key == juce::KeyPress::escapeKey) { close(); return true; }
    return false;
}
bool SmartPlaylistEditor::commitEdits()
{
    const auto selected = match.getSelectedId() == 2 ? SmartPlaylistMatch::any : SmartPlaylistMatch::all;
    const auto changed = std::exchange (draft.match, selected) != selected;
    return rules->commitEdits() || changed;
}
void SmartPlaylistEditor::updatePreview (bool recount)
{
    showingSaveError = false;
    const auto validation = validateSmartPlaylistRules (draft);
    const auto named = name.getText().trim().isNotEmpty();
    save.setEnabled (named && validation.wasOk());
    add.setEnabled (draft.rules.size() < SmartPlaylistRules::maximumRules);
    if (recount && named && validation.wasOk()) matchingTracks = previewCount ? previewCount (draft) : 0;
    auto text = ! named ? I18n::tr ("library.enterAPlaylistNameMessage")
        : validation.failed() ? validation.getErrorMessage()
        : I18n::format (matchingTracks == 1 ? "library.matchingTrackCountOne" : "library.matchingTrackCount",
                        {{ "count", juce::String (matchingTracks) }});
    preview.setText (text, juce::dontSendNotification);
    preview.setTooltip (text);
}
void SmartPlaylistEditor::saveDraft()
{
    if (closing) return;
    commitEdits();
    updatePreview();
    if (! save.isEnabled() || ! saveCallback) return;
    const auto result = saveCallback (name.getText().trim(), draft);
    if (result.failed())
    {
        showingSaveError = true;
        preview.setText (result.getErrorMessage(), juce::dontSendNotification);
        preview.setTooltip (result.getErrorMessage());
        return;
    }
    close();
}
