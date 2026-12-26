#include "skin/SkinLayoutCompiler.h"
#include "skin/SkinLayoutEngine.h"

#include "skin/PlayerComponentCatalog.h"
#include "skin/SkinSchemaValidator.h"

#include <juce_core/juce_core.h>
#include <algorithm>

namespace
{
juce::var object()
{
    return juce::var (new juce::DynamicObject());
}

juce::var array (std::vector<juce::var> values)
{
    juce::Array<juce::var> result;
    for (auto& value : values) result.add (std::move (value));
    return juce::var (std::move (result));
}

juce::var componentNode (const juce::String& nodeId, const juce::String& componentId,
                         int focusOrder = 0)
{
    auto node = object();
    node.getDynamicObject()->setProperty ("id", nodeId);
    node.getDynamicObject()->setProperty ("type", "component");
    node.getDynamicObject()->setProperty ("component", componentId);
    if (const auto* descriptor = PlayerComponentCatalog::find (componentId))
    {
        node.getDynamicObject()->setProperty ("style",
                                              descriptor->defaultRendererTarget + ".default");
        if (descriptor->presentations.contains ("linearHorizontal"))
            node.getDynamicObject()->setProperty ("presentation", "linearHorizontal");
        if (descriptor->interactive && focusOrder > 0)
            node.getDynamicObject()->setProperty ("focusOrder", focusOrder);
    }
    return node;
}

juce::var workspaceRoot (const juce::String& prefix)
{
    auto root = object();
    root.getDynamicObject()->setProperty ("id", prefix + "root");
    root.getDynamicObject()->setProperty ("type", "column");
    std::vector<juce::var> children;
    int focus = 10;
    for (const auto& id : { "library.add", "queue.table", "transport.previous",
                            "transport.playPause", "transport.next", "transport.seek",
                            "transport.time", "transport.volume", "settings.open",
                            "workspace.studio", "workspace.listening", "app.status" })
    {
        const auto* descriptor = PlayerComponentCatalog::find (id);
        children.push_back (componentNode (prefix + juce::String (id).replace (".", "-"),
                                           id, descriptor != nullptr && descriptor->interactive
                                                   ? focus : 0));
        if (descriptor != nullptr && descriptor->interactive) focus += 10;
    }
    root.getDynamicObject()->setProperty ("children", array (std::move (children)));
    return root;
}

juce::var layoutDocument (juce::var root)
{
    auto document = object();
    document.getDynamicObject()->setProperty ("apiVersion", 1);
    document.getDynamicObject()->setProperty ("root", std::move (root));
    return document;
}

juce::var entryRoot (SkinLayoutEntry entry, const juce::String& prefix)
{
    auto root = object();
    root.getDynamicObject()->setProperty ("id", prefix + "root");
    root.getDynamicObject()->setProperty ("type", "column");
    std::vector<juce::var> children;
    int focus = 1;
    for (const auto& descriptor : PlayerComponentCatalog::descriptors())
        if (descriptor.requiredIn.contains (entry))
            children.push_back (componentNode (prefix + descriptor.id.replace (".", "-"),
                                               descriptor.id, descriptor.interactive ? focus++ : 0));
    root.getDynamicObject()->setProperty ("children", array (std::move (children)));
    return root;
}

juce::var visualNode (const juce::String& id)
{
    auto node = object();
    node.getDynamicObject()->setProperty ("id", id);
    node.getDynamicObject()->setProperty ("type", "visual");
    node.getDynamicObject()->setProperty ("style", "surface.card");
    node.getDynamicObject()->setProperty ("pointerEvents", "none");
    return node;
}

juce::var* directComponent (juce::var& root, const juce::String& id)
{
    auto* children = root.getProperty ("children", {}).getArray();
    if (children == nullptr) return nullptr;
    for (auto& child : *children)
        if (child.getProperty ("component", {}).toString() == id)
            return &child;
    return nullptr;
}

std::optional<SkinLayoutDefinition> compileLayout (const juce::var& raw,
                                                   SkinLayoutEntry entry,
                                                   SkinValidationReport& report, bool supports013 = true)
{
    const auto validated = SkinSchemaValidator::validate (SkinSchemaDocument::layout,
                                                           raw, "layout.json", report);
    if (! validated) return std::nullopt;
    return SkinLayoutCompiler::compile (*validated, entry, report, supports013);
}

class SkinLayoutCompilerTests final : public juce::UnitTest
{
public:
    SkinLayoutCompilerTests() : UnitTest ("SkinLayoutCompiler") {}

