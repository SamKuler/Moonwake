#include "fixtures/LibraryAudioBackend.h"
#include "skin/SkinBuiltInPackages.h"
#include "skin/SkinCompiler.h"
#include "skin/SkinRenderCompiler.h"
#include "skin/SkinSession.h"
#include "ui/ConsoleMixerComponent.h"
#include "ui/JuceSkinAdapter.h"
#include "ui/ObjectInspector.h"
#include "ui/OutputSpeakerPosition.h"
#include "ui/SpatialSourceOverlay.h"
#include "ui/SpatialSpeakerSetup.h"
#include "ui/SpeakerRoomComponent.h"

namespace
{
class SkinSpatialStyleTests final : public juce::UnitTest
{
public:
    SkinSpatialStyleTests() : UnitTest ("Spatial skin", "skin") {}

    void runTest() override
    {
        beginTest ("The mixer override and the inherited inspector reach the actual editor on each page");
        SkinValidationReport report;
        const auto package = SkinBuiltInPackages::create (SkinBuiltInPackages::Package::foundation, report);
        const auto base = package ? SkinCompiler::compile (*package, {}, report) : nullptr;
        expect (base != nullptr, report.toText());
        if (! base) return;
        auto skin = std::make_shared<CompiledSkin> (*base);
        const auto tokensDocument = SkinSchemaValidator::validate (SkinSchemaDocument::tokens, juce::JSON::parse (R"json({
            "colors": {"spatial.grid":"#FF00FFFF", "spatial.scene":"#000000FF", "spatial.source":"#00FF00FF",
                       "spatial.editing":"#FF0000FF", "spatial.objectFill":"#0044FFFF", "spatial.objectTrail":"#00FF00FF",
                       "spatial.energy":"#00FF00FF", "spatial.clip":"#FF0000FF"},
            "metrics": {"spatial.headerHeight":42, "spatial.footerHeight":34, "spatial.sidebarWidth":390,
                        "spatial.rowHeight":32, "spatial.rowGap":6, "spatial.portRowHeight":45, "spatial.objectRowHeight":48,
                        "spatial.gridWidth":3, "spatial.markerRoundness":0, "spatial.sourceDiameter":22,
                        "spatial.objectRadius":14, "spatial.trailWidth":5, "spatial.trailOpacity":1}
        })json"), "tokens.json", report);
        const auto tokens = tokensDocument ? SkinTokenStore::compile (*tokensDocument, &base->tokens, report) : std::nullopt;
        const auto surfaceDocument = SkinSchemaValidator::validate (SkinSchemaDocument::render, juce::JSON::parse (R"json({
            "apiVersion":1, "target":"surface",
            "layers":[{"id":"face", "type":"rect", "frame":{"anchor":"bounds"}, "fill":"#FF00FFFF"}],
            "variants":{"selected":{"face.fill":"#00FF00FF"}, "disabled":{"face.fill":"#0000FFFF"}}
        })json"), "surface.json", report);
        const auto surface = surfaceDocument ? SkinRenderCompiler::compileProgram (*surfaceDocument, {}, report) : std::nullopt;
        expect (tokens && surface, report.toText());
        if (! tokens || ! surface) return;
        skin->tokens = *tokens;
        skin->renderers["surface.tint"] = { *surface, {}, skin->assets };
        const auto addInspector = [&] (const juce::String& name, juce::Colour colour)
        {
            auto& field = skin->renderers["textEditor." + name] = skin->renderers.at ("textEditor.default");
            for (auto& layer : field.renderer.baseLayers)
                if (layer.id == "label") layer.properties.at ("color").value = SkinCompiledRenderValue (colour);
            auto& entry = skin->renderers["surface." + name] = skin->renderers.at ("surface.consoleInspector");
            entry.slotStyles["inspector.field"] = "textEditor." + name;
        };
        addInspector ("trackDesk", juce::Colours::red);
        addInspector ("stageDesk", juce::Colours::blue);
        auto& slots = skin->renderers.at ("channelMixer.console").slotStyles;
        slots.erase ("spatial.inspector");
        for (const auto* slot : { "spatial.header", "spatial.footer", "spatial.controls", "spatial.objectRow" })
            slots[slot] = "surface.tint";
        auto& separate = skin->renderers["channelMixer.separate"] = skin->renderers.at ("channelMixer.console");
        separate.slotStyles["spatial.inspector"] = "surface.stageDesk";
        SkinSession session (skin, false);
        SkinRenderer renderer;
        JuceSkinAdapter adapter ([&] (const juce::Component&, SkinRenderTarget target, const juce::String& name)
        {
            return JuceSkinAdapter::RuntimeBinding { skin->resolveStyle (target, name), nullptr, &session, false, &session };
        }, renderer);
        PlayerController player (std::make_unique<LibraryAudioBackend>());
        ConsoleMixerComponent mixer (player);
        mixer.getProperties().set (JuceSkinAdapter::styleProperty, "channelMixer.console");
        mixer.setLookAndFeel (&adapter);
        juce::Component inspector;
        inspector.getProperties().set (JuceSkinAdapter::styleProperty, "surface.trackDesk");
        SpeakerRoomComponent room (mixer);
        room.setInspectorStyleSource (inspector);
        room.open (mixer, mixer);
        room.setSize (1040, 550);
        auto* viewport = dynamic_cast<juce::Viewport*> (room.findChildWithID ("spatial.viewport"));
        auto* sidebar = viewport ? viewport->getViewedComponent() : nullptr;
        auto* controls = sidebar ? sidebar->findChildWithID ("spatial.controls") : nullptr;
        auto* setup = sidebar ? dynamic_cast<SpatialSpeakerSetup*> (sidebar->findChildWithID ("spatial.setup")) : nullptr;
        auto* objects = sidebar ? dynamic_cast<ObjectInspector*> (sidebar->findChildWithID ("spatial.object")) : nullptr;
        expect (controls && setup && objects);
        if (! controls || ! setup || ! objects) return;
        ObjectAudio::Scene dataset;
        dataset.available = dataset.editable = true;
        dataset.points.push_back ({ 1, .5f, .5f, 0, {}, 0 });
        objects->sync (dataset, 1, {}, dataset.editable);
        room.sync();
        const auto fieldMatches = [] (juce::Component* knob, juce::Colour colour)
        {
            if (knob && knob->isEnabled())
                for (auto* part : knob->getChildren())
                    if (auto* editor = dynamic_cast<juce::TextEditor*> (part))
                        return editor->findColour (juce::TextEditor::textColourId) == colour;
            return false;
        };
        const auto checkFields = [&] (juce::Colour colour)
        {
            expect (fieldMatches (controls->findChildWithID ("spatial.azimuth"), colour), "Source azimuth");
            expect (fieldMatches (setup->findChildWithID ("spatial.setup.azimuth"), colour), "Speaker azimuth");
            expect (fieldMatches (objects->findChildWithID ("spatial.object.x"), colour), "Object X position");
        };
        checkFields (juce::Colours::red);
        mixer.getProperties().set (JuceSkinAdapter::styleProperty, "channelMixer.separate");
        room.sync();
        checkFields (juce::Colours::blue);
        mixer.getProperties().set (JuceSkinAdapter::styleProperty, "channelMixer.console");
        room.sync();
        checkFields (juce::Colours::red);

        beginTest ("Frame slots, scrolling pages and controls share the width left by the scene");
        expectEquals (viewport->getWidth(), 390);
        expectEquals (viewport->getY(), 42);
        const auto snapshot = room.createComponentSnapshot (room.getLocalBounds());
        expect (snapshot.getPixelAt (1, 1) == juce::Colours::magenta);
        expect (snapshot.getPixelAt (1, room.getHeight() - 1) == juce::Colours::magenta);
        expect (snapshot.getPixelAt (viewport->getX() + 1, viewport->getY() + 1) == juce::Colours::magenta);
        room.showMonitorControls();
        const auto monitoring = room.createComponentSnapshot (room.getLocalBounds());
        expect (monitoring.getPixelAt (viewport->getX() + 1, viewport->getY() + 1) == juce::Colours::lime);
        room.setSize (848, 384);
        expectEquals (viewport->getWidth(), 340);
        room.setSize (760, 384);
        expect (! viewport->isVisible() && room.controlsOpen());
        room.setSize (1040, 550);
        expect (viewport->isVisible() && room.controlsOpen());
        setup->sync (OutputLayout::nineOneSix, false, false, false, SpatialSpeakerSetup::Page::ports, true);
        setup->setSize (382, setup->minimumHeight());
        auto* first = setup->findChildWithID ("spatial.setup.speaker.0");
        auto* last = setup->findChildWithID ("spatial.setup.speaker.15");
        expect (first && last && last->getY() - first->getY() == 15 * 45 && last->getBottom() <= setup->getHeight());

        beginTest ("Object rows keep their selected and waiting state after scrolling to the last item");
        for (uint32_t i = 1; i < 80; ++i)
            dataset.points.push_back ({ i + 1, .5f, .5f, 0, {}, i });
        objects->setSize (382, 480);
        objects->sync (dataset, 80, {}, dataset.editable);
        auto* list = dynamic_cast<juce::ListBox*> (objects->findChildWithID ("spatial.object.list"));
        expect (list != nullptr);
        if (! list) return;
        expectEquals (list->getRowHeight(), 48);
        expectEquals (list->getSelectedRow(), 79);
        const auto lastRow = list->getRowPosition (79, true);
        expectEquals (list->getRowContainingPosition (10, lastRow.getCentreY()), 79);
        expect (list->getLocalBounds().contains (lastRow.getCentre()));
        const auto rowColour = [&]
        {
            juce::Image image (juce::Image::ARGB, list->getWidth(), list->getRowHeight(), true);
            juce::Graphics g (image);
            list->getListBoxModel()->paintListBoxItem (79, g, image.getWidth(), image.getHeight(), true);
            return image.getPixelAt (3, 3);
        };
        expect (rowColour() == juce::Colours::lime);
        objects->sync ({}, 80, {}, true);
        expect (rowColour() == juce::Colours::blue);

        beginTest ("Styled markers, trajectories and the grid follow the camera without shifting the drag point");
        using namespace SpatialRoom;
        juce::TextButton action;
        const auto style = spatialStyle (adapter, mixer, action);
        const juce::Rectangle<int> field (840, 470);
        for (const auto pose : { home, PlotCamera { 1.25f, .91f, .85f } })
        {
            const View view (field, pose, style.font, {}, Mode::panner, style.markerRoundness);
            juce::Image image (juce::Image::ARGB, field.getWidth(), field.getHeight(), true);
            juce::Graphics g (image);
            view.draw (g, style, {}, false);
            const auto grid = view.project ({ floorDeck.x * .75f, listener.y, floorDeck.z * .1f }).roundToInt();
            expect (image.getPixelAt (grid.x, grid.y) == juce::Colours::magenta);
            SpatialSourceOverlay overlay;
            Spatial::Settings settings;
            settings.mode = Spatial::Mode::point;
            const auto centre = view.project ({ 0, listener.y, -.625f });
            const auto pixel = centre.roundToInt();
            overlay.draw (g, view, style, settings, 0, false);
            expect (image.getPixelAt (pixel.x, pixel.y) == juce::Colours::lime);
            expect (overlay.mouseDown (centre, {}, view, settings, 0, false));
            expect (overlay.mouseDown (centre.translated (10.5f, 10.5f), {}, view, settings, 0, false));
            expect (! overlay.mouseDown (centre.translated (14.5f, 0), {}, view, settings, 0, false));
            overlay.draw (g, view, style, settings, 0, true);
            expect (image.getPixelAt (pixel.x, pixel.y) == juce::Colours::red);

            const View map (field, pose, style.font, {}, Mode::objects, style.markerRoundness);
            const ObjectAudio::Point point { 5, .62f, .5f, .25f, { { .35f, .5f, .25f } } };
            map.draw (g, style, {}, false, { &point, 1 });
            const auto mark = map.project (objectPosition (point.x, point.y, point.z)).roundToInt();
            const auto trail = map.project (objectPosition (.48f, .5f, .25f)).roundToInt();
            expect (image.getPixelAt (mark.x + 10, mark.y + 10) == juce::Colour (0xff0044ff));
            expect (image.getPixelAt (trail.x, trail.y) == juce::Colours::lime);
        }
        beginTest ("All 16 badges remain reachable when the header and meters leave a shorter room");
        const auto channels = toAudioChannelSet (OutputLayout::nineOneSix).getChannelTypes();
        const SpeakerMeterLayout plan (channels);
        std::array<Speaker, 16> speakers;
        std::array<Level, 16> levels;
        levels.fill ({ -60, -60 });
        levels[0] = { -6, -6 };
        levels[1] = { -6, 1 };
        for (size_t i = 0; i < speakers.size(); ++i)
        {
            const auto type = channels[static_cast<int> (i)];
            speakers[i] = { outputCabinet (plan.speakers[i], type == juce::AudioChannelSet::LFE),
                            juce::AudioChannelSet::getAbbreviatedChannelTypeName (type) };
        }
        const View compact ({ 526, 244 }, home, style.font, speakers, Mode::combined);
        juce::Image image (juce::Image::ARGB, 526, 244, true);
        juce::Graphics g (image);
        compact.draw (g, style, levels, false);
        std::array<int, 16> hits {};
        bool energy = false, clip = false;
        for (const int x : { 50, 476 })
            for (int y = 0; y < image.getHeight(); ++y)
            {
                const auto id = compact.speakerAt ({ static_cast<float> (x), static_cast<float> (y) });
                if (id < 0) continue;
                ++hits.at (static_cast<size_t> (id));
                energy |= id == 0 && image.getPixelAt (x, y) == juce::Colours::lime;
                clip |= id == 1 && image.getPixelAt (x, y) == juce::Colours::red;
            }
        expect (std::ranges::all_of (hits, [] (int pixels) { return pixels == 28; }));
        expect (energy && clip);
        expect (session.health() == SkinSessionHealth::healthy, session.runtimeReport().toText());
        mixer.setLookAndFeel (nullptr);
    }
};

SkinSpatialStyleTests skinSpatialStyleTests;
}
