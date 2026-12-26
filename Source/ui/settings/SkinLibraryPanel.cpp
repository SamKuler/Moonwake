#include "SkinLibraryPanel.h"
#include "i18n/TranslationManager.h"
#include "ui/SkinMenu.h"

#include "SettingsSkinContext.h"

#include <array>
#include <algorithm>

class SkinLibraryPanel::SkinListView final : public juce::ListBox,
                                             private juce::ListBoxModel
{
public:
    explicit SkinListView (JuceSkinAdapter* adapterToUse)
        : juce::ListBox (I18n::tr ("help.skin.installed"), nullptr),
          adapter (adapterToUse)
    {
        I18n::bind (*this, [this]
        {
            setName (I18n::tr ("help.skin.installed"));
            setTitle (I18n::tr ("help.skin.description"));
            repaint();
        });
        setWantsKeyboardFocus (true);
        setModel (this);
        setOutlineThickness (0);
        setRowHeight (1);
        setColour (juce::ListBox::backgroundColourId,
                   juce::Colour {});
        setColour (juce::ListBox::outlineColourId,
                   juce::Colour {});
    }

    ~SkinListView() override { setModel (nullptr); }

    void setSelections (std::vector<InstalledSkinDescription> selectionsToUse,
                        const SkinSelection& active, bool previewing)
    {
        const auto previous = selected();
        selections = std::move (selectionsToUse);
        activeSelection = active;
        previewActive = previewing;
        auto selectedIndex = indexOf (previous.value_or (active));
        if (selectedIndex < 0)
            selectedIndex = indexOf (active);
        if (selectedIndex < 0 && ! selections.empty())
            selectedIndex = 0;
        resized();
        updateContent();
        repaint();
        juce::SparseSet<int> selectedRows;
        if (selectedIndex >= 0)
            selectedRows.addRange ({ selectedIndex, selectedIndex + 1 });
        setSelectedRows (selectedRows, juce::dontSendNotification);
        ensureSelectionVisible();
        if (auto* handler = getAccessibilityHandler())
            handler->notifyAccessibilityEvent (
                juce::AccessibilityEvent::structureChanged);
    }

    [[nodiscard]] int count() const noexcept
    {
        return static_cast<int> (selections.size());
    }

    [[nodiscard]] int scrollPosition() const noexcept { return firstVisibleRow; }

    [[nodiscard]] std::optional<SkinSelection> selected() const
    {
        const auto selectedIndex = getSelectedRow();
        if (! juce::isPositiveAndBelow (selectedIndex,
                                        static_cast<int> (selections.size())))
            return std::nullopt;
        return selections[static_cast<size_t> (selectedIndex)].selection;
    }

    void setSelectionChanged (std::function<void()> callback)
    {
        selectionChanged = std::move (callback);
    }

    std::function<bool()> onRecoveryOptions;

    bool select (const SkinSelection& selection)
    {
        const auto index = indexOf (selection);
        if (index < 0)
            return false;
        setSelectedIndex (index, true);
        return true;
    }

    void paint (juce::Graphics& graphics) override
    {
        SkinRenderContext background;
        background.bounds = getLocalBounds().toFloat();
        background.contentBounds = background.bounds;
        background.state.enabled = isEnabled();
        background.state.focused = JuceSkinAdapter::hasVisibleKeyboardFocus (*this, true);
        if (adapter != nullptr)
            static_cast<void> (adapter->drawCustomComponent (
                graphics, *this, SkinRenderTarget::skinList,
                background, "settings.skins.library"));

        juce::ListBox::paint (graphics);
        if (selections.empty())
            if (const auto layout = rowLayout (getWidth()))
                drawTextSlot (graphics, *layout, "empty.message", I18n::tr ("help.skin.empty"), "empty");
    }

    void resized() override
    {
        const auto first = firstVisibleRow;
        const auto applyRows = [this] (int width)
        {
            if (const auto layout = rowLayout (width))
                setRowHeight (juce::jmax (1, juce::roundToInt (layout->rowHeight + layout->rowGap)));
        };
        juce::ListBox::resized();
        const auto width = getViewport()->getMaximumVisibleWidth();
        applyRows (width);
        juce::ListBox::resized();
        if (const auto availableWidth = getViewport()->getMaximumVisibleWidth(); availableWidth != width)
        {
            applyRows (availableWidth);
            juce::ListBox::resized();
        }
        setFirstVisibleRow (first);
        if (adapter != nullptr) adapter->configureListContentClip (*this, SkinRenderTarget::skinList);
    }

    void focusGained (juce::Component::FocusChangeType cause) override
    {
        juce::ListBox::focusGained (cause);
        repaint();
    }

    void focusLost (juce::Component::FocusChangeType cause) override
    {
        juce::ListBox::focusLost (cause);
        repaint();
    }

    void focusOfChildComponentChanged (
        juce::Component::FocusChangeType cause) override
    {
        juce::ListBox::focusOfChildComponentChanged (cause);
        repaint();
    }

    bool keyPressed (const juce::KeyPress& key) override
    {
        if (key.getKeyCode() == juce::KeyPress::F10Key && key.getModifiers().isShiftDown()
            && onRecoveryOptions && onRecoveryOptions())
            return true;
        if (selections.empty()) return false;
        const auto selectedIndex = getSelectedRow();
        if (key == juce::KeyPress::upKey)
            return setSelectedIndex (selectedIndex - 1, true);
        if (key == juce::KeyPress::downKey)
            return setSelectedIndex (selectedIndex + 1, true);
        if (key == juce::KeyPress::pageUpKey)
            return setSelectedIndex (selectedIndex - visibleRowCount(), true);
        if (key == juce::KeyPress::pageDownKey)
            return setSelectedIndex (selectedIndex + visibleRowCount(), true);
        if (key == juce::KeyPress::homeKey)
            return setSelectedIndex (0, true);
        if (key == juce::KeyPress::endKey)
            return setSelectedIndex (static_cast<int> (selections.size()) - 1, true);
        return false;
    }

private:
    int getNumRows() override
    {
        return static_cast<int> (selections.size());
    }

    juce::String getNameForRow (int row) override
    {
        if (! juce::isPositiveAndBelow (row,
                                        static_cast<int> (selections.size())))
            return {};
        const auto& description = selections[static_cast<size_t> (row)];
        const auto& selection = description.selection;
        const auto active = selection == activeSelection;
        const auto status = active ? (previewActive ? I18n::tr ("help.skin.rowPreview") : I18n::tr ("help.skin.rowActive")) : juce::String();
        return I18n::format ("help.skin.row", {{"name", displayName (description)}, {"id", selection.id},
            {"version", selection.version}, {"origin", description.builtIn ? I18n::tr ("help.skin.rowBuiltIn") : I18n::tr ("help.skin.rowImported")}, {"status", status}});
    }

    void paintListBoxItem (int rowNumber, juce::Graphics& graphics,
                           int width, int height, bool rowIsSelected) override
    {
        if (! juce::isPositiveAndBelow (rowNumber,
                                        static_cast<int> (selections.size())))
            return;
        const auto layout = rowLayout (width);
        if (! layout) return;
        const auto& description = selections[static_cast<size_t> (rowNumber)];
        const auto& selection = description.selection;
        const auto builtIn = description.builtIn;
        const auto active = selection == activeSelection;
        const auto previewed = active && previewActive;
        SkinRenderContext rowContext;
        rowContext.bounds = { 0.0f, 0.0f, static_cast<float> (width), static_cast<float> (height) };
        rowContext.contentBounds = rowContext.bounds;
        rowContext.state.enabled = true;
        rowContext.state.selected = rowIsSelected;
        rowContext.extraLookup = [rowNumber,
                                  id = selection.id, name = description.name,
                                  author = description.author,
                                  version = selection.version,
                                  builtIn, active, previewed]
            (std::string_view path) -> std::optional<SkinExpressionValue>
        {
            return SettingsSkinContext::skinListValue (
                path, rowNumber, id, name, author,
                version, builtIn, active, previewed);
        };
        const auto rowKey = "skin:" + juce::String (rowNumber);
        if (const auto surface = layout->slots.find ("row.surface"); surface != layout->slots.end())
        {
            auto surfaceContext = rowContext;
            surfaceContext.bounds = surface->second;
            surfaceContext.contentBounds = surfaceContext.bounds;
            static_cast<void> (adapter->drawCustomSlot (
                graphics, *this, SkinRenderTarget::skinList,
                "row.surface", SkinRenderTarget::surface,
                surfaceContext, rowKey));
        }
        drawTextSlot (graphics, *layout, "row.name", displayName (description),
                      rowKey, &rowContext);
        drawTextSlot (graphics, *layout, "row.author",
                      "by " + description.author,
                      rowKey, &rowContext);
        drawTextSlot (graphics, *layout, "row.version", "v" + selection.version,
                      rowKey, &rowContext);
        drawTextSlot (graphics, *layout, "row.status",
                      previewed ? I18n::tr ("help.skin.preview")
                                : (active ? I18n::tr ("help.skin.active")
                                          : (builtIn ? I18n::tr ("help.skin.builtIn") : I18n::tr ("help.skin.imported"))),
                      rowKey,
                      &rowContext);
    }

    void selectedRowsChanged (int) override
    {
        if (selectionChanged)
            selectionChanged();
    }

    void listWasScrolled() override
    {
        if (const auto* viewport = getViewport())
            firstVisibleRow = juce::jmax (
                0, viewport->getViewPositionY() / getRowHeight());
    }

    [[nodiscard]] int visibleRowCount() const
    {
        return juce::jmax (1, getViewport()->getMaximumVisibleHeight() / getRowHeight());
    }

    bool setFirstVisibleRow (int requested)
    {
        const auto maximum = juce::jmax (
            0, static_cast<int> (selections.size()) - visibleRowCount());
        const auto next = juce::jlimit (0, maximum, requested);
        firstVisibleRow = next;
        if (auto* viewport = getViewport())
            viewport->setViewPosition (
                viewport->getViewPositionX(),
                firstVisibleRow * getRowHeight());
        return true;
    }

    bool setSelectedIndex (int requested, bool notify)
    {
        if (selections.empty()) return false;
        const auto next = juce::jlimit (
            0, static_cast<int> (selections.size()) - 1, requested);
        const auto changed = next != getSelectedRow();
        juce::SparseSet<int> selectedRows;
        selectedRows.addRange ({ next, next + 1 });
        setSelectedRows (selectedRows,
                         notify ? juce::sendNotification
                                : juce::dontSendNotification);
        ensureSelectionVisible();
        if (changed)
            repaintRow (next);
        return true;
    }

    void ensureSelectionVisible()
    {
        const auto selectedIndex = getSelectedRow();
        if (selectedIndex < 0)
            return;
        if (selectedIndex < firstVisibleRow)
            setFirstVisibleRow (selectedIndex);
        else if (selectedIndex >= firstVisibleRow + visibleRowCount())
            setFirstVisibleRow (selectedIndex - visibleRowCount() + 1);
    }

    [[nodiscard]] int indexOf (const SkinSelection& selection) const
    {
        const auto found = std::find_if (
            selections.begin(), selections.end(), [&selection] (const auto& item)
            {
                return item.selection == selection;
            });
        return found == selections.end()
                 ? -1 : static_cast<int> (std::distance (selections.begin(), found));
    }

    static juce::String displayName (const InstalledSkinDescription& description)
    {
        const auto& selection = description.selection;
        if (description.name.isNotEmpty()) return description.name;
        if (selection.id == "builtin.default") return workspaceDisplayName (WorkspaceMode::listening);
        return selection.id;
    }

    [[nodiscard]] std::optional<SkinResolvedRowLayout> rowLayout (int width) const
    {
        if (adapter == nullptr) return std::nullopt;
        SkinRenderContext context;
        context.bounds = { 0.0f, 0.0f, static_cast<float> (width), static_cast<float> (getHeight()) };
        context.tableRowCount = static_cast<int> (selections.size());
        context.tableColumnCount = 4;
        return adapter->rowLayoutFor (*this, SkinRenderTarget::skinList, context);
    }

    void drawTextSlot (juce::Graphics& graphics, const SkinResolvedRowLayout& layout,
                       juce::StringRef slot, const juce::String& text,
                       const juce::String& key,
                       const SkinRenderContext* ownerContext = nullptr)
    {
        const auto frame = layout.slots.find (juce::String (slot));
        if (frame == layout.slots.end()) return;
        SkinRenderContext context;
        context.bounds = frame->second;
        context.contentBounds = context.bounds;
        context.primaryText = text;
        context.state.enabled = true;
        if (ownerContext != nullptr)
            context.extraLookup = ownerContext->extraLookup;
        if (adapter != nullptr)
            static_cast<void> (adapter->drawCustomSlot (
                graphics, *this, SkinRenderTarget::skinList,
                slot, SkinRenderTarget::label, context,
                key + ":" + juce::String (slot)));
    }

    JuceSkinAdapter* adapter = nullptr;
    std::vector<InstalledSkinDescription> selections;
    SkinSelection activeSelection;
    bool previewActive = false;
    int firstVisibleRow = 0;
    std::function<void()> selectionChanged;
};

