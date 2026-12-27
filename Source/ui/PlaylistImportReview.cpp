#include "PlaylistImportReview.h"
#include "i18n/LibraryDiagnostics.h"

#include "SkinListBox.h"
#include "SkinTableListBox.h"
#include "library/LibraryFilter.h"

#include <algorithm>
#include <array>

namespace
{
juce::String trackOrigin (const TrackItem& track)
{
    if (track.source.kind == TrackSource::Kind::webdav)
        return "WebDAV / " + juce::URL::removeEscapeChars (track.source.path);
    if (track.source.kind == TrackSource::Kind::catalog) return track.source.provider + " / " + track.source.itemId;
    return track.file.getFullPathName();
}

juce::String describe (const TrackItem& track)
{
    return track.title + " / " + track.artist + " / " + track.album + " / " + trackOrigin (track);
}

class MatchingTracks final : public SkinListBox
{
public:
    explicit MatchingTracks (JuceSkinAdapter& skin)
        : SkinListBox ("Matching library tracks", &skin, SkinRenderTarget::table)
    {
        getProperties().set (JuceSkinAdapter::presentationProperty, "list");
    }

    void paint (juce::Graphics& graphics) override
    {
        juce::ListBox::paint (graphics);
        if (hasTableStyle)
            adapter->drawListBoxBackground (graphics, *this, getListBoxModel()->getNumRows());
    }

    void updateLayout()
    {
        SkinRenderContext context;
        context.tableRowCount = getListBoxModel()->getNumRows();
        context.tableColumnCount = 3;
        context.extraLookup = [] (std::string_view path) -> std::optional<SkinExpressionValue>
        {
            if (path == "table.presentation") return juce::String ("list");
            return std::nullopt;
        };
        const auto apply = [&] (int width)
        {
            context.bounds = context.contentBounds = getLocalBounds().withWidth (width).toFloat();
            cells.reset();
            if (const auto rows = adapter->rowLayoutFor (*this, SkinRenderTarget::table, context))
            {
                const auto stride = juce::roundToInt (rows->rowHeight + rows->rowGap);
                if (getRowHeight() != stride) setRowHeight (stride);
                const auto rowWidth = static_cast<float> (width);
                cells = hasTableStyle ? SkinTableListBox::listGeometry (*rows)
                                      : JuceSkinAdapter::ListBoxRowGeometry::proportional (rowWidth, rows->rowHeight);
                cells->surface = rows->rowSurface (rowWidth);
            }
        };
        const auto width = getVisibleContentWidth();
        apply (width);
        if (const auto available = getVisibleContentWidth(); available != width) apply (available);
        if (hasTableStyle) adapter->configureListContentClip (*this, SkinRenderTarget::table);
    }

    void drawTrack (juce::Graphics& g, int index, int width, int height, bool selected, const TrackItem& track)
    {
        const auto state = rowState (index, selected);
        adapter->drawListBoxRow (g, *this, index, width, height, selected, track.title + " / " + track.artist,
                                 track.album, trackOrigin (track), cells, state.hover, state.pressed);
    }

    bool hasTableStyle = false;

private:
    std::optional<JuceSkinAdapter::ListBoxRowGeometry> cells;
};

class PlaylistImportReview final : public juce::Component, private juce::ListBoxModel
{
public:
    PlaylistImportReview (JuceSkinAdapter& skin, LibraryImportResult imported)
        : adapter (skin), result (std::move (imported)), matches (skin)
    {
        setFocusContainerType (FocusContainerType::keyboardFocusContainer);
        scope.addItem (I18n::tr ("library.suggestedTracks"), 1);
        scope.addItem (I18n::tr ("library.searchLibrary"), 2);
        int order = 1;
        for (auto* control : std::array<juce::Component*, 13> {
                &heading, &details, &query, &scope, &matches, &previous, &use, &repeat, &skip, &next, &preview, &save, &cancel })
        {
            addAndMakeVisible (control);
            control->setExplicitFocusOrder (order++);
        }
        adapter.configureListBox (matches);
        matches.setModel (this);
        query.onTextChange = [this]
        {
            scope.setSelectedId (2, juce::dontSendNotification);
            refreshCandidates();
        };
        query.onEscapeKey = [this] { exitModalState (0); };
        query.onReturnKey = [this]
        {
            if (getNumRows() > 0) { matches.selectRow (0); matches.grabKeyboardFocus(); }
        };
        scope.onChange = [this]
        {
            if (scope.getSelectedId() == 1) query.setText ({}, false);
            refreshCandidates();
        };
        previous.onClick = [this] { showRow (current - 1); };
        next.onClick = [this] { showRow (current + 1); };
        use.onClick = [this] { assign (matches.getSelectedRow()); };
        repeat.onClick = [this] { assign (matches.getSelectedRow(), true); };
        skip.onClick = [this] { assign (-1); };
        save.onClick = [this] { exitModalState (1); };
        cancel.onClick = [this] { exitModalState (0); };
        showRow (0);
        I18n::bind (*this, [this]
        {
            setName (I18n::tr ("library.reviewPlaylistMatches"));
            query.setName (I18n::tr ("library.searchLibraryForAReplacementTrack"));
            query.setTextToShowWhenEmpty (I18n::tr ("library.searchBySongArtistOrAlbum"), juce::Colours::transparentBlack);
            scope.setName (I18n::tr ("library.candidateSource"));
            const auto selected = scope.getSelectedId();
            scope.changeItemText (1, I18n::tr ("library.suggestedTracks"));
            scope.changeItemText (2, I18n::tr ("library.searchLibrary"));
            scope.setSelectedId (selected, juce::dontSendNotification);
            matches.setName (I18n::tr ("library.matchingLibraryTracks"));
            previous.setButtonText (I18n::tr ("library.previousReviewItem"));
            use.setButtonText (indices.empty() ? I18n::tr ("library.noResults") : I18n::tr ("library.useTrack"));
            repeat.setButtonText (I18n::tr ("library.useForRepeats"));
            repeat.setTooltip (I18n::tr ("library.useThisTrackForEveryOccurrenceOfThe"));
            skip.setButtonText (I18n::tr ("library.skip"));
            next.setButtonText (I18n::tr ("library.nextReviewItem"));
            save.setButtonText (I18n::tr ("library.import"));
            cancel.setButtonText (I18n::tr ("library.cancel"));
            for (auto* button : { &previous, &repeat, &skip, &next, &save, &cancel })
                button->setName (button->getButtonText());
            use.setName (I18n::tr ("library.useTrack"));
            if (current < result.reviewRows.size()) refreshRowLabels();
        });
    }