    void runTest() override
    {
        beginTest ("surface selection and animation identity survive exclusive layout roots");
        {
            auto first = workspaceRoot ("selection-first-");
            auto second = workspaceRoot ("selection-second-");
            for (auto* root : { &first, &second })
            {
                root->getDynamicObject()->setProperty ("style", "surface.card");
                root->getDynamicObject()->setProperty ("selectedBy", "workspace.studio");
                root->getDynamicObject()->setProperty ("animationId", "workspace-selector");
            }
            auto document = layoutDocument (first);
            auto branch = object(), condition = object();
            condition.getDynamicObject()->setProperty ("workspace", "studio");
            branch.getDynamicObject()->setProperty ("when", condition);
            branch.getDynamicObject()->setProperty ("root", second);
            document.getDynamicObject()->setProperty ("breakpoints", array ({ branch }));
            SkinValidationReport report;
            const auto compiled = compileLayout (document, SkinLayoutEntry::listening, report);
            expect (compiled.has_value(), report.toText());
            if (compiled)
                for (const auto workspace : { WorkspaceMode::studio, WorkspaceMode::listening })
                {
                    const auto layout = SkinLayoutEngine::resolve (*compiled, { 0, 0, 1240, 800 }, 1, report, workspace);
                    expect (layout.has_value(), report.toText());
                    if (layout)
                    {
                        expectEquals (layout->root.selectedBy, juce::String ("workspace.studio"));
                        expectEquals (layout->root.animationId, juce::String ("workspace-selector"));
                    }
                }
        }

        beginTest ("Settings groups expose child routes through their parent and retain flat navigation compatibility");
        {
            const auto original = juce::JSON::parse (juce::File (MOONWAKE_SOURCE_DIR)
                .getChildFile ("docs/skin-api/examples/CompleteThirdParty/layouts/settings.json"));
            const auto editNavigation = [] (auto&& self, juce::var node, const auto& edit) -> void
            {
                if (auto* objectValue = node.getDynamicObject())
                {
                    if (node.getProperty ("component", {}).toString().startsWith ("settings.section.")) edit (*objectValue);
                    for (const auto& property : objectValue->getProperties()) self (self, property.value, edit);
                }
                else if (auto* values = node.getArray())
                    for (const auto& value : *values) self (self, value, edit);
            };
            SkinValidationReport groupedReport;
            const auto grouped = compileLayout (original, SkinLayoutEntry::settings, groupedReport);
            expect (grouped.has_value(), groupedReport.toText());
            if (grouped)
            {
                SkinLayoutState state;
                for (const auto& [parent, childSection] : std::array {
                         std::pair { SettingsSection::audio, SettingsSection::calibration },
                         std::pair { SettingsSection::audio, SettingsSection::loudness },
                         std::pair { SettingsSection::appearance, SettingsSection::lyrics },
                         std::pair { SettingsSection::appearance, SettingsSection::menuBar },
                         std::pair { SettingsSection::sources, SettingsSection::music } })
                {
                    const auto childId = "settings.section." + juce::String (settingsSectionName (childSection).data());
                    for (const auto workspace : { WorkspaceMode::listening, WorkspaceMode::studio })
                    {
                        state.settingsSection = SettingsSection::playback;
                        expect (grouped->select ({ 0, 0, 1040, 700 }, 1, workspace, state).root.visibleComponent (childId, state) == nullptr);
                        for (const auto current : { parent, childSection })
                        {
                            state.settingsSection = current;
                            expect (grouped->select ({ 0, 0, 1040, 700 }, 1, workspace, state).root.visibleComponent (childId, state) != nullptr,
                                    childId + " remains reachable within its group");
                        }
                    }
                }
            }
            auto flat = original.clone();
            editNavigation (editNavigation, flat, [] (auto& node) { node.removeProperty ("visibleWhen"); });
            SkinValidationReport flatReport;
            expect (compileLayout (flat, SkinLayoutEntry::settings, flatReport).has_value(), flatReport.toText());

            for (const auto* id : { "settings.section.lyrics", "settings.section.menuBar", "settings.section.appearance" })
            {
                auto inaccessible = original.clone();
                editNavigation (editNavigation, inaccessible, [id] (auto& node)
                {
                    if (node.getProperty ("component").toString() == id)
                        node.setProperty ("visibleWhen", "view.settingsSection == 'lyrics'");
                });
                SkinValidationReport unreachable;
                expect (! compileLayout (inaccessible, SkinLayoutEntry::settings, unreachable)
                    && unreachable.hasCode ("LAYOUT011"), unreachable.toText());
            }
            auto withoutParent = original.clone();
            if (auto* sections = withoutParent.getDynamicObject()->getProperty ("settingsSections").getArray())
                sections->removeAllInstancesOf (juce::var ("sources"));
            SkinValidationReport hiddenRoot;
            expect (! compileLayout (withoutParent, SkinLayoutEntry::settings, hiddenRoot)
                && hiddenRoot.hasCode ("LAYOUT011"), hiddenRoot.toText());
            editNavigation (editNavigation, withoutParent, [] (auto& node)
            {
                if (node.getProperty ("component").toString() == "settings.section.music") node.removeProperty ("visibleWhen");
            });
            SkinValidationReport visibleRoot;
            expect (compileLayout (withoutParent, SkinLayoutEntry::settings, visibleRoot).has_value(), visibleRoot.toText());
        }

        beginTest ("Conditional release notes remain reachable when update content becomes available");
        {
            auto document = juce::JSON::parse (juce::File (MOONWAKE_SOURCE_DIR)
                .getChildFile ("docs/skin-api/examples/CompleteThirdParty/layouts/settings.json"));
            SkinValidationReport valid;
            expect (compileLayout (document, SkinLayoutEntry::settings, valid).has_value(), valid.toText());
            const auto hideAvailableNotes = [] (auto&& self, juce::var node) -> void
            {
                if (auto* object = node.getDynamicObject())
                {
                    if (node.getProperty ("component", {}).toString() == "settings.about.notes")
                        object->setProperty ("visibleWhen", "not view.releaseNotesAvailable");
                    for (const auto& property : object->getProperties()) self (self, property.value);
                }
                else if (const auto* values = node.getArray())
                    for (const auto& value : *values) self (self, value);
            };
            hideAvailableNotes (hideAvailableNotes, document);
            SkinValidationReport unreachable;
            expect (! compileLayout (document, SkinLayoutEntry::settings, unreachable)
                && unreachable.hasCode ("LAYOUT011"), unreachable.toText());

            for (const auto* condition : { "view.skinError", "view.releaseNotesAvailable" })
            {
                auto root = workspaceRoot ("settings-condition-");
                root.getDynamicObject()->setProperty ("visibleWhen", condition);
                SkinValidationReport wrongEntry;
                expect (! compileLayout (layoutDocument (root), SkinLayoutEntry::listening, wrongEntry)
                    && wrongEntry.hasCode ("LAYOUT020"), wrongEntry.toText());
            }
        }

        beginTest ("Settings task breakpoints require the action for each effective phase");
        {
            const auto sectionedExample = juce::JSON::parse (juce::File (MOONWAKE_SOURCE_DIR)
                .getChildFile ("docs/skin-api/examples/CompleteThirdParty/layouts/settings.json"));
            const auto removeControl = [] (auto&& self, juce::var node, const char* id) -> void
            {
                if (! node.isObject()) return;
                if (auto* children = node.getProperty ("children", {}).getArray())
                    for (int i = children->size(); --i >= 0;)
                    {
                        auto child = children->getReference (i);
                        if (child.getProperty ("component", {}).toString() == id) children->remove (i);
                        else self (self, child, id);
                    }
                self (self, node.getProperty ("child", {}), id);
            };
            for (const auto section : { SettingsSection::music, SettingsSection::loudness,
                                        SettingsSection::plugins, SettingsSection::appearance })
            {
                const auto task = *SkinSettingsTaskControls::forSection (section);
                auto document = sectionedExample.clone();
                auto idle = document.getProperty ("root", {});
                auto busy = idle.clone();
                const auto nameBranch = [] (auto&& self, juce::var node) -> void
                {
                    if (! node.isObject()) return;
                    node.getDynamicObject()->setProperty ("id", "busy-" + node.getProperty ("id", {}).toString());
                    if (const auto* children = node.getProperty ("children", {}).getArray())
                        for (const auto& child : *children) self (self, child);
                    self (self, node.getProperty ("child", {}));
                };
                nameBranch (nameBranch, busy);
                removeControl (removeControl, idle, task.cancel);
                if (task.apply) removeControl (removeControl, idle, task.apply);
                removeControl (removeControl, busy, task.start);
                auto condition = object(), branch = object();
                condition.getDynamicObject()->setProperty ("state", "view.settingsSection == '"
                    + juce::String (settingsSectionName (section).data()) + "' and view.settingsTaskActive");
                branch.getDynamicObject()->setProperty ("when", condition);
                branch.getDynamicObject()->setProperty ("root", busy);
                document.getDynamicObject()->setProperty ("breakpoints", array ({ branch }));
                SkinValidationReport valid, older;
                expect (compileLayout (document, SkinLayoutEntry::settings, valid).has_value(), valid.toText());
                expect (! compileLayout (document, SkinLayoutEntry::settings, older, false) && older.hasCode ("LAYOUT020"));
                removeControl (removeControl, busy, task.cancel);
                SkinValidationReport missingCancel;
                expect (! compileLayout (document, SkinLayoutEntry::settings, missingCancel)
                    && missingCancel.hasCode ("COMPONENT004"), task.cancel);
            }
            auto legacy = juce::JSON::parse (juce::File (MOONWAKE_SOURCE_DIR).getChildFile ("Tests/fixtures/skins/continuous-settings/layouts/settings.json"));
            SkinValidationReport oldValid, oldMissing;
            expect (compileLayout (legacy, SkinLayoutEntry::settings, oldValid, false).has_value(), oldValid.toText());
            removeControl (removeControl, legacy.getProperty ("root", {}), "settings.plugins.cancel");
            expect (! compileLayout (legacy, SkinLayoutEntry::settings, oldMissing, false)
                && oldMissing.hasCode ("COMPONENT004"), oldMissing.toText());
        }

        beginTest ("surface state sources must be public buttons present in their root");
        {
            for (const auto* source : { "effects.bypassAll", "app.status", "private.selection" })
            {
                auto root = workspaceRoot ("selection-source-");
                root.getDynamicObject()->setProperty ("style", "surface.card");
                root.getDynamicObject()->setProperty ("selectedBy", source);
                SkinValidationReport report;
                expect (! compileLayout (layoutDocument (root), SkinLayoutEntry::listening, report).has_value(), source);
                if (juce::String (source) == "effects.bypassAll") expect (report.hasCode ("LAYOUT021"), report.toText());
            }
        }

        beginTest ("shared animation identities are unique among simultaneously visible surfaces");
        {
            for (const auto mutuallyExclusive : { false, true })
            {
                auto root = workspaceRoot ("selection-collision-");
                auto first = visualNode ("selection-first"), second = visualNode ("selection-second");
                first.getDynamicObject()->setProperty ("animationId", "shared-selection");
                second.getDynamicObject()->setProperty ("animationId", "shared-selection");
                if (mutuallyExclusive)
                {
                    first.getDynamicObject()->setProperty ("visibleWhen", "view.darkAppearance");
                    second.getDynamicObject()->setProperty ("visibleWhen", "not view.darkAppearance");
                }
                auto* children = root.getProperty ("children", {}).getArray();
                children->add (first); children->add (second);
                SkinValidationReport report;
                expect (compileLayout (layoutDocument (root), SkinLayoutEntry::listening, report).has_value() == mutuallyExclusive);
                if (! mutuallyExclusive) expect (report.hasCode ("LAYOUT021"), report.toText());
            }
        }

        beginTest ("Audio format controls remain required for PCM and live input, while output stays common");
        {
            for (const auto* condition : { "not view.systemPlaybackActive", "not view.liveInput", "false" })
            {
                auto root = entryRoot (SkinLayoutEntry::settings, "audio-format-");
                for (const auto* id : { "settings.audio.sampleRate", "settings.audio.bufferSize", "settings.audio.channelLayout" })
                    directComponent (root, id)->getDynamicObject()->setProperty ("visibleWhen", condition);
                SkinValidationReport report;
                const auto compiled = compileLayout (layoutDocument (root), SkinLayoutEntry::settings, report);
                expect (compiled.has_value() == (juce::String (condition) == "not view.systemPlaybackActive"), report.toText());
                if (! compiled) expect (report.hasCode ("LAYOUT011"), report.toText());
            }
            auto root = entryRoot (SkinLayoutEntry::settings, "audio-output-");
            directComponent (root, "settings.audio.device")->getDynamicObject()->setProperty (
                "visibleWhen", "not view.systemPlaybackActive");
            SkinValidationReport report;
            expect (! compileLayout (layoutDocument (root), SkinLayoutEntry::settings, report));
            expect (report.hasCode ("LAYOUT011"), report.toText());
        }

        beginTest ("song controls may hide in Live while the music branch remains complete");
        {
            auto root = workspaceRoot ("live-transport-");
            for (auto& child : *root.getProperty ("children", {}).getArray())
            {
                const auto id = child.getProperty ("component", {}).toString();
                if (id == "transport.previous" || id == "transport.next"
                    || id == "transport.seek" || id == "transport.time" || id == "queue.table")
                    child.getDynamicObject()->setProperty ("visibleWhen", "not view.liveInput");
            }
            SkinValidationReport report;
            expect (compileLayout (layoutDocument (root), SkinLayoutEntry::listening, report).has_value(), report.toText());
        }

        beginTest ("live input states are sampled only when referenced");
        {
            const auto states = skinLayoutStateSamples ({ "view.liveInput" });
            expect (std::any_of (states.begin(), states.end(), [] (const auto& state) { return state.liveInput; }));
            expect (std::any_of (states.begin(), states.end(), [] (const auto& state) { return ! state.liveInput; }));
            SkinLayoutState live;
            live.liveInput = true;
            expect (std::get<bool> (*live.lookup ("view.liveInput")));
            expect (PlayerComponentCatalog::find ("transport.liveSignal") != nullptr);
            expect (PlayerComponentCatalog::find ("transport.liveStatus") != nullptr);
            expect (PlayerComponentCatalog::find ("transport.liveOutput") != nullptr);
            const auto* transport = PlayerComponentCatalog::find ("transport.playPause");
            expect (std::any_of (transport->slots.begin(), transport->slots.end(), [] (const auto& slot)
                { return slot.name == "icon.stop" && ! slot.requiredInRowLayout; }));
            const auto* meter = PlayerComponentCatalog::find ("transport.liveLevel");
            expect (! meter->interactive);
            expect (meter->kind == SkinComponentKind::outputStage);
            expect (meter->dimensions.has_value());
            expectEquals (meter->dimensions->minimumWidth, 60.0f);
            expectEquals (meter->dimensions->minimumHeight, 16.0f);
        }

        beginTest ("system audio sampling preserves input and closed Live queue invariants");
        {
            const auto states = skinLayoutStateSamples ({ "view.systemAudio", "view.systemMediaAvailable" });
            expect (std::any_of (states.begin(), states.end(), [] (const auto& state) { return state.systemAudio; }));
            expect (std::any_of (states.begin(), states.end(), [] (const auto& state) { return state.liveInput && ! state.systemAudio; }));
            expect (std::any_of (states.begin(), states.end(), [] (const auto& state) { return ! state.liveInput && state.queueOpen; }));
            for (const auto& state : states)
            {
                expect (! state.systemAudio || state.liveInput);
                expect (! state.systemMediaAvailable || state.systemAudio);
                expect (! state.liveInput || ! state.queueOpen);
                expect (std::get<bool> (*state.lookup ("view.systemAudio")) == state.systemAudio);
            }
        }

        beginTest ("queue openers may hide in Live and remain reachable in music");
        {
            auto root = workspaceRoot ("live-queue-");
            auto* table = directComponent (root, "queue.table");
            table->getDynamicObject()->setProperty ("visibleWhen", "view.queueOpen and not view.liveInput");
            auto toggle = componentNode ("live-queue-toggle", "queue.toggle", 200);
            toggle.getDynamicObject()->setProperty ("visibleWhen", "not view.liveInput");
            auto opener = componentNode ("live-queue-open", "queue.open", 210);
            opener.getDynamicObject()->setProperty ("visibleWhen", "not view.liveInput");
            root.getProperty ("children", {}).getArray()->add (toggle);
            root.getProperty ("children", {}).getArray()->add (opener);
            SkinValidationReport report;
            expect (compileLayout (layoutDocument (root), SkinLayoutEntry::listening, report).has_value(), report.toText());
            toggle.getDynamicObject()->setProperty ("visibleWhen", "false");
            SkinValidationReport hiddenReport;
            expect (! compileLayout (layoutDocument (root), SkinLayoutEntry::listening, hiddenReport));
            expect (hiddenReport.toText().contains ("LAYOUT011"));
        }

        beginTest ("typed player view conditions compile without changing legacy queue and lyrics state");
        {
            auto root = workspaceRoot ("typed-view-");
            auto decoration = visualNode ("typed-view-decoration");
            decoration.getDynamicObject()->setProperty ("visibleWhen",
                "view.listeningView == 'lyrics' or view.effectsBrowserOpen");
            root.getProperty ("children", {}).getArray()->add (decoration);
            SkinValidationReport report;
            expect (compileLayout (layoutDocument (root), SkinLayoutEntry::listening, report).has_value(),
                    report.toText());
        }

        beginTest ("state-specific complete roots with the same geometry remain independently reachable");
        {
            auto document = layoutDocument (entryRoot (SkinLayoutEntry::mini, "mini-base-"));
            std::vector<juce::var> branches;
            for (const auto expanded : { false, true })
            {
                auto branch = object();
                auto when = object();
                when.getDynamicObject()->setProperty ("state",
                    expanded ? "view.miniExpanded" : "not view.miniExpanded");
                branch.getDynamicObject()->setProperty ("when", when);
                branch.getDynamicObject()->setProperty ("root",
                    entryRoot (SkinLayoutEntry::mini, expanded ? "mini-large-" : "mini-small-"));
                branches.push_back (branch);
            }
            document.getDynamicObject()->setProperty ("breakpoints", array (std::move (branches)));
            SkinValidationReport report;
            const auto layout = compileLayout (document, SkinLayoutEntry::mini, report);
            expect (layout.has_value(), report.toText());
            if (layout)
                for (const auto expanded : { false, true })
                {
                    SkinLayoutState state;
                    state.miniExpanded = expanded;
                    const auto resolved = SkinLayoutEngine::resolve (*layout, { 0, 0, 480, 200 }, 1, report, {}, nullptr, state);
                    expect (resolved.has_value(), report.toText());
                    if (resolved) expectEquals (resolved->root.nodeId, juce::String (expanded ? "mini-large-root" : "mini-small-root"));
                }
        }

        beginTest ("new layout conditions preserve type and sandbox restrictions");
        for (const auto* expression : { "view.listeningView", "view.unknown", "window.position > 0" })
        {
            auto root = workspaceRoot ("typed-error-");
            auto decoration = visualNode ("typed-error");
            decoration.getDynamicObject()->setProperty ("visibleWhen", expression);
            root.getProperty ("children", {}).getArray()->add (decoration);
            SkinValidationReport report;
            expect (! compileLayout (layoutDocument (root), SkinLayoutEntry::listening, report));
            expect (report.hasCode (juce::String (expression) == "view.listeningView" ? "LAYOUT018" : "EXPR003"), report.toText());
        }

        beginTest ("declared listening views require entry, content and a return to Deck");
        for (const auto missingReturn : { false, true })
            for (const auto currentViewEntry : { false, true })
            {
                auto root = workspaceRoot ("view-deck-");
                auto* children = root.getProperty ("children", {}).getArray();
                if (currentViewEntry) children->add (componentNode ("select-deck", "player.view.deck", 1000));
                children->add (componentNode ("select-artwork", "player.view.artwork", 1010));
                auto focusRoot = entryRoot (SkinLayoutEntry::mini, "focus-");
                focusRoot.getProperty ("children", {}).getArray()->add (componentNode ("cover", "artwork.cover"));
                if (! missingReturn) focusRoot.getProperty ("children", {}).getArray()->add (componentNode ("return-deck", "player.view.deck", 1000));
                auto document = layoutDocument (root);
                document.getDynamicObject()->setProperty ("listeningViews", array ({ "deck", "artwork" }));
                auto when = object(); when.getDynamicObject()->setProperty ("state", "view.listeningView == 'artwork'");
                auto branch = object(); branch.getDynamicObject()->setProperty ("when", when);
                branch.getDynamicObject()->setProperty ("root", focusRoot);
                auto darkRoot = workspaceRoot ("dark-deck-");
                if (currentViewEntry) darkRoot.getProperty ("children", {}).getArray()->add (componentNode ("dark-select-deck", "player.view.deck", 1000));
                darkRoot.getProperty ("children", {}).getArray()->add (componentNode ("dark-select-artwork", "player.view.artwork", 1010));
                auto darkWhen = object(); darkWhen.getDynamicObject()->setProperty ("state", "view.darkAppearance");
                auto darkFallback = object(); darkFallback.getDynamicObject()->setProperty ("when", darkWhen);
                darkFallback.getDynamicObject()->setProperty ("root", darkRoot);
                document.getDynamicObject()->setProperty ("breakpoints", array ({ branch, darkFallback }));
                SkinValidationReport report;
                expect (compileLayout (document, SkinLayoutEntry::listening, report).has_value() != missingReturn, report.toText());
                if (missingReturn) expect (report.hasCode ("COMPONENT004"), report.toText());
            }

        beginTest ("unreachable state branches are rejected even when geometry differs");
        {
            auto document = layoutDocument (entryRoot (SkinLayoutEntry::mini, "unreachable-base-"));
            auto when = object(); when.getDynamicObject()->setProperty ("state", "view.miniExpanded and not view.miniExpanded");
            auto branch = object(); branch.getDynamicObject()->setProperty ("when", when);
            branch.getDynamicObject()->setProperty ("root", entryRoot (SkinLayoutEntry::mini, "unreachable-branch-"));
            document.getDynamicObject()->setProperty ("breakpoints", array ({ branch }));
            SkinValidationReport report;
            expect (! compileLayout (document, SkinLayoutEntry::mini, report));
            expect (report.hasCode ("LAYOUT010"), report.toText());
        }

        beginTest ("lyrics visibility validates both independent view states and preserves queue semantics");
        for (const auto conditional : { false, true })
        {
            auto root = workspaceRoot ("lyrics-");
            auto* children = root.getProperty ("children", {}).getArray();
            children->add (componentNode ("lyrics-toggle", "lyrics.toggle", 1000));
            auto lyrics = componentNode ("lyrics-view", "lyrics.view", 1010);
            lyrics.getDynamicObject()->setProperty ("visibleWhen", conditional
                ? "view.lyricsOpen and not view.queueOpen" : "view.lyricsOpen");
            children->add (lyrics);
            SkinValidationReport report;
            const auto layout = compileLayout (layoutDocument (root), SkinLayoutEntry::listening, report);
            expect (layout.has_value() == ! conditional, report.toText());
            if (conditional) expect (report.hasCode ("LAYOUT011"), report.toText());
            if (layout)
            {
                const auto& nodes = std::get<SkinFlexLayout> (layout->base.payload).children;
                for (const auto queue : { false, true })
                    for (const auto open : { false, true })
                        expect (SkinLayoutState { queue, open }.matches (nodes.back().common.visibleWhen) == open);
            }
        }

        beginTest ("alternate player layouts keep errors visible through a required status component");
        for (const auto entry : { SkinLayoutEntry::immersive, SkinLayoutEntry::mini })
        {
            auto root = entryRoot (entry, "status-");
            auto* children = root.getProperty ("children", {}).getArray();
            for (int i = children->size(); --i >= 0;)
                if (children->getReference (i).getProperty ("component", {}).toString() == "app.status")
                    children->remove (i);
            SkinValidationReport report;
            expect (! compileLayout (layoutDocument (root), entry, report));
            expect (report.hasCode ("COMPONENT004"), report.toText());
        }

        beginTest ("mini preferred size must satisfy the skin root minimum and requires a restore control");
        for (const auto width : { 360, 480 })
        {
            auto root = entryRoot (SkinLayoutEntry::mini, "mini-");
            root.getDynamicObject()->setProperty ("minWidth", 380);
            root.getDynamicObject()->setProperty ("minHeight", 170);
            auto raw = layoutDocument (root);
            auto preferred = object();
            preferred.getDynamicObject()->setProperty ("width", width);
            preferred.getDynamicObject()->setProperty ("height", 200);
            raw.getDynamicObject()->setProperty ("preferredSize", preferred);
            SkinValidationReport report;
            const auto layout = compileLayout (raw, SkinLayoutEntry::mini, report);
            expect (layout.has_value() == (width == 480), report.toText());
            if (layout) expect (layout->preferredSize == juce::Point<float> (480, 200));
            else expect (report.hasCode ("LAYOUT019"), report.toText());
        }

        beginTest ("mini expanded size respects declared bounds and supports unbounded larger windows");
        struct ExpandedCase { int width, height; bool bounded, valid; };
        for (const auto sample : { ExpandedCase { 379, 560, true, false }, { 480, 169, true, false },
                                  { 1000, 800, true, true }, { 1001, 800, true, false },
                                  { 1000, 801, true, false }, { 1400, 900, false, true } })
        {
            auto root = entryRoot (SkinLayoutEntry::mini, "expanded-");
            root.getDynamicObject()->setProperty ("minWidth", 380);
            root.getDynamicObject()->setProperty ("minHeight", 170);
            if (sample.bounded)
            {
                root.getDynamicObject()->setProperty ("maxWidth", 1000);
                root.getDynamicObject()->setProperty ("maxHeight", 800);
            }
            auto raw = layoutDocument (root);
            auto size = object();
            size.getDynamicObject()->setProperty ("width", sample.width);
            size.getDynamicObject()->setProperty ("height", sample.height);
            raw.getDynamicObject()->setProperty ("expandedSize", size);
            SkinValidationReport report;
            const auto layout = compileLayout (raw, SkinLayoutEntry::mini, report);
            expect (layout.has_value() == sample.valid, report.toText());
            if (! sample.valid) expect (report.hasCode ("LAYOUT019"), report.toText());
        }

        beginTest ("conditional layouts reject unreachable controls and invalid expression results");
        for (const auto& expression : { juce::String ("not view.queueOpen"), juce::String ("(1e308 * 2) > 0") })
        {
            auto root = workspaceRoot ("conditional-");
            auto toggle = componentNode ("toggle", "queue.toggle", 1000);
            toggle.getDynamicObject()->setProperty ("visibleWhen", expression);
            root.getProperty ("children", {}).getArray()->add (toggle);
            auto document = object();
            document.getDynamicObject()->setProperty ("apiVersion", 1);
            document.getDynamicObject()->setProperty ("root", root);
            SkinValidationReport report;
            expect (! compileLayout (document, SkinLayoutEntry::listening, report));
            expect (report.hasCode (expression.startsWith ("not") ? "LAYOUT011" : "LAYOUT018"), report.toText());
        }

        beginTest ("queue open aliases require a queue target and a way to close conditional queues in every root");
        for (const auto* opener : { "library.browseQueue", "queue.open" })
        for (const auto breakpoint : { false, true })
            for (const auto target : { "missing", "library", "conditional", "alwaysVisible", "conditionalWithToggle" })
            {
                auto root = entryRoot (SkinLayoutEntry::library, "alias-");
                auto* children = root.getProperty ("children", {}).getArray();
                children->add (componentNode ("open-queue", opener, 1000));
                if (juce::String (target) != "missing")
                {
                    auto table = componentNode ("queue-target", juce::String (target) == "library"
                        ? "library.tracks" : "queue.table", 1010);
                    if (juce::String (target).startsWith ("conditional"))
                        table.getDynamicObject()->setProperty ("visibleWhen", "view.queueOpen");
                    children->add (table);
                }
                if (juce::String (target) == "conditionalWithToggle")
                    children->add (componentNode ("toggle-queue", "queue.toggle", 1020));

                auto document = layoutDocument (breakpoint ? entryRoot (SkinLayoutEntry::library, "base-") : root);
                if (breakpoint)
                {
                    auto studio = object();
                    auto when = object();
                    when.getDynamicObject()->setProperty ("workspace", "studio");
                    studio.getDynamicObject()->setProperty ("when", when);
                    studio.getDynamicObject()->setProperty ("root", root);
                    document.getDynamicObject()->setProperty ("breakpoints", array ({ studio }));
                }
                SkinValidationReport report;
                const auto layout = compileLayout (document, SkinLayoutEntry::library, report);
                const auto valid = juce::String (target) == "alwaysVisible"
                    || juce::String (target) == "conditionalWithToggle";
                const auto context = juce::String (breakpoint ? "Studio breakpoint / " : "Base root / ") + target;
                expect (layout.has_value() == valid, context + "\n" + report.toText());
                if (! valid) expect (report.hasCode ("LAYOUT011"), context + "\n" + report.toText());
            }

        beginTest ("library routes keep required navigation in every workspace breakpoint");
        for (const auto entry : { SkinLayoutEntry::library, SkinLayoutEntry::collection })
        {
            auto raw = layoutDocument (entryRoot (entry, "base-"));
            auto studio = object();
            auto when = object();
            when.getDynamicObject()->setProperty ("workspace", "studio");
            studio.getDynamicObject()->setProperty ("when", when);
            studio.getDynamicObject()->setProperty ("root", entryRoot (entry, "studio-"));
            raw.getDynamicObject()->setProperty ("breakpoints", array ({ studio }));
            SkinValidationReport report;
            const auto layout = compileLayout (raw, entry, report);
            expect (layout.has_value(), report.toText());
            if (layout)
                for (const auto workspace : { WorkspaceMode::studio, WorkspaceMode::listening })
                {
                    SkinValidationReport resolveReport;
                    const auto resolved = SkinLayoutEngine::resolve (*layout, { 0, 0, 1240, 1200 },
                                                                     1.0f, resolveReport, workspace);
                    expect (resolved.has_value(), resolveReport.toText());
                    if (resolved) expectEquals (resolved->root.nodeId,
                        workspace == WorkspaceMode::studio ? juce::String ("studio-root") : juce::String ("base-root"));
                }
            for (const auto& id : juce::StringArray { "transport.playPause", "library.open", "player.open",
                     entry == SkinLayoutEntry::library ? "library.grid" : "library.back" })
            {
                auto missingRoot = entryRoot (entry, "missing-");
                auto* children = missingRoot.getProperty ("children", {}).getArray();
                for (int index = children->size(); --index >= 0;)
                    if (children->getReference (index).getProperty ("component", {}).toString() == id)
                        children->remove (index);
                SkinValidationReport missingReport;
                expect (! compileLayout (layoutDocument (missingRoot), entry, missingReport));
                expect (missingReport.hasCode ("COMPONENT004"), id);
            }
            auto hidden = entryRoot (entry, "hidden-");
            const auto content = entry == SkinLayoutEntry::library ? "library.grid" : "library.tracks";
            directComponent (hidden, content)->getDynamicObject()->setProperty ("visible", false);
            SkinValidationReport hiddenReport;
            expect (! compileLayout (layoutDocument (hidden), entry, hiddenReport));
            expect (hiddenReport.hasCode ("LAYOUT011"));
        }

        const auto addEffectPanel = [] (juce::var& root)
        {
            auto panel = juce::JSON::parse (R"({
              "type":"column", "id":"picker", "pointerEvents":"block",
              "visibleWhen":"view.effectsBrowserOpen", "children":[]
            })");
            int focus = 210;
            for (const auto* id : { "effects.filter", "effects.browser.list", "effects.add", "effects.browser.close" })
                panel["children"].getArray()->add (componentNode (juce::String ("picker-") + id, id, focus++));
            directComponent (panel, "effects.browser.list")->getDynamicObject()->setProperty ("presentation", "popover");
            root["children"].getArray()->add (panel);
            return panel;
        };
        beginTest ("A popover moves search, results and actions together and only opens in the browser state");
        {
            auto root = workspaceRoot ("chooser-");
            auto panel = addEffectPanel (root);
            panel.getDynamicObject()->setProperty ("pointerEvents", "none");
            SkinValidationReport unblocked;
            expect (! compileLayout (layoutDocument (root), SkinLayoutEntry::listening, unblocked)
                    && unblocked.hasCode ("LAYOUT014"), unblocked.toText());
            panel.getDynamicObject()->setProperty ("pointerEvents", "block");
            root["children"].getArray()->add (panel["children"].getArray()->removeAndReturn (0));
            SkinValidationReport detached;
            expect (! compileLayout (layoutDocument (root), SkinLayoutEntry::listening, detached)
                    && detached.hasCode ("LAYOUT011"), detached.toText());
        }
        beginTest ("every catalog presentation passes the public layout schema and compiler");
        for (const auto& descriptor : PlayerComponentCatalog::descriptors())
            for (const auto& presentation : descriptor.presentations)
            {
                auto root = workspaceRoot ("presentation-");
                auto* component = directComponent (root, descriptor.id);
                if (presentation == "popover")
                {
                    auto panel = addEffectPanel (root);
                    component = directComponent (panel, descriptor.id);
                }
                else if (component == nullptr)
                {
                    root.getProperty ("children", {}).getArray()->add (
                        componentNode ("presentation-extra", descriptor.id, 200));
                    component = directComponent (root, descriptor.id);
                }
                component->getDynamicObject()->setProperty ("presentation", presentation);
                const auto target = descriptor.rendererTargetByPresentation.find (presentation);
                component->getDynamicObject()->setProperty ("style",
                    (target != descriptor.rendererTargetByPresentation.end()
                         ? target->second : descriptor.defaultRendererTarget) + ".default");
                if (descriptor.id == "effects.chain" && presentation == "rack")
                {
                    int focus = 210;
                    for (const auto* id : { "effects.browser.close", "effects.filter", "effects.catalog", "effects.add" })
                        root.getProperty ("children", {}).getArray()->add (
                            componentNode (juce::String ("rack-") + id, id, focus++));
                }
                if (descriptor.id == "visualizer.view" && presentation == "plotsOnly")
                    root.getProperty ("children", {}).getArray()->add (
                        componentNode ("presentation-toolbar", "visualizer.toolbar", 210));
                SkinValidationReport report;
                expect (compileLayout (layoutDocument (std::move (root)),
                                       SkinLayoutEntry::listening, report).has_value(),
                        descriptor.id + " / " + presentation + ": " + report.toText());
            }