SkinLibraryPanel::SkinLibraryPanel (SkinManager& managerToUse,
                                    JuceSkinAdapter* adapter)
    : manager (managerToUse),
      library (std::make_unique<SkinListView> (adapter))
{
    headingLabel.setJustificationType (juce::Justification::centredLeft);
    headingLabel.addMouseListener (this, false);
    errorLabel.setJustificationType (juce::Justification::centredLeft);
    errorLabel.addMouseListener (this, false);
    library->addMouseListener (this, true);
    library->onRecoveryOptions = [this]
    {
        if (! failure) return false;
        showActions (*library, true);
        return true;
    };
    actionsButton.onClick = [this] { showActions (actionsButton, false); };

    library->setSelectionChanged ([this] { updateActions(); });
    importButton.onClick = [this]
    {
        if (importCallback)
            importCallback();
    };
    removeButton.onClick = [this] { removeSelected(); };
    previewButton.onClick = [this] { previewSelected(); };
    applyButton.onClick = [this] { applyPreview(); };
    cancelPreviewButton.onClick = [this] { cancelPreview(); };
    reloadButton.onClick = [this] { reloadDeveloperSkin(); };
    I18n::bind (headingLabel, [this]
    {
        removeButton.setButtonText (I18n::tr ("help.skin.remove"));
        previewButton.setButtonText (I18n::tr ("help.skin.preview"));
        actionsButton.setButtonText (I18n::tr ("help.skin.actions"));
        headingLabel.setName (I18n::tr ("help.skin.settings"));
        headingLabel.setTitle (I18n::tr ("help.skin.heading"));
        errorLabel.setName (I18n::tr ("help.skin.error"));
        errorLabel.setTitle (I18n::tr ("help.skin.error"));
        importButton.setButtonText (I18n::tr ("help.skin.import"));
        applyButton.setButtonText (I18n::tr ("help.skin.apply"));
        cancelPreviewButton.setButtonText (I18n::tr ("help.skin.cancel"));
        importButton.setTitle (I18n::tr ("help.skin.importHint"));
        removeButton.setTitle (I18n::tr ("help.skin.removeHint"));
        previewButton.setTitle (I18n::tr ("help.skin.previewHint"));
        applyButton.setTitle (I18n::tr ("help.skin.applyHint"));
        cancelPreviewButton.setTitle (I18n::tr ("help.skin.cancelHint"));
        reloadButton.setTitle (I18n::tr ("help.skin.developerHint"));
        actionsButton.setTitle (I18n::tr ("help.skin.actions"));
        for (auto* button : { &importButton, &removeButton, &previewButton, &applyButton, &cancelPreviewButton, &reloadButton })
            button->setTooltip (button->getTitle());
        updateErrorVisibility();
        refresh();
    });
}

