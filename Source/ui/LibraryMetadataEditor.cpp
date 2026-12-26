#include "LibraryMetadataEditor.h"
#include "i18n/TranslationManager.h"

#include <algorithm>
#include <utility>

namespace
{
constexpr auto editorTarget = SkinRenderTarget::smartPlaylistEditor;
using Key = LibraryMetadataField;
}

LibraryMetadataEditor::Field::Field (Key id, const char* captionKey) : key (id)
{
    I18n::bind (label, [this, captionKey]
    {
        const auto caption = I18n::tr (captionKey);
        value.setName (caption);
        label.setText (caption, juce::dontSendNotification);
        if (mixed) updatePlaceholder();
    });
}

void LibraryMetadataEditor::Field::updatePlaceholder()
{
    value.setTextToShowWhenEmpty (mixed ? (edited ? I18n::tr ("library.clearForAllSongs") : I18n::tr ("library.multipleValues")) : "",
        value.findColour (juce::TextEditor::textColourId).withAlpha (0.65f));
}

void LibraryMetadataEditor::updateHeading()
{
    heading.setText (trackCount == 1 ? I18n::tr ("library.editSongDetails")
        : I18n::format ("library.editSongCount", {{ "count", juce::String (trackCount) }}), juce::dontSendNotification);
}

LibraryMetadataEditor::LibraryMetadataEditor (JuceSkinAdapter& skin)
    : adapter (skin), fields {{
        { Key::title, "library.title" }, { Key::artist, "library.artistsSemicolonSeparated" },
        { Key::album, "library.album" }, { Key::albumArtist, "library.albumArtist" },
        { Key::genre, "library.genre" }, { Key::year, "library.year" },
        { Key::trackNumber, "library.trackNumber" }, { Key::discNumber, "library.discNumber" }
    }}
{
    setLookAndFeel (&adapter);
    setFocusContainerType (FocusContainerType::keyboardFocusContainer);
    I18n::bind (*this, [this]
    {
        setName (I18n::tr ("library.librarySongDetails"));
        updateHeading();
        hint.setText (I18n::tr ("library.editMetadataHint"), juce::dontSendNotification);
        save.setButtonText (I18n::tr ("library.saveChanges"));
        cancel.setButtonText (I18n::tr ("library.cancel"));
    });
    for (auto* label : { &heading, &hint, &status }) addAndMakeVisible (label);
    int focusOrder = 1;
    for (auto& field : fields)
    {
        addAndMakeVisible (field.label);
        addAndMakeVisible (field.value);
        field.value.setExplicitFocusOrder (focusOrder++);
        field.value.onTextChange = [this, &field]
        {
            field.edited = field.mixed || field.value.getText() != field.original;
            if (field.mixed && field.value.getText().isEmpty()) field.updatePlaceholder();
            status.setText ({}, juce::dontSendNotification);
            save.setEnabled (std::any_of (fields.begin(), fields.end(), [] (const auto& item) { return item.edited; }));
        };
        field.value.onEscapeKey = [this] { close(); };
        field.value.onReturnKey = [this] { apply(); };
    }
    for (auto* button : { &save, &cancel })
    {
        addAndMakeVisible (button);
        button->setExplicitFocusOrder (focusOrder++);
    }
    save.onClick = [this] { apply(); };
    cancel.onClick = [this] { close(); };
}

LibraryMetadataEditor::~LibraryMetadataEditor()
{
    if (isCurrentlyModal()) exitModalState (0);
    setLookAndFeel (nullptr);
}