        beginTest ("parses all seven node types and typed percent/fr lengths");
        {
            auto root = workspaceRoot ("base-");
            auto* children = root.getProperty ("children", {}).getArray();
            auto row = object();
            row.getDynamicObject()->setProperty ("id", "row");
            row.getDynamicObject()->setProperty ("type", "row");
            row.getDynamicObject()->setProperty ("pointerEvents", "block");
            auto rowVisual = visualNode ("row-visual");
            rowVisual.getDynamicObject()->setProperty ("width", "36%");
            row.getDynamicObject()->setProperty ("children", array ({ rowVisual }));
            children->add (row);

            auto grid = object();
            grid.getDynamicObject()->setProperty ("id", "grid");
            grid.getDynamicObject()->setProperty ("type", "grid");
            grid.getDynamicObject()->setProperty ("pointerEvents", "block");
            grid.getDynamicObject()->setProperty ("columns", array ({ "1fr", "2fr" }));
            grid.getDynamicObject()->setProperty ("rows", array ({ "auto" }));
            auto gridVisual = visualNode ("grid-visual");
            gridVisual.getDynamicObject()->setProperty ("column", 2);
            gridVisual.getDynamicObject()->setProperty ("row", 1);
            grid.getDynamicObject()->setProperty ("children", array ({ gridVisual }));
            children->add (grid);

            auto stack = object();
            stack.getDynamicObject()->setProperty ("id", "stack");
            stack.getDynamicObject()->setProperty ("type", "stack");
            stack.getDynamicObject()->setProperty ("pointerEvents", "none");
            auto anchored = visualNode ("anchored");
            auto anchors = object();
            anchors.getDynamicObject()->setProperty ("left", 4);
            anchors.getDynamicObject()->setProperty ("top", "10%");
            anchored.getDynamicObject()->setProperty ("anchors", anchors);
            stack.getDynamicObject()->setProperty ("children", array ({ anchored }));
            children->add (stack);

            auto scroll = object();
            scroll.getDynamicObject()->setProperty ("id", "scroll");
            scroll.getDynamicObject()->setProperty ("type", "scroll");
            scroll.getDynamicObject()->setProperty ("direction", "vertical");
            scroll.getDynamicObject()->setProperty ("child", visualNode ("scroll-child"));
            children->add (scroll);

            SkinValidationReport report;
            const auto compiled = compileLayout (layoutDocument (root), SkinLayoutEntry::studio,
                                                 report);
            expect (compiled.has_value(), report.toText());
            if (compiled)
            {
                expect (compiled->base.type() == SkinLayoutNodeType::column);
                const auto& base = std::get<SkinFlexLayout> (compiled->base.payload);
                expect (base.children.size() == 16);
                const auto& parsedRow = std::get<SkinFlexLayout> (base.children[12].payload);
                expect (base.children[12].common.blocksPointer);
                expect (base.children[13].common.blocksPointer);
                expect (! base.children[14].common.blocksPointer);
                expect (parsedRow.children[0].common.width.unit == SkinLength::Unit::percent
                        && parsedRow.children[0].common.width.value == 36.0f);
                const auto& parsedGrid = std::get<SkinGridLayout> (base.children[13].payload);
                expect (parsedGrid.columns[0].unit == SkinLength::Unit::fraction
                        && parsedGrid.columns[1].value == 2.0f);
                expect (base.children[14].type() == SkinLayoutNodeType::stack);
                expect (base.children[15].type() == SkinLayoutNodeType::scroll);
            }
        }