SkinLibraryPanel::~SkinLibraryPanel()
{
    headingLabel.removeMouseListener (this);
    errorLabel.removeMouseListener (this);
    library->removeMouseListener (this);
}

void SkinLibraryPanel::setStatusCallback (StatusCallback callback)
{
    statusCallback = std::move (callback);
}

void SkinLibraryPanel::setImportCallback (ActionCallback callback)
{
    importCallback = std::move (callback);
}

void SkinLibraryPanel::setChooseDeveloperDirectoryCallback (ActionCallback callback)
{
    chooseDeveloperDirectoryCallback = std::move (callback);
}

void SkinLibraryPanel::addTo (juce::Component& parent)
{
    layoutParent = &parent;
    for (auto* component : std::array<juce::Component*, 9> {
             &headingLabel, library.get(), &importButton, &removeButton, &previewButton,
             &applyButton, &cancelPreviewButton, &reloadButton, &actionsButton })
        parent.addAndMakeVisible (component);
    parent.addChildComponent (errorLabel);
}

void SkinLibraryPanel::bind (SkinComponentBindings& bindings,
                             SkinValidationReport& report)
{
    static_cast<void> (bindings.bind ("settings.skins.heading", headingLabel, report));
    static_cast<void> (bindings.bind ("settings.skins.error", errorLabel, report));
    static_cast<void> (bindings.bind ("settings.skins.library", *library, report));
    static_cast<void> (bindings.bind ("settings.skins.import", importButton, report));
    static_cast<void> (bindings.bind ("settings.skins.remove", removeButton, report));
    static_cast<void> (bindings.bind ("settings.skins.preview", previewButton, report));
    static_cast<void> (bindings.bind ("settings.skins.apply", applyButton, report));
    static_cast<void> (bindings.bind ("settings.skins.cancelPreview", cancelPreviewButton, report));
    static_cast<void> (bindings.bind ("settings.skins.actions", actionsButton, report));
    static_cast<void> (bindings.bind ("settings.skins.reload", reloadButton, report));
}

