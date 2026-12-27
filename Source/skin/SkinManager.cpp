#include "SkinManager.h"

#include "SkinBuiltInPackages.h"
#include "SkinCompiler.h"
#include "SkinLayoutEngine.h"
#include "SkinRowLayout.h"

#include <algorithm>

SkinManager::SkinManager() = default;

SkinManager::~SkinManager()
{
    cancelPendingUpdate();
    lifetimeToken.reset();
    if (active) active->setFatalCallback ({});
    if (beforePreview) beforePreview->setFatalCallback ({});
    const juce::ScopedLock lock (pendingFatalLock);
    for (const auto& pending : pendingFatalSessions)
        if (pending.session) pending.session->setFatalCallback ({});
    pendingFatalSessions.clear();
}

bool SkinManager::initialise (const juce::File& installRoot,
                              SkinValidationReport& report)
{
    snapshotDirectory = installRoot.getChildFile (".snapshots");
    if (! snapshotDirectory.createDirectory()
        || ! registry.initialise (installRoot, report))
        return false;
    installer = std::make_unique<SkinInstaller> (installRoot);
    if (! installer->recover (report) || ! registry.refresh (report))
        return false;

    const auto foundationPackage = SkinBuiltInPackages::create (
        SkinBuiltInPackages::Package::foundation, report);
    foundationSkin = foundationPackage
        ? SkinCompiler::compile (*foundationPackage, {}, report) : nullptr;
    const auto defaultPackage = SkinBuiltInPackages::create (
        SkinBuiltInPackages::Package::defaultSkin, report);
    const auto defaultSkin = defaultPackage && foundationSkin
        ? SkinCompiler::compile (*defaultPackage, foundationSkin, report) : nullptr;
    if (! foundationSkin || ! defaultSkin || report.hasErrors()) return false;

    foundationView.reset();
    compiledBuiltIns.clear();
    compiledBuiltIns.emplace (defaultSkin->manifest.id, defaultSkin);
    activeSelectionValue = { defaultSkin->manifest.id, defaultSkin->manifest.version };
    committedSelectionValue = activeSelectionValue;
    setActiveSession (makeSession (defaultSkin, activeSelectionValue, false));
    return active != nullptr;
}

SkinValidationReport SkinManager::importSkin (const juce::File& source)
{
    SkinValidationReport report;
    if (! installer || ! foundationSkin)
    {
        report.addError ("RUNTIME007", source.getFullPathName(), {},
                         "SkinManager is not initialised.");
        return report;
    }
    const auto package = SkinPackage::captureSnapshot (
        source, snapshotDirectory, report);
    const auto compiled = package
        ? SkinCompiler::compile (*package, foundationSkin, report) : nullptr;
    if (! package || ! compiled || report.hasErrors()) return report;
    const SkinSelection incoming { compiled->manifest.id,
                                   compiled->manifest.version };
    if (previewActive
        && ((incoming.id == activeSelectionValue.id
             && incoming.version != activeSelectionValue.version)
            || (incoming.id == committedSelectionValue.id
                && incoming.version != committedSelectionValue.version)))
    {
        report.addError ("RUNTIME005", compiled->manifest.id,
                         compiled->manifest.version,
                         "A different version of a previewed or committed skin cannot be imported during preview.",
                         "Apply or cancel the current preview before importing this version.");
        return report;
    }
    if (! installer->install (*package, compiled->manifest,
                              committedSelectionValue, report))
        return report;
    static_cast<void> (registry.refresh (report));
    return report;
}

std::optional<SkinManager::ResolvedSkin> SkinManager::compileSelection (
    const SkinSelection& requested, SkinValidationReport& report)
{
    // Older sessions may have selected Foundation before it became internal-only.
    const auto resolved = registry.resolve (requested.id == "builtin.foundation"
        ? SkinSelection { "builtin.default", {} } : requested);
    if (! resolved)
    {
        report.addError ("RUNTIME005", requested.id, requested.version,
                         "Skin preview selection is not installed.");
        return std::nullopt;
    }
    if (const auto cached = compiledBuiltIns.find (resolved->id);
        cached != compiledBuiltIns.end())
        return ResolvedSkin { *resolved, cached->second };

    const auto package = registry.packageFor (*resolved, snapshotDirectory, report);
    const auto compiled = package
        ? SkinCompiler::compile (*package, foundationSkin, report) : nullptr;
    if (! compiled || report.hasErrors()) return std::nullopt;
    if (compiled->manifest.id != resolved->id
        || compiled->manifest.version != resolved->version)
    {
        report.addError ("RUNTIME004", "manifest.json", {},
                         "Installed skin manifest does not match its registry path.");
        return std::nullopt;
    }
    // Bundled packages are immutable for the lifetime of the application.
    if (resolved->id.startsWith ("builtin."))
        compiledBuiltIns.emplace (resolved->id, compiled);
    return ResolvedSkin { *resolved, compiled };
}

