#include "MusicDirectoriesPanel.h"
#include "i18n/TranslationManager.h"

#include "SettingsSkinContext.h"
#include "ui/SkinListBox.h"
#include "ui/SourcePanelActions.h"

#include <algorithm>

class MusicDirectoriesPanel::DirectoryList final : public SkinListBox,
                                                   private juce::ListBoxModel
{
public:
    explicit DirectoryList (JuceSkinAdapter& skin)
        : SkinListBox (I18n::tr ("library.musicFolders"), &skin, SkinRenderTarget::directoryList)
    {
        setModel (this);
        setWantsKeyboardFocus (true);
        skin.configureListBox (*this);
        setRowHeight (1);
    }
    ~DirectoryList() override { setModel (nullptr); }
    std::function<void()> onSelection;
    std::vector<MusicDirectory> items;

    const MusicDirectory* selected() const
    {
        const auto index = getSelectedRow();
        return juce::isPositiveAndBelow (index, static_cast<int> (items.size()))
            ? &items[static_cast<size_t> (index)] : nullptr;
    }

    void refresh (const std::vector<MusicDirectory>& next)
    {
        const auto oldId = selected() != nullptr ? selected()->id : juce::String();
        const auto scroll = getViewport()->getViewPosition();
        items = next;
        updateContent();
        auto found = std::find_if (items.begin(), items.end(), [&] (const auto& item) { return item.id == oldId; });
        selectRow (found == items.end() ? (items.empty() ? -1 : 0)
                                     : static_cast<int> (std::distance (items.begin(), found)));
        resized();
        getViewport()->setViewPosition (scroll);
        repaint();
    }

    void paint (juce::Graphics& graphics) override
    {
        SkinRenderContext context;
        context.bounds = context.contentBounds = getLocalBounds().toFloat();
        context.state.enabled = isEnabled();
        context.state.focused = JuceSkinAdapter::hasVisibleKeyboardFocus (*this, true);
        adapter->drawCustomComponent (graphics, *this, SkinRenderTarget::directoryList, context);
        juce::ListBox::paint (graphics);
        if (items.empty())
            if (const auto layout = rowLayout (getWidth()))
                drawSlot (graphics, *layout, "empty.message", I18n::tr ("library.addAFolderToKeepYourMusicLibraryMessage"), "empty", &context);
    }
    void resized() override
    {
        juce::ListBox::resized();
        if (const auto layout = rowLayout (getViewport()->getMaximumVisibleWidth()))
            setRowHeight (juce::jmax (1, juce::roundToInt (layout->rowHeight + layout->rowGap)));
        juce::ListBox::resized();
        adapter->configureListContentClip (*this, SkinRenderTarget::directoryList);
    }

private:
    int getNumRows() override { return static_cast<int> (items.size()); }
    void selectedRowsChanged (int) override { if (onSelection) onSelection(); }
    juce::String getNameForRow (int index) override
    {
        if (! juce::isPositiveAndBelow (index, getNumRows())) return {};
        const auto& item = items[static_cast<size_t> (index)];
        return item.folder.getFullPathName() + (item.automatic ? I18n::tr ("library.automaticScanningSuffix") : I18n::tr ("library.scanningPausedSuffix"));
    }
    std::optional<SkinResolvedRowLayout> rowLayout (int width) const
    {
        SkinRenderContext context;
        context.bounds = { 0, 0, static_cast<float> (width), static_cast<float> (getHeight()) };
        context.tableRowCount = static_cast<int> (items.size());
        return adapter->rowLayoutFor (*this, SkinRenderTarget::directoryList, context);
    }
    void paintListBoxItem (int index, juce::Graphics& graphics, int width, int height, bool selectedRow) override
    {
        if (! juce::isPositiveAndBelow (index, getNumRows())) return;
        const auto layout = rowLayout (width);
        if (! layout) return;
        const auto& item = items[static_cast<size_t> (index)];
        SkinRenderContext context;
        context.bounds = context.contentBounds = juce::Rectangle<float> (0, 0, static_cast<float> (width), static_cast<float> (height));
        context.state = rowState (index, selectedRow);
        context.extraLookup = [index, item] (std::string_view path)
        {
            return SettingsSkinContext::directoryListValue (path, index, item.id,
                item.folder.getFileName(), item.folder.getFullPathName(), item.automatic);
        };
        const auto key = "directory:" + item.id;
        drawSlot (graphics, *layout, "row.surface", {}, key, &context);
        drawSlot (graphics, *layout, "row.name", item.folder.getFileName(), key, &context);
        drawSlot (graphics, *layout, "row.path", item.folder.getFullPathName(), key, &context);
        drawSlot (graphics, *layout, "row.status", item.automatic ? I18n::tr ("library.automatic") : I18n::tr ("library.paused"), key, &context);
    }
};