void SkinLibraryPanel::setVisible (bool shouldBeVisible)
{
    headingLabel.setVisible (shouldBeVisible);
    library->setVisible (shouldBeVisible);
    importButton.setVisible (shouldBeVisible);
    removeButton.setVisible (shouldBeVisible);
    previewButton.setVisible (shouldBeVisible);
    applyButton.setVisible (shouldBeVisible);
    cancelPreviewButton.setVisible (shouldBeVisible);
    actionsButton.setVisible (shouldBeVisible);
    reloadButton.setVisible (shouldBeVisible);
    updateErrorVisibility();
}

void SkinLibraryPanel::refresh()
{
    const auto previousCount = library->count();
    library->setSelections (manager.selectableSkinDescriptions(),
                            manager.activeSelection(), manager.isPreviewing());
    reloadButton.setButtonText (
        manager.developerDirectory() == juce::File()
            ? I18n::tr ("help.skin.developer") : I18n::tr ("help.skin.reload"));
    updateActions();
    if (previousCount != library->count() && onContentHeightChanged && library->isVisible()
        && library->getProperties()[JuceSkinAdapter::presentationProperty].toString() == "fitRows")
        onContentHeightChanged();
}

void SkinLibraryPanel::importFile (const juce::File& file)
{
    perform ({ Action::importSkin, file, {} });
}