std::shared_ptr<SkinSession> SkinManager::makeSession (
    std::shared_ptr<const CompiledSkin> compiled,
    const SkinSelection& selection,
    bool previewSession)
{
    if (! compiled) return {};
    auto session = std::make_shared<SkinSession> (
        std::move (compiled), previewSession);
    std::weak_ptr<int> lifetime (lifetimeToken);
    std::weak_ptr<SkinSession> weakSession (session);
    session->setFatalCallback ([this, lifetime, weakSession, selection]
    {
        if (lifetime.expired()) return;
        if (const auto failed = weakSession.lock())
            enqueueFatalSession (failed, selection);
    });
    return session;
}

void SkinManager::enqueueFatalSession (
    const std::shared_ptr<SkinSession>& session,
    const SkinSelection& selection)
{
    {
        const juce::ScopedLock lock (pendingFatalLock);
        pendingFatalSessions.push_back ({ session, selection });
    }
    triggerAsyncUpdate();
}

bool SkinManager::preview (const SkinSelection& selection,
                           SkinValidationReport& report)
{
    const auto resolved = compileSelection (selection, report);
    if (! resolved) return false;
    auto session = makeSession (resolved->compiled, resolved->selection, true);
    if (! session)
    {
        report.addError ("RUNTIME005", selection.id, selection.version,
                         "Skin preview session could not be created.");
        return false;
    }
    if (! previewActive)
    {
        beforePreview = active;
        beforePreviewSelection = activeSelectionValue;
    }
    setActiveSession (std::move (session));
    activeSelectionValue = resolved->selection;
    previewActive = true;
    developerPreviewActive = false;
    listeners.call ([] (Listener& listener) { listener.skinChanged(); });
    return true;
}

bool SkinManager::applyPreview (SkinValidationReport& report)
{
    if (! previewActive || ! active)
    {
        report.addError ("RUNTIME005", {}, {},
                         "There is no skin preview to apply.");
        return false;
    }
    if (developerPreviewActive)
    {
        report.addError ("RUNTIME005", activeSelectionValue.id,
                         activeSelectionValue.version,
                         "Developer-directory skins are preview-only.",
                         "Import the developer skin package before applying it.");
        return false;
    }
    active->commitPreview();
    beforePreview.reset();
    beforePreviewSelection = {};
    previewActive = false;
    developerPreviewActive = false;
    committedSelectionValue = activeSelectionValue;
    persistCommittedSelection();
    listeners.call ([] (Listener& listener) { listener.skinChanged(); });
    return true;
}

void SkinManager::cancelPreview()
{
    if (! previewActive) return;
    setActiveSession (std::move (beforePreview));
    activeSelectionValue = beforePreviewSelection;
    beforePreviewSelection = {};
    previewActive = false;
    developerPreviewActive = false;
    listeners.call ([] (Listener& listener) { listener.skinChanged(); });
}

bool SkinManager::remove (const SkinSelection& requested,
                          SkinValidationReport& report)
{
    if (! installer) return false;
    const auto resolved = registry.resolve (requested);
    if (! resolved)
    {
        report.addError ("PKG007", requested.id, requested.version,
                         "Requested installed skin version was not found.");
        return false;
    }
    if (*resolved == committedSelectionValue
        || (previewActive && (*resolved == activeSelectionValue
                              || *resolved == beforePreviewSelection)))
    {
        report.addError ("PKG008", resolved->id, resolved->version,
                         "A committed or previewed skin version cannot be removed.");
        return false;
    }
    if (! installer->remove (*resolved, activeSelectionValue, report)) return false;
    return registry.refresh (report);
}

