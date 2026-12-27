#include "fixtures/LibraryAudioBackend.h"
#include "skin/PlayerComponentCatalog.h"
#include "skin/SkinBuiltInPackages.h"
#include "skin/SkinCompiler.h"
#include "ui/LibraryMetadataEditor.h"
#include "ui/MusicLibraryPanel.h"
#include "ui/PlaylistImportReview.h"
#include "ui/SkinTableListBox.h"
#include "ui/SmartPlaylistEditor.h"
#include "ui/SourceItemTable.h"

#include <juce_gui_basics/juce_gui_basics.h>

namespace
{
class QueueRows final : public juce::TableListBoxModel
{
public:
    int getNumRows() override { return 12; }
    void paintRowBackground (juce::Graphics&, int, int, int, bool) override {}
    void paintCell (juce::Graphics&, int, int, int, int, bool) override {}
    void sortOrderChanged (int column, bool ascending) override { sorts.emplace_back (column, ascending); }
    std::vector<std::pair<int, bool>> sorts;
};

void configureQueue (SkinTableListBox& table, QueueRows& rows, bool giveBounds = true)
{
    table.setModel (&rows);
    table.setOutlineThickness (0);
    table.setRowHeight (32);
    table.setHeaderHeight (24);
    table.getHeader().addColumn ("Title", 1, 240, 80, -1);
    table.getHeader().addColumn ("Artist / album", 2, 360, 100, -1);
    table.getHeader().addColumn ("Duration", 3, 90, 40, 120);
    if (giveBounds) table.setBounds (0, 0, 640, 280);
}

void setQueuePresentation (SkinTableListBox& table, const juce::String& presentation)
{
    table.getProperties().set (JuceSkinAdapter::styleProperty,
                              presentation == "list" ? "table.listening" : "table.studio");
    table.setPresentation (presentation);
}

class SkinTableListBoxTests final : public juce::UnitTest
{
public:
    SkinTableListBoxTests() : UnitTest ("SkinTableListBox", "skin") {}