void LibraryMetadataEditor::show (juce::Component& host, const MusicLibrary& library,
                                  const std::vector<juce::String>& ids, Save persist)
{
    commit = std::move (persist);
    trackCount = static_cast<int> (ids.size());
    updateHeading();
    status.setText ({}, juce::dontSendNotification);
    for (auto& field : fields)
    {
        bool first = true;
        field.mixed = field.edited = false;
        for (const auto& id : ids)
            if (const auto* track = library.getTrack (id))
            {
                auto text = libraryMetadataValue (*track, field.key);
                if (! first && text != field.original) { field.mixed = true; break; }
                field.original = std::move (text);
                first = false;
            }
        if (field.mixed) field.original.clear();
        field.value.setText (field.original, false);
    }
    save.setEnabled (false);
    returnFocus = juce::Component::getCurrentlyFocusedComponent();
    host.addAndMakeVisible (*this);
    setBounds (host.getLocalBounds());
    resized();
    toFront (true);
    enterModalState (false);
    fields.front().value.grabKeyboardFocus();
}

void LibraryMetadataEditor::close()
{
    if (isCurrentlyModal()) exitModalState (0);
    setVisible (false);
    if (returnFocus && returnFocus->isShowing() && returnFocus->isEnabled()) returnFocus->grabKeyboardFocus();
    returnFocus = nullptr;
    commit = {};
}

void LibraryMetadataEditor::apply()
{
    if (! save.isEnabled() || ! commit) return;
    LibraryMetadataEdit changes;
    for (const auto& field : fields)
        if (field.edited) changes.emplace (field.key, field.value.getText());
    const auto result = commit (std::move (changes));
    if (result.wasOk()) { close(); return; }
    status.setText (result.getErrorMessage(), juce::dontSendNotification);
    status.setTooltip (result.getErrorMessage());
}

void LibraryMetadataEditor::parentSizeChanged()
{
    if (auto* host = getParentComponent()) setBounds (host->getLocalBounds());
}

void LibraryMetadataEditor::paint (juce::Graphics& g)
{
    SkinRenderContext context;
    context.bounds = context.contentBounds = getLocalBounds().toFloat();
    adapter.drawCustomComponent (g, *this, editorTarget, context);
}

void LibraryMetadataEditor::resized()
{
    SkinRenderContext context;
    context.bounds = context.contentBounds = getLocalBounds().toFloat();
    const auto layout = adapter.rowLayoutFor (*this, editorTarget, context);
    if (! layout) return;
    const auto slot = [&] (const char* name)
    {
        const auto bounds = layout->slots.find (name);
        return bounds != layout->slots.end() ? bounds->second.toNearestInt() : juce::Rectangle<int> {};
    };
    const auto place = [&] (juce::Component& component, const char* name)
    {
        component.setBounds (slot (name));
        adapter.applySlotStyle (component, *this, editorTarget, name);
    };
    place (heading, "editor.heading");
    place (hint, "editor.nameLabel");
    place (status, "editor.preview");
    place (save, "editor.save");
    place (cancel, "editor.cancel");
    const auto area = slot ("editor.name").getUnion (slot ("editor.rules")).getUnion (slot ("editor.add"));
    const auto column = area.getWidth() / 2;
    const auto gap = juce::jmax (0, slot ("editor.match").getX() - slot ("editor.name").getRight());
    const auto row = area.getHeight() / 4;
    for (size_t i = 0; i < fields.size(); ++i)
    {
        auto& field = fields[i];
        auto bounds = juce::Rectangle<int> (area.getX() + static_cast<int> (i % 2) * (column + gap / 2),
            area.getY() + static_cast<int> (i / 2) * row, column - gap / 2, row);
        field.label.setBounds (bounds.removeFromTop (juce::jmin (row / 3, hint.getHeight())));
        field.value.setBounds (bounds.removeFromTop (juce::jmin (bounds.getHeight(), slot ("editor.name").getHeight())));
        adapter.applySlotStyle (field.label, *this, editorTarget, "editor.nameLabel");
        adapter.applySlotStyle (field.value, *this, editorTarget, "editor.name");
        adapter.configureTextEditor (field.value);
        field.updatePlaceholder();
    }
}

bool LibraryMetadataEditor::keyPressed (const juce::KeyPress& key)
{
    if (key != juce::KeyPress::escapeKey) return false;
    close();
    return true;
}