bool SkinManager::setDeveloperDirectory (
    const juce::File& directory, SkinValidationReport& report)
{
    const auto package = SkinPackage::captureSnapshot (
        directory, snapshotDirectory, report);
    const auto compiled = package && foundationSkin
        ? SkinCompiler::compile (*package, foundationSkin, report) : nullptr;
    if (! compiled || report.hasErrors()) return false;
    developmentDirectory = directory;
    return true;
}

bool SkinManager::restoreDeveloperDirectory (
    const juce::File& directory, SkinValidationReport& report)
{
    if (directory.isSymbolicLink())
    {
        report.addError ("PKG002", directory.getFullPathName(), {},
                         "Skin source may not be a symbolic link.");
        return false;
    }
    if (! directory.isDirectory())
    {
        report.addError ("PKG007", directory.getFullPathName(), {},
                         "Saved developer skin directory is unavailable.");
        return false;
    }
    developmentDirectory = directory;
    return true;
}

bool SkinManager::reloadDeveloperSkin (SkinValidationReport& report)
{
    if (developmentDirectory == juce::File())
    {
        report.addError ("RUNTIME005", {}, {},
                         "No developer skin directory is configured.");
        return false;
    }
    const auto package = SkinPackage::captureSnapshot (
        developmentDirectory, snapshotDirectory, report);
    const auto compiled = package && foundationSkin
        ? SkinCompiler::compile (*package, foundationSkin, report) : nullptr;
    if (! compiled || report.hasErrors()) return false;
    const SkinSelection selection { compiled->manifest.id,
                                    compiled->manifest.version };
    auto session = makeSession (compiled, selection, true);
    if (! previewActive)
    {
        beforePreview = active;
        beforePreviewSelection = activeSelectionValue;
    }
    setActiveSession (std::move (session));
    activeSelectionValue = selection;
    previewActive = true;
    developerPreviewActive = true;
    listeners.call ([] (Listener& listener) { listener.skinChanged(); });
    return true;
}

bool SkinManager::activate (const SkinSelection& selection, bool persist,
                            SkinValidationReport& report)
{
    const auto resolved = compileSelection (selection, report);
    if (! resolved) return false;
    auto session = makeSession (resolved->compiled, resolved->selection, false);
    if (! session) return false;
    beforePreview.reset();
    previewActive = false;
    developerPreviewActive = false;
    setActiveSession (std::move (session));
    activeSelectionValue = resolved->selection;
    committedSelectionValue = activeSelectionValue;
    if (persist) persistCommittedSelection();
    listeners.call ([] (Listener& listener) { listener.skinChanged(); });
    return true;
}

void SkinManager::restoreFoundation()
{
    if (! foundationSkin) return;
    beforePreview.reset();
    beforePreviewSelection = {};
    previewActive = false;
    activeSelectionValue = { foundationSkin->manifest.id,
                             foundationSkin->manifest.version };
    setActiveSession (makeSession (foundationSkin, activeSelectionValue, false));
    committedSelectionValue = activeSelectionValue;
    developerPreviewActive = false;
    persistCommittedSelection();
    listeners.call ([] (Listener& listener) { listener.skinChanged(); });
}

juce::File SkinManager::developerDirectory() const
{
    return developmentDirectory;
}

void SkinManager::setActiveSession (std::shared_ptr<SkinSession> session)
{
    active = std::move (session);
    appliedPage.reset();
    fallbacks.clear();
}