MusicDirectoriesPanel::MusicDirectoriesPanel (JuceSkinAdapter& skin)
    : adapter (skin), directories (std::make_unique<DirectoryList> (skin))
{
    I18n::bind (heading, [this]
    {
        for (const auto& [control, caption] : std::initializer_list<std::pair<juce::Button*, juce::String>> {
            { &add, I18n::tr ("library.addFolder") },
            { &scan, I18n::tr ("library.scanNow") },
            { &cancel, I18n::tr ("library.cancelScan") },
            { &remove, I18n::tr ("library.stopManaging") },
            { &automatic, I18n::tr ("library.automaticScanning") } })
        {
            control->setName (caption);
            control->setButtonText (caption);
        }
        heading.setText (I18n::tr ("library.musicFolders"), juce::dontSendNotification);
        heading.setName (I18n::tr ("library.musicLibrarySettings"));
        directories->setName (I18n::tr ("library.managedMusicFolders"));
        directories->repaint();
        status.setName (I18n::tr ("library.musicFolderScanStatus"));
        refreshScanMessage();
        for (auto* button : { &add, &scan, &cancel, &remove })
        {
            button->setTitle (button->getButtonText());
            button->setTooltip (button->getButtonText());
        }
        exclusions.setTitle (I18n::tr ("library.scanExclusions"));
        exclusions.setTooltip (I18n::tr ("library.exclusionsHint"));
        exclusions.setTextToShowWhenEmpty (I18n::tr ("library.excludeEGTmpWavDemosLiveTakes"),
            adapter.findColour (juce::TextEditor::textColourId).withAlpha (0.65f));
        remove.setTooltip (I18n::tr ("library.stopWatchingFolderHint"));
        automatic.setTooltip (I18n::tr ("library.scanTheSelectedFolderOnStartupAndFor"));
    });
    exclusions.onReturnKey = [this]
    {
        if (onExclusionsChanged && editingDirectory.isNotEmpty())
            onExclusionsChanged (editingDirectory, juce::StringArray::fromTokens (exclusions.getText(), ";", ""));
    };
    for (auto* component : controls()) component->setLookAndFeel (&adapter);
    directories->onSelection = [this] { updateActions (taskButtons.isActive()); };
    add.onClick = [this] { if (onAdd) onAdd(); };
    scan.onClick = [this] { if (onScan) onScan(); };
    cancel.onClick = [this] { if (onCancel) onCancel(); };
    remove.onClick = [this] { if (onRemove && selectedDirectoryId().isNotEmpty()) onRemove (selectedDirectoryId()); };
    automatic.onClick = [this]
    {
        if (onAutomaticChanged && selectedDirectoryId().isNotEmpty())
            onAutomaticChanged (selectedDirectoryId(), automatic.getToggleState());
    };
    updateActions (taskButtons.isActive());
}
MusicDirectoriesPanel::~MusicDirectoriesPanel() { for (auto* component : controls()) component->setLookAndFeel (nullptr); }
std::vector<juce::Component*> MusicDirectoriesPanel::controls()
{
    return { &heading, directories.get(), &add, &scan, &cancel, &remove, &automatic, &status, &exclusions };
}
void MusicDirectoriesPanel::addTo (juce::Component& parent) { for (auto* component : controls()) parent.addAndMakeVisible (component); }
void MusicDirectoriesPanel::layoutInSources (juce::Component& parent, const juce::Component& styleOwner)
{
    addTo (parent);
    heading.setVisible (false);
    const auto target = SkinRenderTarget::musicSources;
    const auto* primary = adapter.hasSlotStyle (styleOwner, target, "action.primary") ? "action.primary" : "action";
    const auto* secondary = adapter.hasSlotStyle (styleOwner, target, "action.secondary") ? "action.secondary" : "action";
    adapter.applyActionIcon (add, styleOwner, target, "action.icon", primary, "folderAdd");
    adapter.applyActionIcon (scan, styleOwner, target, "action.icon", secondary, "scan");
    adapter.applyActionIcon (cancel, styleOwner, target, "action.icon", secondary, "stop");
    adapter.applyActionIcon (remove, styleOwner, target, "action.icon", secondary, "folderRemove");
    adapter.applySlotStyle (exclusions, styleOwner, target, "field.editor");
    adapter.applySlotStyle (automatic, styleOwner, target, "enabled");
    adapter.applySlotStyle (status, styleOwner, target, "status");
    adapter.applySlotStyle (*directories, styleOwner, target, "folders");
    directories->getProperties().remove (JuceSkinAdapter::presentationProperty);
    const auto style = adapter.controlStyleFor (styleOwner, target);
    const int gap = juce::roundToInt (style && style->itemGap ? *style->itemGap : 6);
    const auto length = [&] (juce::StringRef token, int fallback, int minimum, int maximum)
    {
        return sourcePanelLength (adapter, styleOwner, target, token, fallback, minimum, maximum);
    };
    const int groupGap = length ("metrics.sources.groupGap", juce::jmax (12, 2 * gap), gap, 48);
    const int height = length ("metrics.sources.controlHeight", 32, 32, 48);
    const int toolbarHeight = length ("metrics.sources.folderToolbarHeight", height, 28, 48);
    const int statusHeight = length ("metrics.sources.scanStatusHeight", 24, 18, 48);
    const int listMinimum = length ("metrics.sources.folderListHeight", 96, 64, 320);
    auto bounds = parent.getLocalBounds();
    int y = bounds.getY(), order = 0;
    const auto layoutActions = [&] (std::initializer_list<juce::Button*> buttons, int rowHeight, bool apply)
    {
        int x = bounds.getX(), rowY = y;
        for (auto* button : buttons)
        {
            auto width = sourceActionWidth (adapter, *button, rowHeight);
            if (button == &scan) width = juce::jmax (width, sourceActionWidth (adapter, cancel, rowHeight));
            width = juce::jmin (width, bounds.getWidth());
            if (x > bounds.getX() && x + width > bounds.getRight())
            {
                x = bounds.getX();
                rowY += rowHeight + gap;
            }
            if (apply)
            {
                button->setBounds (x, rowY, width, rowHeight);
                button->setExplicitFocusOrder (++order);
            }
            x += width + gap;
        }
        return rowY + rowHeight - y;
    };
    y += layoutActions ({ &add, &scan }, toolbarHeight, true);
    cancel.setBounds (scan.getBounds());
    cancel.setExplicitFocusOrder (scan.getExplicitFocusOrder());
    scan.setVisible (! taskButtons.isActive());
    cancel.setVisible (taskButtons.isActive());
    status.setBounds (bounds.getX(), y + gap, bounds.getWidth(), statusHeight);
    y = status.getBottom() + groupGap;
    const int selectionActionsHeight = layoutActions ({ &automatic, &remove }, height, false);
    const int maximumListHeight = juce::jmax (listMinimum, bounds.getBottom() - y - height - 2 * gap - selectionActionsHeight);
    const int rowsHeight = directories->getRowHeight() * static_cast<int> (directories->items.size());
    const int listHeight = juce::jlimit (listMinimum, maximumListHeight, rowsHeight);
    directories->setBounds (bounds.getX(), y, bounds.getWidth(), listHeight);
    directories->setExplicitFocusOrder (++order);
    y = directories->getBottom() + gap;
    y += layoutActions ({ &automatic, &remove }, height, true) + gap;
    exclusions.setBounds (bounds.getX(), y, bounds.getWidth(), height);
    exclusions.setExplicitFocusOrder (++order);
}
void MusicDirectoriesPanel::bind (SkinComponentBindings& bindings, SkinValidationReport& report)
{
    const juce::StringArray ids { "heading", "directories", "add", "scan", "cancel", "remove", "automatic", "status", "exclusions" };
    const auto components = controls();
    for (int index = 0; index < ids.size(); ++index)
        bindings.bind ("settings.music." + ids[index], *components[static_cast<size_t> (index)], report);
}
void MusicDirectoriesPanel::refresh (const std::vector<MusicDirectory>& items)
{
    const bool countChanged = directories->items.size() != items.size();
    directories->refresh (items);
    updateActions (taskButtons.isActive());
    if (countChanged && onContentHeightChanged && directories->isVisible())
        onContentHeightChanged();
}
void MusicDirectoriesPanel::setVisible (bool visible) { for (auto* component : controls()) component->setVisible (visible); }
void MusicDirectoriesPanel::setScanStatusProvider (bool running, std::function<juce::String()> message)
{
    scanMessage = std::move (message);
    refreshScanMessage();
    updateActions (running);
}
void MusicDirectoriesPanel::refreshScanMessage()
{
    const auto message = scanMessage ? scanMessage() : juce::String();
    status.setTooltip (message);
    status.setText (message, juce::dontSendNotification);
}
juce::String MusicDirectoriesPanel::selectedDirectoryId() const
{
    const auto* item = directories->selected();
    return item != nullptr ? item->id : juce::String();
}
void MusicDirectoriesPanel::updateActions (bool scanning)
{
    const auto* item = directories->selected();
    taskButtons.update (scanning, scan, ! scanning && ! directories->items.empty(), cancel, scanning);
    add.setEnabled (! scanning);
    remove.setEnabled (! scanning && item != nullptr);
    exclusions.setEnabled (! scanning && item != nullptr);
    const auto nextDirectory = selectedDirectoryId();
    if (nextDirectory != editingDirectory || ! exclusions.hasKeyboardFocus (true))
    {
        editingDirectory = nextDirectory;
        exclusions.setText (item == nullptr ? juce::String() : item->exclusions.joinIntoString ("; "), false);
    }
    automatic.setEnabled (! scanning && item != nullptr);
    automatic.setToggleState (item != nullptr && item->automatic, juce::dontSendNotification);
}