void SkinLibraryPanel::setDeveloperDirectory (const juce::File& directory)
{
    perform ({ Action::chooseDeveloperFolder, directory, {} });
}

void SkinLibraryPanel::previewSelected()
{
    if (const auto selected = library->selected())
        perform ({ Action::preview, {}, *selected });
}

void SkinLibraryPanel::removeSelected()
{
    if (const auto selected = library->selected())
        perform ({ Action::remove, {}, *selected });
}

void SkinLibraryPanel::applyPreview()
{
    perform ({ Action::apply, {}, manager.activeSelection() });
}

void SkinLibraryPanel::cancelPreview()
{
    manager.cancelPreview();
    if (statusCallback)
        statusCallback (I18n::tr ("help.skin.cancelled"), false);
    refresh();
    if (library->isShowing()) library->grabKeyboardFocus();
}

void SkinLibraryPanel::reloadDeveloperSkin()
{
    const auto folder = manager.developerDirectory();
    if (folder == juce::File())
    {
        if (chooseDeveloperDirectoryCallback)
            chooseDeveloperDirectoryCallback();
        return;
    }
    perform ({ Action::reloadDeveloperFolder, folder, {} });
}

void SkinLibraryPanel::perform (const Operation& operation)
{
    SkinValidationReport report;
    juce::String subject, success;
    bool completed = false;
    switch (operation.action)
    {
        case Action::importSkin:
            subject = operation.path.getFileName();
            report = manager.importSkin (operation.path);
            completed = ! report.hasErrors();
            success = I18n::tr ("help.skin.importSuccess");
            break;
        case Action::preview:
            subject = operation.selection.id + " " + operation.selection.version;
            completed = manager.preview (operation.selection, report);
            success = I18n::format ("help.skin.previewing", {{"id", operation.selection.id}});
            break;
        case Action::remove:
            subject = operation.selection.id + " " + operation.selection.version;
            completed = manager.remove (operation.selection, report);
            success = I18n::format ("help.skin.removed", {{"subject", subject}});
            break;
        case Action::apply:
            subject = operation.selection.id + " " + operation.selection.version;
            completed = manager.applyPreview (report);
            success = I18n::tr ("help.skin.applied");
            break;
        case Action::chooseDeveloperFolder:
            subject = operation.path.getFileName();
            completed = manager.setDeveloperDirectory (operation.path, report)
                     && manager.reloadDeveloperSkin (report);
            success = I18n::tr ("help.skin.loaded");
            break;
        case Action::reloadDeveloperFolder:
            subject = operation.path.getFileName();
            completed = manager.reloadDeveloperSkin (report);
            success = I18n::tr ("help.skin.reloaded");
            break;
    }

    if (! completed || report.hasErrors())
    {
        const auto& diagnostics = report.getDiagnostics();
        const auto firstError = std::find_if (diagnostics.begin(), diagnostics.end(), [] (const auto& diagnostic)
        {
            return diagnostic.severity == SkinDiagnosticSeverity::error;
        });
        failure = Failure { operation, subject, firstError == diagnostics.end() ? juce::String{} : firstError->message,
                            report.toText(), ++failureSequence };
        updateErrorVisibility();
        refresh();
        if (statusCallback) statusCallback (errorDetails(), true);
        return;
    }

    if (failure)
    {
        const auto usesDeveloperFolder = [] (Action candidate)
        {
            return candidate == Action::chooseDeveloperFolder || candidate == Action::reloadDeveloperFolder;
        };
        const auto& failedOperation = failure->operation;
        if (failedOperation == operation
            || (usesDeveloperFolder (operation.action) && usesDeveloperFolder (failedOperation.action)
                && failedOperation.path == operation.path))
            failure.reset();
    }
    updateErrorVisibility();
    refresh();
    if (statusCallback) statusCallback (success, false);
    if (operation.action == Action::preview && applyButton.isShowing() && applyButton.isEnabled())
        applyButton.grabKeyboardFocus();
    if (operation.action == Action::apply && library->isShowing())
        library->grabKeyboardFocus();
}

