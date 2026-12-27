#include "fixtures/SkinTestControl.h"
#include "skin/PlayerComponentCatalog.h"
#include "skin/SkinComponentBindings.h"
#include "skin/SkinRenderDefinition.h"

#include <juce_gui_basics/juce_gui_basics.h>

#include <memory>
#include <set>

namespace
{
juce::StringArray exactIds()
{
    return {
        "app.brand.eyebrow", "app.brand.title", "app.deviceStatus", "app.status", "app.statusActions",
        "workspace.studio", "workspace.listening", "settings.open",
        "library.add", "library.open", "library.home", "library.globalSearch", "listeningProfile.open",
        "library.home.panel", "library.globalSearch.panel", "library.quickSearch.panel", "player.open", "library.back", "library.forward",
        "library.browsePlaylists", "library.browseAlbums", "library.browseArtists", "library.browseFolders",
        "library.browseSongs", "library.browseFavourites", "library.browseQueue",
        "library.online", "library.online.toolbar", "library.online.panel", "library.gridSearch", "library.overview.history", "library.grid", "library.detailCover", "library.description",
        "library.play", "library.shufflePlay", "library.search", "library.search.history", "library.collections", "library.actions", "library.newPlaylist",
        "library.title", "library.count", "library.empty", "library.emptyAction", "library.tracks",
        "queue.toggle", "queue.open", "queue.actions", "queue.radio", "library.changeArtwork", "queue.title", "queue.count", "queue.table", "queue.empty", "queue.browseLibrary",
        "queue.remove", "queue.clear", "queue.moveUp", "queue.moveDown",
        "artwork.cover", "artwork.ambience", "artwork.actions", "artwork.metadata", "nowPlaying.eyebrow", "nowPlaying.title",
        "nowPlaying.metadata", "nowPlaying.artist", "transport.title", "transport.artist", "transport.artwork",
        "nowPlaying.album", "nowPlaying.format", "nowPlaying.position", "nowPlaying.favourite", "library.breadcrumb", "lyrics.view", "lyrics.toggle", "lyrics.actions", "lyrics.follow",
        "player.fullscreen", "player.mini", "player.restore", "player.pin", "player.view.deck", "player.view.artwork", "player.view.lyrics", "player.view.visualizer", "visualizer.view",
        "visualizer.toolbar", "visualizer.unavailable",
        "player.appearance", "player.mini.expand", "player.mini.options", "transport.previous", "transport.playPause",
        "transport.next", "transport.systemPrevious", "transport.systemPlayPause", "transport.systemNext", "transport.systemSeek", "transport.systemTime", "transport.systemShuffle", "transport.systemRepeat",
        "transport.seek", "transport.liveLevel", "transport.time", "transport.liveStatus", "transport.liveOutput", "transport.liveSignal", "transport.shuffle",
        "transport.repeat", "transport.repeatCycle",
        "artwork.sourceStatus", "artwork.sourceBypass", "transport.sourceStatus", "transport.sourceBypass",
        "transport.volumeLabel", "transport.volumeValue",
        "transport.volume", "effects.open", "effects.close", "effects.browser.open", "effects.browser.close", "effects.summary",
        "effects.title", "listeningPreset.select", "listeningPreset.actions",
        "effects.preset.select", "effects.preset.actions", "effects.filterLabel", "effects.filter",
        "effects.typeFilter", "effects.manufacturerFilter", "effects.formatFilter", "effects.catalog", "effects.scope", "effects.scopeLabel",
        "effects.add", "effects.clearTails", "effects.bypassAll", "effects.compare.original", "effects.compare.processed",
        "effects.compare.match", "effects.compare.reset", "effects.compare.status", "effects.chain", "effects.empty", "effects.systemPlaybackNotice", "effects.outputLayout",
        "console.mixLabel", "console.monitorLabel", "console.monitoring", "console.views",
        "console.mixer", "console.inspector", "console.addChannel", "console.racksMenu", "effects.channelSelect",
        "output.stage", "output.unavailable", "output.mixer", "output.calibration", "output.title", "output.mode", "output.vuReference", "output.reset", "settings.appearance.heading", "settings.appearance.themeHeading", "settings.appearance.modeLabel", "settings.appearance.mode", "settings.appearance.collectionLayoutLabel", "settings.appearance.collectionLayout", "settings.appearance.languageLabel", "settings.appearance.language", "settings.appearance.accentLabel", "settings.appearance.accent", "settings.appearance.accentCustom",
        "settings.appearance.lyrics.heading", "settings.appearance.lyrics.fontLabel", "settings.appearance.lyrics.font",
        "settings.appearance.lyrics.textSizeLabel", "settings.appearance.lyrics.textSizeValue",
        "settings.appearance.lyrics.lineSpacingLabel", "settings.appearance.lyrics.lineSpacingValue",
        "settings.appearance.lyrics.textSize", "settings.appearance.lyrics.lineSpacing",
        "settings.appearance.lyrics.translation", "settings.appearance.lyrics.romanization",
        "settings.appearance.lyrics.reset", "settings.appearance.lyrics.preview",
        "settings.title", "settings.section.playback",
        "settings.section.lyrics",
        "settings.section.menuBar",
        "settings.section.shortcuts",
        "settings.section.about",
        "settings.playback.heading",
        "settings.lyrics.heading",
        "settings.shortcuts.heading",
        "settings.about.heading",
        "settings.playback.modeLabel",
        "settings.playback.mode",
        "settings.playback.overlapLabel",
        "settings.playback.overlap",
        "settings.playback.tempoLabel",
        "settings.playback.tempo",
        "settings.playback.status",
        "settings.desktop.lyricsHeading",
        "settings.desktop.visible",
        "settings.desktop.pinned",
        "settings.desktop.locked",
        "settings.desktop.clickThrough",
        "settings.desktop.fontLabel",
        "settings.desktop.font",
        "settings.desktop.preview",
        "settings.desktop.sizeLabel",
        "settings.desktop.size",
        "settings.desktop.lineSpacingLabel",
        "settings.desktop.lineSpacing",
        "settings.desktop.lineSpacingValue",
        "settings.desktop.reset",
        "settings.desktop.opacityLabel",
        "settings.desktop.opacity",
        "settings.desktop.linesLabel",
        "settings.desktop.lines",
        "settings.desktop.translation",
        "settings.desktop.romanization",
        "settings.menuBar.heading",
        "settings.menuBar.enabled",
        "settings.menuBar.captionLabel",
        "settings.menuBar.caption",
        "settings.menuBar.widthLabel",
        "settings.menuBar.width",
        "settings.menuBar.status",
        "settings.shortcuts.playPauseLabel",
        "settings.shortcuts.playPause",
        "settings.shortcuts.playPauseClear",
        "settings.shortcuts.previousLabel",
        "settings.shortcuts.previous",
        "settings.shortcuts.previousClear",
        "settings.shortcuts.nextLabel",
        "settings.shortcuts.next",
        "settings.shortcuts.nextClear",
        "settings.shortcuts.mainLabel",
        "settings.shortcuts.main",
        "settings.shortcuts.mainClear",
        "settings.shortcuts.lyricsLabel",
        "settings.shortcuts.lyrics",
        "settings.shortcuts.lyricsClear",
        "settings.shortcuts.defaults",
        "settings.shortcuts.status",
        "settings.about.version",
        "settings.about.weekly",
        "settings.about.check",
        "settings.about.status",
        "settings.about.notes",
        "settings.about.release",
        "settings.about.download",
        "settings.about.privacy",
        "settings.about.licences",
        "settings.playback.overlapValue",
        "settings.playback.tempoValue",
        "settings.desktop.sizeValue",
        "settings.desktop.opacityValue",
        "settings.menuBar.widthValue",
        "settings.shortcuts.playPauseValue",
        "settings.shortcuts.previousValue",
        "settings.shortcuts.nextValue",
        "settings.shortcuts.mainValue",
        "settings.shortcuts.lyricsValue",
        "settings.section.audio", "settings.section.calibration",
        "settings.section.loudness", "settings.section.music", "settings.section.sources", "settings.sources.panel", "settings.section.plugins", "settings.section.appearance", "settings.close", "settings.audio.heading", "settings.audio.playbackHeading", "settings.audio.outputHeading",
        "settings.audio.inputLabel", "settings.audio.input", "settings.audio.inputToggle", "settings.audio.inputStatus",
        "settings.audio.systemPlayback", "settings.audio.systemPlaybackDescription",
        "settings.audio.deviceLabel", "settings.audio.sampleRateLabel", "settings.audio.bufferSizeLabel", "settings.audio.channelLayoutLabel",
        "settings.loudness.heading", "settings.loudness.modeLabel",
        "settings.loudness.targetLabel", "settings.loudness.mode", "settings.loudness.target",
        "settings.loudness.preventClipping", "settings.loudness.analyze", "settings.loudness.cancel",
        "settings.loudness.status", "settings.calibration.title",
        "settings.audio.device", "settings.audio.deviceConfiguration",
        "settings.audio.sampleRate", "settings.audio.bufferSize",
        "settings.audio.channelLayout", "settings.audio.channelMap", "settings.audio.routing",
        "settings.plugins.formats", "settings.plugins.isolation", "settings.plugins.scanHeading", "settings.plugins.inventoryHeading", "settings.plugins.reconfigurationTransitionLabel", "settings.plugins.reconfigurationTransition",
        "settings.plugins.enableVst3", "settings.plugins.enableAu", "settings.plugins.filter",
        "settings.plugins.typeFilter", "settings.plugins.manufacturerFilter", "settings.plugins.formatFilter", "effects.browser.list", "settings.plugins.knownList",
        "settings.plugins.scanAll", "settings.plugins.scanFolder",
        "settings.plugins.cancel", "settings.plugins.scanStatus", "settings.plugins.progress",
        "settings.plugins.scanScope", "settings.plugins.defaultLocations", "settings.plugins.customDirectories", "settings.plugins.removeDirectory",
        "settings.skins.heading", "settings.skins.library", "settings.skins.import", "settings.skins.remove",
        "settings.skins.preview", "settings.skins.apply",
        "settings.skins.cancelPreview", "settings.skins.actions", "settings.skins.error", "settings.skins.reload",
        "settings.music.heading", "settings.music.directories", "settings.music.add",
        "settings.music.scan", "settings.music.cancel", "settings.music.remove",
        "settings.music.automatic", "settings.music.exclusions", "settings.music.status",
        "library.smartPlaylistEditor", "library.smartPlaylistRules"
    };
}

std::set<juce::String> requiredFor (SkinLayoutEntry entry)
{
    std::set<juce::String> result;
    for (const auto& descriptor : PlayerComponentCatalog::descriptors())
        if (descriptor.requiredIn.contains (entry))
            result.insert (descriptor.id);
    return result;
}

std::set<juce::String> setOf (std::initializer_list<const char*> values)
{
    std::set<juce::String> result;
    for (const auto* value : values) result.insert (value);
    return result;
}

std::map<juce::String, juce::String> slotsOf (juce::StringRef id)
{
    std::map<juce::String, juce::String> result;
    if (const auto* descriptor = PlayerComponentCatalog::find (juce::String (id)))
        for (const auto& slot : descriptor->slots)
            result.emplace (slot.name, slot.rendererTarget);
    return result;
}

class PlayerComponentCatalogTests final : public juce::UnitTest
{
public:
    PlayerComponentCatalogTests() : UnitTest ("PlayerComponentCatalog") {}