        beginTest ("rejects duplicate IDs, invalid anchors, grid overflow and bad min/max");
        {
            auto root = workspaceRoot ("duplicate-");
            root.getProperty ("children", {}).getArray()->add (visualNode ("duplicate-root"));
            SkinValidationReport report;
            expect (! compileLayout (layoutDocument (root), SkinLayoutEntry::studio, report));
            expect (report.hasCode ("LAYOUT002"));
        }
        {
            auto root = workspaceRoot ("anchor-");
            auto* node = directComponent (root, "library.add");
            auto anchors = object();
            anchors.getDynamicObject()->setProperty ("left", 0);
            if (node) node->getDynamicObject()->setProperty ("anchors", anchors);
            SkinValidationReport report;
            expect (! compileLayout (layoutDocument (root), SkinLayoutEntry::studio, report));
            expect (report.hasCode ("LAYOUT008"));
        }
        {
            auto root = workspaceRoot ("grid-overflow-");
            auto grid = object();
            grid.getDynamicObject()->setProperty ("id", "overflow-grid");
            grid.getDynamicObject()->setProperty ("type", "grid");
            grid.getDynamicObject()->setProperty ("columns", array ({ "1fr" }));
            grid.getDynamicObject()->setProperty ("rows", array ({ "1fr" }));
            auto child = visualNode ("overflow-child");
            child.getDynamicObject()->setProperty ("column", 1);
            child.getDynamicObject()->setProperty ("columnSpan", 2);
            child.getDynamicObject()->setProperty ("row", 1);
            grid.getDynamicObject()->setProperty ("children", array ({ child }));
            root.getProperty ("children", {}).getArray()->add (grid);
            SkinValidationReport report;
            expect (! compileLayout (layoutDocument (root), SkinLayoutEntry::studio, report));
            expect (report.hasCode ("LAYOUT007"));
        }
        {
            auto root = workspaceRoot ("overconstrained-");
            auto stack = object();
            stack.getDynamicObject()->setProperty ("id", "over-stack");
            stack.getDynamicObject()->setProperty ("type", "stack");
            auto child = visualNode ("over-child");
            child.getDynamicObject()->setProperty ("width", 100);
            auto anchors = object();
            anchors.getDynamicObject()->setProperty ("left", 0);
            anchors.getDynamicObject()->setProperty ("right", 0);
            child.getDynamicObject()->setProperty ("anchors", anchors);
            stack.getDynamicObject()->setProperty ("children", array ({ child }));
            root.getProperty ("children", {}).getArray()->add (stack);
            SkinValidationReport report;
            expect (! compileLayout (layoutDocument (root), SkinLayoutEntry::studio, report));
            expect (report.hasCode ("LAYOUT008"));
        }
        {
            auto root = workspaceRoot ("minmax-");
            auto* node = directComponent (root, "library.add");
            if (node)
            {
                node->getDynamicObject()->setProperty ("minWidth", 100);
                node->getDynamicObject()->setProperty ("maxWidth", 20);
            }
            SkinValidationReport report;
            expect (! compileLayout (layoutDocument (root), SkinLayoutEntry::studio, report));
            expect (report.hasCode ("LAYOUT005"));
        }