    void runTest() override
    {
        beginTest ("skin fixtures compile with table geometry");
        SkinValidationReport report;
        const auto foundationPackage = SkinBuiltInPackages::create (
            SkinBuiltInPackages::Package::foundation, report);
        const auto foundation = foundationPackage
            ? SkinCompiler::compile (*foundationPackage, {}, report) : nullptr;
        const auto package = SkinBuiltInPackages::create (
            SkinBuiltInPackages::Package::defaultSkin, report);
        const auto skin = package && foundation ? SkinCompiler::compile (*package, foundation, report) : nullptr;
        expect (skin != nullptr, report.toText());
        if (! skin) return;
        SkinRenderer renderer;
        JuceSkinAdapter adapter ([&] (const juce::Component&, SkinRenderTarget target, const juce::String& style)
        {
            return JuceSkinAdapter::RuntimeBinding { skin->resolveStyle (target, style), nullptr, nullptr, false };
        }, renderer);

        beginTest ("A selected source table detaches without calling its owner during teardown");
        {
            bool closing = false;
            int teardownCalls = 0, selectionChanges = 0;
            {
                SourceItemTable table (adapter, "Recording", "Connection", "Status");
                table.rowCount = [&]
                {
                    if (closing) ++teardownCalls;
                    return closing ? 0 : 20;
                };
                table.selectionChanged = [&]
                {
                    if (closing) ++teardownCalls;
                    else ++selectionChanges;
                };
                table.scrolled = [&] { if (closing) ++teardownCalls; };
                table.setBounds (0, 0, 480, 120);
                table.updateContent();
                table.selectRow (19);
                expectEquals (table.getSelectedRow(), 19);
                expect (selectionChanges > 0);
                // The parent may already have destroyed its row data and progress bar.
                closing = true;
            }
            expectEquals (teardownCalls, 0);
        }

        beginTest ("queue catalog exposes table and list presentations");
        {
            const auto* descriptor = PlayerComponentCatalog::find ("queue.table");
            expect (descriptor != nullptr);
            if (descriptor != nullptr)
                expect (descriptor->presentations == juce::StringArray ({ "table", "list" }));
        }

        beginTest ("list rows reserve a fixed duration column and fill the remaining visible width");
        {
            QueueRows rows;
            SkinTableListBox table;
            configureQueue (table, rows);
            table.setLookAndFeel (&adapter);
            table.selectRow (2);
            setQueuePresentation (table, "list");
            for (const auto width : { 320, 380, 440, 720 })
            {
                table.setSize (width, 280);
                const auto geometry = table.rowGeometry (table.getRowHeight());
                expectEquals (table.getRowHeight(), 56);
                expectEquals (table.getHeaderHeight(), 0);
                expectEquals (table.getHeader().getNumColumns (true), 2);
                expectEquals (table.getHeader().getColumnWidth (3), 56);
                expect (geometry.location.isEmpty());
                expectEquals (geometry.title.getX(), 0.0f);
                expectEquals (geometry.title.getRight(), geometry.duration.getX());
                expectEquals (geometry.duration.getRight(),
                              static_cast<float> (table.getVisibleContentWidth()));
                expectEquals (table.getRowPosition (2, true).getHeight(), 56);
                expectEquals (table.getSelectedRow(), 2);
            }
            table.setLookAndFeel (nullptr);
        }

        beginTest ("table rows expose three contiguous columns and retain the header");
        {
            QueueRows rows;
            SkinTableListBox table;
            configureQueue (table, rows);
            table.setLookAndFeel (&adapter);
            setQueuePresentation (table, "table");
            for (const auto width : { 420, 640, 900 })
            {
                table.setSize (width, 280);
                const auto geometry = table.rowGeometry (table.getRowHeight());
                expectEquals (table.getRowHeight(), 40);
                expectEquals (table.getHeaderHeight(), 28);
                expectEquals (table.getHeader().getNumColumns (true), 3);
                expectEquals (table.getHeader().getColumnWidth (3), 80);
                expectEquals (geometry.duration.getWidth(), 80.0f);
                expectEquals (geometry.title.getRight(), geometry.location.getX());
                expectEquals (geometry.location.getRight(), geometry.duration.getX());
                expectEquals (geometry.duration.getRight(),
                              static_cast<float> (table.getVisibleContentWidth()));
                expectEquals (table.getRowPosition (2, true).getHeight(), 40);
            }
            table.setLookAndFeel (nullptr);
        }

        beginTest ("table profile initializes after empty bounds and survives uncustomized restores");
        {
            QueueRows rows;
            SkinTableListBox table;
            configureQueue (table, rows, false);
            table.setLookAndFeel (&adapter);
            setQueuePresentation (table, "table");
            for (const auto width : { 640, 520, 720 })
            {
                table.setSize (width, 280);
                expectEquals (table.getHeader().getColumnWidth (3), 80);
                const auto geometry = table.rowGeometry (table.getRowHeight());
                expectEquals (geometry.duration.getWidth(), 80.0f);
                expectEquals (geometry.duration.getRight(), static_cast<float> (table.getVisibleContentWidth()));
                table.resetPresentation();
                table.setBounds ({});
                setQueuePresentation (table, "table");
            }
            table.setLookAndFeel (nullptr);
        }

        beginTest ("changing language in a skinned list also updates the restored heading");
        {
            QueueRows rows;
            SkinTableListBox table;
            configureQueue (table, rows);
            table.setLookAndFeel (&adapter);
            setQueuePresentation (table, "list");
            table.setMetadataHeading ("Artist / Album (updated)");
            setQueuePresentation (table, "table");
            table.resetPresentation();
            expectEquals (table.getHeader().getColumnName (2), juce::String ("Artist / Album (updated)"));
            table.setLookAndFeel (nullptr);
        }

        beginTest ("explicit narrow duration width survives zero bounds and list transitions");
        {
            QueueRows rows;
            SkinTableListBox table;
            configureQueue (table, rows);
            table.setLookAndFeel (&adapter);
            setQueuePresentation (table, "table");
            table.getHeader().setColumnWidth (3, 40);
            table.resetPresentation();
            table.setBounds ({});
            setQueuePresentation (table, "table");
            table.setSize (520, 280);
            expectEquals (table.getHeader().getColumnWidth (3), 40);
            setQueuePresentation (table, "list");
            expectEquals (table.getHeader().getColumnWidth (3), 56);
            setQueuePresentation (table, "table");
            expectEquals (table.getHeader().getColumnWidth (3), 40);
            table.setLookAndFeel (nullptr);
        }

        beginTest ("switching back to table preserves user column order and widths");
        {
            QueueRows rows;
            SkinTableListBox table;
            configureQueue (table, rows);
            table.setLookAndFeel (&adapter);
            setQueuePresentation (table, "table");
            auto& header = table.getHeader();
            header.setColumnWidth (1, 220);
            header.setColumnWidth (3, 88);
            header.setColumnWidth (2, table.getVisibleContentWidth() - 220 - 88);
            header.moveColumn (3, 0);
            header.setSortColumnId (3, false);
            const auto customised = header.toString();
            setQueuePresentation (table, "list");
            setQueuePresentation (table, "list");
            setQueuePresentation (table, "table");
            expectEquals (header.toString(), customised);
            setQueuePresentation (table, "table");
            expectEquals (header.toString(), customised);
            table.setLookAndFeel (nullptr);
        }

        beginTest ("wide collections split metadata and compact skins retain the combined cell");
        for (const auto* theme : { "studioCollection", "listeningCollection" })
        {
            QueueRows rows;
            SkinTableListBox table;
            configureQueue (table, rows);
            table.getHeader().addColumn ("Album", 4, 220, 80, -1);
            table.setLookAndFeel (&adapter);
            table.getProperties().set (JuceSkinAdapter::styleProperty, "table." + juce::String (theme));
            table.setPresentation ("table");
            for (const auto width : { 640, 940, 1180 })
            {
                table.setSize (width, 280);
                const auto cells = table.rowGeometry (table.getRowHeight());
                expectEquals (table.getHeader().getNumColumns (true), 4);
                expectEquals (table.getHeader().getColumnName (2), juce::String ("Artist"));
                expect (cells.location.isEmpty());
                expectWithinAbsoluteError (cells.title.getRight(), cells.artist.getX(), 1.0f);
                expectWithinAbsoluteError (cells.artist.getRight(), cells.album.getX(), 1.0f);
                expectWithinAbsoluteError (cells.album.getRight(), cells.duration.getX(), 1.0f);
                expectWithinAbsoluteError (cells.duration.getRight(), static_cast<float> (table.getVisibleContentWidth()), 1.0f);
            }
            setQueuePresentation (table, "list");
            expectEquals (table.getHeader().getNumColumns (true), 2);
            setQueuePresentation (table, "table");
            expectEquals (table.getHeader().getNumColumns (true), 3);
            const auto cells = table.rowGeometry (table.getRowHeight());
            expect (! cells.location.isEmpty());
            expect (cells.artist.isEmpty() && cells.album.isEmpty());
            table.setLookAndFeel (nullptr);
        }

        beginTest ("Table profiles retain deliberate widths, order and visibility independently");
        {
            QueueRows rows;
            SkinTableListBox table;
            configureQueue (table, rows);
            auto& header = table.getHeader();
            header.addColumn ("Album", 4, 220, 80, -1);
            header.addColumn ("#", 5, 40, 32, 80, 0);
            table.setLookAndFeel (&adapter);
            const auto collection = [&]
            {
                table.getProperties().set (JuceSkinAdapter::styleProperty, "table.studioCollection");
                table.setPresentation ("table");
            };
            collection();
            header.setColumnWidth (3, 95);
            header.setColumnVisible (4, false);
            header.moveColumn (3, 1);
            header.setSortColumnId (2, false);
            juce::MessageManager::getInstance()->runDispatchLoopUntil (10);
            table.resized();
            const auto customised = header.toString();
            const auto width = table.getWidth();
            table.setSize (410, 280);
            setQueuePresentation (table, "list");
            setQueuePresentation (table, "table");
            expectEquals (header.getColumnWidth (3), 80);
            expect (! table.rowGeometry (table.getRowHeight()).location.isEmpty());
            table.setSize (width, 280);
            collection();
            expectEquals (header.toString(), customised);
            const auto cells = table.rowGeometry (table.getRowHeight());
            expect (cells.album.isEmpty() && cells.location.isEmpty());
            expectEquals (header.getColumnIdAtX (juce::roundToInt (cells.duration.getCentreX())), 3);
            expectEquals (header.getTotalWidth(), table.getVisibleContentWidth());
            setQueuePresentation (table, "table");
            header.columnClicked (1, {});
            juce::MessageManager::getInstance()->runDispatchLoopUntil (10);
            collection();
            juce::MessageManager::getInstance()->runDispatchLoopUntil (10);
            expect (rows.sorts == std::vector<std::pair<int, bool>> { { 2, false }, { 1, true } });
            expectEquals (header.getSortColumnId(), 1);
            expect (header.isSortedForwards());
            table.setLookAndFeel (nullptr);
        }

        beginTest ("Only user sorting changes a saved playlist across breakpoints, lists and layout resets");
        {
            const auto root = juce::File::getSpecialLocation (juce::File::tempDirectory)
                .getChildFile ("moonwake-table-" + juce::Uuid().toString());
            expect (root.createDirectory().wasOk());
            juce::ScopeGuard cleanup ([&] { root.deleteRecursively(); });
            PlayerController player (std::make_unique<LibraryAudioBackend>(), {}, root.getChildFile ("artwork"),
                                     root.getChildFile ("cache"), MusicSourceStore (root.getChildFile ("sources.xml")));
            const auto playlist = player.createSavedPlaylist ("Concerts");
            const auto collection = "playlist:" + playlist;
            std::vector<TrackMetadataResult> songs;
            for (const auto& [title, album] : { std::pair { "Alpha", "B" }, { "Bravo", "C" }, { "Charlie", "A" } })
            {
                auto& song = songs.emplace_back();
                song.ok = true;
                song.track.title = title;
                song.track.album = album;
                song.track.file = root.getChildFile (song.track.title + ".wav");
                song.track.fileIdentity = song.track.file.getFullPathName();
            }
            player.importPreparedTracks (std::move (songs), collection);
            const auto entries = [&] { return player.getLibrary().getPlaylist (playlist)->entries; };
            const auto initial = entries();
            expectEquals (static_cast<int> (initial.size()), 3);
            if (initial.size() != 3) return;

            auto style = *skin->resolveStyle (SkinRenderTarget::table, "table.studio");
            const auto& wide = skin->resolveStyle (SkinRenderTarget::table, "table.studioCollection")->renderer;
            style.renderer.rowLayout->breakpoints.push_back ({ 600.0f, {}, wide.rowLayout->base });
            JuceSkinAdapter responsive ([&] (const juce::Component&, SkinRenderTarget target, const juce::String& name)
            {
                return JuceSkinAdapter::RuntimeBinding { target == SkinRenderTarget::table && name == "table.studio"
                    ? &style : skin->resolveStyle (target, name) };
            }, renderer);
            MusicLibraryPanel panel (player, responsive);
            panel.selectCollection (collection);
            int changes = 0;
            panel.onChanged = [&] { ++changes; panel.refresh(); };
            auto& table = dynamic_cast<SkinTableListBox&> (panel.tableControl());
            table.setLookAndFeel (&responsive);
            auto& header = table.getHeader();
            const auto dispatch = [] { juce::MessageManager::getInstance()->runDispatchLoopUntil (10); };
            table.setSize (480, 280);
            setQueuePresentation (table, "table");
            expect (! header.isColumnVisible (4));
            table.setSize (800, 280);
            expect (header.isColumnVisible (4));
            header.columnClicked (4, {});
            dispatch();
            const std::vector<PlaylistEntry> ascending { initial[2], initial[0], initial[1] };
            expect (entries() == ascending);
            expectEquals (changes, 1);
            table.setSize (480, 280);
            dispatch();
            expect (! header.isColumnVisible (4));
            expectEquals (header.getSortColumnId(), 4);
            expect (entries() == ascending);
            expectEquals (changes, 1);

            // Deliver the second click after a layout change has hidden the sorted column.
            table.setSize (800, 280);
            header.columnClicked (4, {});
            table.setSize (480, 280);
            dispatch();
            const std::vector<PlaylistEntry> descending { initial[1], initial[0], initial[2] };
            expect (entries() == descending);
            expectEquals (changes, 2);
            const auto revision = player.getStateRevision();
            setQueuePresentation (table, "list");
            table.setSize (800, 280);
            setQueuePresentation (table, "table");
            dispatch();
            expectEquals (header.getSortColumnId(), 4);
            expect (! header.isSortedForwards());
            table.resetPresentation();
            dispatch();
            expectEquals (header.getSortColumnId(), 4);
            expect (! header.isSortedForwards());
            header.setSortColumnId (0, true);
            dispatch();
            expect (entries() == descending);
            expectEquals (changes, 2);
            expect (player.getStateRevision() == revision);
            table.setLookAndFeel (nullptr);
        }

        beginTest ("Online links, painted rows and native headers use the same adjusted cells");
        {
            auto style = *skin->resolveStyle (SkinRenderTarget::table, "table.studioCollection");
            auto& layout = style.renderer.rowLayout->base;
            layout.rowGap->value = SkinCompiledRenderValue (6.0);
            layout.slots.at ("cell.index").width.value = SkinCompiledRenderValue (52.0);
            layout.slots.at ("cell.duration").width.value = SkinCompiledRenderValue (96.0);
            auto& artist = layout.slots.at ("cell.artist");
            artist.y.value = SkinCompiledRenderValue (2.0);
            artist.height.value = SkinCompiledRenderValue (18.0);
            JuceSkinAdapter online ([&] (const juce::Component&, SkinRenderTarget target, const juce::String& name)
            {
                return JuceSkinAdapter::RuntimeBinding {
                    target == SkinRenderTarget::table ? &style
                    : target == SkinRenderTarget::surface ? nullptr : skin->resolveStyle (target, name) };
            }, renderer);
            SourceItemTable table (online, "Title", "Artist", "Time");
            auto& header = table.getHeader();
            header.addColumn ("Album", 4, 160, 70, -1);
            table.showPageRowNumbers();
            int count = 1;
            table.rowCount = [&] { return count; };
            table.row = [] (int) { return SourceItemTable::Row { "Track", "Quartet", "3:10", "Live", {} }; };
            table.isLink = [] (int, int column) { return column == 2; };
            int activated = 0;
            table.followLink = [&] (int, int, const juce::String&, juce::Point<int>) { ++activated; };
            table.setLookAndFeel (&online);
            table.setSize (740, 240);
            table.updateContent();
            expectEquals (header.getColumnWidth (3), 96);
            expectEquals (header.getColumnWidth (5), 52);
            expectEquals (table.getRowHeight(), 50);
            header.moveColumn (2, 1);
            count = 20;
            table.updateContent();
            expectEquals (header.getTotalWidth(), table.getVisibleContentWidth());
            const auto cells = table.rowGeometry (table.getRowHeight());
            const auto slot = cells.artist.toNearestInt();
            expectEquals (slot.getX(), header.getColumnWidth (5));
            expectEquals (slot.getY(), 2);
            expectEquals (slot.getHeight(), 18);
            expectEquals (cells.title.getHeight(), 44.0f);
            juce::Image image (juce::Image::ARGB, header.getTotalWidth(), table.getRowHeight(), true);
            juce::Graphics graphics (image);
            auto& model = *table.getTableListBoxModel();
            model.paintRowBackground (graphics, 0, image.getWidth(), image.getHeight(), false);
            juce::Rectangle<int> ink;
            for (int y = 0; y < image.getHeight(); ++y)
                for (int x = slot.getX(); x < slot.getRight(); ++x)
                    if (image.getPixelAt (x, y).getAlpha() > 0) ink = ink.getUnion ({ x, y, 1, 1 });
            expect (! ink.isEmpty() && slot.contains (ink));
            const auto click = [&] (juce::Point<int> point)
            {
                const auto now = juce::Time::getCurrentTime();
                const juce::MouseEvent event { juce::Desktop::getInstance().getMainMouseSource(), point.toFloat(),
                    juce::ModifierKeys::leftButtonModifier, 0, 0, 0, 0, 0, &table, &table, now, point.toFloat(), now, 1, false };
                model.cellClicked (0, header.getColumnIdAtX (point.x), event);
            };
            click (ink.getCentre());
            expectEquals (activated, 1);
            click (ink.getCentre().withY (table.getRowHeight() - 1));
            expectEquals (activated, 1);
            const auto original = header.toString();
            table.setAlbumTracks (true);
            expect (table.rowGeometry (table.getRowHeight()).album.isEmpty());
            expectEquals (header.getTotalWidth(), table.getVisibleContentWidth());
            table.setAlbumTracks (false);
            expectEquals (header.toString(), original);

            beginTest ("The index follows the skin while user widths survive resizes and column changes");
            header.setColumnWidth (3, 88);
            header.setColumnWidth (1, 250);
            header.setColumnWidth (2, 150);
            header.setColumnWidth (4, 100);
            auto& breakpoint = style.renderer.rowLayout->breakpoints.emplace_back();
            breakpoint.minWidth = 800.0f;
            auto& index = breakpoint.values.slots["cell.index"];
            index = layout.slots.at ("cell.index");
            index.width.value = SkinCompiledRenderValue (68.0);
            for (const auto width : { 960, 740, 920 })
            {
                table.setSize (width, 240);
                const auto indexWidth = width >= 800 ? 68 : 52;
                expectEquals (header.getColumnWidth (5), indexWidth);
                expectEquals (table.rowGeometry (table.getRowHeight()).index.getWidth(), static_cast<float> (indexWidth));
                expectEquals (header.getColumnWidth (3), 88);
                const auto remaining = table.getVisibleContentWidth() - indexWidth - 88;
                expectEquals (header.getColumnWidth (1), juce::roundToInt (remaining * 0.5));
                expectEquals (header.getTotalWidth(), table.getVisibleContentWidth());
                table.setAlbumTracks (true);
                table.setAlbumTracks (false);
                expectEquals (header.getColumnWidth (5), indexWidth);
                expectEquals (header.getColumnWidth (3), 88);
            }
            table.setLookAndFeel (nullptr);
        }

        beginTest ("skin row metrics determine native row stride and header height");
        {
            auto style = *skin->resolveStyle (SkinRenderTarget::table, "table.listening");
            expect (style.renderer.rowLayout.has_value());
            if (style.renderer.rowLayout)
            {
                style.renderer.rowLayout->base.rowHeight->value = SkinCompiledRenderValue (72.0);
                style.renderer.rowLayout->base.rowGap->value = SkinCompiledRenderValue (4.0);
                style.renderer.rowLayout->base.headerHeight->value = SkinCompiledRenderValue (18.0);
                JuceSkinAdapter customAdapter ([&] (const juce::Component&, SkinRenderTarget, const juce::String&)
                {
                    return JuceSkinAdapter::RuntimeBinding { &style, nullptr, nullptr, false };
                }, renderer);
                QueueRows rows;
                SkinTableListBox table;
                configureQueue (table, rows);
                table.setLookAndFeel (&customAdapter);
                setQueuePresentation (table, "list");
                expectEquals (table.getRowHeight(), 76);
                expectEquals (table.getHeaderHeight(), 18);
                const auto geometry = table.rowGeometry (table.getRowHeight());
                expectEquals (geometry.title.getHeight(), 72.0f);
                expectEquals (table.getRowPosition (1, true).getY()
                              - table.getRowPosition (0, true).getY(), 76);
                table.setLookAndFeel (nullptr);
            }
        }

        beginTest ("Metadata, import review and matching tracks independently opt into page styles");
        {
            const auto tint = [&] (SkinRenderTarget target, juce::Colour colour)
            {
                auto entry = *foundation->resolveStyle (target, {});
                entry.renderer.baseLayers.front().properties.at ("fill").value = SkinCompiledRenderValue (colour);
                return entry;
            };
            constexpr auto editorTarget = SkinRenderTarget::smartPlaylistEditor;
            auto primary = tint (editorTarget, juce::Colours::blue);
            const auto metadataStyle = tint (editorTarget, juce::Colours::lime);
            auto reviewStyle = tint (editorTarget, juce::Colours::red);
            auto matchesStyle = tint (SkinRenderTarget::table, juce::Colours::yellow);
            matchesStyle.renderer.rowLayout->base.rowHeight->value = SkinCompiledRenderValue (51.0);
            reviewStyle.slotStyles["editor.matches"] = "table.candidates";
            auto& frames = reviewStyle.renderer.rowLayout->base.slots;
            frames["editor.matches"] = frames.at ("editor.rules");
            frames["editor.matches"].width.value = SkinCompiledRenderValue (640.0);
            JuceSkinAdapter overlays ([&] (const juce::Component&, SkinRenderTarget target, const juce::String& name)
            {
                if (target == editorTarget)
                    return JuceSkinAdapter::RuntimeBinding { name == "smartPlaylistEditor.metadata" ? &metadataStyle
                        : name == "smartPlaylistEditor.review" ? &reviewStyle : &primary };
                if (target == SkinRenderTarget::table && name == "table.candidates")
                    return JuceSkinAdapter::RuntimeBinding { &matchesStyle };
                return JuceSkinAdapter::RuntimeBinding { foundation->resolveStyle (target, name) };
            }, renderer);
            const auto backdrop = [] (juce::Component& view)
            {
                juce::Image image (juce::Image::ARGB, 8, 8, true);
                juce::Graphics g (image);
                view.paint (g);
                return image.getPixelAt (3, 3);
            };
            juce::Component host;
            host.setLookAndFeel (&overlays);
            host.setSize (1040, 700);
            SmartPlaylistEditor playlist (overlays);
            playlist.setBounds (host.getLocalBounds());
            LibraryMetadataEditor metadata (overlays);
            host.addAndMakeVisible (metadata);
            for (const auto custom : { false, true, false })
            {
                if (custom)
                {
                    primary.slotStyles["editor.metadata"] = "smartPlaylistEditor.metadata";
                    primary.slotStyles["editor.importReview"] = "smartPlaylistEditor.review";
                }
                else
                {
                    primary.slotStyles.erase ("editor.metadata");
                    primary.slotStyles.erase ("editor.importReview");
                }
                metadata.parentSizeChanged();
                LibraryImportResult input;
                input.reviewRows.emplace_back();
                auto review = showPlaylistImportReview (host, overlays, std::move (input), [] (auto) {});
                expect (backdrop (playlist) == juce::Colours::blue);
                expect (backdrop (metadata) == (custom ? juce::Colours::lime : juce::Colours::blue));
                expect (backdrop (*review) == (custom ? juce::Colours::red : juce::Colours::blue));
                juce::ListBox* matches = nullptr;
                for (auto* child : review->getChildren())
                    if (auto* list = dynamic_cast<juce::ListBox*> (child)) matches = list;
                expect (matches != nullptr);
                if (matches)
                {
                    expectEquals (matches->getRowHeight(), custom ? 51 : 40);
                    expectEquals (matches->getWidth(), custom ? 640 : 792);
                    if (custom) expect (backdrop (*matches) == juce::Colours::yellow);
                }
                review->exitModalState (0);
            }
            host.setLookAndFeel (nullptr);
        }

        beginTest ("reset restores original third-party geometry and column state");
        for (const auto stretch : { false, true })
        {
            QueueRows rows;
            SkinTableListBox table;
            configureQueue (table, rows);
            auto& header = table.getHeader();
            header.setStretchToFitActive (false);
            table.setRowHeight (35);
            table.setHeaderHeight (21);
            header.setColumnWidth (1, 197);
            header.setColumnWidth (2, 243);
            header.setColumnWidth (3, 91);
            header.setColumnVisible (2, false);
            header.moveColumn (3, 0);
            header.setSortColumnId (1, false);
            header.setStretchToFitActive (stretch);
            const auto original = header.toString();
            table.setPresentation ("table");
            table.setPresentation ("list");
            table.setSize (400, 300);
            table.setPresentation ({});
            expectEquals (header.toString(), original);
            expectEquals (table.getRowHeight(), 35);
            expectEquals (table.getHeaderHeight(), 21);
            expect (header.isStretchToFitActive() == stretch);
            header.setStretchToFitActive (false);
            header.setColumnWidth (1, 213);
            table.resetPresentation();
            expectEquals (header.getColumnWidth (1), 213);
        }
    }
};

SkinTableListBoxTests skinTableListBoxTests;
} // namespace