    void runTest() override
    {
        beginTest ("Lyrics appearance exposes compact selectors, absolute size controls and keyboard previews");
        {
            for (const auto* id : { "settings.appearance.lyrics.font", "settings.desktop.font" })
            {
                const auto* selector = PlayerComponentCatalog::find (id);
                expect (selector != nullptr);
                if (selector != nullptr)
                {
                    expect (selector->kind == SkinComponentKind::comboBox && selector->interactive);
                    expect (slotsOf (selector->id) == std::map<juce::String, juce::String> {
                        { "font.search", "textEditor" }, { "font.list", "table" }, { "font.surface", "surface" } });
                    expect (selector->dimensions.has_value());
                    if (selector->dimensions) expect (selector->dimensions->minimumWidth >= 180.0f);
                }
            }
            for (const auto* id : { "settings.appearance.lyrics.textSize", "settings.appearance.lyrics.lineSpacing",
                                    "settings.desktop.size", "settings.desktop.lineSpacing" })
                if (const auto* slider = PlayerComponentCatalog::find (id))
                {
                    expect (slider->kind == SkinComponentKind::linearSlider && slider->interactive);
                    expect (slider->dimensions && slider->dimensions->minimumWidth >= 180.0f
                        && slider->dimensions->minimumHeight >= 28.0f);
                }
                else expect (false, id);
            for (const auto* id : { "settings.appearance.lyrics.preview", "settings.desktop.preview" })
            {
                const auto* preview = PlayerComponentCatalog::find (id);
                expect (preview != nullptr && preview->kind == SkinComponentKind::lyrics && preview->interactive
                    && preview->requiredSettingsSection == SettingsSection::lyrics, id);
            }
        }

        beginTest ("freezes the exact Skin API 1 ID list and unique descriptor table");
        {
            const auto expected = exactIds();
            const auto& descriptors = PlayerComponentCatalog::descriptors();
            expectEquals (static_cast<int> (descriptors.size()), expected.size());
            std::set<juce::String> unique;
            for (int i = 0; i < expected.size() && i < static_cast<int> (descriptors.size()); ++i)
            {
                expectEquals (descriptors[static_cast<size_t> (i)].id, expected[i]);
                unique.insert (descriptors[static_cast<size_t> (i)].id);
                expect (PlayerComponentCatalog::find (expected[i]) != nullptr);
            }
            expectEquals (static_cast<int> (unique.size()), expected.size());
            expect (PlayerComponentCatalog::find ("unknown.component") == nullptr);
            expect (PlayerComponentCatalog::find ("effects.close") != nullptr);
            const auto* search = PlayerComponentCatalog::find ("library.search");
            expect (search != nullptr && search->kind == SkinComponentKind::textEditor
                    && search->defaultRendererTarget == "textEditor"
                    && search->interactive && search->requiredIn.empty());
        }

        beginTest ("freezes required sets for Studio, Listening, Effects and Settings");
        {
            const auto workspace = setOf ({
                "library.add", "queue.table", "transport.previous", "transport.playPause",
                "transport.next", "transport.seek", "transport.time", "transport.volume",
                "settings.open", "workspace.studio", "workspace.listening", "app.status"
            });
            expect (requiredFor (SkinLayoutEntry::studio) == workspace);
            expect (requiredFor (SkinLayoutEntry::listening) == workspace);
            expect (requiredFor (SkinLayoutEntry::effects) == setOf ({
                "effects.filter", "effects.catalog", "effects.add",
                "effects.chain"
            }));
            expect (requiredFor (SkinLayoutEntry::settings) == setOf ({
                "settings.audio.device", "settings.audio.sampleRate",
                "settings.audio.bufferSize", "settings.audio.channelLayout",
                "settings.plugins.scanAll", "settings.plugins.scanFolder",
                "settings.plugins.cancel", "settings.plugins.progress",
                "settings.skins.library", "settings.skins.import", "settings.skins.apply",
                "settings.skins.cancelPreview"
            }));
        }

        beginTest ("system media controls are optional versioned icon buttons with compact dimensions");
        for (const auto* id : { "transport.systemPrevious", "transport.systemPlayPause", "transport.systemNext" })
        {
            const auto* descriptor = PlayerComponentCatalog::find (id);
            expect (descriptor != nullptr);
            if (descriptor == nullptr) continue;
            expect (descriptor->kind == SkinComponentKind::textButton && descriptor->interactive);
            expect (descriptor->requiredIn.empty());
            expectEquals (descriptor->minimumAppVersion, juce::String ("0.12.0"));
            expect (descriptor->dimensions.has_value());
            if (descriptor->dimensions)
            {
                expectEquals (descriptor->dimensions->minimumWidth, 28.0f);
                expectEquals (descriptor->dimensions->minimumHeight, 28.0f);
                expectEquals (descriptor->dimensions->preferredWidth, 32.0f);
                expectEquals (descriptor->dimensions->preferredHeight, 32.0f);
            }
        }
        expect (slotsOf ("transport.systemPlayPause").contains ("icon.play"));
        expect (slotsOf ("transport.systemPlayPause").contains ("icon.pause"));

        beginTest ("VU reference is an optional discrete vertical slider");
        {
            const auto* control = PlayerComponentCatalog::find ("output.vuReference");
            expect (control && control->kind == SkinComponentKind::linearSlider && control->interactive
                && control->requiredIn.empty() && control->dimensions.has_value());
            if (control && control->dimensions)
            {
                expect (control->dimensions->minimumWidth == 36.0f && control->dimensions->minimumHeight == 100.0f);
                expect (control->minimumAppVersion == "0.13.0");
                expect (control->presentations.contains ("linearVertical")
                    && control->rendererTargetByPresentation.at ("linearVertical") == "linearSlider");
            }
            expect (slotsOf ("output.vuReference").empty());
        }

        beginTest ("system transport extensions preserve native control contracts");
        {
            const auto* seek = PlayerComponentCatalog::find ("transport.systemSeek");
            expect (seek && seek->kind == SkinComponentKind::linearSlider
                && seek->presentations.contains ("linearHorizontal") && seek->requiredIn.empty());
            const auto* time = PlayerComponentCatalog::find ("transport.systemTime");
            expect (time && time->kind == SkinComponentKind::label && time->presentations.contains ("split")
                && time->textAlignment == "center" && ! time->interactive && time->requiredIn.empty());
            const auto* shuffle = PlayerComponentCatalog::find ("transport.systemShuffle");
            expect (shuffle && shuffle->kind == SkinComponentKind::toggleButton && shuffle->requiredIn.empty());
            expect (slotsOf ("transport.systemRepeat").contains ("icon.repeat"));
            expect (slotsOf ("transport.systemRepeat").contains ("icon.repeatOne"));
            for (const auto* id : { "transport.systemSeek", "transport.systemTime", "transport.systemShuffle", "transport.systemRepeat" })
                expectEquals (PlayerComponentCatalog::find (id)->minimumAppVersion, juce::String ("0.12.0"));
        }

        beginTest ("maps default targets and the two volume presentations exactly");
        {
            const auto* time = PlayerComponentCatalog::find ("transport.time");
            expect (time != nullptr && time->presentations.contains ("split"));
            if (time != nullptr) expectEquals (time->rendererTargetByPresentation.at ("split"), juce::String ("label"));
            const auto* seek = PlayerComponentCatalog::find ("transport.seek");
            expect (seek != nullptr && seek->defaultRendererTarget == "linearSlider"
                    && seek->presentations == juce::StringArray ({ "linearHorizontal" }));
            const auto* volume = PlayerComponentCatalog::find ("transport.volume");
            expect (volume != nullptr && volume->defaultRendererTarget == "linearSlider");
            if (volume)
            {
                expect (volume->presentations
                        == juce::StringArray ({ "linearHorizontal", "rotary" }));
                expect (volume->rendererTargetByPresentation
                        == std::map<juce::String, juce::String> ({
                            { "linearHorizontal", "linearSlider" },
                            { "rotary", "rotarySlider" }
                        }));
            }
            const auto* lyrics = PlayerComponentCatalog::find ("lyrics.view");
            expect (lyrics != nullptr && lyrics->presentations == juce::StringArray ({ "document", "line" }));
            if (lyrics)
                expect (lyrics->rendererTargetByPresentation == std::map<juce::String, juce::String> ({
                    { "document", "lyrics" }, { "line", "lyrics" }
                }));
            const auto* queue = PlayerComponentCatalog::find ("queue.table");
            expect (queue != nullptr && queue->defaultRendererTarget == "table");
            const auto* outputMap = PlayerComponentCatalog::find (
                "settings.audio.channelMap");
            expect (outputMap != nullptr && ! outputMap->interactive,
                    "The legacy channel map retains its read-only interaction contract.");
        }

        beginTest ("library browsing is an optional workspace table alternative");
        {
            const auto* queue = PlayerComponentCatalog::find ("queue.table");
            const auto* library = PlayerComponentCatalog::find ("library.tracks");
            expect (queue != nullptr && library != nullptr);
            if (queue && library)
            {
                expect (queue->requiredAlternatives == juce::StringArray { "library.tracks" });
                expect (library->requiredIn == std::set<SkinLayoutEntry> { SkinLayoutEntry::collection });
                expect (library->kind == queue->kind && library->interactive);
                expectEquals (library->defaultRendererTarget, queue->defaultRendererTarget);
                expect (library->presentations == queue->presentations);
                expect (library->rendererTargetByPresentation == queue->rendererTargetByPresentation);
                auto expected = slotsOf (queue->id);
                expected.emplace ("thumbnail.placeholder", "surface");
                expect (slotsOf (library->id) == expected);
            }
            for (const auto entry : { SkinLayoutEntry::studio, SkinLayoutEntry::listening })
            {
                expect (PlayerComponentCatalog::isRequired ("queue.table", entry));
                expect (PlayerComponentCatalog::isRequired ("library.tracks", entry));
                expect (! PlayerComponentCatalog::isRequired ("library.collections", entry));
            }
            expect (! PlayerComponentCatalog::isRequired ("library.tracks", SkinLayoutEntry::settings));
            for (const auto& [id, kind] : std::map<juce::String, SkinComponentKind> {
                     { "library.collections", SkinComponentKind::comboBox },
                     { "library.newPlaylist", SkinComponentKind::textButton },
                     { "library.actions", SkinComponentKind::textButton } })
            {
                const auto* descriptor = PlayerComponentCatalog::find (id);
                expect (descriptor != nullptr && descriptor->kind == kind
                        && descriptor->interactive && descriptor->requiredIn.empty(), id);
            }
        }

        beginTest ("optional library pages share navigation and playback requirements");
        {
            auto required = setOf ({
                "library.open", "player.open", "transport.previous", "transport.playPause",
                "transport.next", "transport.seek", "transport.time", "transport.volume",
                "settings.open", "app.status"
            });
            auto overview = required;
            overview.insert ("library.grid");
            expect (requiredFor (SkinLayoutEntry::library) == overview);
            auto detail = required;
            detail.insert ("library.tracks");
            detail.insert ("library.back");
            expect (requiredFor (SkinLayoutEntry::collection) == detail);
            for (const auto entry : { SkinLayoutEntry::immersive, SkinLayoutEntry::mini })
                expect (requiredFor (entry) == setOf ({ "app.status", "player.restore", "transport.previous",
                                                       "transport.playPause", "transport.next" }));
            expect (requiredSkinLayoutEntries() == std::set<SkinLayoutEntry> {
                SkinLayoutEntry::studio, SkinLayoutEntry::listening, SkinLayoutEntry::effects, SkinLayoutEntry::settings
            });
            for (const auto& entryName : skinLayoutEntryNames())
            {
                const auto entry = skinLayoutEntryFromName (entryName);
                expect (entry.has_value());
                if (entry) expectEquals (skinLayoutEntryName (*entry), entryName);
            }
            expect (! skinLayoutEntryFromName ("unknown"));
            expect (slotsOf ("library.grid") == std::map<juce::String, juce::String> {
                { "card.surface", "surface" }, { "card.cover", "artwork" },
                { "card.title", "label" }, { "card.summary", "label" }, { "card.date", "label" }
            });
            expect (slotsOf ("library.detailCover") == std::map<juce::String, juce::String> {
                { "frame.background", "surface" }, { "frame.overlay", "surface" } });
        }

        beginTest ("freezes semantic alignment for every label component");
        {
            const std::map<juce::String, juce::String> nonLeftAlignments {
                { "settings.shortcuts.playPauseValue", "right" },
                { "settings.shortcuts.previousValue", "right" },
                { "settings.shortcuts.nextValue", "right" },
                { "settings.shortcuts.mainValue", "right" },
                { "settings.shortcuts.lyricsValue", "right" },
                { "settings.playback.overlapValue", "right" },
                { "settings.playback.tempoValue", "right" },
                { "settings.desktop.sizeValue", "right" },
                { "settings.desktop.lineSpacingValue", "right" },
                { "settings.desktop.opacityValue", "right" },
                { "settings.menuBar.widthValue", "right" },
                { "queue.count", "right" },
                { "library.count", "right" },
                { "app.deviceStatus", "right" },
                { "transport.volumeLabel", "right" },
                { "transport.volumeValue", "right" },
                { "settings.appearance.lyrics.textSizeValue", "right" },
                { "settings.appearance.lyrics.lineSpacingValue", "right" },
                { "transport.time", "center" }, { "transport.systemTime", "center" }, { "transport.liveStatus", "center" },
                { "queue.empty", "center" },
                { "library.empty", "center" },
                { "artwork.metadata", "center" },
                { "effects.empty", "center" }, { "effects.systemPlaybackNotice", "center" },
                { "visualizer.unavailable", "center" }, { "output.unavailable", "center" }
            };
            for (const auto& descriptor : PlayerComponentCatalog::descriptors())
            {
                if (descriptor.kind != SkinComponentKind::label) continue;
                const auto expected = nonLeftAlignments.find (descriptor.id);
                expectEquals (descriptor.textAlignment,
                              expected == nonLeftAlignments.end()
                                  ? juce::String ("left") : expected->second,
                              descriptor.id);
            }
        }

        beginTest ("freezes semantic icons for universally recognisable actions");
        {
            const std::map<juce::String, juce::String> expectedIcons {
                { "app.statusActions", "close" },
                { "library.overview.history", "history" },
                { "library.search.history", "history" },
                { "settings.shortcuts.playPause", "edit" },
                { "settings.shortcuts.previous", "edit" },
                { "settings.shortcuts.next", "edit" },
                { "settings.shortcuts.main", "edit" },
                { "settings.shortcuts.lyrics", "edit" },
                { "settings.shortcuts.playPauseClear", "close" },
                { "settings.shortcuts.previousClear", "close" },
                { "settings.shortcuts.nextClear", "close" },
                { "settings.shortcuts.mainClear", "close" },
                { "settings.shortcuts.lyricsClear", "close" },
                { "settings.shortcuts.defaults", "reload" },
                { "settings.about.check", "reload" },
                { "settings.about.release", "externalLink" },
                { "settings.about.download", "import" },
                { "settings.appearance.lyrics.reset", "reload" },
                { "settings.desktop.reset", "reload" },
                { "settings.open", "settings" }, { "library.add", "add" }, { "library.online", "globe" },
                { "library.home", "home" }, { "library.globalSearch", "search" }, { "listeningProfile.open", "headphones" },
                { "library.newPlaylist", "playlistAdd" },
                { "lyrics.toggle", "lyrics" }, { "lyrics.actions", "more" }, { "artwork.actions", "more" },
                { "player.fullscreen", "fullscreen" }, { "player.mini", "mini" },
                { "player.restore", "restore" }, { "player.pin", "pin" },
                { "player.mini.expand", "mini" }, { "player.mini.options", "more" }, { "effects.browser.open", "add" }, { "effects.browser.close", "close" },
                { "queue.toggle", "queue" }, { "queue.open", "queue" }, { "queue.remove", "remove" }, { "queue.moveUp", "moveUp" },
                { "queue.moveDown", "moveDown" },
                { "transport.systemPrevious", "previous" }, { "transport.systemPlayPause", "play" },
                { "transport.systemNext", "next" }, { "transport.systemRepeat", "repeat" },
                { "transport.previous", "previous" }, { "transport.repeatCycle", "repeat" },
                { "transport.playPause", "play" }, { "transport.next", "next" },
                { "effects.open", "effects" }, { "effects.close", "close" },
                { "effects.add", "add" }, { "console.addChannel", "add" }, { "settings.close", "close" },
                { "settings.audio.deviceConfiguration", "settings" },
                { "settings.music.add", "folderAdd" }, { "settings.music.scan", "scan" },
                { "settings.music.cancel", "stop" }, { "settings.music.remove", "folderRemove" },
                { "settings.plugins.scanAll", "scan" },
                { "settings.plugins.scanFolder", "folderAdd" },
                { "settings.plugins.cancel", "stop" },
                { "settings.plugins.removeDirectory", "folderRemove" },
                { "settings.skins.import", "import" },
                { "settings.skins.remove", "remove" },
                { "settings.skins.preview", "preview" },
                { "settings.skins.actions", "more" }, { "settings.skins.reload", "reload" }
            };
            const juce::StringArray leadingIcons { "library.home", "library.globalSearch", "listeningProfile.open", "library.online", "settings.skins.reload", "console.addChannel" };
            for (const auto& descriptor : PlayerComponentCatalog::descriptors())
            {
                const auto expected = expectedIcons.find (descriptor.id);
                expectEquals (descriptor.iconName,
                              expected == expectedIcons.end()
                                  ? juce::String() : expected->second,
                              descriptor.id);
                if (expected != expectedIcons.end())
                {
                    const auto expectedPresentation = leadingIcons.contains (descriptor.id)
                        ? juce::String ("leading") : juce::String ("only");
                    expectEquals (descriptor.iconPresentation,
                                  expectedPresentation, descriptor.id);
                    expect (skinCompileSvgPathData (
                                PlayerComponentCatalog::fallbackIconPathData (
                                    descriptor.iconName)).has_value(),
                            descriptor.iconName);
                    expect (PlayerComponentCatalog::fallbackIconPath (
                                descriptor.iconName) != nullptr,
                            descriptor.iconName);
                }
            }
        }

        beginTest ("freezes every composite slot name and target type");
        expect (slotsOf ("queue.table") == std::map<juce::String, juce::String> ({
            { "header.surface", "surface" }, { "header.text", "label" },
            { "row.surface", "surface" }, { "cell.title", "label" },
            { "cell.location", "label" }, { "cell.duration", "label" },
            { "cell.artist", "label" }, { "cell.album", "label" }, { "cell.index", "label" }
        }));
        expect (slotsOf ("lyrics.view") == std::map<juce::String, juce::String> ({
            { "line.text", "label" }, { "line.romanization", "label" }, { "line.translation", "label" },
            { "empty.title", "label" }, { "empty.detail", "label" }
        }));
        auto artwork = slotsOf ("library.detailCover");
        artwork.emplace ("vinyl.readout", "label");
        for (const auto* name : { "vinyl.labelRim", "vinyl.armBase", "vinyl.lampGlow",
                                 "vinyl.plinth", "vinyl.record", "vinyl.arm", "vinyl.spindle", "vinyl.control",
                                 "tape.body", "tape.panel", "tape.reel", "tape.hub", "tape.head", "tape.display",
                                 "tape.control", "tape.indicator" })
            artwork.emplace (name, "surface");
        expect (slotsOf ("artwork.cover") == artwork);
        expect (slotsOf ("effects.chain") == std::map<juce::String, juce::String> ({
            { "slot.surface", "surface" }, { "slot.name", "label" },
            { "slot.bypass", "textButton" }, { "slot.editor", "textButton" },
            { "slot.expand", "textButton" },
            { "slot.remove", "textButton" }, { "slot.scope", "textButton" }, { "slot.dragIndicator", "surface" },
            { "chain.add", "textButton" }, { "editor.background", "surface" }
        }));
        expect (slotsOf ("output.mixer") == std::map<juce::String, juce::String> ({
            { "row.surface", "surface" }, { "row.source", "label" },
            { "row.destination", "label" }, { "row.peak", "label" },
            { "row.gain", "linearSlider" }, { "row.mute", "toggleButton" },
            { "row.solo", "toggleButton" }, { "row.meter", "progressBar" }, { "row.editStrip", "textButton" },
            { "panel.strip", "outputCalibration" }, { "panel.closeStrip", "textButton" },
            { "panel.heading", "label" }
        }));
        expect (slotsOf ("settings.audio.channelMap")
                == std::map<juce::String, juce::String> ({
                    { "row.surface", "surface" }, { "row.source", "label" },
                    { "row.destination", "label" }, { "header.label", "label" }, { "empty.message", "label" }
                }));
        expect (slotsOf ("settings.audio.routing")
                == std::map<juce::String, juce::String> ({
                    { "row.surface", "surface" }, { "row.source", "label" },
                    { "row.destination", "label" }, { "row.output", "comboBox" },
                    { "header.label", "label" }, { "empty.message", "label" }
                }));
        expect (slotsOf ("settings.plugins.knownList")
                == std::map<juce::String, juce::String> ({
                    { "row.surface", "surface" }, { "row.name", "label" },
                    { "row.manufacturer", "label" }, { "row.format", "label" },
                    { "row.status", "label" }, { "header.label", "label" }, { "empty.message", "label" }
                }));
        expect (slotsOf ("settings.skins.library")
                == std::map<juce::String, juce::String> ({
                    { "row.surface", "surface" }, { "row.name", "label" },
                    { "row.author", "label" }, { "row.version", "label" },
                    { "row.status", "label" }, { "empty.message", "label" }
                }));

        beginTest ("runtime bindings reject unknown, duplicate and JUCE type mismatches");
        {
            SkinComponentBindings bindings;
            juce::Label label;
            SkinValidationReport report;
            expect (! bindings.bind ("unknown.component", label, report));
            expect (report.hasCode ("COMPONENT001"));
        }
        {
            SkinComponentBindings bindings;
            juce::TextButton first, second;
            SkinValidationReport report;
            expect (bindings.bind ("library.add", first, report));
            expectEquals (first.getProperties()[SkinComponentBindings::iconNameProperty]
                              .toString(),
                          juce::String ("add"));
            expect (! bindings.bind ("library.add", second, report));
            expect (report.hasCode ("COMPONENT007"));
        }
        {
            SkinComponentBindings bindings;
            juce::Label wrong;
            SkinValidationReport report;
            expect (! bindings.bind ("library.add", wrong, report));
            expect (report.hasCode ("COMPONENT007"));
        }

        beginTest ("accepts one matching runtime binding for every descriptor");
        {
            SkinComponentBindings bindings;
            SkinValidationReport report;
            std::vector<std::unique_ptr<juce::Component>> components;
            double progress = 0.0;
            for (const auto& descriptor : PlayerComponentCatalog::descriptors())
            {
                auto component = makeSkinTestControl (descriptor.kind, progress);
                expect (component != nullptr);
                if (component)
                {
                    expect (bindings.bind (descriptor.id, *component, report),
                            descriptor.id + " " + report.toText());
                    components.push_back (std::move (component));
                }
            }
            expectEquals (bindings.ids().size(),
                          static_cast<int> (PlayerComponentCatalog::descriptors().size()));
            for (const auto& descriptor : PlayerComponentCatalog::descriptors())
                expect (bindings.find (descriptor.id) != nullptr);
        }
    }
};

PlayerComponentCatalogTests playerComponentCatalogTests;
} // namespace