ResolvedSkinPage SkinManager::resolvePage (SkinLayoutEntry entry, juce::Rectangle<float> bounds,
                                            WorkspaceMode workspace, SkinLayoutState state,
                                            bool supportsSystemPlayback)
{
    SkinPageSource source { entry, workspace, bounds.withZeroOrigin().getBottomRight().roundToInt(),
                            {}, activeSelectionValue.id, {}, {} };
    auto* reason = &source.fallbackReason;
    auto session = workspace == WorkspaceMode::listening
        ? sessionForListeningView (entry, state.listeningView, reason) : active;
    if (session == active)
        session = sessionForSourcePage (entry, state.settingsSection, session, reason);
    if (entry == SkinLayoutEntry::online && state.librarySearch && session == active)
    {
        const auto& page = session->compiledSkin()->layouts.at (entry).select (bounds, 1.f, workspace, state);
        if (! page.root.visibleComponent ("library.globalSearch.panel", state))
            session = foundationPageSession (reason, "Missing Search page");
    }
    if (session == active)
        session = sessionForCalibrationPage (entry, bounds, workspace, state, session, reason);
    if (session == active && supportsSystemPlayback)
        session = sessionForSystemPlayback (entry, bounds, workspace, state, session, reason);

    const auto skin = session->compiledSkin();
    if (const auto layout = skin->layouts.find (entry); layout != skin->layouts.end())
    {
        const auto& definition = layout->second;
        state = definition.projectState (std::move (state));
        if ((entry == SkinLayoutEntry::listening || entry == SkinLayoutEntry::immersive)
            && std::find (definition.listeningViews.begin(), definition.listeningViews.end(), state.listeningView)
                == definition.listeningViews.end()) state.listeningView = ListeningView::deck;
        if (! definition.settingsSections.empty()
            && std::find (definition.settingsSections.begin(), definition.settingsSections.end(), state.settingsSection)
                == definition.settingsSections.end()) state.settingsSection = SettingsSection::audio;
    }
    if (entry == SkinLayoutEntry::online && state.librarySearch)
        source.subpage = "search";
    if (entry == SkinLayoutEntry::settings)
        source.subpage = settingsSectionName (state.settingsSection).data();
    if (workspace == WorkspaceMode::listening
        && (entry == SkinLayoutEntry::listening || entry == SkinLayoutEntry::immersive))
        source.subpage = listeningViewName (state.listeningView).data();
    source.appliedSkinId = skin->manifest.id;
    return { std::move (session), std::move (state), std::move (source) };
}

void SkinManager::pageApplied (const ResolvedSkinPage& page)
{
    if (appliedPage == page.source) return;
    appliedPage = page.source;
    if (page.source.fallbackReason.isEmpty()) return;

    // Retain one observation per entry and subpage while this skin session is active.
    const auto found = std::find_if (fallbacks.begin(), fallbacks.end(), [&] (const auto& previous)
    {
        return previous.entry == page.source.entry && previous.subpage == page.source.subpage;
    });
    if (found == fallbacks.end()) fallbacks.push_back (page.source);
    else *found = page.source;
}

std::shared_ptr<SkinSession> SkinManager::sessionForListeningView (
    SkinLayoutEntry entry, ListeningView view, juce::String* reason)
{
    if (! active || view != ListeningView::visualizer
        || (entry != SkinLayoutEntry::listening && entry != SkinLayoutEntry::immersive)) return active;
    const auto& layouts = active->compiledSkin()->layouts;
    const auto layout = layouts.find (entry);
    if (layout == layouts.end()) return foundationPageSession (reason, "Missing " + skinLayoutEntryName (entry) + " layout");
    const auto& views = layout->second.listeningViews;
    if (std::find (views.begin(), views.end(), view) != views.end()) return active;
    return foundationPageSession (reason, "Missing Visualizer view (listeningViews)");
}

std::shared_ptr<SkinSession> SkinManager::sessionForSourcePage (
    SkinLayoutEntry entry, SettingsSection section, std::shared_ptr<SkinSession> preferred, juce::String* reason)
{
    if (preferred)
    {
        const auto& layouts = preferred->compiledSkin()->layouts;
        if (entry != SkinLayoutEntry::online && entry != SkinLayoutEntry::settings) return preferred;
        if (auto it = layouts.find (entry); it != layouts.end())
        {
            if (entry == SkinLayoutEntry::online) return preferred;
            const auto& sections = it->second.settingsSections;
            for (const auto required : { section, SettingsSection::playback, SettingsSection::lyrics,
                                         SettingsSection::menuBar, SettingsSection::shortcuts, SettingsSection::about })
                if (std::find (sections.begin(), sections.end(), required) == sections.end())
                    return foundationPageSession (reason, "Missing settingsSections entry "
                        + juce::String (settingsSectionName (required).data()));
            return preferred;
        }
    }
    return foundationPageSession (reason, "Missing " + skinLayoutEntryName (entry) + " layout");
}