        beginTest ("enforces depth 32 and the 5000 declared-node budget");
        {
            auto nested = workspaceRoot ("deep-leaf-");
            for (int i = 0; i < 32; ++i)
            {
                auto parent = object();
                parent.getDynamicObject()->setProperty ("id", "deep-" + juce::String (i));
                parent.getDynamicObject()->setProperty ("type", "column");
                parent.getDynamicObject()->setProperty ("children", array ({ nested }));
                nested = parent;
            }
            SkinValidationReport report;
            expect (! compileLayout (layoutDocument (nested), SkinLayoutEntry::studio, report));
            expect (report.hasCode ("LAYOUT003"));
        }
        {
            auto root = workspaceRoot ("budget-");
            for (int group = 0; group < 5; ++group)
            {
                auto container = object();
                container.getDynamicObject()->setProperty ("id", "budget-group-" + juce::String (group));
                container.getDynamicObject()->setProperty ("type", "row");
                std::vector<juce::var> decorations;
                for (int i = 0; i < 1000; ++i)
                    decorations.push_back (visualNode ("budget-" + juce::String (group)
                                                       + "-" + juce::String (i)));
                container.getDynamicObject()->setProperty ("children", array (std::move (decorations)));
                root.getProperty ("children", {}).getArray()->add (container);
            }
            SkinValidationReport report;
            expect (! compileLayout (layoutDocument (root), SkinLayoutEntry::studio, report));
            expect (report.hasCode ("LAYOUT004"));
        }