    ~PlaylistImportReview() override { matches.setModel (nullptr); }

    void open (juce::Component& owner, LibraryImportService::CompletionCallback completion)
    {
        owner.addAndMakeVisible (*this);
        parentSizeChanged();
        setAlwaysOnTop (true);
        enterModalState (false, juce::ModalCallbackFunction::create (
            [safe = SafePointer<PlaylistImportReview> (this), finish = std::move (completion)] (int accepted)
            {
                if (safe == nullptr) return;
                safe->result.cancelled = accepted == 0;
                finish (std::move (safe->result));
            }));
        if (query.isShowing()) query.grabKeyboardFocus();
    }

    void parentSizeChanged() override
    {
        if (const auto* owner = getParentComponent())
        {
            adapter.applySlotStyle (*this, *owner, target, "editor.importReview");
            setBounds (owner->getLocalBounds());
        }
    }

    bool keyPressed (const juce::KeyPress& key) override
    {
        if (key != juce::KeyPress::escapeKey) return false;
        exitModalState (0);
        return true;
    }

    void paint (juce::Graphics& g) override
    {
        SkinRenderContext context;
        context.bounds = context.contentBounds = getLocalBounds().toFloat();
        adapter.drawCustomComponent (g, *this, target, context);
    }

    void resized() override
    {
        SkinRenderContext context;
        context.bounds = context.contentBounds = getLocalBounds().toFloat();
        const auto layout = adapter.rowLayoutFor (*this, target, context);
        if (! layout) return;
        for (const auto& [control, slot] : std::array<std::pair<juce::Component*, const char*>, 7> {{
            { &heading, "editor.heading" }, { &details, "editor.nameLabel" }, { &query, "editor.name" },
            { &scope, "editor.match" },
            { &preview, "editor.preview" }, { &save, "editor.save" }, { &cancel, "editor.cancel" }
        }})
        {
            adapter.applySlotStyle (*control, *this, target, slot);
            if (const auto frame = layout->slots.find (slot); frame != layout->slots.end())
                control->setBounds (frame->second.toNearestInt());
        }
        const auto ownMatches = adapter.hasSlotStyle (*this, target, "editor.matches");
        const auto& matchOwner = ownMatches ? *this : *getParentComponent();
        matches.hasTableStyle = ownMatches || adapter.hasSlotStyle (matchOwner, target, "editor.matches");
        adapter.applySlotStyle (matches, matchOwner, target, "editor.matches");
        const auto review = skinImportReviewBounds (*layout, getLocalBounds());
        matches.setBounds (review.matches);
        matches.updateLayout();
        const std::array actions { &previous, &use, &repeat, &skip, &next };
        for (size_t i = 0; i < actions.size(); ++i)
        {
            adapter.applySlotStyle (*actions[i], *this, target, "editor.add");
            actions[i]->setBounds (review.actions[i]);
        }
        adapter.configureTextEditor (query);
    }

private:
    PlaylistFileReviewRow& row() { return result.reviewRows[current]; }