std::shared_ptr<SkinSession> SkinManager::sessionForCalibrationPage (
    SkinLayoutEntry entry, juce::Rectangle<float> bounds, WorkspaceMode workspace,
    const SkinLayoutState& state, std::shared_ptr<SkinSession> preferred, juce::String* reason)
{
    if (entry != SkinLayoutEntry::settings || state.settingsSection != SettingsSection::calibration)
        return preferred;
    if (! preferred) return foundationPageSession (reason, "Skin session unavailable");
    const auto skin = preferred->compiledSkin();
    const auto definition = skin->layouts.find (entry);
    if (definition == skin->layouts.end()) return foundationPageSession (reason, "Missing settings layout");

    SkinValidationReport report;
    const auto layout = SkinLayoutEngine::resolve (definition->second, bounds, 1.0f, report, workspace, skin.get(), state);
    const auto* node = layout ? layout->component ("output.calibration") : nullptr;
    if (node == nullptr) return foundationPageSession (reason, "Calibration panel unavailable");

    const auto* style = skin->resolveStyle (SkinRenderTarget::outputCalibration, node->style);
    if (style == nullptr || ! style->renderer.rowLayout)
        return foundationPageSession (reason, "Missing calibration row layout");
    SkinRenderContext context;
    const auto frame = node->bounds.getSmallestIntegerContainer();
    context.bounds = context.contentBounds = frame.withPosition (0, 0).toFloat();
    preferred->applyAppearance (context);
    auto row = resolveSkinRowLayout (style->renderer, context, report);
    if (row && juce::roundToInt (row->rowHeight) > frame.getHeight())
    {
        // The inner viewport reserves scrollbar width before selecting the final row breakpoint.
        const auto contentWidth = juce::jmax (0, frame.getWidth() - juce::roundToInt (layout->scrollBarWidth));
        context.bounds.setWidth (static_cast<float> (contentWidth));
        context.contentBounds = context.bounds;
        row = resolveSkinRowLayout (style->renderer, context, report);
    }
    if (! row) return foundationPageSession (reason, "Calibration row layout could not be resolved");

    // The EQ graph is optional. Older skins without the adjustment controls use Foundation.
    const auto& contract = PlayerComponentCatalog::find ("output.calibration")->slots;
    for (const auto& slot : contract)
        if (slot.name.startsWith ("calibration.eq") && slot.usesDefaultRenderer
            && slot.rendererTarget != "surface" && ! row->slots.contains (slot.name))
            return foundationPageSession (reason, "Missing EQ control " + slot.name);
    return preferred;
}

std::shared_ptr<SkinSession> SkinManager::sessionForSystemPlayback (
    SkinLayoutEntry entry, juce::Rectangle<float> bounds, WorkspaceMode workspace,
    const SkinLayoutState& state, std::shared_ptr<SkinSession> preferred, juce::String* reason)
{
    if (! preferred) return foundationPageSession (reason, "Skin session unavailable");
    const auto& layouts = preferred->compiledSkin()->layouts;
    const auto found = layouts.find (entry);
    if (found == layouts.end()) return preferred;
    const auto projected = found->second.projectState (state);
    const auto& root = found->second.select (bounds, 1.0f, workspace, projected).root;
    const auto has = [&] (const char* id) { return root.visibleComponent (id, projected) != nullptr; };
    if (entry == SkinLayoutEntry::settings && state.settingsSection == SettingsSection::audio && ! state.liveInput)
        for (const auto* id : { "settings.audio.systemPlayback", "settings.audio.systemPlaybackDescription" })
            if (! has (id)) return foundationPageSession (reason, "System playback requires " + juce::String (id));
    if (state.systemPlaybackActive
        && has ("effects.chain") && ! has ("effects.systemPlaybackNotice"))
        return foundationPageSession (reason, "System playback requires effects.systemPlaybackNotice");
    if (state.systemPlaybackActive && has ("output.stage") && ! has ("output.unavailable"))
        return foundationPageSession (reason, "System playback requires output.unavailable");
    if (state.systemPlaybackActive && has ("visualizer.view") && ! has ("visualizer.unavailable"))
        return foundationPageSession (reason, "System playback requires visualizer.unavailable");
    return preferred;
}

