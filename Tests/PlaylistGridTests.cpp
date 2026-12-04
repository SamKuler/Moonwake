#include "ui/PlaylistGridComponent.h"
#include "ui/JuceSkinAdapter.h"
#include "skin/SkinRenderCompiler.h"
#include "skin/SkinSchemaValidator.h"
#include "fixtures/TestComponentPeer.h"

#include <juce_gui_basics/juce_gui_basics.h>

namespace
{
bool dispatchGridUntil (const std::function<bool()>& ready)
{
    const auto deadline = juce::Time::getMillisecondCounterHiRes() + 2000.0;
    while (! ready() && juce::Time::getMillisecondCounterHiRes() < deadline)
        if (! juce::MessageManager::getInstance()->runDispatchLoopUntil (10)) break;
    return ready();
}

std::optional<SkinRenderProgram> gridTestProgram (SkinValidationReport& report)
{
    const auto document = SkinSchemaValidator::validate (SkinSchemaDocument::render,
        juce::JSON::parse (R"json({
          "apiVersion": 1, "target": "playlistGrid",
          "layers": [{ "id": "body", "type": "rect", "frame": { "anchor": "bounds" }, "fill": "#00000000" }],
          "variants": { "focused": { "body.fill": "#FFFFFF20" } },
          "controlStyle": { "minItemWidth": 160, "itemGap": 16 },
          "rowLayout": {
            "rowHeight": { "$expr": "bounds.width + 72" },
            "slots": {
              "card.surface": { "x": 0, "y": 0, "width": { "$context": "bounds.width" }, "height": { "$context": "layout.rowHeight" } },
              "card.cover": { "x": 0, "y": 0, "width": { "$context": "bounds.width" }, "height": { "$context": "bounds.width" } },
              "card.title": { "x": 0, "y": { "$context": "bounds.width" }, "width": { "$context": "bounds.width" }, "height": 24 },
              "card.summary": { "x": 0, "y": { "$expr": "bounds.width + 24" }, "width": { "$context": "bounds.width" }, "height": 24 },
              "card.date": { "x": 0, "y": { "$expr": "bounds.width + 48" }, "width": { "$context": "bounds.width" }, "height": 24 }
            }
          }
        })json"), "grid-test.json", report);
    if (! document) return std::nullopt;
    return SkinRenderCompiler::compileProgram (*document, SkinTokenStore {}, report);
}

class PlaylistGridTests final : public juce::UnitTest
{
public:
    PlaylistGridTests() : UnitTest ("PlaylistGrid", "library") {}