bool SkinLibraryPanel::canRetry (const Operation& operation) const
{
    if (operation.action == Action::apply)
        return manager.isPreviewing() && ! manager.isDeveloperPreviewing()
            && manager.activeSelection() == operation.selection;
    if (operation.action == Action::reloadDeveloperFolder)
        return manager.developerDirectory() == operation.path;
    return true;
}

void SkinLibraryPanel::retryFailedOperation()
{
    if (failure && canRetry (failure->operation))
    {
        const auto operation = failure->operation;
        perform (operation);
    }
}

void SkinLibraryPanel::dismissError()
{
    if (! failure) return;
    failure.reset();
    updateErrorVisibility();
    if (statusCallback) statusCallback ({}, false);
}

juce::String SkinLibraryPanel::Failure::actionName() const
{
    switch (operation.action)
    {
        case Action::importSkin: return I18n::tr ("help.skin.actionImport");
        case Action::preview: return I18n::tr ("help.skin.actionPreview");
        case Action::remove: return I18n::tr ("help.skin.actionRemove");
        case Action::apply: return I18n::tr ("help.skin.actionApply");
        case Action::chooseDeveloperFolder: return I18n::tr ("help.skin.actionLoad");
        case Action::reloadDeveloperFolder: return I18n::tr ("help.skin.actionReload");
    }
    return {};
}