    void refreshRowLabels()
    {
        const auto& item = row();
        heading.setText (I18n::tr ("library.reviewPrefix") + juce::String (current + 1) + " / " + juce::String (result.reviewRows.size())
            + (item.choice ? I18n::tr ("library.matchedSuffix") : item.ambiguous ? I18n::tr ("library.multipleMatchesSuffix") : I18n::tr ("library.noExactMatchSuffix")),
            juce::dontSendNotification);
        const auto label = I18n::playlistLocation (item.location) + "    " + (item.title.isEmpty() ? I18n::tr ("library.unknownTrack") : item.title)
            + (item.artist.isNotEmpty() ? " / " + item.artist : juce::String())
            + (item.album.isNotEmpty() ? " / " + item.album : juce::String());
        details.setText (label, juce::dontSendNotification);
        details.setTooltip (label);
        const auto included = result.tracks.size() + result.assignedReviewRows;
        const auto summary = I18n::format ("library.importSummary", { { "included", juce::String (included) },
            { "skipped", juce::String (result.reviewRows.size() - result.assignedReviewRows) } });
        preview.setText (summary, juce::dontSendNotification);
        preview.setTooltip (summary);
    }

    void showRow (size_t index)
    {
        current = index;
        refreshRowLabels();
        const auto& item = row();
        previous.setEnabled (index > 0);
        next.setEnabled (index + 1 < result.reviewRows.size());
        scope.setItemEnabled (1, item.candidates != nullptr);
        const auto suggestions = item.candidates && ! item.choice;
        scope.setSelectedId (suggestions ? 1 : 2, juce::dontSendNotification);
        query.setText (suggestions || item.choice ? juce::String() : item.title, false);
        refreshCandidates();
        save.setEnabled (! result.tracks.empty() || result.assignedReviewRows > 0);
    }

    void refreshCandidates()
    {
        indices.clear();
        if (scope.getSelectedId() == 1)
            indices = *row().candidates;
        else
        {
            filter.setQuery (query.getText());
            filter.rebuild (result.reviewLibrary);
            for (int i = 0; i < filter.visibleCount(); ++i)
                indices.push_back (static_cast<size_t> (filter.playlistIndexForRow (i)));
        }
        matches.deselectAllRows();
        matches.updateContent();
        if (! matches.getLocalBounds().isEmpty()) matches.updateLayout();
        matches.setVerticalPosition (0);
        if (row().choice)
        {
            const auto found = std::find (indices.begin(), indices.end(), *row().choice);
            if (found != indices.end()) matches.selectRow (static_cast<int> (found - indices.begin()));
        }
        selectedRowsChanged (matches.getSelectedRow());
        use.setButtonText (indices.empty() ? I18n::tr ("library.noResults") : I18n::tr ("library.useTrack"));
        matches.repaint();
    }

    void assign (int selected, bool all = false)
    {
        std::optional<size_t> choice;
        if (selected >= 0) choice = indices[static_cast<size_t> (selected)];
        result.choosePlaylistTrack (current, choice, all);
        auto destination = juce::jmin (current + 1, result.reviewRows.size() - 1);
        if (all)
            while (destination + 1 < result.reviewRows.size() && result.reviewRows[destination].choice)
                ++destination;
        showRow (destination);
    }

    int getNumRows() override { return static_cast<int> (indices.size()); }
    const TrackItem& candidate (int index) const { return result.reviewLibrary[indices[static_cast<size_t> (index)]]; }
    void selectedRowsChanged (int index) override
    {
        use.setEnabled (index >= 0);
        repeat.setEnabled (index >= 0 && row().title.isNotEmpty() && result.reviewRows.size() > 1);
    }
    void listBoxItemDoubleClicked (int index, const juce::MouseEvent&) override
    {
        if (juce::isPositiveAndBelow (index, getNumRows())) assign (index);
    }
    void returnKeyPressed (int index) override { if (index >= 0) assign (index); }
    juce::String getNameForRow (int index) override
    {
        return juce::isPositiveAndBelow (index, getNumRows()) ? describe (candidate (index)) : juce::String();
    }
    juce::String getTooltipForRow (int index) override { return getNameForRow (index); }
    void paintListBoxItem (int index, juce::Graphics& g, int width, int height, bool selected) override
    {
        if (! juce::isPositiveAndBelow (index, getNumRows())) return;
        matches.drawTrack (g, index, width, height, selected, candidate (index));
    }

    static constexpr auto target = SkinRenderTarget::smartPlaylistEditor;
    JuceSkinAdapter& adapter;
    LibraryImportResult result;
    LibraryFilter filter;
    size_t current = 0;
    std::vector<size_t> indices;
    juce::Label heading, details, preview;
    juce::TextEditor query;
    juce::ComboBox scope;
    MatchingTracks matches;
    juce::TextButton previous, use, repeat, skip, next, save, cancel;
};
}

std::unique_ptr<juce::Component> showPlaylistImportReview (
    juce::Component& parent, JuceSkinAdapter& adapter, LibraryImportResult result, LibraryImportService::CompletionCallback completion)
{
    auto review = std::make_unique<PlaylistImportReview> (adapter, std::move (result));
    review->open (parent, std::move (completion));
    return review;
}