        beginTest ("breakpoint ranges are inclusive at every exact boundary and first-match ordered");
        {
            auto document = layoutDocument (workspaceRoot ("base-"));
            auto breakpoint = object();
            auto when = object();
            when.getDynamicObject()->setProperty ("minWidth", 1000);
            when.getDynamicObject()->setProperty ("maxWidth", 1200);
            when.getDynamicObject()->setProperty ("minHeight", 700);
            when.getDynamicObject()->setProperty ("maxHeight", 900);
            when.getDynamicObject()->setProperty ("minScaleFactor", 1.0);
            when.getDynamicObject()->setProperty ("maxScaleFactor", 2.0);
            breakpoint.getDynamicObject()->setProperty ("when", when);
            breakpoint.getDynamicObject()->setProperty ("root", workspaceRoot ("bp-"));
            document.getDynamicObject()->setProperty ("breakpoints", array ({ breakpoint }));
            SkinValidationReport report;
            const auto compiled = compileLayout (document, SkinLayoutEntry::listening, report);
            expect (compiled.has_value(), report.toText());
            if (compiled)
            {
                const auto& condition = compiled->breakpoints[0];
                expect (condition.widths.contains (1000.0f) && condition.widths.contains (1200.0f));
                expect (! condition.widths.contains (999.999f) && ! condition.widths.contains (1200.001f));
                expect (condition.heights.contains (700.0f) && condition.heights.contains (900.0f));
                expect (condition.scaleFactors.contains (1.0f)
                        && condition.scaleFactors.contains (2.0f));
            }
        }
        {
            auto document = layoutDocument (workspaceRoot ("order-base-"));
            auto broad = object();
            auto broadWhen = object();
            broadWhen.getDynamicObject()->setProperty ("maxWidth", 1200);
            broad.getDynamicObject()->setProperty ("when", broadWhen);
            broad.getDynamicObject()->setProperty ("root", workspaceRoot ("order-broad-"));
            auto narrow = object();
            auto narrowWhen = object();
            narrowWhen.getDynamicObject()->setProperty ("maxWidth", 1100);
            narrow.getDynamicObject()->setProperty ("when", narrowWhen);
            narrow.getDynamicObject()->setProperty ("root", workspaceRoot ("order-narrow-"));
            document.getDynamicObject()->setProperty ("breakpoints", array ({ broad, narrow }));
            SkinValidationReport report;
            expect (! compileLayout (document, SkinLayoutEntry::studio, report));
            expect (report.hasCode ("LAYOUT010"));
        }
        {
            auto document = layoutDocument (workspaceRoot ("complete-base-"));
            auto breakpoint = object();
            auto when = object();
            when.getDynamicObject()->setProperty ("maxWidth", 1000);
            auto incomplete = workspaceRoot ("incomplete-bp-");
            incomplete.getProperty ("children", {}).getArray()->remove (0);
            breakpoint.getDynamicObject()->setProperty ("when", when);
            breakpoint.getDynamicObject()->setProperty ("root", incomplete);
            document.getDynamicObject()->setProperty ("breakpoints", array ({ breakpoint }));
            SkinValidationReport report;
            expect (! compileLayout (document, SkinLayoutEntry::studio, report));
            expect (report.hasCode ("COMPONENT004"));
        }