juce::String SkinLibraryPanel::Failure::title() const
{
    return I18n::format ("help.skin.failed", {{"action", actionName()}, {"subject", subject}});
}

juce::String SkinLibraryPanel::errorDetails() const
{
    return failure ? failure->title() + "\n" + failure->diagnostics : juce::String {};
}

bool SkinLibraryPanel::isPlaced (const juce::Component& control) const
{
    return control.getParentComponent() != nullptr && control.getParentComponent() != layoutParent.getComponent();
}

juce::Component* SkinLibraryPanel::inlineErrorControl() noexcept
{
    if (errorLabel.isVisible()) return &errorLabel;
    if (isPlaced (headingLabel) && headingLabel.isVisible()) return &headingLabel;
    return nullptr;
}

void SkinLibraryPanel::updateErrorVisibility()
{
    const auto hasInlineLabel = isPlaced (errorLabel);
    const auto details = errorDetails();
    auto summary = failure ? failure->title() : juce::String {};
    if (failure && failure->firstError.isNotEmpty()) summary += " " + failure->firstError;
    errorLabel.setText (summary, juce::dontSendNotification);
    errorLabel.setTooltip (details);
    errorLabel.setDescription (details);
    errorLabel.setVisible (failure.has_value() && hasInlineLabel && library->isVisible());
    const auto showInHeading = failure.has_value() && ! hasInlineLabel;
    headingLabel.setText (showInHeading ? I18n::format ("help.skin.errorHeading", {{"summary", summary}}) : I18n::tr ("help.skin.heading"),
                          juce::dontSendNotification);
    headingLabel.setTooltip (showInHeading ? details : juce::String {});
    headingLabel.setDescription (showInHeading ? details : juce::String {});
    library->setDescription (showInHeading && ! isPlaced (headingLabel) ? details : juce::String {});
    actionsButton.setTooltip (failure ? I18n::tr ("help.skin.retryHint")
                                      : I18n::tr ("help.skin.actionsHint"));
}