std::shared_ptr<SkinSession> SkinManager::foundationPageSession (juce::String* reason, const juce::String& detail)
{
    if (reason != nullptr) *reason = detail;
    if (! foundationView)
        foundationView = makeSession (foundationSkin, { foundationSkin->manifest.id, foundationSkin->manifest.version }, false);
    return foundationView;
}

std::shared_ptr<SkinSession> SkinManager::activeSession() const
{
    return active;
}

SkinSelection SkinManager::activeSelection() const
{
    return activeSelectionValue;
}

SkinSelection SkinManager::committedSelection() const
{
    return committedSelectionValue;
}

bool SkinManager::isPreviewing() const noexcept
{
    return previewActive;
}

bool SkinManager::isDeveloperPreviewing() const noexcept
{
    return previewActive && developerPreviewActive;
}

std::optional<SkinFailedSessionRecord> SkinManager::lastFailedSession() const
{
    return failedSession;
}

void SkinManager::clearLastFailedSession()
{
    failedSession.reset();
}

std::vector<SkinSelection> SkinManager::installedSkins() const
{
    std::vector<SkinSelection> result;
    for (const auto& entry : registry.entries()) result.push_back (entry.selection);
    return result;
}

std::vector<InstalledSkinDescription> SkinManager::selectableSkinDescriptions() const
{
    std::vector<InstalledSkinDescription> result;
    const auto entries = registry.entries();
    result.reserve (entries.size() + 1);
    for (const auto& entry : entries)
    {
        if (entry.selection.id == "builtin.foundation") continue;

        InstalledSkinDescription description;
        description.selection = entry.selection;
        description.name = entry.name.isNotEmpty() ? entry.name
                                                   : entry.selection.id;
        description.author = entry.author;
        description.builtIn = entry.builtIn;

        const CompiledSkin* compiled = nullptr;
        if (const auto cached = compiledBuiltIns.find (entry.selection.id);
            cached != compiledBuiltIns.end())
            compiled = cached->second.get();
        else if (entry.selection == activeSelectionValue && active != nullptr)
            compiled = active->compiledSkin().get();

        if (compiled != nullptr)
        {
            description.name = compiled->manifest.name;
            description.author = compiled->manifest.authorName;
        }
        result.push_back (std::move (description));
    }

    const auto activeInstalled = std::any_of (
        result.begin(), result.end(), [this] (const auto& description)
        {
            return description.selection == activeSelectionValue;
        });
    if (! activeInstalled && activeSelectionValue.id != "builtin.foundation"
        && active != nullptr && active->compiledSkin() != nullptr)
    {
        const auto& manifest = active->compiledSkin()->manifest;
        result.push_back ({ activeSelectionValue, manifest.name,
                            manifest.authorName,
                            activeSelectionValue.id.startsWith ("builtin.") });
    }
    return result;
}

void SkinManager::setPersistenceCallback (
    std::function<void (const SkinSelection&)> callback)
{
    persistenceCallback = std::move (callback);
}

void SkinManager::addListener (Listener* listener)
{
    listeners.add (listener);
}

void SkinManager::removeListener (Listener* listener)
{
    listeners.remove (listener);
}

void SkinManager::persistCommittedSelection()
{
    if (persistenceCallback) persistenceCallback (committedSelectionValue);
}

void SkinManager::handleAsyncUpdate()
{
    std::vector<PendingFatalSession> pending;
    {
        const juce::ScopedLock lock (pendingFatalLock);
        pending.swap (pendingFatalSessions);
    }

    for (const auto& failure : pending)
    {
        if (! failure.session
            || failure.session->health() != SkinSessionHealth::fatal)
            continue;
        failedSession = SkinFailedSessionRecord {
            failure.selection,
            failure.session->health(),
            failure.session->runtimeReport()
        };

        if (failure.session == active)
        {
            restoreFoundation();
            continue;
        }

        if (previewActive && failure.session == beforePreview && foundationSkin)
        {
            beforePreviewSelection = { foundationSkin->manifest.id,
                                       foundationSkin->manifest.version };
            beforePreview = makeSession (foundationSkin,
                                         beforePreviewSelection, false);
            committedSelectionValue = beforePreviewSelection;
            persistCommittedSelection();
        }
    }
}

void SkinManager::processPendingFallback()
{
    handleUpdateNowIfNeeded();
}