        beginTest ("workspace conditions are disjoint and defaults follow the layout entry");
        for (const auto entry : { SkinLayoutEntry::studio, SkinLayoutEntry::listening,
                                  SkinLayoutEntry::effects, SkinLayoutEntry::settings })
        {
            auto document = layoutDocument (entryRoot (entry, "base-"));
            std::vector<juce::var> breakpoints;
            for (const auto* workspace : { "studio", "listening" })
            {
                auto condition = object();
                condition.getDynamicObject()->setProperty ("workspace", workspace);
                condition.getDynamicObject()->setProperty ("maxWidth", 1240);
                auto breakpoint = object();
                breakpoint.getDynamicObject()->setProperty ("when", condition);
                breakpoint.getDynamicObject()->setProperty ("root", entryRoot (entry, workspace));
                breakpoints.push_back (breakpoint);
            }
            document.getDynamicObject()->setProperty ("breakpoints", array (breakpoints));
            SkinValidationReport report;
            const auto compiled = compileLayout (document, entry, report);
            expect (compiled.has_value(), report.toText());
            if (compiled)
            {
                expect (compiled->defaultWorkspace == (entry == SkinLayoutEntry::studio
                    ? WorkspaceMode::studio : WorkspaceMode::listening));
                expect (compiled->breakpoints[0].workspace == WorkspaceMode::studio);
                expect (compiled->breakpoints[1].workspace == WorkspaceMode::listening);
            }
            auto broad = object();
            auto condition = object();
            condition.getDynamicObject()->setProperty ("maxWidth", 1200);
            broad.getDynamicObject()->setProperty ("when", condition);
            broad.getDynamicObject()->setProperty ("root", entryRoot (entry, "unreachable-"));
            breakpoints.push_back (broad);
            document.getDynamicObject()->setProperty ("breakpoints", array (breakpoints));
            SkinValidationReport coveredReport;
            expect (! compileLayout (document, entry, coveredReport));
            expect (coveredReport.hasCode ("LAYOUT010"), coveredReport.toText());

            breakpoints.erase (breakpoints.begin() + 1);
            document.getDynamicObject()->setProperty ("breakpoints", array (breakpoints));
            SkinValidationReport partialReport;
            expect (compileLayout (document, entry, partialReport).has_value(), partialReport.toText());
        }

        beginTest ("workspace values are validated and wildcard conditions shadow themed ranges");
        {
            auto document = layoutDocument (workspaceRoot ("base-"));
            auto themed = object();
            auto condition = object();
            condition.getDynamicObject()->setProperty ("workspace", "effects");
            themed.getDynamicObject()->setProperty ("when", condition);
            themed.getDynamicObject()->setProperty ("root", workspaceRoot ("themed-"));
            document.getDynamicObject()->setProperty ("breakpoints", array ({ themed }));
            SkinValidationReport invalidReport;
            expect (! compileLayout (document, SkinLayoutEntry::listening, invalidReport));
            expect (invalidReport.hasCode ("SCHEMA003"), invalidReport.toText());
            condition.getDynamicObject()->setProperty ("workspace", "studio");
            condition.getDynamicObject()->setProperty ("maxWidth", 1100);
            auto broad = object();
            auto broadCondition = object();
            broadCondition.getDynamicObject()->setProperty ("maxWidth", 1200);
            broad.getDynamicObject()->setProperty ("when", broadCondition);
            broad.getDynamicObject()->setProperty ("root", workspaceRoot ("broad-"));
            document.getDynamicObject()->setProperty ("breakpoints", array ({ broad, themed }));
            SkinValidationReport coveredReport;
            expect (! compileLayout (document, SkinLayoutEntry::listening, coveredReport));
            expect (coveredReport.hasCode ("LAYOUT010"), coveredReport.toText());
        }

        beginTest ("ancillary styles are closed to supported targets and retain qualified names");
        {
            auto document = layoutDocument (workspaceRoot ("base-"));
            auto styles = object();
            styles.getDynamicObject()->setProperty ("popupMenu", "popupMenu.studio");
            styles.getDynamicObject()->setProperty ("tooltip", "tooltip.default");
            document.getDynamicObject()->setProperty ("ancillaryStyles", styles);
            SkinValidationReport report;
            const auto compiled = compileLayout (document, SkinLayoutEntry::studio, report);
            expect (compiled.has_value(), report.toText());
            if (compiled) expectEquals (compiled->ancillaryStyles.at ("popupMenu"), juce::String ("popupMenu.studio"));
            styles.getDynamicObject()->setProperty ("popupMenu", "tooltip.studio");
            SkinValidationReport targetReport;
            expect (! compileLayout (document, SkinLayoutEntry::studio, targetReport));
            expect (targetReport.hasCode ("LAYOUT013"), targetReport.toText());
            styles.getDynamicObject()->setProperty ("popupMenu", "popupMenu.studio");
            styles.getDynamicObject()->setProperty ("label", "label.default");
            SkinValidationReport unknownReport;
            expect (! compileLayout (document, SkinLayoutEntry::studio, unknownReport));
            expect (unknownReport.hasCode ("SCHEMA001"), unknownReport.toText());
        }