juce::PopupMenu SkinLibraryPanel::createActionsMenu (bool recoveryOnly, CopyDetails copyDetails)
{
    const juce::Component::SafePointer<SkinListView> safe (library.get());
    juce::PopupMenu menu;
    if (! recoveryOnly)
    {
        const auto folder = manager.developerDirectory();
        menu.addItem (folder == juce::File()
            ? I18n::tr ("help.skin.choose") : I18n::tr ("help.skin.reloadDeveloper"), [this, safe, folder]
        {
            if (safe && safe->isShowing() && manager.developerDirectory() == folder)
                reloadDeveloperSkin();
        });
        if (! removeButton.isVisible())
        {
            const auto selected = library->selected();
            menu.addItem (I18n::tr ("help.skin.removeSelected"), removeButton.isEnabled(), false, [this, safe, selected]
            {
                if (safe && safe->isShowing() && selected == library->selected() && removeButton.isEnabled())
                    removeSelected();
            });
        }
    }
    if (failure)
    {
        if (! recoveryOnly) menu.addSeparator();
        const auto stillCurrent = [this, safe, sequence = failure->sequence]
        {
            return safe && failure && failure->sequence == sequence;
        };
        menu.addItem (I18n::format ("help.skin.retry", {{"action", failure->actionName()}}),
                      canRetry (failure->operation), false, [this, stillCurrent]
        {
            if (stillCurrent()) retryFailedOperation();
        });
        menu.addItem (I18n::tr ("help.skin.copy"), [write = std::move (copyDetails), details = errorDetails()]
        {
            write (details);
        });
        menu.addItem (I18n::tr ("help.skin.dismiss"), [this, stillCurrent]
        {
            if (stillCurrent()) dismissError();
        });
    }
    return menu;
}

void SkinLibraryPanel::showActions (juce::Component& anchor, bool recoveryOnly)
{
    auto menu = createActionsMenu (recoveryOnly, juce::SystemClipboard::copyTextToClipboard);
    SkinMenu::show (std::move (menu), juce::PopupMenu::Options().withTargetComponent (&anchor).withDeletionCheck (anchor));
}

void SkinLibraryPanel::mouseUp (const juce::MouseEvent& event)
{
    if (! failure || ! event.mods.isPopupMenu() || ! event.mouseWasClicked()) return;
    if (event.originalComponent == &errorLabel || event.originalComponent == &headingLabel)
        showActions (*event.originalComponent, true);
    else if (! actionsButton.isShowing())
        showActions (*library, true);
}

void SkinLibraryPanel::updateActions()
{
    const auto selected = library->selected();
    const auto builtIn = selected && selected->id.startsWith ("builtin.");
    const auto protectedSelection = selected
                                 && (*selected == manager.committedSelection()
                                     || *selected == manager.activeSelection());
    removeButton.setEnabled (selected.has_value() && ! builtIn && ! protectedSelection);
    previewButton.setEnabled (selected.has_value()
                              && *selected != manager.activeSelection());
    applyButton.setEnabled (manager.isPreviewing()
                            && ! manager.isDeveloperPreviewing());
    cancelPreviewButton.setEnabled (manager.isPreviewing());
}

juce::Component& SkinLibraryPanel::libraryControl() noexcept { return *library; }
juce::Label& SkinLibraryPanel::headingControl() noexcept { return headingLabel; }
juce::TextButton& SkinLibraryPanel::importControl() noexcept { return importButton; }
juce::TextButton& SkinLibraryPanel::removeControl() noexcept { return removeButton; }
juce::TextButton& SkinLibraryPanel::previewControl() noexcept { return previewButton; }
juce::TextButton& SkinLibraryPanel::applyControl() noexcept { return applyButton; }
juce::TextButton& SkinLibraryPanel::cancelPreviewControl() noexcept { return cancelPreviewButton; }
juce::TextButton& SkinLibraryPanel::reloadControl() noexcept { return reloadButton; }
int SkinLibraryPanel::skinCount() const noexcept { return library->count(); }
std::optional<SkinSelection> SkinLibraryPanel::selectedSkin() const { return library->selected(); }
bool SkinLibraryPanel::selectSkin (const SkinSelection& selection) { return library->select (selection); }
int SkinLibraryPanel::libraryScrollPosition() const noexcept { return library->scrollPosition(); }