    void runTest() override
    {
        beginTest ("collection covers use one image or four filled quadrants with bounded dimensions");
        const auto directory = juce::File (MOONWAKE_SOURCE_DIR).getChildFile ("build")
            .getNonexistentChildFile ("playlist-grid-tests", {});
        expect (directory.createDirectory());
        std::vector<juce::File> files;
        const std::vector<juce::Colour> colours {
            juce::Colours::red, juce::Colours::green, juce::Colours::blue, juce::Colours::yellow
        };
        for (const auto colour : colours)
        {
            const auto file = directory.getChildFile (juce::String (static_cast<int> (files.size())) + ".png");
            juce::Image image (juce::Image::ARGB, 128, 64, true);
            juce::Graphics (image).fillAll (colour);
            juce::FileOutputStream output (file);
            expect (output.openedOk());
            expect (juce::PNGImageFormat().writeImageToStream (image, output));
            output.flush();
            files.push_back (file);
        }
        expect (PlaylistGridComponent::buildCollectionCover ({}).isNull());
        expect (PlaylistGridComponent::buildCollectionCover ({ directory.getChildFile ("missing.png") }).isNull());
        const auto single = PlaylistGridComponent::buildCollectionCover ({ files[0], files[0] }, 64);
        expect (single.isValid());
        expectEquals (single.getWidth(), 64);
        expectEquals (single.getHeight(), 32);
        expect (single.getPixelAt (32, 16) == colours[0]);
        for (size_t count = 2; count <= 4; ++count)
        {
            const auto image = PlaylistGridComponent::buildCollectionCover (
                std::vector<juce::File> (files.begin(), files.begin() + static_cast<ptrdiff_t> (count)), 64);
            expectEquals (image.getWidth(), 64);
            expectEquals (image.getHeight(), 64);
            for (int index = 0; index < 4; ++index)
                expect (image.getPixelAt ((index % 2) * 32 + 16, (index / 2) * 32 + 16)
                        == colours[static_cast<size_t> (index) % count]);
        }

        beginTest ("grid uses skin card geometry and preserves scroll and card identity for unchanged collections");
        SkinValidationReport report;
        const auto program = gridTestProgram (report);
        expect (program.has_value(), report.toText());
        if (program)
        {
            SkinRenderStyleEntry entry;
            entry.renderer = *program;
            entry.slotStyles["card.cover"] = "artwork.card";
            SkinRenderer renderer;
            JuceSkinAdapter adapter ([&] (const juce::Component&, SkinRenderTarget target, const juce::String&)
            {
                return JuceSkinAdapter::RuntimeBinding { target == SkinRenderTarget::playlistGrid ? &entry : nullptr };
            }, renderer);
            PlaylistGridComponent grid;
            grid.setLookAndFeel (&adapter);
            grid.setVisible (true);
            grid.setBounds (0, 0, 640, 240);
            std::vector<LibraryCollectionSummary> collections;
            for (int i = 0; i < 8; ++i)
            {
                LibraryCollectionSummary collection;
                collection.id = "playlist:" + juce::String (i);
                collection.name = i == 0 ? "Evening Mix" : "Collection " + juce::String (i);
                collection.subtitle = i == 1 ? "Evening sessions" : "Archive";
                collections.push_back (collection);
            }
            grid.setCollections (collections, {});
            expectEquals (grid.visibleCollectionCount(), 8);
            auto* viewport = dynamic_cast<juce::Viewport*> (grid.getChildComponent (0));
            expect (viewport != nullptr);
            if (viewport != nullptr)
            {
                auto* content = viewport->getViewedComponent();
                auto* first = content->getChildComponent (0);
                auto* second = content->getChildComponent (1);
                expectEquals (first->getHeight(), first->getWidth() + 72);
                expectEquals (second->getX() - first->getRight(), 16);
                expect (first->getChildComponent (0)->getProperties()[JuceSkinAdapter::styleProperty]
                            .toString() == "artwork.card");
                viewport->setViewPosition (0, 300);
                const auto viewPosition = viewport->getViewPosition();
                grid.setCollections (collections, {});
                expect (content->getChildComponent (0) == first);
                expect (viewport->getViewPosition() == viewPosition);
                grid.setSize (360, 240);
                expect (content->getChildComponent (2)->getY() > content->getChildComponent (0)->getY());
            }

            beginTest ("collection cards do not show a tooltip over their cover or metadata");
            if (viewport != nullptr)
            {
                auto* card = viewport->getViewedComponent()->findChildWithID ("playlist:0");
                expect (card != nullptr);
                if (card != nullptr)
                {
                    const auto coverCentre = card->getChildComponent (0)->getBounds().getCentre();
                    const juce::Point<int> metadataCentre (coverCentre.x, card->getHeight() - 12);
                    for (const auto point : { coverCentre, metadataCentre })
                    {
                        auto* hovered = card->getComponentAt (point);
                        expect (hovered == card);
                        auto* tooltipClient = dynamic_cast<juce::TooltipClient*> (hovered);
                        expect (tooltipClient == nullptr || tooltipClient->getTooltip().isEmpty());
                    }
                }
            }

            beginTest ("query filters names and subtitles and a card dispatches its stable collection ID");
            grid.setQuery (" EVENING ");
            expectEquals (grid.visibleCollectionCount(), 2);
            if (viewport != nullptr)
            {
                auto* button = dynamic_cast<juce::Button*> (viewport->getViewedComponent()->getChildComponent (1));
                expect (button != nullptr);
                juce::String opened;
                grid.onOpenCollection = [&] (juce::String id) { opened = std::move (id); };
                if (button != nullptr)
                {
                    expect (static_cast<juce::Component*> (button)->keyPressed (juce::KeyPress (juce::KeyPress::returnKey)));
                    const auto deadline = juce::Time::getMillisecondCounterHiRes() + 1000;
                    while (opened.isEmpty() && juce::Time::getMillisecondCounterHiRes() < deadline)
                        if (! juce::MessageManager::getInstance()->runDispatchLoopUntil (10)) break;
                    expectEquals (opened, juce::String ("playlist:1"));
                }
            }
            grid.setQuery ("absent collection");
            expectEquals (grid.visibleCollectionCount(), 0);
            grid.setQuery ({});
            expectEquals (grid.visibleCollectionCount(), 8);

            beginTest ("large collections materialize a bounded window and keyboard navigation reaches unloaded cards");
            TestUiRoot host;
            host.setBounds (0, 0, 640, 400);
            host.addToDesktop (0);
            host.setVisible (true);
            host.addAndMakeVisible (grid);
            grid.setBounds (0, 0, 640, 240);
            for (int i = 8; i < 5000; ++i)
            {
                LibraryCollectionSummary collection;
                collection.id = "playlist:" + juce::String (i);
                collection.name = "Collection " + juce::String (i);
                collections.push_back (std::move (collection));
            }
            grid.setCollections (collections, {});
            expectEquals (grid.visibleCollectionCount(), 5000);
            if (viewport != nullptr)
            {
                auto* content = viewport->getViewedComponent();
                expect (content->getNumChildComponents() < 20, "Only visible rows and a small overscan window need controls.");
                auto* first = content->findChildWithID ("playlist:0");
                expect (first != nullptr);
                if (first != nullptr)
                {
                    first->grabKeyboardFocus();
                    for (int index = 1; index <= 40; ++index)
                    {
                        expect (host.getPeer()->handleKeyPress (juce::KeyPress (juce::KeyPress::rightKey)));
                        auto* focused = juce::Component::getCurrentlyFocusedComponent();
                        expect (focused != nullptr && focused->getComponentID() == "playlist:" + juce::String (index));
                        if (focused != nullptr)
                            expect (viewport->getViewArea().intersects (focused->getBounds()));
                        expect (content->getNumChildComponents() < 20);
                    }
                    const juce::Component::SafePointer<juce::Component> focusedCard (juce::Component::getCurrentlyFocusedComponent());
                    grid.setQuery ("Collection");
                    expect (focusedCard != nullptr && focusedCard->hasKeyboardFocus (true));
                    if (focusedCard != nullptr)
                        expectEquals (focusedCard->getComponentID(), juce::String ("playlist:40"));
                    collections[40].name = "Collection 40 Renamed";
                    grid.setCollections (collections, {});
                    expect (focusedCard != nullptr && focusedCard->hasKeyboardFocus (true));
                    if (focusedCard != nullptr)
                        expectEquals (focusedCard->getTitle(), collections[40].name);
                    juce::String opened;
                    grid.onOpenCollection = [&] (juce::String id) { opened = std::move (id); };
                    expect (host.getPeer()->handleKeyPress (juce::KeyPress (juce::KeyPress::returnKey)));
                    expect (dispatchGridUntil ([&] { return opened.isNotEmpty(); }));
                    expectEquals (opened, juce::String ("playlist:40"));
                    viewport->setViewPosition (0, content->getHeight());
                    expect (content->findChildWithID ("playlist:4999") != nullptr);
                    expect (focusedCard != nullptr && focusedCard->hasKeyboardFocus (true), "Scrolling preserves the focused collection identity.");
                    expect (content->getNumChildComponents() < 20);
                    expect (host.getPeer()->handleKeyPress (juce::KeyPress (juce::KeyPress::tabKey)));
                    auto* next = juce::Component::getCurrentlyFocusedComponent();
                    expect (next != nullptr && next->getComponentID() == "playlist:41");
                    expect (next != nullptr && viewport->getViewArea().intersects (next->getBounds()));
                    if (next != nullptr)
                    {
                        juce::String contextCollection;
                        grid.onContextMenu = [&] (juce::String id) { contextCollection = std::move (id); };
                        const auto point = host.getLocalPoint (next, juce::Point<int> (8, 8)).toFloat();
                        const auto time = juce::Time::currentTimeMillis();
                        host.getPeer()->handleMouseEvent (juce::MouseInputSource::InputSourceType::mouse, point, {}, 0, 0, time);
                        host.getPeer()->handleMouseEvent (juce::MouseInputSource::InputSourceType::mouse, point,
                            juce::ModifierKeys::rightButtonModifier, 0, 0, time + 1);
                        host.getPeer()->handleMouseEvent (juce::MouseInputSource::InputSourceType::mouse, point, {}, 0, 0, time + 2);
                        expectEquals (contextCollection, juce::String ("playlist:41"));
                        grid.onContextMenu = {};
                    }
                    expect (host.getPeer()->handleKeyPress (juce::KeyPress (juce::KeyPress::endKey)));
                    expectEquals (juce::Component::getCurrentlyFocusedComponent()->getComponentID(), juce::String ("playlist:4999"));
                    expect (host.getPeer()->handleKeyPress (juce::KeyPress (juce::KeyPress::homeKey)));
                    expectEquals (juce::Component::getCurrentlyFocusedComponent()->getComponentID(), juce::String ("playlist:1"));
                    viewport->setViewPosition (0, content->getHeight());
                    grid.setQuery ("absent collection");
                    expectEquals (content->getNumChildComponents(), 0);
                }
            }
            host.removeChildComponent (&grid);
            grid.setLookAndFeel (nullptr);

            beginTest ("layout reparenting retains covers while settled visibility and artwork changes invalidate them");
            {
                juce::Component firstParent, secondParent;
                firstParent.setVisible (true);
                secondParent.setVisible (true);
                juce::WaitableEvent releaseFirst;
                std::atomic<int> loads { 0 };
                PlaylistGridComponent retainedGrid ([&] (const std::vector<juce::File>& requested)
                {
                    if (++loads == 1) releaseFirst.wait (2000);
                    juce::Image result (juce::Image::ARGB, 16, 16, true);
                    juce::Graphics (result).fillAll (requested.front().getFileNameWithoutExtension() == "original"
                        ? juce::Colours::red : juce::Colours::blue);
                    return result;
                });
                retainedGrid.setLookAndFeel (&adapter);
                firstParent.addAndMakeVisible (retainedGrid);
                retainedGrid.setBounds (0, 0, 200, 240);
                LibraryCollectionSummary collection;
                collection.id = "retained";
                collection.name = "Retained collection";
                collection.artworkKeys.add ("original");
                const auto resolve = [&] (const juce::String& key) { return directory.getChildFile (key + ".png"); };
                retainedGrid.setCollections ({ collection }, resolve);
                expect (dispatchGridUntil ([&] { return loads.load() == 1; }));
                auto* retainedViewport = dynamic_cast<juce::Viewport*> (retainedGrid.getChildComponent (0));
                expect (retainedViewport != nullptr);
                if (retainedViewport != nullptr)
                {
                    const juce::Component::SafePointer<juce::Component> retainedCard (
                        retainedViewport->getViewedComponent()->findChildWithID (collection.id));
                    const auto reparent = [&] (juce::Component& destination)
                    {
                        retainedGrid.setVisible (false);
                        retainedGrid.getParentComponent()->removeChildComponent (&retainedGrid);
                        retainedGrid.setBounds ({});
                        destination.addAndMakeVisible (retainedGrid);
                        retainedGrid.setBounds (0, 0, 200, 240);
                    };
                    const auto drainUpdates = [&]
                    {
                        auto drained = std::make_shared<bool> (false);
                        juce::MessageManager::callAsync ([drained] { *drained = true; });
                        expect (dispatchGridUntil ([&] { return *drained; }));
                    };
                    const auto coverColour = [&]
                    {
                        if (retainedCard == nullptr) return juce::Colour {};
                        auto* cover = retainedCard->getChildComponent (0);
                        const auto image = cover->createComponentSnapshot (cover->getLocalBounds());
                        return image.getPixelAt (image.getWidth() / 2, image.getHeight() / 2);
                    };

                    reparent (secondParent);
                    drainUpdates();
                    releaseFirst.signal();
                    expect (dispatchGridUntil ([&] { return coverColour() == juce::Colours::red; }));
                    expectEquals (loads.load(), 1, "A temporary layout visibility change retains the pending cover request.");

                    reparent (firstParent);
                    expect (retainedCard != nullptr);
                    expect (coverColour() == juce::Colours::red, "Reparenting retains the decoded cover throughout layout.");
                    drainUpdates();
                    expectEquals (loads.load(), 1);

                    retainedGrid.setVisible (false);
                    drainUpdates();
                    expect (coverColour() != juce::Colours::red, "A grid that remains hidden releases its decoded covers.");
                    retainedGrid.setVisible (true);
                    expect (dispatchGridUntil ([&] { return coverColour() == juce::Colours::red; }));
                    expectEquals (loads.load(), 2);

                    collection.artworkKeys = { "replacement" };
                    retainedGrid.setCollections ({ collection }, resolve);
                    expect (dispatchGridUntil ([&] { return coverColour() == juce::Colours::blue; }));
                    expectEquals (loads.load(), 3);
                }
                releaseFirst.signal();
                retainedGrid.setLookAndFeel (nullptr);
            }

            beginTest ("scroll cancellation skips queued covers and stale results cannot reset a replacement request");
            {
                juce::WaitableEvent releaseFirst, releaseReplacement;
                std::atomic<int> firstLoads { 0 }, otherLoads { 0 };
                std::atomic<bool> firstStarted { false }, replacementStarted { false };
                PlaylistGridComponent loadingGrid ([&] (const std::vector<juce::File>& requested)
                {
                    const auto firstFile = requested.front().getFileNameWithoutExtension() == "first";
                    const auto occurrence = firstFile ? ++firstLoads : ++otherLoads;
                    if (firstFile && occurrence == 1)
                    {
                        firstStarted.store (true);
                        releaseFirst.wait (2000);
                    }
                    else if (firstFile && occurrence == 2)
                    {
                        replacementStarted.store (true);
                        releaseReplacement.wait (2000);
                    }
                    juce::Image result (juce::Image::ARGB, 16, 16, true);
                    juce::Graphics (result).fillAll (firstFile
                        ? (occurrence == 1 ? juce::Colours::red : juce::Colours::blue)
                        : juce::Colours::green);
                    return result;
                });
                loadingGrid.setLookAndFeel (&adapter);
                loadingGrid.setVisible (true);
                loadingGrid.setBounds (0, 0, 200, 180);
                LibraryCollectionSummary firstCollection, otherCollection;
                firstCollection.id = "first";
                firstCollection.name = "First";
                firstCollection.artworkKeys.add ("first");
                otherCollection.id = "other";
                otherCollection.name = "Other";
                otherCollection.artworkKeys.add ("other");
                int firstResolutions = 0, otherResolutions = 0;
                std::vector<LibraryCollectionSummary> loadingCollections { firstCollection, otherCollection };
                for (int index = 0; index < 10; ++index)
                {
                    LibraryCollectionSummary item;
                    item.id = "filler:" + juce::String (index);
                    item.name = "Filler " + juce::String (index);
                    loadingCollections.push_back (std::move (item));
                }
                loadingGrid.setCollections (loadingCollections, [&] (const juce::String& key)
                {
                    if (key == "first") ++firstResolutions;
                    else ++otherResolutions;
                    return directory.getChildFile (key + ".png");
                });
                expect (dispatchGridUntil ([&] { return firstStarted.load(); }));
                auto* loadingViewport = dynamic_cast<juce::Viewport*> (loadingGrid.getChildComponent (0));
                expect (loadingViewport != nullptr);
                if (loadingViewport != nullptr)
                {
                    auto* firstCard = loadingViewport->getViewedComponent()->getChildComponent (0);
                    auto* otherCard = loadingViewport->getViewedComponent()->getChildComponent (1);
                    const juce::Component::SafePointer<juce::Component> originalFirst (firstCard);
                    loadingViewport->setViewPosition (0, otherCard->getY());
                    expect (dispatchGridUntil ([&] { return otherResolutions == 1; }));
                    loadingViewport->setViewPosition (0, loadingViewport->getViewedComponent()->getHeight());
                    expect (originalFirst == nullptr, "Scrolling beyond overscan retires the card while its loader is running.");
                    loadingViewport->setViewPosition (0, 0);
                    firstCard = loadingViewport->getViewedComponent()->findChildWithID ("first");
                    otherCard = loadingViewport->getViewedComponent()->findChildWithID ("other");
                    expect (firstCard != nullptr && otherCard != nullptr);
                    expect (dispatchGridUntil ([&] { return firstResolutions == 2; }));
                    releaseFirst.signal();
                    expect (dispatchGridUntil ([&] { return replacementStarted.load(); }));
                    expectEquals (otherLoads.load(), 0, "The offscreen queued cover must not call the loader.");

                    loadingGrid.resized();
                    bool drained = false;
                    juce::MessageManager::callAsync ([&] { drained = true; });
                    expect (dispatchGridUntil ([&] { return drained; }));
                    expectEquals (firstResolutions, 2, "An old result must not clear the replacement request's pending state.");
                    releaseReplacement.signal();
                    const auto coverColour = [] (juce::Component& card)
                    {
                        auto* cover = card.getChildComponent (0);
                        const auto image = cover->createComponentSnapshot (cover->getLocalBounds());
                        return image.getPixelAt (image.getWidth() / 2, image.getHeight() / 2);
                    };
                    expect (dispatchGridUntil ([&] { return coverColour (*firstCard) == juce::Colours::blue; }),
                            "The returning card must display the replacement request, not the old red image.");
                    loadingViewport->setViewPosition (0, otherCard->getY());
                    expect (dispatchGridUntil ([&] { return coverColour (*otherCard) == juce::Colours::green; }),
                            "A previously cancelled queued card must load when it becomes visible again.");
                    expectEquals (otherLoads.load(), 1);
                }
                releaseFirst.signal();
                releaseReplacement.signal();
                loadingGrid.setLookAndFeel (nullptr);
            }

            beginTest ("grid reserves vertical scrollbar space so cover sizes stay constant across item counts and queries");
            {
                for (const auto size : { juce::Point<int> (640, 400), juce::Point<int> (512, 400) })
                {
                    PlaylistGridComponent consistentGrid;
                    consistentGrid.setLookAndFeel (&adapter);
                    consistentGrid.setVisible (true);
                    consistentGrid.setBounds (0, 0, size.x, size.y);

                    std::vector<LibraryCollectionSummary> oneCollection (1);
                    oneCollection[0].id = "playlist:0";
                    oneCollection[0].name = "Unique";
                    consistentGrid.setCollections (oneCollection, {});

                    auto* gridViewport = dynamic_cast<juce::Viewport*> (consistentGrid.getChildComponent (0));
                    expect (gridViewport != nullptr);
                    if (gridViewport == nullptr) continue;

                    auto* content = gridViewport->getViewedComponent();
                    expectEquals (content->getNumChildComponents(), 1);
                    expect (! gridViewport->getVerticalScrollBar().isVisible());
                    expect (! gridViewport->getHorizontalScrollBar().isVisible());
                    const auto singleCover = content->getChildComponent (0)->getChildComponent (0)->getBounds();
                    expect (singleCover.getWidth() > 0 && singleCover.getWidth() == singleCover.getHeight());

                    std::vector<LibraryCollectionSummary> many = oneCollection;
                    for (int index = 1; index < 12; ++index)
                    {
                        LibraryCollectionSummary item;
                        item.id = "album:" + juce::String (index);
                        item.name = "Album " + juce::String (index);
                        many.push_back (std::move (item));
                    }
                    consistentGrid.setCollections (many, {});
                    expect (gridViewport->getVerticalScrollBar().isVisible());
                    expect (! gridViewport->getHorizontalScrollBar().isVisible());
                    const auto scrolledCover = content->getChildComponent (0)->getChildComponent (0)->getBounds();
                    expect (scrolledCover == singleCover,
                            "Cover size changed between non-scrolling (" + singleCover.toString()
                            + ") and scrolling (" + scrolledCover.toString() + ") at width " + juce::String (size.x));

                    consistentGrid.setQuery ("Unique");
                    expectEquals (consistentGrid.visibleCollectionCount(), 1);
                    expect (! gridViewport->getVerticalScrollBar().isVisible());
                    const auto filteredCover = content->getChildComponent (0)->getChildComponent (0)->getBounds();
                    expect (filteredCover == singleCover);

                    consistentGrid.setLookAndFeel (nullptr);
                }
            }
        }
        expect (directory.deleteRecursively());
    }
};

PlaylistGridTests playlistGridTests;
}
