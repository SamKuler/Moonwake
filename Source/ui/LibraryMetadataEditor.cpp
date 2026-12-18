#include "LibraryMetadataEditor.h"

#include <algorithm>
#include <utility>

namespace
{
constexpr auto editorTarget = SkinRenderTarget::smartPlaylistEditor;
using Key = LibraryMetadataField;
}

LibraryMetadataEditor::Field::Field (Key id, juce::String name) : key (id)
{
    value.setName (name);
    label.setText (name, juce::dontSendNotification);
}

LibraryMetadataEditor::LibraryMetadataEditor (JuceSkinAdapter& skin)
    : adapter (skin), fields {{
        { Key::title, "Title" }, { Key::artist, "Artists (semicolon-separated)" },
        { Key::album, "Album" }, { Key::albumArtist, "Album artist" },
        { Key::genre, "Genre" }, { Key::year, "Year" },
        { Key::trackNumber, "Track number" }, { Key::discNumber, "Disc number" }
    }}
{
    setName ("Library song details");
    setLookAndFeel (&adapter);
    setFocusContainerType (FocusContainerType::keyboardFocusContainer);
    hint.setText ("Only edited fields change. Audio files keep their original tags.", juce::dontSendNotification);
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
            if (field.mixed && field.value.getText().isEmpty())
                field.value.setTextToShowWhenEmpty ("Clear for all songs", field.value.findColour (juce::TextEditor::textColourId));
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
    const auto count = static_cast<int> (ids.size());
    heading.setText (count == 1 ? juce::String ("Edit song details") : "Edit " + juce::String (count) + " songs",
                     juce::dontSendNotification);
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
        field.value.setTextToShowWhenEmpty (field.mixed ? (field.edited ? "Clear for all songs" : "Multiple values") : "",
            field.value.findColour (juce::TextEditor::textColourId).withAlpha (0.65f));
    }
}

bool LibraryMetadataEditor::keyPressed (const juce::KeyPress& key)
{
    if (key != juce::KeyPress::escapeKey) return false;
    close();
    return true;
}