        beginTest ("smart playlist controls retain their style routes and reject direct layout placement");
        {
            const auto entry = SkinLayoutEntry::effects;
            auto document = layoutDocument (entryRoot (entry, "base-"));
            auto styles = object();
            styles.getDynamicObject()->setProperty ("smartPlaylistEditor", "smartPlaylistEditor.custom");
            document.getDynamicObject()->setProperty ("ancillaryStyles", styles);
            SkinValidationReport valid;
            const auto layout = compileLayout (document, entry, valid);
            expect (layout.has_value(), valid.toText());
            if (layout)
                expectEquals (layout->ancillaryStyles.at ("smartPlaylistEditor"),
                              juce::String ("smartPlaylistEditor.custom"));

            const auto ids = SkinSchemaRegistry::jsonSchema (SkinSchemaDocument::layout)["$defs"]["componentId"];
            for (const auto* id : { "library.smartPlaylistEditor", "library.smartPlaylistRules" })
            {
                const auto* descriptor = PlayerComponentCatalog::find (id);
                expect (descriptor != nullptr && ! descriptor->canPlaceInLayout());
                if (! descriptor) continue;
                const auto info = ids["x-runtimeComponents"][id];
                expectEquals (info["target"].toString(), descriptor->defaultRendererTarget);
                expectEquals (info["styleSource"].toString(), descriptor->runtimeStyleSource);

                auto branch = object(), condition = object();
                condition.getDynamicObject()->setProperty ("workspace", "studio");
                branch.getDynamicObject()->setProperty ("when", condition);
                auto root = entryRoot (entry, "themed-");
                auto placement = componentNode ("overlay", id, 500);
                placement.getDynamicObject()->setProperty ("visible", false);
                root["children"].getArray()->insert (0, placement);
                branch.getDynamicObject()->setProperty ("root", root);
                document.getDynamicObject()->setProperty ("breakpoints", array ({ branch }));
                SkinValidationReport invalid;
                expect (! compileLayout (document, entry, invalid));
                expect (invalid.hasCode ("LAYOUT020"), invalid.toText());
                if (! invalid.getDiagnostics().empty())
                {
                    const auto& error = invalid.getDiagnostics().front();
                    expectEquals (error.pointer, juce::String ("/breakpoints/0/root/children/0/component"));
                    expect (error.suggestion.contains (descriptor->runtimeStyleSource), invalid.toText());
                }
            }
        }

        beginTest ("workspace content accepts either queue or library and requires one visible alternative");
        for (const auto entry : { SkinLayoutEntry::studio, SkinLayoutEntry::listening })
        {
            for (const auto* id : { "queue.table", "library.tracks" })
            {
                auto root = workspaceRoot ("alternative-");
                directComponent (root, "queue.table")->getDynamicObject()->setProperty ("component", id);
                SkinValidationReport report;
                expect (compileLayout (layoutDocument (root), entry, report).has_value(), report.toText());
            }
            {
                auto root = workspaceRoot ("no-content-");
                root.getProperty ("children", {}).getArray()->remove (1);
                SkinValidationReport report;
                expect (! compileLayout (layoutDocument (root), entry, report));
                expect (report.hasCode ("COMPONENT004"), report.toText());
            }
            for (const auto* property : { "visible", "opacity", "width", "height" })
                for (const auto visibleAlternative : { false, true })
                {
                    auto root = workspaceRoot ("hidden-content-");
                    auto* queue = directComponent (root, "queue.table");
                    const auto hiddenValue = juce::String (property) == "visible"
                        ? juce::var (false) : juce::var (0);
                    queue->getDynamicObject()->setProperty (property, hiddenValue);
                    auto library = componentNode ("library-alternative", "library.tracks", 200);
                    if (! visibleAlternative)
                        library.getDynamicObject()->setProperty (property, hiddenValue);
                    root.getProperty ("children", {}).getArray()->add (library);
                    SkinValidationReport report;
                    const auto compiled = compileLayout (layoutDocument (root), entry, report);
                    expect (compiled.has_value() == visibleAlternative, report.toText());
                    if (! visibleAlternative) expect (report.hasCode ("LAYOUT011"), report.toText());
                }
        }

        beginTest ("enforces Component singletons, required visibility, targets and focus order");
        {
            auto root = workspaceRoot ("unknown-");
            if (auto* node = directComponent (root, "library.add"))
                node->getDynamicObject()->setProperty ("component", "unknown.component");
            SkinValidationReport report;
            expect (! compileLayout (layoutDocument (root), SkinLayoutEntry::studio, report));
            expect (report.hasCode ("SCHEMA003") || report.hasCode ("SCHEMA005")
                    || report.hasCode ("COMPONENT001"));
        }
        {
            auto root = workspaceRoot ("missing-");
            auto* children = root.getProperty ("children", {}).getArray();
            children->remove (0);
            SkinValidationReport report;
            expect (! compileLayout (layoutDocument (root), SkinLayoutEntry::studio, report));
            expect (report.hasCode ("COMPONENT004"));
        }
        {
            auto root = workspaceRoot ("duplicate-component-");
            root.getProperty ("children", {}).getArray()->add (
                componentNode ("second-add", "library.add", 999));
            SkinValidationReport report;
            expect (! compileLayout (layoutDocument (root), SkinLayoutEntry::studio, report));
            expect (report.hasCode ("COMPONENT003"));
        }
        {
            auto root = workspaceRoot ("hidden-");
            if (auto* node = directComponent (root, "library.add"))
                node->getDynamicObject()->setProperty ("visible", false);
            SkinValidationReport report;
            expect (! compileLayout (layoutDocument (root), SkinLayoutEntry::studio, report));
            expect (report.hasCode ("LAYOUT011"));
        }
        {
            auto root = workspaceRoot ("zero-");
            if (auto* node = directComponent (root, "library.add"))
                node->getDynamicObject()->setProperty ("width", 0);
            SkinValidationReport report;
            expect (! compileLayout (layoutDocument (root), SkinLayoutEntry::studio, report));
            expect (report.hasCode ("LAYOUT011"));
        }
        {
            auto root = workspaceRoot ("style-");
            if (auto* node = directComponent (root, "library.add"))
                node->getDynamicObject()->setProperty ("style", "label.default");
            SkinValidationReport report;
            expect (! compileLayout (layoutDocument (root), SkinLayoutEntry::studio, report));
            expect (report.hasCode ("LAYOUT013"));
        }
        {
            auto root = workspaceRoot ("presentation-");
            if (auto* node = directComponent (root, "transport.seek"))
                node->getDynamicObject()->setProperty ("presentation", "rotary");
            SkinValidationReport report;
            expect (! compileLayout (layoutDocument (root), SkinLayoutEntry::studio, report));
            expect (report.hasCode ("LAYOUT014"));
        }
        {
            auto root = workspaceRoot ("missing-focus-");
            if (auto* node = directComponent (root, "library.add"))
                node->getDynamicObject()->removeProperty ("focusOrder");
            SkinValidationReport report;
            expect (! compileLayout (layoutDocument (root), SkinLayoutEntry::studio, report));
            expect (report.hasCode ("LAYOUT012"));
        }
        {
            auto root = workspaceRoot ("duplicate-focus-");
            auto* first = directComponent (root, "library.add");
            auto* second = directComponent (root, "queue.table");
            if (first && second)
                second->getDynamicObject()->setProperty (
                    "focusOrder", first->getProperty ("focusOrder", {}));
            SkinValidationReport report;
            expect (! compileLayout (layoutDocument (root), SkinLayoutEntry::studio, report));
            expect (report.hasCode ("LAYOUT012"));
        }

        beginTest ("schema rejects negative lengths and scroll objects with extra children");
        {
            auto root = workspaceRoot ("negative-");
            if (auto* node = directComponent (root, "library.add"))
                node->getDynamicObject()->setProperty ("width", -1);
            SkinValidationReport report;
            expect (! compileLayout (layoutDocument (root), SkinLayoutEntry::studio, report));
            expect (report.hasCode ("SCHEMA004") || report.hasCode ("SCHEMA005"));
        }
        {
            auto root = workspaceRoot ("scroll-shape-");
            auto scroll = object();
            scroll.getDynamicObject()->setProperty ("id", "bad-scroll");
            scroll.getDynamicObject()->setProperty ("type", "scroll");
            scroll.getDynamicObject()->setProperty ("direction", "vertical");
            scroll.getDynamicObject()->setProperty ("child", visualNode ("one-child"));
            scroll.getDynamicObject()->setProperty ("children", array ({ visualNode ("extra-child") }));
            root.getProperty ("children", {}).getArray()->add (scroll);
            SkinValidationReport report;
            expect (! compileLayout (layoutDocument (root), SkinLayoutEntry::studio, report));
            expect (report.hasCode ("SCHEMA001") || report.hasCode ("SCHEMA005"));
        }
    }
};

SkinLayoutCompilerTests skinLayoutCompilerTests;
} // namespace
