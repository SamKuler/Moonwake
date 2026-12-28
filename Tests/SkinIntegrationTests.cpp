#include "audio/MonitorMode.h"
#include "skin/SkinBuiltInPackages.h"
#include "skin/SkinCompiler.h"
#include "skin/SkinCompatibilityChecker.h"
#include "skin/SkinComponentBindings.h"
#include "skin/SkinControlStyle.h"
#include "skin/SkinLayoutEngine.h"
#include "skin/SkinRenderer.h"
#include "ui/JuceSkinAdapter.h"
#include "ui/SkinMenu.h"
#include "ui/AppTooltipWindow.h"
#include "fixtures/TestComponentPeer.h"
#include "skin/SkinSession.h"
#include "skin/SkinManager.h"
#include "ui/AlbumArtworkComponent.h"
#include "ui/OutputMixerComponent.h"

#include <juce_core/juce_core.h>

#include <cmath>
#include <initializer_list>
#include <utility>

namespace
{
juce::MemoryBlock bytes (const juce::String& text)
{
    return { text.toRawUTF8(), text.getNumBytesAsUTF8() };
}

juce::String manifestFor (juce::String id, juce::String extraEntrypoints = {},
                          int skinApi = 1, juce::String minApp = "0.1.0",
                          juce::String capabilities = "\"tokens\"")
{
    return "{\"skinApi\":" + juce::String (skinApi)
        + ",\"id\":\"" + id + "\",\"name\":\"Fixture\",\"version\":\"1.0.0\""
        + ",\"author\":{\"name\":\"Tests\"},\"minAppVersion\":\"" + minApp
        + "\",\"extends\":\"builtin.foundation\",\"capabilities\":["
        + capabilities + "],\"entrypoints\":{" + extraEntrypoints + "}}";
}

std::optional<SkinPackage> embedded (
    juce::String id, std::vector<SkinPackage::EmbeddedFile> files,
    SkinValidationReport& report)
{
    return SkinPackage::fromEmbedded (std::move (id), std::move (files), report);
}

// Foundation 0.13 used one calibration row for channel settings and test tones.
constexpr auto calibration013 = R"json({
    "apiVersion":1,
    "target":"outputCalibration",
    "layers":[{"id":"body","type":"rect","frame":{"anchor":"bounds"},"fill":"#00000000"}],
    "variants":{"focused":{"body.fill":{"$expr":"alpha(token.colors.focus, 0.06)"}}},
    "rowLayout":{"rowHeight":400,"slots":{
        "calibration.channelLabel":{"x":0,"y":0,"width":{"$expr":"bounds.width"},"height":20},
        "calibration.channel":{"x":0,"y":24,"width":{"$expr":"bounds.width"},"height":32},
        "calibration.trimLabel":{"x":0,"y":68,"width":{"$expr":"(bounds.width - 12) / 2"},"height":20},
        "calibration.delayLabel":{"x":{"$expr":"(bounds.width + 12) / 2"},"y":68,"width":{"$expr":"(bounds.width - 12) / 2"},"height":20},
        "calibration.trim":{"x":0,"y":92,"width":{"$expr":"(bounds.width - 12) / 2"},"height":32},
        "calibration.delay":{"x":{"$expr":"(bounds.width + 12) / 2"},"y":92,"width":{"$expr":"(bounds.width - 12) / 2"},"height":32},
        "calibration.polarity":{"x":0,"y":132,"width":{"$expr":"bounds.width"},"height":32},
        "calibration.signalLabel":{"x":0,"y":180,"width":{"$expr":"bounds.width"},"height":20},
        "calibration.signal":{"x":0,"y":204,"width":{"$expr":"bounds.width"},"height":32},
        "calibration.levelLabel":{"x":0,"y":248,"width":{"$expr":"(bounds.width - 12) / 2"},"height":20},
        "calibration.frequencyLabel":{"x":{"$expr":"(bounds.width + 12) / 2"},"y":248,"width":{"$expr":"(bounds.width - 12) / 2"},"height":20},
        "calibration.level":{"x":0,"y":272,"width":{"$expr":"(bounds.width - 12) / 2"},"height":32},
        "calibration.frequency":{"x":{"$expr":"(bounds.width + 12) / 2"},"y":272,"width":{"$expr":"(bounds.width - 12) / 2"},"height":32},
        "calibration.startStop":{"x":0,"y":320,"width":{"$expr":"bounds.width"},"height":32},
        "calibration.status":{"x":0,"y":360,"width":{"$expr":"bounds.width"},"height":32}
    }}
})json";

constexpr auto calibrationIndex013 = R"json({
    "default":{"renderer":"components/output-calibration.json","slots":{
        "calibration.channelLabel":"label.muted",
        "calibration.channel":"comboBox.default",
        "calibration.trimLabel":"label.muted",
        "calibration.trim":"textEditor.default",
        "calibration.delayLabel":"label.muted",
        "calibration.delay":"textEditor.default",
        "calibration.polarity":"textButton.default",
        "calibration.signalLabel":"label.muted",
        "calibration.signal":"comboBox.default",
        "calibration.levelLabel":"label.muted",
        "calibration.level":"textEditor.default",
        "calibration.frequencyLabel":"label.muted",
        "calibration.frequency":"textEditor.default",
        "calibration.startStop":"textButton.primary",
        "calibration.status":"label.calibrationStatus"
    }}
})json";

void useLegacyDeck (juce::var layout, juce::StringRef componentVersion)
{
    layout.getDynamicObject()->removeProperty ("listeningViews");
    const auto maximumVersion = *SkinSemVersion::parse (componentVersion);
    const auto prune = [&] (auto&& self, juce::var node) -> void
    {
        if (auto* children = node.getProperty ("children", {}).getArray())
            for (int i = children->size(); --i >= 0;)
            {
                const auto child = children->getReference (i);
                const auto* descriptor = PlayerComponentCatalog::find (child["component"].toString());
                const auto introduced = descriptor ? SkinSemVersion::parse (descriptor->minimumAppVersion) : std::nullopt;
                if (introduced && *introduced > maximumVersion) children->remove (i);
                else self (self, child);
            }
        if (node.hasProperty ("child")) self (self, node["child"]);
    };
    prune (prune, layout["root"]);
}

juce::String customButton()
{
    return R"json({
      "apiVersion": 1,
      "target": "textButton",
      "layers": [
        { "id": "body", "type": "roundedRect", "frame": { "anchor": "bounds" },
          "radius": 8, "fill": { "$ref": "colors.fixture" } },
        { "id": "focus", "type": "roundedRect", "visible": { "$context": "state.focused" },
          "frame": { "anchor": "bounds", "inset": 1 }, "radius": 8,
          "fill": "#00000000", "stroke": { "color": "#FFFFFFFF", "width": 2 } }
      ]
    })json";
}

juce::String customChain()
{
    return R"json({
      "apiVersion": 1,
      "target": "effectChain",
      "layers": [
        { "id": "body", "type": "roundedRect", "frame": { "anchor": "bounds" },
          "radius": 10, "fill": { "$ref": "colors.fixture" } },
        { "id": "focus", "type": "roundedRect", "visible": { "$context": "state.focused" },
          "frame": { "anchor": "bounds", "inset": 1 }, "radius": 10,
          "fill": "#00000000", "stroke": { "color": "#FFFFFFFF", "width": 2 } }
      ]
    })json";
}

std::optional<SkinPackage> completeFixture (const SkinPackage& foundationPackage,
                                            SkinValidationReport& report)
{
    std::vector<SkinPackage::EmbeddedFile> files {
        { "manifest.json", bytes (manifestFor (
            "com.example.integration",
            "\"tokens\":\"tokens.json\",\"components\":\"components/index.json\","
            "\"layouts\":{\"studio\":\"layouts/studio.json\","
            "\"listening\":\"layouts/listening.json\","
            "\"effects\":\"layouts/effects.json\","
            "\"settings\":\"layouts/settings.json\"}",
            1, "0.14.0", "\"tokens\",\"renderers\",\"layouts\"")) },
        { "tokens.json", bytes (
            "{\"colors\":{\"fixture\":\"#336699FF\",\"control\":\"#010203FF\"},"
            "\"durations\":{\"fast\":333},\"metrics\":{\"radius\":16},"
            "\"strings\":{\"assetProbe\":\"assets/foundation-mark.svg\"},"
            "\"fonts\":{\"body\":{\"source\":\"assets/child-font.ttf\","
            "\"families\":[\"sans-serif\"],\"weight\":500}}}") },
        { "components/index.json", bytes (R"json({
            "textButton": { "custom": "components/button.json" },
            "artwork": { "localProbe": "components/artwork.json" },
            "effectChain": {
              "custom": {
                "renderer": "components/chain.json",
                "slots": {
                  "slot.surface": "surface.default",
                  "slot.name": "label.default",
                  "slot.bypass": "textButton.custom",
                  "slot.editor": "textButton.default",
                  "slot.remove": "textButton.default",
                  "slot.dragIndicator": "surface.default"
                }
              }
            }
        })json") },
        { "components/button.json", bytes (customButton()) },
        { "components/chain.json", bytes (customChain()) },
        { "components/artwork.json", bytes (R"json({
            "apiVersion": 1, "target": "artwork",
            "layers": [{ "id": "mark", "type": "svg",
              "frame": { "anchor": "bounds" },
              "source": "assets/foundation-mark.svg", "fit": "contain",
              "tint": "#FFFFFFFF" }]
        })json") },
        { "assets/foundation-mark.svg", bytes (
            "<svg width=\"8\" height=\"8\" viewBox=\"0 0 8 8\">"
            "<circle cx=\"4\" cy=\"4\" r=\"3\" fill=\"#336699\"/></svg>") },
        { "assets/child-font.ttf", bytes ("invalid child font with declared fallback") }
    };
    for (const auto& name : { "studio", "listening", "effects", "settings" })
    {
        const auto path = "layouts/" + juce::String (name) + ".json";
        const auto before = report.getDiagnostics().size();
        auto layout = foundationPackage.readBinary (path, report);
        if (report.getDiagnostics().size() != before) return std::nullopt;
        files.push_back ({ path, std::move (layout) });
    }
    return embedded ("complete-fixture", std::move (files), report);
}

std::optional<SkinPackage> noOpFocusedSlotFixture (SkinValidationReport& report)
{
    return embedded (
        "no-op-focused-slot",
        {
            { "manifest.json", bytes (manifestFor (
                "com.example.no-op-focused-slot",
                "\"tokens\":\"tokens.json\","
                "\"components\":\"components/index.json\"",
                1, "0.1.0", "\"tokens\",\"renderers\"")) },
            { "tokens.json", bytes ("{\"colors\":{\"fixture\":\"#336699FF\"}}") },
            { "components/index.json", bytes (R"json({
                "textButton": { "noFocus": "components/no-focus-button.json" },
                "effectChain": {
                  "slotProbe": {
                    "renderer": "components/chain.json",
                    "slots": {
                      "slot.surface": "surface.default",
                      "slot.name": "label.default",
                      "slot.bypass": "textButton.noFocus",
                      "slot.editor": "textButton.default",
                      "slot.remove": "textButton.default",
                      "slot.dragIndicator": "surface.default"
                    }
                  }
                }
            })json") },
            { "components/no-focus-button.json", bytes (R"json({
                "apiVersion": 1,
                "target": "textButton",
                "layers": [
                  { "id": "body", "type": "roundedRect",
                    "frame": { "anchor": "bounds" },
                    "radius": 8, "fill": "#336699FF",
                    "visible": { "$expr": "true" } }
                ],
                "variants": {
                  "focused": { "body.visible": { "$expr": "true" } }
                }
            })json") },
            { "components/chain.json", bytes (customChain()) }
        },
        report);
}

std::optional<SkinPackage> exactSlotContextFixture (SkinValidationReport& report)
{
    return embedded (
        "exact-slot-context",
        {
            { "manifest.json", bytes (manifestFor (
                "com.example.exact-slot-context",
                "\"components\":\"components/index.json\"",
                1, "0.1.0", "\"renderers\"")) },
            { "components/index.json", bytes (R"json({
                "surface": { "pluginRow": "components/plugin-row.json" },
                "textButton": { "contextFocus": "components/context-button.json" },
                "pluginList": {
                  "contextual": {
                    "renderer": "components/plugin-list.json",
                    "slots": { "row.surface": "surface.pluginRow" }
                  }
                },
                "effectChain": {
                  "contextFocus": {
                    "renderer": "components/effect-chain.json",
                    "slots": { "slot.bypass": "textButton.contextFocus" }
                  }
                }
            })json") },
            { "components/plugin-row.json", bytes (R"json({
                "apiVersion": 1, "target": "surface",
                "layers": [{
                  "id": "row", "type": "rect",
                  "frame": { "anchor": "bounds" }, "fill": "#FFFFFFFF",
                  "visible": { "$expr": "plugin.name == 'Compressor'" }
                }]
            })json") },
            { "components/plugin-list.json", bytes (R"json({
                "apiVersion": 1, "target": "pluginList",
                "layers": [{ "id": "body", "type": "rect",
                  "frame": { "anchor": "bounds" }, "fill": "#00000000" }]
            })json") },
            { "components/context-button.json", bytes (R"json({
                "apiVersion": 1, "target": "textButton",
                "layers": [{ "id": "body", "type": "rect",
                  "frame": { "anchor": "bounds" }, "fill": "#FFFFFFFF" }],
                "variants": {
                  "focused": {
                    "body.opacity": { "$expr": "0.5 + slot.index * 0" }
                  }
                }
            })json") },
            { "components/effect-chain.json", bytes (R"json({
                "apiVersion": 1, "target": "effectChain",
                "layers": [{ "id": "body", "type": "rect",
                  "frame": { "anchor": "bounds" }, "fill": "#00000000" }]
            })json") }
        },
        report);
}

std::optional<SkinPackage> contaminatedSlotContextFixture (
    SkinValidationReport& report)
{
    return embedded (
        "contaminated-slot-context",
        {
            { "manifest.json", bytes (manifestFor (
                "com.example.contaminated-slot-context",
                "\"components\":\"components/index.json\"",
                1, "0.1.0", "\"renderers\"")) },
            { "components/index.json", bytes (R"json({
                "label": { "pluginRow": "components/plugin-label.json" },
                "table": {
                  "contaminated": {
                    "renderer": "components/table.json",
                    "slots": { "header.text": "label.pluginRow" }
                  }
                }
            })json") },
            { "components/plugin-label.json", bytes (R"json({
                "apiVersion": 1, "target": "label",
                "layers": [{
                  "id": "body", "type": "rect",
                  "frame": { "anchor": "bounds" },
                  "fill": "#FFFFFFFF",
                  "visible": { "$expr": "plugin.name == 'Compressor'" }
                }]
            })json") },
            { "components/table.json", bytes (R"json({
                "apiVersion": 1, "target": "table",
                "layers": [{ "id": "body", "type": "rect",
                  "frame": { "anchor": "bounds" }, "fill": "#00000000" }]
            })json") }
        },
        report);
}

std::optional<SkinPackage> constantFocusLayerFixture (SkinValidationReport& report)
{
    return embedded (
        "constant-focus-layer",
        {
            { "manifest.json", bytes (manifestFor (
                "com.example.constant-focus-layer",
                "\"tokens\":\"tokens.json\","
                "\"components\":\"components/index.json\"",
                1, "0.1.0", "\"tokens\",\"renderers\"")) },
            { "tokens.json", bytes ("{\"colors\":{\"fixture\":\"#336699FF\"}}") },
            { "components/index.json", bytes (R"json({
                "textButton": { "constantFocus": "components/button.json" },
                "effectChain": {
                  "constantProbe": {
                    "renderer": "components/chain.json",
                    "slots": { "slot.bypass": "textButton.constantFocus" }
                  }
                }
            })json") },
            { "components/button.json", bytes (R"json({
                "apiVersion": 1,
                "target": "textButton",
                "layers": [{
                  "id": "body", "type": "roundedRect",
                  "frame": { "anchor": "bounds" }, "radius": 8,
                  "fill": "#336699FF",
                  "visible": { "$expr": "state.focused or true" }
                }]
            })json") },
            { "components/chain.json", bytes (customChain()) }
        },
        report);
}

std::optional<SkinPackage> invisibleFocusLayerFixture (SkinValidationReport& report)
{
    return embedded (
        "invisible-focus-layer",
        {
            { "manifest.json", bytes (manifestFor (
                "com.example.invisible-focus-layer",
                "\"tokens\":\"tokens.json\","
                "\"components\":\"components/index.json\"",
                1, "0.1.0", "\"tokens\",\"renderers\"")) },
            { "tokens.json", bytes ("{\"colors\":{\"fixture\":\"#336699FF\"}}") },
            { "components/index.json", bytes (R"json({
                "textButton": { "invisibleFocus": "components/button.json" },
                "effectChain": {
                  "invisibleProbe": {
                    "renderer": "components/chain.json",
                    "slots": { "slot.bypass": "textButton.invisibleFocus" }
                  }
                }
            })json") },
            { "components/button.json", bytes (R"json({
                "apiVersion": 1,
                "target": "textButton",
                "layers": [{
                  "id": "focus", "type": "roundedRect",
                  "frame": { "anchor": "bounds" }, "radius": 8,
                  "fill": "#FFFFFFFF", "opacity": 0,
                  "visible": { "$context": "state.focused" }
                }]
            })json") },
            { "components/chain.json", bytes (customChain()) }
        },
        report);
}

std::optional<SkinPackage> singleProbeFocusFixture (SkinValidationReport& report)
{
    return embedded (
        "single-probe-focus",
        {
            { "manifest.json", bytes (manifestFor (
                "com.example.single-probe-focus",
                "\"tokens\":\"tokens.json\","
                "\"components\":\"components/index.json\"",
                1, "0.1.0", "\"tokens\",\"renderers\"")) },
            { "tokens.json", bytes ("{\"colors\":{\"fixture\":\"#336699FF\"}}") },
            { "components/index.json", bytes (R"json({
                "textButton": { "singleProbe": "components/button.json" },
                "effectChain": {
                  "singleProbe": {
                    "renderer": "components/chain.json",
                    "slots": { "slot.bypass": "textButton.singleProbe" }
                  }
                }
            })json") },
            { "components/button.json", bytes (R"json({
                "apiVersion": 1,
                "target": "textButton",
                "layers": [{
                  "id": "focus", "type": "roundedRect",
                  "frame": { "anchor": "bounds" }, "radius": 8,
                  "fill": "#FFFFFFFF",
                  "visible": { "$expr": "state.focused and bounds.width == 160" }
                }]
            })json") },
            { "components/chain.json", bytes (customChain()) }
        },
        report);
}

void routeTextButtonsThroughSafeExactStyle (CompiledSkin& skin)
{
    skin.renderers.emplace ("textButton.safe",
                            skin.renderers.at ("textButton.default"));
    for (auto& [ignored, renderer] : skin.renderers)
    {
        juce::ignoreUnused (ignored);
        for (auto& [ignoredSlot, style] : renderer.slotStyles)
        {
            juce::ignoreUnused (ignoredSlot);
            if (style == "textButton.default") style = "textButton.safe";
        }
    }
    const auto visit = [&] (const auto& self, SkinLayoutNode& node) -> void
    {
        if (const auto* component = std::get_if<SkinComponentLayout> (&node.payload))
            if (const auto* descriptor = PlayerComponentCatalog::find (
                    component->componentId);
                descriptor != nullptr
                && descriptor->defaultRendererTarget == "textButton")
                node.common.style = "textButton.safe";
        const auto visitChildren = [&] (auto& children)
        {
            for (auto& child : children) self (self, child);
        };
        if (auto* flex = std::get_if<SkinFlexLayout> (&node.payload))
            visitChildren (flex->children);
        else if (auto* grid = std::get_if<SkinGridLayout> (&node.payload))
            visitChildren (grid->children);
        else if (auto* stack = std::get_if<SkinStackLayout> (&node.payload))
            visitChildren (stack->children);
        else if (auto* scroll = std::get_if<SkinScrollLayout> (&node.payload))
        {
            if (scroll->child != nullptr) self (self, *scroll->child);
        }
    };
    for (auto& [ignored, layout] : skin.layouts)
    {
        juce::ignoreUnused (ignored);
        visit (visit, layout.base);
        for (auto& breakpoint : layout.breakpoints) visit (visit, breakpoint.root);
    }
}

std::optional<SkinPackage> omittedFocusedSlotFixture (SkinValidationReport& report)
{
    return embedded (
        "omitted-focused-slot",
        {
            { "manifest.json", bytes (manifestFor (
                "com.example.omitted-focused-slot",
                "\"tokens\":\"tokens.json\","
                "\"components\":\"components/index.json\"",
                1, "0.1.0", "\"tokens\",\"renderers\"")) },
            { "tokens.json", bytes ("{\"colors\":{\"fixture\":\"#336699FF\"}}") },
            { "components/index.json", bytes (R"json({
                "textButton": { "default": "components/no-focus-button.json" },
                "effectChain": { "omittedProbe": "components/chain.json" }
            })json") },
            { "components/no-focus-button.json", bytes (R"json({
                "apiVersion": 1,
                "target": "textButton",
                "layers": [
                  { "id": "body", "type": "roundedRect",
                    "frame": { "anchor": "bounds" },
                    "radius": 8, "fill": "#336699FF" }
                ]
            })json") },
            { "components/chain.json", bytes (customChain()) }
        },
        report);
}

std::optional<SkinPackage> foundationWithAssetToken (
    const SkinPackage& source, SkinValidationReport& report)
{
    std::vector<SkinPackage::EmbeddedFile> files;
    for (const auto& path : source.listFiles())
    {
        if (path == "tokens.json")
        {
            auto tokens = juce::JSON::parse (source.readText (path, report));
            auto strings = tokens.getProperty ("strings", {});
            strings.getDynamicObject()->setProperty (
                "assetProbe", "assets/foundation-mark.svg");
            auto fonts = tokens.getProperty ("fonts", {});
            auto body = fonts.getProperty ("body", {});
            body.getDynamicObject()->setProperty ("source", "assets/probe-font.ttf");
            files.push_back ({ path, bytes (juce::JSON::toString (tokens)) });
            continue;
        }
        if (path == "components/artwork-asset-probe.json")
        {
            files.push_back ({ path, bytes (R"json({
                "apiVersion": 1,
                "target": "artwork",
                "layers": [{
                  "id": "mark", "type": "svg",
                  "frame": { "anchor": "bounds" },
                  "source": { "$ref": "strings.assetProbe" },
                  "fit": "contain", "tint": "#FFFFFFFF"
                }]
            })json") });
            continue;
        }
        files.push_back ({ path, source.readBinary (path, report) });
    }
    files.push_back ({ "assets/probe-font.ttf",
                       bytes ("invalid parent font with declared fallback") });
    return report.hasErrors()
        ? std::nullopt
        : embedded ("foundation-with-asset-token", std::move (files), report);
}

std::optional<SkinPackage> localInheritedAssetFixture (SkinValidationReport& report)
{
    return embedded (
        "local-inherited-asset",
        {
            { "manifest.json", bytes (manifestFor (
                "com.example.local-inherited-asset",
                "\"components\":\"components/index.json\"",
                1, "0.1.0", "\"renderers\"")) },
            { "components/index.json", bytes (R"json({
                "artwork": { "localInherited": "components/artwork.json" },
                "label": { "localInheritedFont": "components/label.json" }
            })json") },
            { "components/artwork.json", bytes (R"json({
                "apiVersion": 1,
                "target": "artwork",
                "layers": [{
                  "id": "mark", "type": "svg",
                  "frame": { "anchor": "bounds" },
                  "source": { "$ref": "strings.assetProbe" },
                  "fit": "contain", "tint": "#FFFFFFFF"
                }]
            })json") },
            { "components/label.json", bytes (R"json({
                "apiVersion": 1,
                "target": "label",
                "layers": [{
                  "id": "text", "type": "text",
                  "frame": { "anchor": "bounds" },
                  "text": "Probe", "font": { "$ref": "fonts.body" },
                  "fontSize": 12, "color": "#FFFFFFFF"
                }]
            })json") }
        },
        report);
}

class SilentFaultSink final : public SkinRuntimeFaultSink
{
public:
    void reportRenderFault (const SkinDiagnostic&, SkinRenderStatus) override {}
};

juce::Colour renderCentre (const SkinRenderStyleEntry& style, bool selected = false)
{
    juce::Image image (juce::Image::ARGB, 32, 32, true);
    SkinRenderContext context;
    context.bounds = image.getBounds().toFloat();
    context.contentBounds = context.bounds;
    context.state.enabled = true;
    context.state.selected = selected;
    SkinRenderer renderer (style.assets);
    SilentFaultSink sink;
    {
        juce::Graphics graphics (image);
        renderer.draw (graphics, style.renderer, context, true, sink);
    }
    return image.getPixelAt (16, 16);
}

juce::Colour renderCentreWithContext (const SkinRenderStyleEntry& style,
                                      SkinRenderContext context)
{
    juce::Image image (juce::Image::ARGB, 160, 36, true);
    context.bounds = image.getBounds().toFloat();
    context.contentBounds = context.bounds;
    context.state.enabled = true;
    SkinRenderer renderer (style.assets);
    SilentFaultSink sink;
    {
        juce::Graphics graphics (image);
        renderer.draw (graphics, style.renderer, context, true, sink);
    }
    return image.getPixelAt (80, 18);
}

juce::Colour renderPixelWithContext (const SkinRenderStyleEntry& style,
                                     SkinRenderContext context,
                                     int width, int height, int x, int y)
{
    juce::Image image (juce::Image::ARGB, width, height, true);
    context.bounds = image.getBounds().toFloat();
    context.contentBounds = context.bounds;
    context.state.enabled = true;
    SkinRenderer renderer (style.assets);
    SilentFaultSink sink;
    {
        juce::Graphics graphics (image);
        renderer.draw (graphics, style.renderer, context, true, sink);
    }
    return image.getPixelAt (x, y);
}

template <typename Callback>
void visitLayoutComponents (const SkinLayoutNode& node,
                            const juce::String& parentId,
                            Callback&& callback)
{
    if (const auto* component = std::get_if<SkinComponentLayout> (&node.payload))
        callback (component->componentId, parentId);

    const auto visit = [&] (const auto& children)
    {
        for (const auto& child : children)
            visitLayoutComponents (child, node.common.id, callback);
    };
    if (const auto* flexLayout = std::get_if<SkinFlexLayout> (&node.payload))
        visit (flexLayout->children);
    else if (const auto* gridLayout = std::get_if<SkinGridLayout> (&node.payload))
        visit (gridLayout->children);
    else if (const auto* stackLayout = std::get_if<SkinStackLayout> (&node.payload))
        visit (stackLayout->children);
    else if (const auto* scrollLayout = std::get_if<SkinScrollLayout> (&node.payload))
        if (scrollLayout->child != nullptr)
            visitLayoutComponents (*scrollLayout->child, node.common.id, callback);
}

std::map<juce::String, juce::String> componentParents (
    const SkinLayoutDefinition& layout)
{
    std::map<juce::String, juce::String> result;
    visitLayoutComponents (layout.base, {}, [&] (const auto& id, const auto& parent)
    {
        result.emplace (id, parent);
    });
    return result;
}

const SkinRenderLayer* findLayer (
    const std::vector<SkinRenderLayer>& layers, juce::StringRef layerId)
{
    for (const auto& layer : layers)
    {
        if (layer.id == layerId) return &layer;
        if (const auto* child = findLayer (layer.children, layerId)) return child;
    }
    return nullptr;
}

std::optional<juce::Colour> colourProperty (
    const SkinRenderStyleEntry& style, juce::StringRef layerId,
    juce::StringRef property)
{
    const auto* layer = findLayer (style.renderer.baseLayers, layerId);
    if (layer == nullptr) return std::nullopt;
    const auto binding = layer->properties.find (juce::String (property));
    if (binding == layer->properties.end()) return std::nullopt;
    const auto resolved = binding->second.resolve ({}, {});
    if (const auto* colour = std::get_if<juce::Colour> (&resolved)) return *colour;
    return std::nullopt;
}

std::optional<double> numberProperty (
    const SkinRenderStyleEntry& style, juce::StringRef layerId,
    juce::StringRef property)
{
    const auto* layer = findLayer (style.renderer.baseLayers, layerId);
    if (layer == nullptr) return std::nullopt;
    const auto binding = layer->properties.find (juce::String (property));
    if (binding == layer->properties.end()) return std::nullopt;
    const auto resolved = binding->second.resolve ({}, {});
    if (const auto* number = std::get_if<double> (&resolved)) return *number;
    return std::nullopt;
}

std::optional<double> variantNumber (
    const SkinRenderStyleEntry& style, juce::StringRef variantName,
    juce::StringRef property)
{
    const auto variant = std::find_if (
        style.renderer.variants.begin(), style.renderer.variants.end(),
        [&] (const auto& candidate) { return candidate.name == variantName; });
    if (variant == style.renderer.variants.end()) return std::nullopt;
    const auto binding = variant->properties.find (juce::String (property));
    if (binding == variant->properties.end()) return std::nullopt;
    const auto resolved = binding->second.resolve ({}, {});
    if (const auto* number = std::get_if<double> (&resolved)) return *number;
    return std::nullopt;
}

constexpr auto legacyPopup = R"json({"apiVersion":1,"target":"popupMenu","layers":[
    {"id":"body","type":"rect","frame":{"anchor":"bounds"},"fill":"#222222FF",
     "visible":{"$expr":"menu.part == 'background'"}},
    {"id":"label","type":"text","text":{"$context":"text.primary"},"color":"#FFFFFFFF",
     "visible":{"$expr":"menu.part == 'item'"},"frame":{"anchor":"contentBounds","inset":8},
     "font":{"$ref":"fonts.body"},"fontSize":14,"align":"left","maxLines":1,"overflow":"ellipsis"}
]})json";

class SkinIntegrationTests final : public juce::UnitTest
{
public:
    SkinIntegrationTests() : UnitTest ("SkinIntegration", "skin") {}

    void runTest() override
    {
        beginTest ("embedded Foundation and Default compile as complete immutable skins");
        SkinValidationReport foundationReport;
        const auto embeddedFoundation = SkinBuiltInPackages::create (
            SkinBuiltInPackages::Package::foundation, foundationReport);
        expect (embeddedFoundation.has_value(), foundationReport.toText());
        if (! embeddedFoundation) return;
        const auto foundationPackage = *embeddedFoundation;
        const auto foundation = SkinCompiler::compile (foundationPackage, {}, foundationReport);
        expect (foundation != nullptr, foundationReport.toText());
        if (foundation)
        {
            expectEquals (foundation->manifest.id, juce::String ("builtin.foundation"));
            expectEquals (static_cast<int> (foundation->layouts.size()), 7);
            expect (! foundation->layouts.contains (SkinLayoutEntry::library));
            expect (! foundation->layouts.contains (SkinLayoutEntry::collection));
            expect (foundation->resolveStyle (SkinRenderTarget::playlistGrid, {}) == nullptr);
            for (const auto& targetName : skinRenderTargetNames())
            {
                const auto target = skinRenderTargetFromName (targetName);
                if (target == SkinRenderTarget::playlistGrid) continue;
                expect (target && foundation->resolveStyle (*target, {}) != nullptr,
                        "Missing foundation default for " + targetName);
            }
            expect (foundation->resolveStyle (SkinRenderTarget::scrollBar,
                                              "scrollBar.default") != nullptr);
            expect (foundation->resolveStyle (SkinRenderTarget::popupMenu,
                                              "popupMenu.default") != nullptr);
            expect (foundation->resolveStyle (SkinRenderTarget::tooltip,
                                              "tooltip.default") != nullptr);
        }

        beginTest ("named mixer rows inherit default wrapping consistently in compiler and native layout");
        for (const auto valid : { false, true })
        {
            SkinValidationReport report;
            auto namedRenderer = juce::JSON::parse (foundationPackage.readText ("components/channel-mixer.json", report));
            if (! valid)
                namedRenderer.getProperty ("rowLayout", {}).getProperty ("slots", {})
                    .getProperty ("row.gain", {}).getDynamicObject()->setProperty ("width", 175);
            auto defaultRenderer = juce::JSON::parse (foundationPackage.readText ("components/channel-mixer.json", report));
            defaultRenderer.getDynamicObject()->setProperty ("controlStyle", juce::JSON::parse (
                R"({"minItemWidth":120,"itemGap":16})"));
            auto index = juce::JSON::parse (foundationPackage.readText ("components/index.json", report));
            auto mixers = index.getProperty ("channelMixer", {});
            auto namedStyle = mixers.getProperty ("default", {}).clone();
            namedStyle.getDynamicObject()->setProperty ("renderer", "components/named-mixer.json");
            mixers.getDynamicObject()->setProperty ("named", namedStyle);
            auto layout = foundationPackage.readText ("layouts/studio.json", report)
                .replace ("\"console.mixer\"", "\"output.mixer\"")
                .replace ("\"channelMixer.console\"", "\"channelMixer.named\"");
            std::vector<SkinPackage::EmbeddedFile> files;
            for (const auto& path : foundationPackage.listFiles())
            {
                if (path == "components/channel-mixer.json")
                    files.push_back ({ path, bytes (juce::JSON::toString (defaultRenderer)) });
                else if (path == "components/index.json")
                    files.push_back ({ path, bytes (juce::JSON::toString (index)) });
                else if (path == "layouts/studio.json") files.push_back ({ path, bytes (layout) });
                else files.push_back ({ path, foundationPackage.readBinary (path, report) });
            }
            files.push_back ({ "components/named-mixer.json", bytes (juce::JSON::toString (namedRenderer)) });
            const auto package = embedded ("inherited-mixer-wrapping", std::move (files), report);
            const auto skin = package ? SkinCompiler::compile (*package, {}, report) : nullptr;
            if (! valid)
            {
                expect (skin == nullptr, "A fixed native fader that fits a full row must still be rejected when inherited wrapping narrows it.");
                expect (report.hasCode ("RENDER004"), report.toText());
                continue;
            }
            expect (skin != nullptr, report.toText());
            if (! skin) continue;
            const auto* named = skin->resolveStyle (SkinRenderTarget::channelMixer, "channelMixer.named");
            expect (named != nullptr && ! named->renderer.controlStyle);
            SkinRenderer renderer;
            JuceSkinAdapter adapter ([&] (const juce::Component&, SkinRenderTarget target, const juce::String& style)
                { return JuceSkinAdapter::RuntimeBinding { skin->resolveStyle (target, style) }; }, renderer);
            OutputMixerComponent mixer;
            mixer.getProperties().set (JuceSkinAdapter::styleProperty, "channelMixer.named");
            mixer.setLookAndFeel (&adapter);
            mixer.setSize (360, 520);
            mixer.setState (OutputLayout::nineOneSix, defaultOutputChannelMix(), {});
            auto* viewport = dynamic_cast<juce::Viewport*> (mixer.getChildComponent (0));
            expect (viewport != nullptr);
            if (viewport != nullptr)
                for (auto* row : viewport->getViewedComponent()->getChildren())
                {
                    expectEquals (row->getWidth(), 172);
                    for (auto* control : row->getChildren())
                        expect (row->getLocalBounds().contains (control->getBounds()), control->getTitle());
                }
            mixer.setLookAndFeel (nullptr);
        }

        beginTest ("self-contained pre-lyrics packages compile without optional lyrics renderers or window layouts");
        {
            SkinValidationReport legacyReport;
            std::vector<SkinPackage::EmbeddedFile> files;
            for (const auto& path : foundationPackage.listFiles())
            {
                if (path == "manifest.json")
                {
                    auto manifest = juce::JSON::parse (foundationPackage.readText (path, legacyReport));
                    manifest.getDynamicObject()->setProperty ("id", "com.example.legacy-player");
                    manifest.getDynamicObject()->setProperty ("minAppVersion", "0.9.0");
                    auto layouts = manifest.getProperty ("entrypoints", {}).getProperty ("layouts", {});
                    layouts.getDynamicObject()->removeProperty ("immersive");
                    layouts.getDynamicObject()->removeProperty ("mini");
                    layouts.getDynamicObject()->removeProperty ("online");
                    files.push_back ({ path, bytes (juce::JSON::toString (manifest)) });
                }
                else if (path == "components/index.json")
                {
                    auto index = juce::JSON::parse (foundationPackage.readText (path, legacyReport));
                    index.getDynamicObject()->removeProperty ("lyrics");
                    index.getDynamicObject()->removeProperty ("visualizer");
                    index["textButton"].getDynamicObject()->removeProperty ("online");
                    index.getDynamicObject()->removeProperty ("onlineCatalog");
                    index.getDynamicObject()->removeProperty ("musicSources");
                    index["label"].getDynamicObject()->removeProperty ("playbackTitle");
                    for (const auto& group : index.getDynamicObject()->getProperties())
                    {
                        auto* styles = group.value.getDynamicObject();
                        juce::StringArray consoleStyles;
                        for (const auto& style : styles->getProperties())
                            if (style.name.toString().startsWith ("console")) consoleStyles.add (style.name.toString());
                        for (const auto& style : consoleStyles) styles->removeProperty (style);
                    }
                    index["channelMixer"].getDynamicObject()->removeProperty ("strips");
                    index.getDynamicObject()->setProperty ("outputCalibration", juce::JSON::parse (calibrationIndex013));
                    index["linearSlider"].getDynamicObject()->removeProperty ("stripGain");
                    index["progressBar"].getDynamicObject()->removeProperty ("stripMeter");
                    index["progressBar"].getDynamicObject()->removeProperty ("sourceActivity");
                    for (const auto* tableStyle : { "default", "list" })
                        index["table"][tableStyle]["slots"].getDynamicObject()->setProperty ("cell.title", "label.default");
                    files.push_back ({ path, bytes (juce::JSON::toString (index)) });
                }
                else if (path == "components/output-calibration.json")
                    files.push_back ({ path, bytes (calibration013) });
                else if (path == "components/popup-menu.json")
                    files.push_back ({ path, bytes (legacyPopup) });
                else if (path == "components/progress-bar.json")
                {
                    auto renderer = juce::JSON::parse (foundationPackage.readText (path, legacyReport));
                    const auto linearLayers = renderer["layers"][0]["children"];
                    renderer.getDynamicObject()->setProperty ("layers", linearLayers);
                    files.push_back ({ path, bytes (juce::JSON::toString (renderer)) });
                }
                else if (path.startsWith ("layouts/") && path.endsWith (".json"))
                {
                    auto layout = juce::JSON::parse (foundationPackage.readText (path, legacyReport));
                    layout.getDynamicObject()->removeProperty ("breakpoints");
                    useLegacyDeck (layout, "0.9.0");
                    layout.getDynamicObject()->removeProperty ("settingsSections");
                    const auto prune = [&] (auto&& self, juce::var node) -> void
                    {
                        if (node.hasProperty ("child")) self (self, node["child"]);
                        const auto condition = node["visibleWhen"].toString();
                        if (condition == "view.queueOpen or view.effectsBrowserOpen")
                            node.getDynamicObject()->setProperty ("visibleWhen", "view.queueOpen");
                        else if (condition.isNotEmpty() && ! condition.contains ("view.queueOpen")
                                 && ! condition.contains ("view.lyricsOpen"))
                            node.getDynamicObject()->removeProperty ("visibleWhen");
                        if (node["presentation"].toString() == "fitRows")
                            node.getDynamicObject()->removeProperty ("presentation");
                        if (auto* children = node.getProperty ("children", {}).getArray())
                            for (int i = children->size(); --i >= 0;)
                            {
                                const auto child = children->getReference (i);
                                const auto component = child.getProperty ("component", {}).toString();
                                if (child.getProperty ("id", {}).toString() == "lyrics-column"
                                    || child["id"].toString() == "settings-navigation" || child["id"].toString() == "settings-content-device-row-input"
                                    || component == "settings.sources.panel" || component.startsWith ("lyrics.") || component.startsWith ("settings.audio.input")
                                    || component == "player.fullscreen"
                                    || component == "player.mini") children->remove (i);
                                else self (self, child);
                            }
                    };
                    prune (prune, layout.getProperty ("root", {}));
                    files.push_back ({ path, bytes (juce::JSON::toString (layout)) });
                }
                else files.push_back ({ path, foundationPackage.readBinary (path, legacyReport) });
            }
            const auto legacy = embedded ("legacy-player", std::move (files), legacyReport);
            const auto compiled = legacy ? SkinCompiler::compile (*legacy, {}, legacyReport) : nullptr;
            expect (compiled != nullptr, legacyReport.toText());
            if (compiled)
            {
                expect (compiled->resolveStyle (SkinRenderTarget::lyrics, {}) == nullptr);
                expect (! compiled->layouts.contains (SkinLayoutEntry::mini));
                expect (! compiled->layouts.contains (SkinLayoutEntry::immersive));
                expectEquals (static_cast<int> (compiled->layouts.size()), 4);
                juce::TemporaryFile scratch;
                const auto root = scratch.getFile(), packageRoot = root.getChildFile ("legacy");
                for (const auto& path : legacy->listFiles())
                {
                    const auto file = packageRoot.getChildFile (path);
                    expect (file.getParentDirectory().createDirectory().wasOk());
                    const auto data = legacy->readBinary (path, legacyReport);
                    expect (file.replaceWithData (data.getData(), data.getSize()), path);
                }
                SkinManager manager;
                expect (manager.initialise (root.getChildFile ("installed"), legacyReport));
                expect (! manager.importSkin (packageRoot).hasErrors());
                expect (manager.activate ({ compiled->manifest.id, compiled->manifest.version }, false, legacyReport),
                        legacyReport.toText());
                const auto selected = manager.activeSession();
                if (selected)
                {
                    expectEquals (selected->compiledSkin()->manifest.id, compiled->manifest.id);
                    const auto online = manager.sessionForSourcePage (SkinLayoutEntry::online, SettingsSection::audio, selected);
                    const auto sources = manager.sessionForSourcePage (SkinLayoutEntry::settings, SettingsSection::sources, selected);
                    expect (online && online == sources && online != selected && online->compiledSkin()->layouts.contains (SkinLayoutEntry::online));
                    expect (manager.activeSession() == selected && manager.sessionForSourcePage (
                        SkinLayoutEntry::listening, SettingsSection::audio, selected) == selected);
                }
                expect (root.deleteRecursively());
            }
        }

        SkinValidationReport defaultReport;
        const auto defaultPackage = SkinBuiltInPackages::create (
            SkinBuiltInPackages::Package::defaultSkin, defaultReport);
        const auto defaultSkin = defaultPackage && foundation
            ? SkinCompiler::compile (*defaultPackage, foundation, defaultReport) : nullptr;
        expect (defaultSkin != nullptr, defaultReport.toText());
        if (defaultSkin)
        {
            expectEquals (defaultSkin->manifest.id, juce::String ("builtin.default"));
            expect (defaultSkin->resolveStyle (SkinRenderTarget::surface,
                                               "surface.studio") != nullptr);
            expect (defaultSkin->resolveStyle (SkinRenderTarget::surface,
                                               "surface.listening") != nullptr);
            expect (defaultSkin->resolveStyle (SkinRenderTarget::rotarySlider,
                                               "rotarySlider.listening") != nullptr);
            expect (defaultSkin->resolveStyle (SkinRenderTarget::scrollBar,
                                               "scrollBar.default")
                    == &defaultSkin->renderers.at ("scrollBar.default"));
            expect (defaultSkin->resolveStyle (SkinRenderTarget::popupMenu,
                                               "popupMenu.default")
                    == &defaultSkin->renderers.at ("popupMenu.default"));
            expect (defaultSkin->resolveStyle (SkinRenderTarget::tooltip,
                                               "tooltip.default")
                    == &defaultSkin->renderers.at ("tooltip.default"));
            expect (defaultSkin->layouts.at (SkinLayoutEntry::listening).listeningViews
                    == std::vector { ListeningView::deck, ListeningView::artwork, ListeningView::lyrics, ListeningView::visualizer });
        }

        beginTest ("plug-in chooser accepts row or legacy owner focus and rejects missing feedback");
        if (defaultPackage && foundation)
            for (const auto& focus : { juce::String ("row"), juce::String ("owner"), juce::String ("none"), juce::String ("readonly") })
            {
                SkinValidationReport report;
                std::vector<SkinPackage::EmbeddedFile> files;
                for (const auto& path : defaultPackage->listFiles())
                {
                    if (path.endsWith ("ChooserRow.json") || path.endsWith ("Chooser.json"))
                    {
                        auto document = juce::JSON::parse (defaultPackage->readText (path, report));
                        if (path.endsWith ("ChooserRow.json") && (focus == "owner" || focus == "none"))
                            document.getDynamicObject()->removeProperty ("variants");
                        if (path.endsWith ("Chooser.json") && focus == "owner")
                            document.getDynamicObject()->setProperty ("variants", juce::JSON::parse (
                                R"({"focused":{"body.fill":"#FF0000FF"}})"));
                        files.push_back ({ path, bytes (juce::JSON::toString (document, true)) });
                    }
                    else if (focus == "readonly" && path == "layouts/settings.json")
                    {
                        auto layout = juce::JSON::parse (defaultPackage->readText (path, report));
                        const auto replace = [&] (auto&& self, juce::var value) -> void
                        {
                            if (value.getProperty ("component", {}).toString() == "settings.plugins.knownList")
                                value.getDynamicObject()->setProperty ("style", "pluginList.listeningChooser");
                            if (auto* object = value.getDynamicObject())
                                for (const auto& property : object->getProperties()) self (self, property.value);
                            else if (auto* array = value.getArray())
                                for (const auto& child : *array) self (self, child);
                        };
                        replace (replace, layout);
                        files.push_back ({ path, bytes (juce::JSON::toString (layout, true)) });
                    }
                    else files.push_back ({ path, defaultPackage->readBinary (path, report) });
                }
                const auto package = embedded ("chooser-focus-" + focus, std::move (files), report);
                expect (package.has_value(), report.toText());
                if (! package) continue;
                const auto compiled = SkinCompiler::compile (*package, foundation, report);
                if (focus == "none" || focus == "readonly")
                {
                    expect (compiled == nullptr);
                    expect (report.hasCode ("RENDER004"), report.toText());
                }
                else expect (compiled != nullptr, report.toText());
            }

        beginTest ("playlist card surfaces own visible focus validation");
        if (defaultPackage && foundation)
            for (const auto cardOwnsFocus : { false, true })
            {
                SkinValidationReport report;
                std::vector<SkinPackage::EmbeddedFile> files;
                for (const auto& path : defaultPackage->listFiles())
                {
                    const auto gridRenderer = path.endsWith ("-collection-grid.json");
                    if (gridRenderer || (! cardOwnsFocus && path.endsWith ("-collection-surface.json")))
                    {
                        auto renderer = juce::JSON::parse (defaultPackage->readText (path, report));
                        if (gridRenderer)
                        {
                            renderer.getDynamicObject()->removeProperty ("variants");
                            if (! cardOwnsFocus)
                                renderer.getDynamicObject()->setProperty ("variants", juce::JSON::parse (
                                    R"json({"focused":{"background.fill":"#FFFFFFFF"}})json"));
                        }
                        else renderer.getProperty ("variants", {}).getDynamicObject()->removeProperty ("focused");
                        files.push_back ({ path, bytes (juce::JSON::toString (renderer, true)) });
                    }
                    else files.push_back ({ path, defaultPackage->readBinary (path, report) });
                }
                const auto package = embedded (cardOwnsFocus ? "card-focus-only" : "grid-focus-only",
                                               std::move (files), report);
                expect (package.has_value(), report.toText());
                if (! package) continue;
                const auto skin = SkinCompiler::compile (*package, foundation, report);
                if (cardOwnsFocus)
                    expect (skin != nullptr, "The grid itself cannot receive keyboard focus. " + report.toText());
                else
                {
                    expect (skin == nullptr, "A focused grid background cannot replace the card's focus feedback.");
                    expect (report.hasCode ("RENDER004"), report.toText());
                }
            }

        beginTest ("complete packages compile named ancillary styles and require default fallbacks");
        if (foundation)
        {
            SkinValidationReport report;
            auto index = juce::JSON::parse (foundationPackage.readText ("components/index.json", report));
            auto layout = juce::JSON::parse (foundationPackage.readText ("layouts/effects.json", report));
            auto manifest = juce::JSON::parse (foundationPackage.readText ("manifest.json", report));
            manifest.getDynamicObject()->setProperty ("id", "com.example.ancillary-variants");
            auto listeningStyles = juce::var (new juce::DynamicObject());
            auto studioStyles = juce::var (new juce::DynamicObject());
            for (const auto* target : { "popupMenu", "tooltip", "scrollBar" })
            {
                auto group = index.getProperty (target, {});
                group.getDynamicObject()->setProperty ("studio", group.getProperty ("default", {}));
                group.getDynamicObject()->setProperty ("listening", group.getProperty ("default", {}));
                listeningStyles.getDynamicObject()->setProperty (target, juce::String (target) + ".listening");
                studioStyles.getDynamicObject()->setProperty (target, juce::String (target) + ".studio");
            }
            layout.getDynamicObject()->setProperty ("ancillaryStyles", listeningStyles);
            auto studioRoot = layout.getProperty ("root", {}).clone();
            const auto suffixIds = [&] (const auto& self, juce::var node) -> void
            {
                if (! node.isObject()) return;
                node.getDynamicObject()->setProperty ("id", node.getProperty ("id", {}).toString() + "-studio");
                if (const auto* children = node.getProperty ("children", {}).getArray())
                    for (const auto& child : *children) self (self, child);
                self (self, node.getProperty ("child", {}));
            };
            suffixIds (suffixIds, studioRoot);
            auto condition = juce::var (new juce::DynamicObject());
            condition.getDynamicObject()->setProperty ("workspace", "studio");
            auto breakpoint = juce::var (new juce::DynamicObject());
            breakpoint.getDynamicObject()->setProperty ("when", condition);
            breakpoint.getDynamicObject()->setProperty ("root", studioRoot);
            breakpoint.getDynamicObject()->setProperty ("ancillaryStyles", studioStyles);
            layout.getDynamicObject()->setProperty ("breakpoints", juce::Array<juce::var> { breakpoint });
            std::vector<SkinPackage::EmbeddedFile> files;
            for (const auto& path : foundationPackage.listFiles())
            {
                if (path == "manifest.json") files.push_back ({ path, bytes (juce::JSON::toString (manifest, true)) });
                else if (path == "components/index.json") files.push_back ({ path, bytes (juce::JSON::toString (index, true)) });
                else if (path == "layouts/effects.json") files.push_back ({ path, bytes (juce::JSON::toString (layout, true)) });
                else files.push_back ({ path, foundationPackage.readBinary (path, report) });
            }
            const auto package = embedded ("ancillary-variants", files, report);
            const auto skin = package ? SkinCompiler::compile (*package, {}, report) : nullptr;
            expect (skin != nullptr, report.toText());
            if (skin)
                for (const auto workspace : { WorkspaceMode::studio, WorkspaceMode::listening })
                {
                    const auto resolved = SkinLayoutEngine::resolve (skin->layouts.at (SkinLayoutEntry::effects),
                        { 0, 0, 1240, 800 }, 1.0f, report, workspace);
                    expect (resolved.has_value(), report.toText());
                    if (! resolved) continue;
                    for (const auto target : { SkinRenderTarget::popupMenu, SkinRenderTarget::tooltip,
                                               SkinRenderTarget::scrollBar })
                    {
                        const auto name = skinRenderTargetName (target);
                        const auto requested = resolved->ancillaryStyles.at (name);
                        expectEquals (requested, name + "." + toString (workspace));
                        expect (skin->resolveStyle (target, requested) == &skin->renderers.at (requested));
                        expect (skin->resolveStyle (target, {}) == &skin->renderers.at (name + ".default"));
                    }
                }
            for (const auto* target : { "popupMenu", "tooltip", "scrollBar" })
            {
                auto missingDefault = index.clone();
                missingDefault.getProperty (target, {}).getDynamicObject()->removeProperty ("default");
                auto incompleteFiles = files;
                for (auto& file : incompleteFiles)
                    if (file.path == "components/index.json")
                        file.bytes = bytes (juce::JSON::toString (missingDefault, true));
                SkinValidationReport missingReport;
                const auto incomplete = embedded ("ancillary-without-default", std::move (incompleteFiles), missingReport);
                expect (incomplete && ! SkinCompiler::compile (*incomplete, {}, missingReport));
                expect (missingReport.hasCode ("RENDER004"), missingReport.toText());
            }
        }

        beginTest ("state-conditioned breakpoints require 0.12 even with legacy context or constant expressions");
        for (const auto* condition : { "view.queueOpen", "view.lyricsOpen", "true" })
        for (const auto* version : { "0.11.0", "0.12.0" })
        {
            SkinValidationReport report;
            auto layout = juce::JSON::parse (foundationPackage.readText ("layouts/listening.json", report));
            useLegacyDeck (layout, "0.11.0");
            auto* when = new juce::DynamicObject();
            when->setProperty ("state", condition);
            auto* branch = new juce::DynamicObject();
            branch->setProperty ("when", juce::var (when));
            auto branchRoot = layout["root"].clone();
            const auto prefixIds = [] (const auto& self, juce::var node) -> void
            {
                if (! node.isObject()) return;
                node.getDynamicObject()->setProperty ("id", "conditional-" + node["id"].toString());
                if (const auto* children = node.getProperty ("children", {}).getArray())
                    for (const auto& child : *children) self (self, child);
                self (self, node.getProperty ("child", {}));
            };
            prefixIds (prefixIds, branchRoot);
            branch->setProperty ("root", branchRoot);
            layout.getDynamicObject()->setProperty ("breakpoints", juce::Array<juce::var> { juce::var (branch) });
            const auto package = embedded ("state-breakpoint", {
                { "manifest.json", bytes (manifestFor ("test.state-breakpoint", "\"layouts\":{\"listening\":\"listening.json\"}", 1, version, "\"layouts\"")) },
                { "listening.json", bytes (juce::JSON::toString (layout)) }
            }, report);
            expect (package.has_value(), report.toText());
            if (package)
            {
                const auto skin = SkinCompiler::compile (*package, foundation, report);
                expect ((skin != nullptr) == (juce::String (version) == "0.12.0"), report.toText());
                expect (report.hasCode ("COMPAT005") == (juce::String (version) == "0.11.0"), report.toText());
            }
        }

        beginTest ("font sizing declarations require the supporting application version");
        for (const auto* version : { "0.11.0", "0.12.0" })
        {
            SkinValidationReport report;
            const auto package = embedded ("font-sizing", {
                { "manifest.json", bytes (manifestFor ("test.font-sizing", "\"tokens\":\"tokens.json\"", 1, version)) },
                { "tokens.json", bytes (R"({"fonts":{"body":{"families":["Avenir Next","sans-serif"],"weight":400,"sizeUnit":"em"}}})") }
            }, report);
            expect (package.has_value(), report.toText());
            if (package)
            {
                const auto skin = SkinCompiler::compile (*package, foundation, report);
                expect ((skin != nullptr) == (juce::String (version) == "0.12.0"), report.toText());
                expect (report.hasCode ("COMPAT005") == (juce::String (version) == "0.11.0"), report.toText());
            }
        }

        beginTest ("console slot overrides require the first host with those slots");
        for (const auto* version : { "0.13.0", "0.14.0" })
        {
            SkinValidationReport report;
            const auto package = embedded ("console-slot-version", {
                { "manifest.json", bytes (manifestFor ("test.console-slots", R"("components":"components/index.json")", 1, version, R"("renderers")")) },
                { "components/index.json", bytes (R"({"channelMixer":{"custom":{"renderer":"components/panel.json","slots":{"master.vu":"outputStage.default"}}}})") },
                { "components/panel.json", foundationPackage.readBinary ("components/channelMixer-console.json", report) }
            }, report);
            const auto skin = package ? SkinCompiler::compile (*package, foundation, report) : nullptr;
            expect ((skin != nullptr) == (juce::String (version) == "0.14.0"), report.toText());
            expect (report.hasCode ("COMPAT005") == (juce::String (version) == "0.13.0"), report.toText());
        }

        beginTest ("a progress renderer using the activity phase requires 0.14 even without an owner");
        for (const auto* version : { "0.13.0", "0.14.0" })
        {
            SkinValidationReport report;
            const auto package = embedded ("activity-version", {
                { "manifest.json", bytes (manifestFor ("test.activity", R"("components":"components/index.json")", 1, version, R"("renderers")")) },
                { "components/index.json", bytes (R"({"progressBar":{"activity":"components/wait.json"}})") },
                { "components/wait.json", foundationPackage.readBinary ("components/sourceActivity.json", report) }
            }, report);
            const auto skin = package ? SkinCompiler::compile (*package, foundation, report) : nullptr;
            expect ((skin != nullptr) == (juce::String (version) == "0.14.0"), report.toText());
            expect (report.hasCode ("COMPAT005") == (juce::String (version) == "0.13.0"), report.toText());
        }

        beginTest ("the public globe material belongs to the 0.13 Online button contract");
        for (const auto* version : { "0.12.0", "0.13.0" })
        {
            SkinValidationReport report;
            const auto package = embedded ("online-icon", {
                { "manifest.json", bytes (manifestFor ("test.online-icon", R"("components":"components/index.json")", 1, version, R"("renderers")")) },
                { "components/index.json", bytes (R"({"textButton":{"catalogue":{"renderer":"components/button.json","slots":{"icon.globe":"surface.icon"}}}})") },
                { "components/button.json", foundationPackage.readBinary ("components/leading-button.json", report) }
            }, report);
            expect ((package && SkinCompiler::compile (*package, foundation, report)) == (juce::String (version) == "0.13.0"), report.toText());
            expect (report.hasCode ("COMPAT005") == (juce::String (version) == "0.12.0"), report.toText());
        }

        beginTest ("VU reference renderer context requires the 0.13 display contract");
        for (const auto* version : { "0.12.0", "0.13.0" })
        {
            SkinValidationReport report;
            const auto package = embedded ("vu-reference", {
                { "manifest.json", bytes (manifestFor ("test.vu-reference", R"("components":"components/index.json")", 1, version, R"("renderers")")) },
                { "components/index.json", bytes (R"({"outputStage":{"reference":"components/reference.json"}})") },
                { "components/reference.json", bytes (R"({"apiVersion":1,"target":"outputStage","layers":[{"id":"value","type":"rect","frame":{"x":0,"y":0,"width":10,"height":{"$expr":"-meter.vuReferenceDb"}},"fill":"#FFFFFFFF"}]})") }
            }, report);
            expect ((package && SkinCompiler::compile (*package, foundation, report)) == (juce::String (version) == "0.13.0"), report.toText());
            expect (report.hasCode ("COMPAT005") == (juce::String (version) == "0.12.0"), report.toText());
        }

        beginTest ("VU detector readings require the 0.14 renderer contract");
        for (const auto* version : { "0.13.0", "0.14.0" })
        {
            SkinValidationReport report;
            const auto package = embedded ("vu-meter", {
                { "manifest.json", bytes (manifestFor ("test.vu-meter", R"("components":"components/index.json")", 1, version, R"("renderers")")) },
                { "components/index.json", bytes (R"({"outputStage":{"vu":"components/vu.json"}})") },
                { "components/vu.json", bytes (R"({"apiVersion":1,"target":"outputStage","layers":[{"id":"level","type":"rect","frame":{"x":0,"y":0,"width":{"$expr":"meter.channels[0].vuRatio * 10"},"height":{"$expr":"60 + meter.channels[1].vuDb"}},"fill":"#FFFFFFFF"}]})") }
            }, report);
            expect ((package && SkinCompiler::compile (*package, foundation, report)) == (juce::String (version) == "0.14.0"), report.toText());
            expect (report.hasCode ("COMPAT005") == (juce::String (version) == "0.13.0"), report.toText());
        }

        beginTest ("Output format requires app 0.14");
        for (const auto* version : { "0.13.0", "0.14.0" })
        {
            SkinValidationReport report;
            const auto package = embedded ("output-format", {
                { "manifest.json", bytes (manifestFor ("test.output-format", R"("components":"components/index.json")", 1, version, R"("renderers")")) },
                { "components/index.json", bytes (R"({"outputStage":{"route":"components/route.json"}})") },
                { "components/route.json", bytes (R"({"apiVersion":1,"target":"outputStage","layers":[{"id":"status","type":"rect","visible":{"$expr":"output.formatText != ''"},"frame":{"x":0,"y":0,"width":10,"height":10},"fill":"#FFFFFFFF"}]})") }
            }, report);
            expect ((package && SkinCompiler::compile (*package, foundation, report)) == (juce::String (version) == "0.14.0"), report.toText());
            expect (report.hasCode ("COMPAT005") == (juce::String (version) == "0.13.0"), report.toText());
        }

        beginTest ("Speaker map and meter bank fields require app 0.14");
        for (const auto* version : { "0.13.0", "0.14.0" })
        {
            SkinValidationReport report;
            const auto package = embedded ("surround-meter", {
                { "manifest.json", bytes (manifestFor ("test.surround-meter", R"("components":"components/index.json")", 1, version, R"("renderers")")) },
                { "components/index.json", bytes (R"({"outputStage":{"room":"components/room.json"}})") },
                { "components/room.json", foundationPackage.readBinary ("components/console-surround.json", report) }
            }, report);
            expect ((package && SkinCompiler::compile (*package, foundation, report)) == (juce::String (version) == "0.14.0"), report.toText());
            expect (report.hasCode ("COMPAT005") == (juce::String (version) == "0.13.0"), report.toText());
        }

        beginTest ("source and grouped Settings expressions declare app 0.13");
        for (const auto* version : { "0.12.0", "0.13.0" })
        for (const auto* condition : { "'sources' != view.settingsSection", "'sources' != view.settingsGroup" })
        {
            SkinValidationReport report;
            auto layout = juce::JSON::parse (foundationPackage.readText ("layouts/listening.json", report));
            layout.getDynamicObject()->removeProperty ("breakpoints");
            useLegacyDeck (layout, "0.12.0");
            auto* header = layout["root"]["children"][0]["children"][0]["children"].getArray();
            if (! header) { expect (false); return; }
            header->getReference (0).getDynamicObject()->setProperty ("visibleWhen", condition);
            const auto package = embedded ("source-condition", {
                { "manifest.json", bytes (manifestFor ("test.source-condition", R"("layouts":{"listening":"layouts/player.json"})", 1, version, R"("layouts")")) },
                { "layouts/player.json", bytes (juce::JSON::toString (layout)) }
            }, report);
            expect ((package && SkinCompiler::compile (*package, foundation, report)) == (juce::String (version) == "0.13.0"), report.toText());
            expect (report.hasCode ("COMPAT005") == (juce::String (version) == "0.12.0"), report.toText());
        }

        beginTest ("popup padding declarations require 0.12 while inherited defaults remain compatible");
        if (foundation)
            for (const auto* padding : { "", "6", R"({"$ref":"metrics.radius"})", R"({"$expr":"3 + 3"})" })
                for (const auto* version : { "0.11.0", "0.12.0" })
                {
                    SkinValidationReport report;
                    auto renderer = juce::JSON::parse (legacyPopup);
                    const auto declared = juce::String (padding).isNotEmpty();
                    if (declared)
                    {
                        auto* controlStyle = new juce::DynamicObject();
                        controlStyle->setProperty ("padding", juce::JSON::fromString (padding));
                        renderer.getDynamicObject()->setProperty ("controlStyle", juce::var (controlStyle));
                    }
                    const auto package = embedded ("popup-version", {
                        { "manifest.json", bytes (manifestFor ("test.popup-version", "\"components\":\"components/index.json\"",
                                                               1, version, "\"renderers\"")) },
                        { "components/index.json", bytes (R"({"popupMenu":{"default":"components/popup.json"}})") },
                        { "components/popup.json", bytes (juce::JSON::toString (renderer)) }
                    }, report);
                    const auto skin = package ? SkinCompiler::compile (*package, foundation, report) : nullptr;
                    const auto supported = ! declared || juce::String (version) == "0.12.0";
                    expect ((skin != nullptr) == supported, report.toText());
                    expect (report.hasCode ("COMPAT005") == ! supported, report.toText());
                    if (skin && ! declared)
                    {
                        const auto* style = skin->resolveStyle (SkinRenderTarget::popupMenu, "default");
                        expect (style != nullptr && style->renderer.controlStyle.has_value());
                        if (style != nullptr && style->renderer.controlStyle)
                            expect (style->renderer.controlStyle->properties.contains ("padding"));
                    }
                }

        beginTest ("Popup action columns require app 0.14 only when declared locally");
        for (const auto* version : { "0.13.0", "0.14.0" })
        {
            SkinValidationReport report;
            const auto package = embedded ("popup-actions", {
                { "manifest.json", bytes (manifestFor ("test.popup-actions", R"("components":"components/index.json")",
                                                       1, version, R"("renderers")")) },
                { "components/index.json", bytes (R"({"popupMenu":{"default":"components/popup.json"}})") },
                { "components/popup.json", foundationPackage.readBinary ("components/popup-menu.json", report) }
            }, report);
            const auto skin = package ? SkinCompiler::compile (*package, foundation, report) : nullptr;
            const bool supported = juce::String (version) == "0.14.0";
            expect ((skin != nullptr) == supported, report.toText());
            expect (report.hasCode ("COMPAT005") == ! supported, report.toText());
        }

        beginTest ("legacy lyrics padding keeps its original application compatibility");
        if (foundation)
        {
            SkinValidationReport report;
            const auto package = embedded ("lyrics-padding-version", {
                { "manifest.json", bytes (manifestFor ("test.lyrics-padding-version", "\"components\":\"components/index.json\"",
                                                       1, "0.11.0", "\"renderers\"")) },
                { "components/index.json", bytes (R"({"lyrics":{"default":{"renderer":"components/lyrics.json","slots":{"line.text":"label.lyricsDocumentLine","empty.title":"label.lyricsEmptyTitle","empty.detail":"label.lyricsEmptyDetail"}}}})") },
                { "components/lyrics.json", foundationPackage.readBinary ("components/lyrics-document.json", report) }
            }, report);
            expect (package && SkinCompiler::compile (*package, foundation, report) != nullptr, report.toText());
            expect (! report.hasCode ("COMPAT005"), report.toText());
        }

        beginTest ("effect-slot byline contexts require 0.12 while literal text remains compatible");
        if (foundation)
            for (const auto* text : { R"({"$context":"slot.byline"})", R"({"$expr":"slot.byline"})", R"("slot.byline")" })
                for (const auto* version : { "0.11.0", "0.12.0" })
                {
                    SkinValidationReport report;
                    auto renderer = juce::JSON::parse (foundationPackage.readText ("components/label.json", report));
                    renderer["layers"][0].getDynamicObject()->setProperty ("text", juce::JSON::fromString (text));
                    const auto package = embedded ("byline-version", {
                        { "manifest.json", bytes (manifestFor ("test.byline-version", "\"components\":\"components/index.json\"",
                                                               1, version, "\"renderers\"")) },
                        { "components/index.json", bytes (R"({
                            "label":{"byline":"components/byline.json"},
                            "effectChain":{"default":{"renderer":"components/chain.json","slots":{"slot.name":"label.byline"}}}
                        })") },
                        { "components/byline.json", bytes (juce::JSON::toString (renderer)) },
                        { "components/chain.json", foundationPackage.readBinary ("components/effect-chain.json", report) }
                    }, report);
                    const auto skin = package ? SkinCompiler::compile (*package, foundation, report) : nullptr;
                    const auto context = juce::JSON::fromString (text).isObject();
                    const auto supported = ! context || juce::String (version) == "0.12.0";
                    expect ((skin != nullptr) == supported, report.toText());
                    expect (report.hasCode ("COMPAT005") == ! supported, report.toText());
                }

        beginTest ("split time presentation checks base and breakpoint roots without changing legacy time labels");
        if (foundation)
            for (const auto* location : { "legacy", "root", "breakpoint" })
                for (const auto* version : { "0.11.0", "0.12.0" })
                {
                    SkinValidationReport report;
                    auto layout = juce::JSON::parse (foundationPackage.readText ("layouts/listening.json", report));
                    layout.getDynamicObject()->removeProperty ("breakpoints");
                    useLegacyDeck (layout, "0.11.0");
                    const auto split = juce::String (location) != "legacy";
                    if (split)
                    {
                        const auto inBreakpoint = juce::String (location) == "breakpoint";
                        auto root = inBreakpoint ? layout["root"].clone() : layout["root"];
                        const auto visit = [&] (auto&& self, juce::var node) -> void
                        {
                            if (! node.isObject()) return;
                            if (inBreakpoint)
                                node.getDynamicObject()->setProperty ("id", "split-" + node["id"].toString());
                            if (node.getProperty ("component", {}).toString() == "transport.time")
                                node.getDynamicObject()->setProperty ("presentation", "split");
                            if (const auto* children = node.getProperty ("children", {}).getArray())
                                for (const auto& child : *children) self (self, child);
                            self (self, node.getProperty ("child", {}));
                        };
                        visit (visit, root);
                        if (inBreakpoint)
                        {
                            auto* branch = new juce::DynamicObject();
                            branch->setProperty ("when", juce::JSON::parse (R"({"workspace":"studio"})"));
                            branch->setProperty ("root", root);
                            layout.getDynamicObject()->setProperty ("breakpoints", juce::Array<juce::var> { juce::var (branch) });
                        }
                    }
                    const auto package = embedded ("split-time-version", {
                        { "manifest.json", bytes (manifestFor ("test.split-time-version", "\"layouts\":{\"listening\":\"listening.json\"}",
                                                               1, version, "\"layouts\"")) },
                        { "listening.json", bytes (juce::JSON::toString (layout)) }
                    }, report);
                    const auto skin = package ? SkinCompiler::compile (*package, foundation, report) : nullptr;
                    const auto supported = ! split || juce::String (version) == "0.12.0";
                    expect ((skin != nullptr) == supported, report.toText());
                    expect (report.hasCode ("COMPAT005") == ! supported, report.toText());
                }

        beginTest ("built-in typography retains semantic roles and renderer ownership");
        if (foundation && defaultSkin)
        {
            const auto* foundationBody = foundation->tokens.find<SkinFontValue> ("fonts.body");
            const auto* foundationTitle = foundation->tokens.find<SkinFontValue> ("fonts.title");
            expect (foundationBody != nullptr && foundationBody->weight == 400
                    && foundationBody->families[0] == "system-ui" && foundationBody->families.contains ("sans-serif"));
            expect (foundationTitle != nullptr && foundationTitle->weight == 600
                    && foundationTitle->families[0] == "system-ui" && foundationTitle->families.contains ("sans-serif"));
            const auto* body = defaultSkin->tokens.find<SkinFontValue> ("fonts.workspaceBody");
            const auto* medium = defaultSkin->tokens.find<SkinFontValue> ("fonts.workspaceMedium");
            const auto* title = defaultSkin->tokens.find<SkinFontValue> ("fonts.workspaceTitle");
            const auto* data = defaultSkin->tokens.find<SkinFontValue> ("fonts.workspaceData");
            expect (body && medium && title && data);
            if (body && medium && title && data)
            {
                expect (body->families.contains ("sans-serif") && medium->families.contains ("sans-serif")
                        && title->families.contains ("sans-serif"));
                expect (body->weight < medium->weight);
                expectEquals (body->families[0], juce::String ("system-ui"));
                expect (body->sizeUnit == SkinFontValue::SizeUnit::em);
                expect (title->sizeUnit == SkinFontValue::SizeUnit::em);
                expect (body->lineHeight.has_value());
                if (body->lineHeight) expectWithinAbsoluteError (*body->lineHeight, 1.45f, 0.001f);
                const auto* semibold = defaultSkin->tokens.find<SkinFontValue> ("fonts.workspaceSemibold");
                expect (semibold && semibold->weight == 600);
                expect (foundationBody->sizeUnit == SkinFontValue::SizeUnit::height);
                expect (data->lineHeight && body->lineHeight && *data->lineHeight <= *body->lineHeight);
            }
            for (const auto& theme : { juce::String ("studio"), juce::String ("listening") })
            {
                const auto& table = defaultSkin->renderers.at ("table." + theme);
                for (const auto* slot : { "header.text", "cell.title", "cell.location", "cell.duration" })
                {
                    expect (table.slotStyles.contains (slot), theme + ":" + slot);
                    if (! table.slotStyles.contains (slot)) continue;
                    const auto style = table.slotStyles.at (slot);
                    expect (style.startsWith ("label." + theme), style);
                    expect (defaultSkin->resolveSlotStyle (table, slot, SkinRenderTarget::label)
                            == &defaultSkin->renderers.at (style), style);
                }
                const auto& metadata = defaultSkin->renderers.at (table.slotStyles.at ("cell.location"));
                for (const auto* context : { "row.artist", "row.album", "text.primary" })
                    expect (metadata.renderer.contextPaths.contains (context), theme + ":" + context);
                const auto titleSize = numberProperty (defaultSkin->renderers.at ("label." + theme + "Title"),
                                                      "label", "fontSize").value_or (0.0);
                const auto bodySize = numberProperty (defaultSkin->renderers.at ("label." + theme),
                                                     "label", "fontSize").value_or (0.0);
                expect (bodySize > 0.0 && titleSize > bodySize, theme + " must distinguish title and body roles");
                for (const auto* suffix : { "", "Data", "Table" })
                {
                    const auto style = "label." + theme + suffix;
                    expect (defaultSkin->renderers.at (style).renderer.contextPaths.contains ("text.align"), style);
                }
                const auto icon = "surface." + theme + "OnPrimaryIcon";
                expect (defaultSkin->renderers.at (icon).renderer.contextPaths.contains ("icon.path"));
                expectEquals (defaultSkin->renderers.at ("textButton." + theme + "IconPrimary")
                                  .slotStyles.at ("icon.play"), icon);
                const auto& skinList = defaultSkin->renderers.at ("skinList." + theme);
                for (const auto* slot : { "row.surface", "row.name", "row.author", "row.version", "row.status" })
                    expect (skinList.slotStyles.contains (slot), theme + ":" + slot);
            }
            const auto& meter = defaultSkin->renderers.at ("outputStage.studio").renderer;
            for (const auto* context : { "meter.mode", "meter.channelCount", "item.peakDb", "item.label", "meter.interrupted" })
                expect (meter.contextPaths.contains (context), context);
            const auto channels = std::find_if (meter.baseLayers.begin(), meter.baseLayers.end(),
                [] (const auto& layer) { return layer.repeatSource == "meter.channels"; });
            expect (channels != meter.baseLayers.end() && channels->repeatLimit >= 16,
                    "Studio meters must use the actual channel list through 9.1.6");
            expectEquals (foundation->manifest.version, juce::String ("1.0.0"));
            expectEquals (foundation->manifest.minAppVersion, juce::String ("0.14.0"));
            expectEquals (foundation->manifest.license, juce::String ("AGPL-3.0-only"));
            expectEquals (defaultSkin->manifest.version, juce::String ("1.1.0"));
            expectEquals (defaultSkin->manifest.minAppVersion, juce::String ("0.14.0"));
            expectEquals (defaultSkin->manifest.license, juce::String ("AGPL-3.0-only"));
        }

        beginTest ("all built-in volume styles share the metal dial asset");
        if (defaultSkin)
            for (const auto* name : { "listening", "darkListening", "listeningCompactKnob", "studioCompactKnob" })
            {
                const auto& program = defaultSkin->renderers.at ("rotarySlider." + juce::String (name)).renderer;
                expect (std::any_of (program.baseLayers.begin(), program.baseLayers.end(), [] (const auto& layer)
                { return layer.id == "metal-face" && layer.primitive == SkinPrimitive::image; }), name);
            }

        beginTest ("skin status indicators remain inside translated status slots");
        if (defaultSkin)
            for (const auto* theme : { "listening", "studio" })
            {
                const auto& owner = defaultSkin->renderers.at ("skinList." + juce::String (theme));
                const auto* status = defaultSkin->resolveStyle (SkinRenderTarget::label, owner.slotStyles.at ("row.status"));
                expect (status != nullptr);
                if (status == nullptr) continue;
                juce::Image image (juce::Image::ARGB, 240, 64, true);
                juce::Graphics graphics (image);
                SkinRenderContext context;
                context.bounds = context.contentBounds = { 100, 20, 120, 28 };
                context.extraLookup = [] (std::string_view path) -> std::optional<SkinExpressionValue>
                { return path == "skin.active" ? std::optional<SkinExpressionValue> (true) : std::nullopt; };
                SilentFaultSink sink;
                SkinRenderer renderer (status->assets);
                expect (renderer.draw (graphics, status->renderer, context, true, sink) == SkinRenderStatus::ok);
                expect (image.getPixelAt (108, 34).getAlpha() > 0);
                expectEquals (static_cast<int> (image.getPixelAt (8, 14).getAlpha()), 0);
            }

        beginTest ("complete player view matrix preserves bounds, reachable controls and themed ancillary styles");
        if (defaultSkin)
            for (const auto& [entry, definition] : defaultSkin->layouts)
                for (const auto& state : definition.validationStates)
                    for (const auto small : { false, true })
                    {
                        const auto mini = entry == SkinLayoutEntry::mini;
                        const auto dimensions = mini ? (state.miniExpanded ? *definition.expandedSize
                            : small ? juce::Point<float> (380, 120) : *definition.preferredSize)
                            : small ? juce::Point<float> (1040, 700) : juce::Point<float> (1240, 800);
                        const juce::Rectangle<float> bounds (0, 0, dimensions.x, dimensions.y);
                        for (const auto workspace : { WorkspaceMode::studio, WorkspaceMode::listening })
                        {
                            if ((entry == SkinLayoutEntry::studio && workspace != WorkspaceMode::studio)
                                || (entry == SkinLayoutEntry::listening && workspace != WorkspaceMode::listening)) continue;
                            SkinValidationReport report;
                            const auto layout = SkinLayoutEngine::resolve (definition, bounds, 1, report, workspace, defaultSkin.get(), state);
                            expect (layout.has_value(), report.toText());
                            if (! layout) continue;
                            expect (layout->root.bounds == bounds);
                            const auto require = [&] (const char* id)
                            {
                                const auto* control = layout->component (id);
                                expect (control && control->visible && ! control->bounds.isEmpty(), id);
                                if (control)
                                {
                                    auto revealed = control->bounds;
                                    const auto reveal = [&] (auto&& self, const SkinResolvedNode& node) -> bool
                                    {
                                        if (&node == control) return true;
                                        for (const auto& child : node.children)
                                            if (self (self, child))
                                            {
                                                if (node.type == SkinLayoutNodeType::scroll)
                                                {
                                                    const auto view = node.scrollViewportBounds;
                                                    const auto content = node.scrollContentBounds;
                                                    expect (content.contains (revealed), juce::String (id) + " outside scroll content");
                                                    if (node.scrollVertical)
                                                        revealed.translate (0, -juce::jlimit (0.0f, juce::jmax (0.0f, content.getHeight() - view.getHeight()),
                                                            revealed.getBottom() - view.getBottom()));
                                                    else
                                                        revealed.translate (-juce::jlimit (0.0f, juce::jmax (0.0f, content.getWidth() - view.getWidth()),
                                                            revealed.getRight() - view.getRight()), 0);
                                                    expect (view.contains (revealed), juce::String (id) + " cannot be fully revealed by scrolling");
                                                }
                                                return true;
                                            }
                                        return false;
                                    };
                                    expect (reveal (reveal, layout->root));
                                    expect (bounds.contains (revealed), juce::String (id) + " outside window after scrolling");
                                }
                            };
                            require ("app.status");
                            const bool focusPage = (entry == SkinLayoutEntry::listening || entry == SkinLayoutEntry::immersive)
                                && workspace == WorkspaceMode::listening && state.listeningView != ListeningView::deck;
                            const bool tapeTransport = focusPage && state.listeningView == ListeningView::artwork
                                && state.artworkStyle == ArtworkStyle::tapeMachine && (! state.liveInput || state.systemMediaAvailable);
                            if (state.liveInput)
                            {
                                const bool transportVisible = ! tapeTransport && (state.controlsVisible || workspace == WorkspaceMode::studio);
                                if (transportVisible && ! state.systemMediaAvailable)
                                {
                                    require ("transport.liveLevel");
                                    if (entry != SkinLayoutEntry::mini)
                                    {
                                        const auto* processing = layout->component ("transport.playPause");
                                        const auto* meter = layout->component ("transport.liveLevel");
                                        if (processing && meter)
                                            expectWithinAbsoluteError (processing->bounds.getUnion (meter->bounds).getCentreX(),
                                                bounds.getCentreX(), 0.5f, "Monitoring controls must be centred in the window");
                                        const auto* device = layout->component ("transport.liveOutput");
                                        expect (device != nullptr);
                                        if (meter && device)
                                        {
                                            expectWithinAbsoluteError (device->bounds.getX(), meter->bounds.getX(), 0.5f);
                                            expectWithinAbsoluteError (device->bounds.getWidth(), meter->bounds.getWidth(), 0.5f);
                                            expect (device->bounds.getY() >= meter->bounds.getBottom());
                                        }
                                    }
                                }
                                else
                                    expect (layout->component ("transport.liveLevel") == nullptr);
                                for (const auto* id : { "queue.toggle", "queue.open", "library.browseQueue", "queue.table" })
                                    expect (layout->component (id) == nullptr, juce::String (id) + " is local music UI");
                                for (const auto* id : { "transport.systemShuffle", "transport.systemPrevious", "transport.systemPlayPause", "transport.systemNext", "transport.systemRepeat", "transport.systemSeek", "transport.systemTime" })
                                {
                                    if (state.systemMediaAvailable && transportVisible) require (id);
                                    else expect (layout->component (id) == nullptr);
                                }
                                if (transportVisible)
                                {
                                    const auto* processing = layout->component ("transport.playPause");
                                    for (const auto* id : { "transport.systemPrevious", "transport.systemPlayPause", "transport.systemNext" })
                                        if (const auto* media = layout->component (id))
                                        {
                                            expect (media->bounds.getWidth() >= 28.0f && media->bounds.getHeight() >= 28.0f);
                                            expect (processing && ! media->bounds.intersects (processing->bounds));
                                        }
                                }
                            }
                            if (entry == SkinLayoutEntry::mini) { require ("player.restore"); require ("player.mini.options"); require ("transport.playPause"); require ("transport.volume"); }
                            if (focusPage)
                            {
                                require (state.listeningView == ListeningView::visualizer ? "visualizer.view"
                                    : state.listeningView == ListeningView::lyrics ? "lyrics.view" : "artwork.cover");
                                if (state.controlsVisible) require ("player.view.deck");
                                if (state.controlsVisible && tapeTransport) require ("artwork.actions");
                                if (state.controlsVisible && ! tapeTransport) require ("transport.playPause");
                                else expect (layout->component ("transport.playPause") == nullptr);
                            }
                            else if (entry != SkinLayoutEntry::mini)
                            {
                                if (entry != SkinLayoutEntry::immersive)
                                    for (const auto* id : { "player.open", "library.open", "settings.open" }) require (id);
                                const auto playerPage = entry == SkinLayoutEntry::studio || entry == SkinLayoutEntry::listening || entry == SkinLayoutEntry::immersive;
                                for (const auto* id : { "workspace.studio", "workspace.listening" })
                                    if (playerPage) require (id);
                                    else expect (layout->component (id) == nullptr, "Workspace switches belong to Now playing");
                                if (entry == SkinLayoutEntry::online)
                                {
                                    require (state.librarySearch ? "library.globalSearch.panel" : "library.online.panel");
                                    expect (layout->component (state.librarySearch ? "library.online.panel" : "library.globalSearch.panel") == nullptr);
                                    if (state.librarySearch) require ("library.breadcrumb");
                                }
                                if (entry == SkinLayoutEntry::library)
                                {
                                    const auto* title = layout->component ("library.breadcrumb");
                                    const auto* create = layout->component ("library.newPlaylist");
                                    require ("library.breadcrumb");
                                    if (state.libraryHome)
                                    {
                                        require ("library.home.panel");
                                        expect (create == nullptr && layout->component ("library.grid") == nullptr);
                                    }
                                    else
                                    {
                                        require ("library.grid");
                                        expect (layout->component ("library.home.panel") == nullptr);
                                        expect (title && create && std::abs (title->bounds.getCentreY() - create->bounds.getCentreY()) < 1.0f,
                                                "Playlist creation belongs to the page header");
                                    }
                                }
                                if (entry == SkinLayoutEntry::effects)
                                {
                                    require ("effects.close");
                                    const auto* close = layout->component ("effects.close");
                                    expect (close && close->focusOrder > 0 && bounds.contains (close->bounds));
                                }
                                if (entry == SkinLayoutEntry::settings) require ("settings.close");
                                if (entry != SkinLayoutEntry::immersive) require ("app.brand.title");
                                if (entry != SkinLayoutEntry::immersive) require ("app.brand.eyebrow");
                            }
                            if (entry == SkinLayoutEntry::settings)
                            {
                                for (const auto section : definition.settingsSections)
                                {
                                    const auto id = "settings.section." + juce::String (settingsSectionName (section).data());
                                    const auto group = settingsSectionGroup (section);
                                    if (group == section || group == settingsSectionGroup (state.settingsSection))
                                        require (id.toRawUTF8());
                                    else
                                        expect (layout->component (id) == nullptr, id + " belongs to an inactive settings group");
                                }
                                const std::array<const char*, settingsSectionNames.size()> controls { "settings.audio.device", "output.calibration", "settings.loudness.mode",
                                    "settings.music.directories", "settings.plugins.knownList", "settings.skins.library", "settings.sources.panel", "settings.playback.mode", "settings.desktop.visible", "settings.menuBar.enabled", "settings.shortcuts.playPause", "settings.about.version" };
                                require (controls[static_cast<size_t> (state.settingsSection)]);
                                if (state.settingsSection == SettingsSection::audio)
                                {
                                    require ("settings.audio.inputLabel");
                                    require ("settings.audio.input");
                                    for (const auto* id : { "settings.audio.inputToggle", "settings.audio.inputStatus" })
                                        if (state.liveInput) require (id);
                                        else expect (layout->component (id) == nullptr, juce::String (id) + " belongs to Live input");
                                    for (const auto* id : { "settings.audio.systemPlayback", "settings.audio.systemPlaybackDescription" })
                                        if (! state.liveInput) require (id);
                                        else expect (layout->component (id) == nullptr, juce::String (id) + " belongs to music playback");
                                }
                                for (size_t i = 0; i < controls.size(); ++i)
                                    if (i != static_cast<size_t> (state.settingsSection)) expect (layout->component (controls[i]) == nullptr);
                                require ("settings.close");
                            }
                            if (entry == SkinLayoutEntry::studio || entry == SkinLayoutEntry::effects)
                            {
                                if (entry == SkinLayoutEntry::effects)
                                {
                                    require ("effects.channelSelect");
                                    require ("effects.chain");
                                    expect (layout->component ("effects.chain")->presentation == "rack");
                                }
                                else
                                {
                                    require ("console.mixLabel");
                                    require ("effects.outputLayout");
                                    require ("console.monitorLabel");
                                    require ("console.monitoring");
                                    require ("console.views");
                                    require ("console.mixer");
                                    for (const auto* id : { "console.inspector", "console.racksMenu", "console.addChannel",
                                                            "effects.bypassAll", "effects.clearTails", "effects.open", "output.mode", "output.reset",
                                                            "effects.preset.select", "effects.preset.actions" })
                                    {
                                        if (! state.consoleMixing) expect (layout->component (id) == nullptr, id);
                                        else require (id);
                                    }
                                }
                                expect (layout->component ("effects.browser.open") == nullptr);
                                if (state.effectsBrowserOpen) { require ("effects.filter"); require ("effects.browser.list"); require ("effects.add"); require ("effects.browser.close"); }
                                else expect (layout->component ("effects.filter") == nullptr);
                            }
                            for (const auto* target : { "popupMenu", "tooltip", "scrollBar" })
                                expect (layout->ancillaryStyles.contains (target));
                        }
                    }

        beginTest ("fullscreen control hiding leaves artwork and lyrics anchored");
        if (defaultSkin)
            for (const auto view : { ListeningView::artwork, ListeningView::lyrics })
            {
                SkinValidationReport report;
                SkinLayoutState state;
                state.listeningView = view;
                state.fullscreen = true;
                const auto& definition = defaultSkin->layouts.at (SkinLayoutEntry::immersive);
                const auto visible = SkinLayoutEngine::resolve (definition, { 0, 0, 1240, 800 }, 1, report,
                    WorkspaceMode::listening, defaultSkin.get(), state);
                state.controlsVisible = false;
                const auto hidden = SkinLayoutEngine::resolve (definition, { 0, 0, 1240, 800 }, 1, report,
                    WorkspaceMode::listening, defaultSkin.get(), state);
                expect (visible && hidden, report.toText());
                if (! visible || ! hidden) continue;
                for (const auto* id : { "artwork.cover", "nowPlaying.title", "nowPlaying.artist" })
                {
                    if (view == ListeningView::artwork && juce::String (id).startsWith ("nowPlaying.")) continue;
                    const auto* before = visible->component (id); const auto* after = hidden->component (id);
                    expect (before && after, id);
                    if (before && after) expect (before->bounds == after->bounds, juce::String (id) + " shifted when controls hid");
                }
                expect (visible->component ("transport.playPause") != nullptr);
                expect (hidden->component ("transport.playPause") == nullptr);
                if (view == ListeningView::lyrics)
                    expect (visible->component ("lyrics.view")->bounds == hidden->component ("lyrics.view")->bounds);
            }

        beginTest ("Default queue overlays preserve page geometry and keep navigation and transport accessible");
        if (defaultSkin)
        {
            for (const auto workspace : { WorkspaceMode::studio, WorkspaceMode::listening })
                for (const auto entry : { workspace == WorkspaceMode::studio
                                             ? SkinLayoutEntry::studio : SkinLayoutEntry::listening,
                                         SkinLayoutEntry::library, SkinLayoutEntry::collection })
                    for (const auto bounds : { juce::Rectangle<float> (0, 0, 1040, 700),
                                               juce::Rectangle<float> (0, 0, 1240, 800) })
                    for (bool dark : { false, true })
                    {
                        SkinLayoutState closedState, openState;
                        closedState.darkAppearance = openState.darkAppearance = dark;
                        openState.queueOpen = true;
                        SkinValidationReport report;
                        const auto closed = SkinLayoutEngine::resolve (
                            defaultSkin->layouts.at (entry), bounds, 1.0f, report,
                            workspace, defaultSkin.get(), closedState);
                        const auto opened = SkinLayoutEngine::resolve (
                            defaultSkin->layouts.at (entry), bounds, 1.0f, report,
                            workspace, defaultSkin.get(), openState);
                        expect (closed && opened, report.toText());
                        if (! closed || ! opened) continue;

                        const auto findPanel = [] (auto&& self, const SkinResolvedNode& node) -> const SkinResolvedNode*
                        {
                            for (const auto& child : node.children)
                                if (const auto* found = self (self, child)) return found;
                            if (! node.blocksPointer) return nullptr;
                            const auto containsQueue = [] (auto&& visit, const SkinResolvedNode& candidate) -> bool
                            {
                                if (candidate.componentId == "queue.table") return true;
                                for (const auto& child : candidate.children) if (visit (visit, child)) return true;
                                return false;
                            };
                            return containsQueue (containsQueue, node) ? &node : nullptr;
                        };
                        if (entry == SkinLayoutEntry::studio)
                        {
                            const auto* mixer = opened->component ("console.mixer");
                            const auto* inspector = opened->component ("console.inspector");
                            const auto* queue = opened->component ("queue.table");
                            const auto* drawer = findPanel (findPanel, opened->root);
                            expect (mixer && inspector && queue && drawer);
                            if (mixer && inspector && queue && drawer)
                            {
                                const auto* closedInspector = closed->component ("console.inspector");
                                expect (closedInspector && inspector->bounds.getRight() < closedInspector->bounds.getRight());
                                expect (mixer->bounds.getRight() <= inspector->bounds.getX());
                                expect (queue->bounds.getWidth() >= 280 && queue->bounds.getHeight() >= 240);
                                expectWithinAbsoluteError (drawer->bounds.getRight(), bounds.getRight() - 16, 0.1f);
                                expectWithinAbsoluteError (drawer->bounds.getWidth(), 328.0f, 0.1f);
                                expect (mixer->bounds.getRight() <= drawer->bounds.getX());
                                expect (inspector->bounds.getRight() <= drawer->bounds.getX());
                            }
                            for (const auto* id : { "transport.playPause", "transport.seek", "queue.toggle", "workspace.studio", "workspace.listening" })
                                expect (closed->component (id)->bounds == opened->component (id)->bounds, id);
                            continue;
                        }

                        const auto pageComponents = [] (const SkinResolvedNode& root)
                        {
                            std::map<juce::String, const SkinResolvedNode*> result;
                            const auto collect = [&] (const auto& self, const SkinResolvedNode& node) -> void
                            {
                                if (node.componentId.isNotEmpty()
                                    && (! node.componentId.startsWith ("queue.") || node.componentId == "queue.toggle"))
                                    result.emplace (node.componentId, &node);
                                for (const auto& child : node.children) self (self, child);
                            };
                            collect (collect, root);
                            return result;
                        };
                        const auto before = pageComponents (closed->root);
                        const auto after = pageComponents (opened->root);
                        expectEquals (static_cast<int> (before.size()), static_cast<int> (after.size()));
                        for (const auto& [id, component] : before)
                        {
                            expect (after.contains (id), id);
                            if (! after.contains (id)) continue;
                            const auto* expanded = after.at (id);
                            expect (component->bounds == expanded->bounds, id + " moves when the queue opens");
                            expect (component->clipBounds == expanded->clipBounds, id + " changes clipping when the queue opens");
                            expectEquals (component->style, expanded->style, id);
                            expectEquals (component->presentation, expanded->presentation, id);
                            expect (component->visible == expanded->visible, id);
                        }

                        expect (closed->component ("queue.table") == nullptr);
                        const auto* table = opened->component ("queue.table");
                        expect (table != nullptr);
                        const auto* panel = findPanel (findPanel, opened->root);
                        expect (panel != nullptr, "The queue must have a blocking overlay surface");
                        if (panel == nullptr || table == nullptr) continue;
                        expect (panel->zIndex > 0);
                        expect (panel->blocksPointer, "Queue padding must block clicks into the covered page");
                        expect (bounds.contains (panel->bounds) && panel->bounds.contains (table->bounds));
                        expect (table->bounds.getWidth() >= 280.0f && table->bounds.getHeight() >= 240.0f,
                                "Queue rows need a usable viewport at the minimum window size");
                        expectWithinAbsoluteError (panel->bounds.getRight(), bounds.getRight() - 16, 0.01f);
                        expectWithinAbsoluteError (panel->bounds.getWidth(), 328.0f, 0.01f);

                        for (const auto& [id, component] : after)
                            if (id.startsWith ("transport.")
                                || id.startsWith ("workspace.") || id == "queue.toggle"
                                || id == "library.open" || id == "player.open" || id == "settings.open"
                                || id == "library.add" || id == "app.brand.title")
                                expect (! panel->bounds.intersects (component->bounds),
                                        id + " must remain outside the queue overlay");

                        const auto* title = opened->component ("queue.title");
                        const auto* count = opened->component ("queue.count");
                        const auto* actions = opened->component ("queue.actions");
                        const auto* empty = opened->component ("queue.empty");
                        expect (title && count && actions && empty);
                        if (title && count && actions && empty)
                        {
                            expect (panel->bounds.contains (title->bounds) && panel->bounds.contains (count->bounds)
                                    && panel->bounds.contains (actions->bounds));
                            expect (! title->bounds.intersects (count->bounds)
                                    && ! title->bounds.intersects (actions->bounds)
                                    && ! count->bounds.intersects (actions->bounds));
                            expect (juce::approximatelyEqual (count->bounds.getCentreY(), actions->bounds.getCentreY()));
                            expect (actions->clipBounds.contains (actions->bounds));
                            expect (table->bounds.getY() >= title->bounds.getBottom());
                            expect (table->bounds.contains (empty->bounds));
                        }

                        const auto* content = opened->component (
                            entry == SkinLayoutEntry::library ? "library.grid"
                            : entry == SkinLayoutEntry::collection ? "library.tracks"
                            : workspace == WorkspaceMode::studio ? "output.stage" : "artwork.cover");
                        expect (content != nullptr, "Queue visibility must retain the existing page content");
                    }
        }

        beginTest ("native fields and compact actions show at most one focus border");
        if (defaultSkin)
        {
            for (auto theme : { juce::String ("listening"), juce::String ("studio") })
                for (auto style : { "comboBox." + theme, "textEditor." + theme, "textButton." + theme + "ActionPower",
                                     "textButton." + theme + "LiveControl", "textButton." + theme + "RoomPlay" })
                    for (bool selected : { false, true })
                    {
                        const auto& item = defaultSkin->renderers.at (style);
                        SkinRenderContext context;
                        context.state.selected = selected;
                        int changedBands = 0;
                        bool previous = false;
                        for (int x = 0; x < 40; ++x)
                        {
                            context.state.focused = false;
                            const auto rest = renderPixelWithContext (item, context, 80, 36, x, 18);
                            context.state.focused = true;
                            const auto focused = renderPixelWithContext (item, context, 80, 36, x, 18);
                            const auto changed = rest != focused;
                            if (changed && ! previous) ++changedBands;
                            previous = changed;
                        }
                        expectEquals (changedBands, 1, style);
                    }
        }

        beginTest ("effect drag handles stay inside their slot and remain hidden at rest");
        for (const auto& source : { std::pair { foundation.get(), juce::String ("effectChain.default") },
                                   std::pair { defaultSkin.get(), juce::String ("effectChain.studio") },
                                   std::pair { defaultSkin.get(), juce::String ("effectChain.listening") } })
        {
            if (source.first == nullptr) continue;
            const auto* owner = source.first->resolveStyle (SkinRenderTarget::effectChain, source.second);
            const auto* handle = owner != nullptr ? source.first->resolveSlotStyle (
                *owner, "slot.dragIndicator", SkinRenderTarget::surface) : nullptr;
            expect (handle != nullptr);
            if (handle == nullptr) continue;
            for (const auto hover : { false, true })
            {
                juce::Image image (juce::Image::ARGB, 80, 60, true);
                SkinRenderContext context;
                context.bounds = context.contentBounds = { 20.0f, 18.0f, 4.0f, 16.0f };
                context.state.hover = hover;
                SkinRenderer renderer (handle->assets);
                SilentFaultSink sink;
                {
                    juce::Graphics graphics (image);
                    renderer.draw (graphics, handle->renderer, context, true, sink);
                }
                juce::Rectangle<int> painted;
                for (int y = 0; y < image.getHeight(); ++y)
                    for (int x = 0; x < image.getWidth(); ++x)
                        if (! image.getPixelAt (x, y).isTransparent()) painted = painted.getUnion ({ x, y, 1, 1 });
                expect (hover ? ! painted.isEmpty() && context.bounds.toNearestInt().contains (painted)
                              : painted.isEmpty(), source.second);
            }
        }

        beginTest ("scrollbar skins draw the native thumb instead of the full track");
        if (foundation && defaultSkin)
            for (const auto& source : { std::pair { foundation.get(), juce::String ("scrollBar.default") },
                                       std::pair { defaultSkin.get(), juce::String ("scrollBar.studio") },
                                       std::pair { defaultSkin.get(), juce::String ("scrollBar.listening") } })
            {
                SkinRenderer renderer;
                JuceSkinAdapter adapter ([&] (const juce::Component&, SkinRenderTarget target, const juce::String&)
                {
                    return JuceSkinAdapter::RuntimeBinding { source.first->resolveStyle (target, source.second) };
                }, renderer);
                for (const auto vertical : { true, false })
                {
                    juce::ScrollBar bar (vertical);
                    const auto render = [&] (int start, int size)
                    {
                        juce::Image image (juce::Image::ARGB, vertical ? 12 : 220, vertical ? 220 : 12, true);
                        juce::Graphics graphics (image);
                        adapter.drawScrollbar (graphics, bar, vertical ? 0 : 10, vertical ? 10 : 0,
                            vertical ? 12 : 200, vertical ? 200 : 12, vertical, start, size, false, false);
                        return image;
                    };
                    const auto first = render (20, 30), middle = render (90, 30), last = render (170, 40);
                    const auto pixel = [vertical] (const juce::Image& image, int position)
                    { return image.getPixelAt (vertical ? 6 : position, vertical ? position : 6); };
                    const auto track = pixel (first, 130);
                    expect (pixel (first, 35) != track, source.second + " first thumb is distinct from its track");
                    expect (pixel (first, 105) == track);
                    expect (pixel (middle, 105) != track, source.second + " thumb follows native scroll position");
                    expect (pixel (middle, 35) == track);
                    expect (pixel (last, 190) != track);
                    expect (pixel (last, 105) == track);
                    const auto empty = render (20, 0);
                    expect (pixel (empty, 35) == track, "A zero-sized native thumb remains hidden.");
                }
            }

        beginTest ("Studio and the other pages share navigation and transport anchors");
        if (defaultSkin)
            for (const auto bounds : { juce::Rectangle<float> (0, 0, 1040, 700), juce::Rectangle<float> (0, 0, 1240, 800) })
            {
                std::map<juce::String, juce::Rectangle<float>> anchors;
                for (const auto workspace : { WorkspaceMode::studio, WorkspaceMode::listening })
                    for (const auto entry : { workspace == WorkspaceMode::studio ? SkinLayoutEntry::studio : SkinLayoutEntry::listening,
                                             SkinLayoutEntry::library, SkinLayoutEntry::collection, SkinLayoutEntry::effects, SkinLayoutEntry::settings })
                    {
                        SkinValidationReport report;
                        const auto layout = SkinLayoutEngine::resolve (defaultSkin->layouts.at (entry), bounds, 1, report, workspace, defaultSkin.get());
                        expect (layout.has_value(), report.toText());
                        if (! layout) continue;
                        for (const auto* id : { "library.open", "player.open", "settings.open", "transport.playPause", "transport.seek", "transport.volume" })
                        {
                            if (entry == SkinLayoutEntry::settings && juce::String (id).startsWith ("transport.")) continue;
                            const auto* node = layout->component (id);
                            expect (node != nullptr, id);
                            if (! node) continue;
                            if (anchors.contains (id)) expect (node->bounds == anchors.at (id), juce::String (id) + " moved during navigation");
                            else anchors.emplace (id, node->bounds);
                        }
                    }
            }

        beginTest ("queue row metadata renders inside its own non-zero cell bounds");
        if (defaultSkin)
        {
            struct RowFaultSink final : SkinRuntimeFaultSink
            {
                void reportRenderFault (const SkinDiagnostic&, SkinRenderStatus) override { failed = true; }
                bool failed = false;
            } sink;
            SkinRenderer renderer;
            JuceSkinAdapter adapter ([&] (const juce::Component&, SkinRenderTarget target, const juce::String& style)
            {
                return JuceSkinAdapter::RuntimeBinding { defaultSkin->resolveStyle (target, style), nullptr, &sink, true };
            }, renderer);
            juce::ListBox list;
            const auto renderRow = [&] (const juce::String& theme, const juce::String& artist,
                                       const juce::String& album, bool compact,
                                       const juce::String& title = "Track title")
            {
                list.getProperties().set (JuceSkinAdapter::styleProperty, "table." + theme);
                juce::Image image (juce::Image::ARGB, 460, 84, true);
                juce::Graphics graphics (image);
                const JuceSkinAdapter::ListBoxRowGeometry geometry {
                    { 12.0f, 10.0f, compact ? 170.0f : 350.0f, compact ? 40.0f : 56.0f },
                    compact ? juce::Rectangle<float> (188, 10, 192, 40) : juce::Rectangle<float>(),
                    { 386.0f, 10.0f, 62.0f, compact ? 40.0f : 56.0f }
                };
                adapter.drawListBoxRow (graphics, list, 0, 460, 84, false, title,
                    "/Music/Album/Track.flac", "3:12", geometry, false, false, true, artist, album);
                return image;
            };
            const auto expectChangesOnlyWithin = [&] (const juce::Image& before, const juce::Image& after,
                                                      juce::Rectangle<int> expected)
            {
                int changed = 0;
                bool inside = true;
                for (int y = 0; y < before.getHeight(); ++y)
                    for (int x = 0; x < before.getWidth(); ++x)
                        if (before.getPixelAt (x, y) != after.getPixelAt (x, y))
                        {
                            ++changed;
                            inside = inside && expected.contains (x, y);
                        }
                expect (changed > 0, "Changing row text must affect the resolved label renderer");
                expect (inside, "Row text must stay within its expected bounds");
            };
            const auto& listTitle = defaultSkin->renderers.at (
                defaultSkin->renderers.at ("table.listening").slotStyles.at ("cell.title"));
            expect (listTitle.renderer.contextPaths.contains ("row.title"));
            expect (listTitle.renderer.contextPaths.contains ("row.artist"));
            // With no artist the title moves to the middle of the cell. Test that
            // layout separately so an artist edit only changes the second line.
            const auto single = renderRow ("listening", "", "", false);
            const auto withArtist = renderRow ("listening", "First artist", "", false);
            expectChangesOnlyWithin (single, renderRow ("listening", "", "", false, "Another title"),
                                     { 12, 27, 350, 22 });
            expectChangesOnlyWithin (single, withArtist, { 12, 10, 350, 56 });
            expectChangesOnlyWithin (withArtist, renderRow ("listening", "Second artist", "", false),
                                     { 12, 38, 350, 28 });
            expectChangesOnlyWithin (renderRow ("studio", "First artist", "First album", true),
                                     renderRow ("studio", "Second artist", "Second album", true),
                                     { 188, 10, 192, 40 });
            expect (! sink.failed, "compiled Default row styles must render without runtime faults");
        }

        beginTest ("new navigation keeps library editing and all settings capabilities available");
        if (defaultSkin)
        {
            const auto overview = componentParents (defaultSkin->layouts.at (SkinLayoutEntry::library));
            const auto detail = componentParents (defaultSkin->layouts.at (SkinLayoutEntry::collection));
            for (const auto* page : { &overview, &detail })
                for (const auto* id : { "library.add", "library.actions", "library.breadcrumb", "settings.open" })
                    expect (page->contains (id), id);
            expect (overview.contains ("library.newPlaylist"));
            for (const auto* id : { "library.play", "library.shufflePlay", "library.title", "library.collections", "library.back" })
                expect (detail.contains (id), id);
            const auto settings = componentParents (defaultSkin->layouts.at (SkinLayoutEntry::settings));
            for (const auto* id : { "settings.audio.device", "settings.audio.sampleRate", "settings.audio.bufferSize", "settings.audio.routing",
                    "settings.audio.deviceConfiguration", "output.calibration", "listeningPreset.select", "output.reset",
                    "settings.plugins.knownList", "settings.plugins.scanAll", "settings.plugins.scanFolder", "settings.plugins.cancel",
                    "settings.plugins.progress", "settings.skins.library", "settings.skins.import", "settings.skins.remove",
                    "settings.skins.preview", "settings.skins.apply", "settings.skins.cancelPreview", "settings.skins.actions",
                    "settings.sources.panel", "settings.section.sources", "settings.loudness.mode", "settings.loudness.target", "settings.loudness.analyze" })
                expect (settings.contains (id), id);
            expect (settings.contains ("settings.close"));
            for (const auto* id : { "player.open", "library.open", "settings.open" })
                expect (settings.contains (id), "Page navigation remains reachable: " + juce::String (id));
        }

        beginTest ("Listening A explicitly supplies a complete bright native-control family");
        if (defaultSkin)
        {
            const std::vector<std::pair<SkinRenderTarget, juce::String>> styles {
                { SkinRenderTarget::label, "label.listening" },
                { SkinRenderTarget::textButton, "textButton.listeningNeutral" },
                { SkinRenderTarget::textButton, "textButton.listeningPrimary" },
                { SkinRenderTarget::toggleButton, "toggleButton.listening" },
                { SkinRenderTarget::comboBox, "comboBox.listening" },
                { SkinRenderTarget::textEditor, "textEditor.listening" },
                { SkinRenderTarget::linearSlider, "linearSlider.listening" },
                { SkinRenderTarget::rotarySlider, "rotarySlider.listening" },
                { SkinRenderTarget::progressBar, "progressBar.listening" },
                { SkinRenderTarget::table, "table.listening" },
                { SkinRenderTarget::surface, "surface.listening" },
                { SkinRenderTarget::artwork, "artwork.listening" },
                { SkinRenderTarget::effectChain, "effectChain.listening" },
                { SkinRenderTarget::channelMap, "channelMap.listening" },
                { SkinRenderTarget::pluginList, "pluginList.listening" },
                { SkinRenderTarget::skinList, "skinList.listening" }
            };
            for (const auto& [target, style] : styles)
                expect (defaultSkin->resolveStyle (target, style)
                            == &defaultSkin->renderers.at (style), style);

            const auto token = [&] (juce::StringRef path)
            {
                return defaultSkin->tokens.find<juce::Colour> (path);
            };
            for (const auto* path : {
                     "colors.listening.background", "colors.listening.surface",
                     "colors.listening.control", "colors.listening.track" })
            {
                const auto* colour = token (path);
                expect (colour != nullptr && colour->getPerceivedBrightness() > 0.62f,
                        path);
            }

            const auto neutralFill = colourProperty (
                defaultSkin->renderers.at ("textButton.listeningNeutral"),
                "body", "fill");
            expect (neutralFill && token ("colors.listening.control")
                    && *neutralFill == *token ("colors.listening.control"));
            SkinSession session (defaultSkin, false);
            for (auto accent : { juce::Colours::darkred, juce::Colours::navy })
            {
                session.setAccentColour (accent);
                SkinRenderContext context;
                session.applyAppearance (context);
                auto fill = renderPixelWithContext (defaultSkin->renderers.at ("textButton.listeningPrimary"),
                                                    context, 140, 36, 16, 18);
                expect (fill == context.accentLight && neutralFill && fill != *neutralFill);
            }
            for (const auto* style : { "textButton.listeningNeutral",
                                       "textButton.listeningPrimary" })
            {
                const auto opacity = variantNumber (
                    defaultSkin->renderers.at (style), "disabled", "label.opacity");
                expect (opacity && *opacity >= 0.55, style);
            }

            expect (renderCentre (defaultSkin->renderers.at ("surface.listeningListRow"))
                    != renderCentre (defaultSkin->renderers.at ("surface.listeningListRow"), true),
                    "Listening skin rows must render a visible selected surface.");
            expect (renderCentre (foundation->renderers.at ("surface.default"))
                    != renderCentre (foundation->renderers.at ("surface.default"), true),
                    "Foundation skin rows must render a visible selected surface.");

            for (const auto& probe : {
                     std::tuple { "comboBox.listening", "body", "fill",
                                  "colors.listening.control" },
                     std::tuple { "textEditor.listening", "body", "fill",
                                  "colors.listening.control" },
                     std::tuple { "popupMenu.default", "body", "fill", "colors.listening.menu" },
                     std::tuple { "popupMenu.listening", "body", "fill", "colors.listening.menu" },
                     std::tuple { "popupMenu.studio", "body", "fill", "colors.studio.menu" } })
            {
                const auto [style, layer, property, tokenPath] = probe;
                const auto colour = colourProperty (
                    defaultSkin->renderers.at (style), layer, property);
                expect (colour && token (tokenPath) && *colour == *token (tokenPath),
                        style);
            }

            for (const auto* skin : { foundation.get(), defaultSkin.get() })
            {
                const auto& popup = skin->renderers.at ("popupMenu.default");
                SkinRenderContext background;
                background.menuPart = "background";
                expect (! renderCentreWithContext (popup, background).isTransparent(),
                        "A popup must draw one outer surface.");

                SkinRenderContext normalItem;
                normalItem.menuPart = "item";
                normalItem.menuItemIndex = 0;
                expect (renderCentreWithContext (popup, normalItem).isTransparent(),
                        "A normal popup item must not redraw the outer card.");

                normalItem.state.hover = true;
                expect (! renderCentreWithContext (popup, normalItem).isTransparent(),
                        "A hovered popup item must draw a single highlight.");
            }

            SkinRenderContext focusedTable;
            focusedTable.state.focused = true;
            for (const auto& theme : { juce::String ("listening"), juce::String ("studio") })
            {
                const auto* selection = token ("colors." + theme + ".selection");
                expect (selection != nullptr);
                for (const auto* suffix : { "", "Queue", "Collection", "SourceItems" })
                {
                    const auto& table = defaultSkin->renderers.at ("table." + theme + suffix);
                    expect (renderPixelWithContext (table, focusedTable, 160, 44, 80, 22).isTransparent(),
                            "Keyboard focus leaves the page colour visible between rows");
                    const auto& row = defaultSkin->renderers.at (table.slotStyles.at ("row.surface"));
                    SkinRenderContext context;
                    context.extraLookup = [] (std::string_view path) -> std::optional<SkinExpressionValue>
                    {
                        if (path == "row.playing") return SkinExpressionValue (false);
                        if (path == "row.dropEdge") return SkinExpressionValue (0.0);
                        return std::nullopt;
                    };
                    context.state.selected = true;
                    const auto normal = renderPixelWithContext (row, context, 160, 44, 80, 22);
                    context.state.focused = context.state.hover = true;
                    const auto hover = renderPixelWithContext (row, context, 160, 44, 80, 22);
                    expect (selection && normal == *selection && hover == normal,
                            "A focused or hovered selection keeps the navigation highlight in " + theme + suffix);
                }
            }
            expect (renderPixelWithContext (foundation->renderers.at ("table.default"),
                                            focusedTable, 160, 36, 4, 18).getAlpha() <= 0x10);
            SkinRenderContext selectedRow;
            selectedRow.state.focused = true;
            selectedRow.state.selected = true;
            for (const auto& [skin, style] : {
                     std::pair { defaultSkin.get(), "surface.studioListRow" },
                     std::pair { defaultSkin.get(), "surface.listeningListRow" },
                     std::pair { defaultSkin.get(), "surface.listeningSkinCard" },
                     std::pair { foundation.get(), "surface.listRow" },
                     std::pair { foundation.get(), "surface.skinRow" } })
                expect (! renderPixelWithContext (
                             skin->renderers.at (style), selectedRow,
                             160, 36, 2, 18).isTransparent(),
                        juce::String (style)
                            + " must use one flat full-width selection surface.");

            SkinRenderer renderer;
            JuceSkinAdapter adapter ([&] (const juce::Component&, SkinRenderTarget t, const juce::String& style)
            { return JuceSkinAdapter::RuntimeBinding { defaultSkin->resolveStyle (t, style), &session.animations(),
                                                        &session, false, &session }; }, renderer);
            AlbumArtworkComponent cover;
            cover.setBounds (0, 0, 160, 160);
            cover.getProperties().set (JuceSkinAdapter::styleProperty, "artwork.listening");
            cover.setLookAndFeel (&adapter);
            const auto empty = cover.createComponentSnapshot (cover.getLocalBounds());
            cover.setImage ("track", "Track", {});
            const auto missing = cover.createComponentSnapshot (cover.getLocalBounds());
            juce::Image red (juce::Image::RGB, 160, 160, true);
            { juce::Graphics g (red); g.fillAll (juce::Colours::red); }
            cover.setImage ("track", "Track", red);
            const auto actual = cover.createComponentSnapshot (cover.getLocalBounds());
            int marked = 0;
            for (int y = 58; y < 101; ++y)
                for (int x = 50; x < 110; ++x)
                {
                    if (empty.getPixelAt (x, y) != empty.getPixelAt (80, 40)) ++marked;
                    if (missing.getPixelAt (x, y) != empty.getPixelAt (x, y)
                        || actual.getPixelAt (x, y) != juce::Colours::red)
                    { expect (false, "The placeholder gives way to the decoded cover"); break; }
                }
            expect (marked > 10);
            expect (actual.getPixelAt (0, 0) != juce::Colours::red);
            expect (! session.runtimeReport().hasErrors(), session.runtimeReport().toText());
            cover.setLookAndFeel (nullptr);
        }

        beginTest ("full pipeline preserves inherited exact styles and composite slot tables");
        if (foundation)
        {
            SkinValidationReport fixtureReport;
            const auto fixturePackage = completeFixture (foundationPackage, fixtureReport);
            auto parentWithExact = std::make_shared<CompiledSkin> (*foundation);
            parentWithExact->renderers.emplace (
                "textButton.parentExact", foundation->renderers.at ("textButton.default"));
            auto expressionStyle = foundation->renderers.at ("textButton.default");
            SkinValidationReport expressionReport;
            const auto compileExpression = [&] (const juce::String& source)
            {
                return SkinExpression::compile (
                    source,
                    skinRenderContextForTarget (SkinRenderTarget::textButton),
                    parentWithExact->tokens, expressionReport,
                    "parent-expression.json", "/test");
            };
            const auto baseExpression = compileExpression ("token.metrics.radius / 8");
            const auto variantExpression = compileExpression ("token.metrics.radius / 16");
            const auto fromExpression = compileExpression ("token.metrics.radius / 32");
            expect (baseExpression && variantExpression && fromExpression,
                    expressionReport.toText());
            if (baseExpression && variantExpression && fromExpression)
            {
                auto baseBinding = expressionStyle.renderer.baseLayers.front()
                                       .properties.at ("opacity");
                baseBinding.value = *baseExpression;
                expressionStyle.renderer.baseLayers.front().properties["opacity"] = baseBinding;
                auto& hover = *std::find_if (
                    expressionStyle.renderer.variants.begin(),
                    expressionStyle.renderer.variants.end(),
                    [] (const auto& patch) { return patch.name == "hover"; });
                auto variantBinding = baseBinding;
                variantBinding.value = *variantExpression;
                hover.properties["body.opacity"] = variantBinding;
                auto fromBinding = baseBinding;
                fromBinding.value = *fromExpression;
                expressionStyle.renderer.transitions[SkinAnimationTrigger::workspaceEnter] = {
                    100, 0, SkinAnimationEasing::linear, { "body.opacity" },
                    { { "body.opacity", fromBinding } }, true, {}
                };
                parentWithExact->renderers.emplace (
                    "textButton.parentExpression", std::move (expressionStyle));
            }
            const auto fixture = fixturePackage
                ? SkinCompiler::compile (*fixturePackage, parentWithExact, fixtureReport)
                : nullptr;
            expect (fixture != nullptr, fixtureReport.toText());
            if (fixture)
            {
                expectEquals (fixture->manifest.id,
                              juce::String ("com.example.integration"));
                const auto* token = fixture->tokens.find<juce::Colour> ("colors.fixture");
                expect (token != nullptr && token->getRed() == 0x33);
                expect (fixture->resolveStyle (SkinRenderTarget::textButton,
                                               "textButton.parentExact")
                        == &fixture->renderers.at ("textButton.parentExact"));
                const auto& inheritedButton = fixture->renderers.at (
                    "textButton.default").renderer;
                const auto* inheritedFill = std::get_if<SkinCompiledRenderValue> (
                    &inheritedButton.baseLayers.front().properties.at ("fill").value);
                const auto* inheritedColour = inheritedFill != nullptr
                    ? std::get_if<juce::Colour> (inheritedFill) : nullptr;
                expect (inheritedColour != nullptr
                        && inheritedColour->getRed() == 0x01
                        && inheritedColour->getGreen() == 0x02
                        && inheritedColour->getBlue() == 0x03,
                        "Child token overrides must rebind inherited renderer properties.");
                expectEquals (inheritedButton.transitions.at (
                                  SkinAnimationTrigger::hover).durationMs,
                              333);
                const auto& inheritedExpression = fixture->renderers.at (
                    "textButton.parentExpression").renderer;
                const auto evaluateNumber = [&] (const SkinRenderPropertyBinding& binding)
                {
                    const auto* expression = std::get_if<SkinExpression> (&binding.value);
                    const auto value = expression != nullptr
                        ? expression->evaluate (SkinExpressionContext {}) : std::nullopt;
                    return value && std::holds_alternative<double> (*value)
                        ? std::get<double> (*value) : -1.0;
                };
                expectWithinAbsoluteError (evaluateNumber (
                    inheritedExpression.baseLayers.front().properties.at ("opacity")),
                    2.0, 0.000001);
                const auto& inheritedHover = *std::find_if (
                    inheritedExpression.variants.begin(), inheritedExpression.variants.end(),
                    [] (const auto& patch) { return patch.name == "hover"; });
                expectWithinAbsoluteError (evaluateNumber (
                    inheritedHover.properties.at ("body.opacity")), 1.0, 0.000001);
                expectWithinAbsoluteError (evaluateNumber (
                    inheritedExpression.transitions.at (
                        SkinAnimationTrigger::workspaceEnter).from.at ("body.opacity")),
                    0.5, 0.000001);
                const auto& chain = fixture->renderers.at ("effectChain.custom");
                expectEquals (chain.slotStyles.at ("slot.bypass"),
                              juce::String ("textButton.custom"));
                expect (fixture->resolveSlotStyle (chain, "slot.bypass",
                                                   SkinRenderTarget::textButton)
                        == &fixture->renderers.at ("textButton.custom"));
                expect (fixture->renderers.at ("table.default").slotStyles.contains (
                    "cell.title"));
                const auto& inheritedAsset = fixture->renderers.at (
                    "artwork.assetProbe");
                const auto& localAsset = fixture->renderers.at ("artwork.localProbe");
                expect (inheritedAsset.assets == foundation->assets);
                expect (localAsset.assets == fixture->assets);
                expect (inheritedAsset.assets != localAsset.assets);
                if (inheritedAsset.assets != nullptr && localAsset.assets != nullptr)
                {
                    expect (inheritedAsset.assets->findSvg (
                        "assets/foundation-mark.svg") != nullptr);
                    expect (localAsset.assets->findSvg (
                        "assets/foundation-mark.svg") != nullptr);
                }
                expectEquals (static_cast<int> (fixture->layouts.size()), 7);
            }
        }

        beginTest ("An actual console strip exposes routing but a toolbar divider has no channel");
        for (const auto* slot : { "strip.surface", "view.divider" })
        {
            SkinValidationReport report;
            const auto index = juce::String (R"json({
              "channelMixer":{"panel":{"renderer":"components/mixer.json","slots":{"SLOT":"surface.route"}}},
              "surface":{"route":"components/route.json"}
            })json").replace ("SLOT", slot);
            const auto package = embedded ("routing-slot", {
                { "manifest.json", bytes (manifestFor ("test.routing-slot", R"("components":"components/index.json")", 1, "0.14.0", R"("renderers")")) },
                { "components/index.json", bytes (index) },
                { "components/mixer.json", foundationPackage.readBinary ("components/channelMixer-console.json", report) },
                { "components/route.json", bytes (R"json({"apiVersion":1,"target":"surface","layers":[
                    {"id":"connected","type":"rect","frame":{"anchor":"bounds"},"visible":{"$context":"channel.connected"},"fill":"#00FF00FF"}]})json") }
            }, report);
            const auto compiled = package ? SkinCompiler::compile (*package, foundation, report) : nullptr;
            const bool strip = juce::String (slot) == "strip.surface";
            expect ((compiled != nullptr) == strip, report.toText());
            expect (report.hasCode ("RENDER005") == ! strip, report.toText());
        }

        beginTest ("composite contexts are exact to each owner and slot");
        {
            const auto routingContext = skinRenderContextForCompositeSlot (
                SkinRenderTarget::channelMap, "row.output", SkinRenderTarget::comboBox);
            expect (routingContext.contains ("combo.popupOpen"));
            expect (! routingContext.contains ("channel.index"));
        }
        if (foundation)
        {
            SkinValidationReport exactReport;
            const auto exactPackage = exactSlotContextFixture (exactReport);
            const auto exactSkin = exactPackage
                ? SkinCompiler::compile (*exactPackage, foundation, exactReport)
                : nullptr;
            expect (exactSkin != nullptr, exactReport.toText());

            SkinValidationReport contaminatedReport;
            const auto contaminatedPackage = contaminatedSlotContextFixture (
                contaminatedReport);
            expect (contaminatedPackage
                    && ! SkinCompiler::compile (*contaminatedPackage, foundation,
                                                contaminatedReport));
            expect (contaminatedReport.hasCode ("RENDER005"),
                    contaminatedReport.toText());
        }

        beginTest ("interactive composite slots reject no-op focused variants");
        if (foundation)
        {
            SkinValidationReport focusReport;
            const auto focusPackage = noOpFocusedSlotFixture (focusReport);
            expect (focusPackage
                    && ! SkinCompiler::compile (*focusPackage, foundation, focusReport));
            expect (focusReport.hasCode ("RENDER004"), focusReport.toText());
        }

        beginTest ("a focus expression must change between unfocused and focused states");
        if (foundation)
        {
            SkinValidationReport constantReport;
            const auto constantPackage = constantFocusLayerFixture (constantReport);
            expect (constantPackage
                    && ! SkinCompiler::compile (*constantPackage, foundation,
                                                constantReport));
            expect (constantReport.hasCode ("RENDER004"), constantReport.toText());
        }

        beginTest ("focus validation rejects changes that produce no visible pixels");
        {
            SkinValidationReport invisibleReport;
            const auto invisiblePackage = invisibleFocusLayerFixture (invisibleReport);
            expect (invisiblePackage
                    && ! SkinCompiler::compile (
                        *invisiblePackage, foundation, invisibleReport));
            expect (invisibleReport.hasCode ("RENDER004"),
                    invisibleReport.toText());
        }

        beginTest ("focus validation requires visible pixels at every probe size");
        {
            SkinValidationReport probeReport;
            const auto probePackage = singleProbeFocusFixture (probeReport);
            expect (probePackage
                    && ! SkinCompiler::compile (*probePackage, foundation, probeReport));
            expect (probeReport.hasCode ("RENDER004"), probeReport.toText());
        }

        beginTest ("omitted composite slots still validate their default interactive style");
        if (foundation)
        {
            auto safeParent = std::make_shared<CompiledSkin> (*foundation);
            routeTextButtonsThroughSafeExactStyle (*safeParent);
            SkinValidationReport omittedReport;
            const auto omittedPackage = omittedFocusedSlotFixture (omittedReport);
            expect (omittedPackage
                    && ! SkinCompiler::compile (*omittedPackage, safeParent, omittedReport));
            expect (omittedReport.hasCode ("RENDER004"), omittedReport.toText());
        }

        beginTest ("asset token provenance follows the package that declared the token");
        {
            SkinValidationReport assetFoundationReport;
            const auto assetFoundationPackage = foundationWithAssetToken (
                foundationPackage, assetFoundationReport);
            const auto assetFoundation = assetFoundationPackage
                ? SkinCompiler::compile (*assetFoundationPackage, {}, assetFoundationReport)
                : nullptr;
            expect (assetFoundation != nullptr, assetFoundationReport.toText());
            if (assetFoundation && assetFoundationPackage)
            {
                SkinValidationReport overrideReport;
                const auto overridePackage = completeFixture (
                    *assetFoundationPackage, overrideReport);
                const auto overridden = overridePackage
                    ? SkinCompiler::compile (*overridePackage, assetFoundation,
                                             overrideReport)
                    : nullptr;
                expect (overridden != nullptr, overrideReport.toText());
                if (overridden)
                {
                    const auto colour = renderCentre (
                        overridden->renderers.at ("artwork.assetProbe"));
                    expect (colour.getRed() == 0x33 && colour.getGreen() == 0x66
                            && colour.getBlue() == 0x99,
                            "Inherited renderer must use the child-owned asset token cache.");
                    const auto& inheritedLabel = overridden->renderers.at (
                        "label.default").renderer.baseLayers.front();
                    expect (inheritedLabel.properties.at ("font").assets
                            == overridden->assets,
                            "Inherited font override must bind to the child cache.");
                }

                SkinValidationReport localReport;
                const auto localPackage = localInheritedAssetFixture (localReport);
                const auto local = localPackage
                    ? SkinCompiler::compile (*localPackage, assetFoundation, localReport)
                    : nullptr;
                expect (local != nullptr, localReport.toText());
                if (local)
                {
                    const auto colour = renderCentre (
                        local->renderers.at ("artwork.localInherited"));
                    expect (colour.getRed() == 0xD6 && colour.getGreen() == 0x97
                            && colour.getBlue() == 0x62,
                            "Local renderer must reuse its inherited token's parent cache.");
                    const auto& localLabel = local->renderers.at (
                        "label.localInheritedFont").renderer.baseLayers.front();
                    expect (localLabel.properties.at ("font").assets
                            == assetFoundation->assets,
                            "Local inherited font token must retain the parent cache.");
                }
            }
        }

        beginTest ("production compile rejects every compatibility class before entrypoint reads");
        if (foundation)
        {
            const auto expectCompatibility = [&] (juce::String manifest, juce::String code)
            {
                SkinValidationReport report;
                const auto package = embedded (
                    "compat-" + code,
                    { { "manifest.json", bytes (manifest) } }, report);
                expect (package && ! SkinCompiler::compile (*package, foundation, report));
                expect (report.hasCode (code), report.toText());
                expect (! report.hasCode ("PKG008"), report.toText());
            };
            expectCompatibility (manifestFor ("com.example.future", {}, 2), "COMPAT001");
            expectCompatibility (manifestFor ("com.example.old", {}, 0), "COMPAT004");
            expectCompatibility (manifestFor ("com.example.new-app", {}, 1, "999.0.0"),
                                 "COMPAT002");
            expectCompatibility (manifestFor ("com.example.capability", {}, 1, "0.1.0",
                                              "\"scripts\""), "COMPAT003");
        }

        beginTest ("new view features require a version floor while legacy inherited layouts remain valid");
        for (const auto minimum : { "0.1.0", "0.12.0" })
        {
            SkinValidationReport report;
            const auto package = embedded ("view-version", {
                { "manifest.json", bytes (manifestFor ("com.example.view-version", "\"layouts\":{\"mini\":\"mini.json\"}", 1, minimum, "\"layouts\"")) },
                { "mini.json", bytes (R"json({"apiVersion":1,"root":{"id":"root","type":"column","children":[
                    {"id":"restore","type":"component","component":"player.restore","focusOrder":1},
                    {"id":"play","type":"component","component":"transport.playPause","focusOrder":2},
                    {"id":"prev","type":"component","component":"transport.previous","focusOrder":3},
                    {"id":"next","type":"component","component":"transport.next","focusOrder":4},
                    {"id":"status","type":"component","component":"app.status"},
                    {"id":"expand","type":"component","component":"player.mini.expand","focusOrder":5}]}})json") }
            }, report);
            const auto skin = package ? SkinCompiler::compile (*package, foundation, report) : nullptr;
            expect ((skin != nullptr) == (juce::String (minimum) == "0.12.0"), report.toText());
            if (! skin) expect (report.hasCode ("COMPAT005"), report.toText());
        }

        beginTest ("schema and token stages stop semantic render compilation in order");
        if (foundation)
        {
            SkinValidationReport schemaReport;
            const auto schemaPackage = embedded (
                "schema-order",
                {
                    { "manifest.json", bytes (manifestFor (
                        "com.example.schema-order", "\"tokens\":\"tokens.json\"")) },
                    { "tokens.json", bytes ("{\"unknownGroup\":{}}") }
                }, schemaReport);
            expect (schemaPackage
                    && ! SkinCompiler::compile (*schemaPackage, foundation, schemaReport));
            expect (schemaReport.hasCode ("SCHEMA001"), schemaReport.toText());
            expect (! schemaReport.hasCode ("TOKEN001"), schemaReport.toText());

            SkinValidationReport renderSchemaReport;
            const auto renderSchemaPackage = embedded (
                "render-schema-order",
                {
                    { "manifest.json", bytes (manifestFor (
                        "com.example.render-schema-order",
                        "\"tokens\":\"tokens.json\","
                        "\"components\":\"components/index.json\"",
                        1, "0.1.0", "\"tokens\",\"renderers\"")) },
                    { "tokens.json", bytes ("{}") },
                    { "components/index.json", bytes (
                        "{\"surface\":{\"broken\":\"components/broken.json\"}}") },
                    { "components/broken.json", bytes ("{}") }
                }, renderSchemaReport);
            expect (renderSchemaPackage
                    && ! SkinCompiler::compile (*renderSchemaPackage, foundation,
                                                renderSchemaReport));
            expect (renderSchemaReport.hasCode ("SCHEMA004"),
                    renderSchemaReport.toText());
            expect (! renderSchemaReport.hasCode ("RENDER004"),
                    renderSchemaReport.toText());

            SkinValidationReport tokenReport;
            const auto tokenPackage = embedded (
                "token-order",
                {
                    { "manifest.json", bytes (manifestFor (
                        "com.example.token-order",
                        "\"tokens\":\"tokens.json\","
                        "\"components\":\"components/index.json\"",
                        1, "0.1.0", "\"tokens\",\"renderers\"")) },
                    { "tokens.json", bytes (
                        "{\"colors\":{\"a\":{\"$ref\":\"colors.b\"},"
                        "\"b\":{\"$ref\":\"colors.a\"}}}") },
                    { "components/index.json", bytes (
                        "{\"surface\":{\"broken\":\"components/broken.json\"}}") },
                    { "components/broken.json", bytes (
                        "{\"apiVersion\":1,\"target\":\"surface\",\"layers\":[{"
                        "\"id\":\"body\",\"type\":\"roundedRect\","
                        "\"frame\":{\"anchor\":\"bounds\"},\"radius\":8,"
                        "\"fill\":{\"$ref\":\"colors.notThere\"}}]}") }
                }, tokenReport);
            expect (tokenPackage
                    && ! SkinCompiler::compile (*tokenPackage, foundation, tokenReport));
            expect (tokenReport.hasCode ("TOKEN004"), tokenReport.toText());
            expect (! tokenReport.hasCode ("RENDER006"), tokenReport.toText());
        }

        beginTest ("a schema-valid layout with missing required components never returns a skin");
        if (foundation)
        {
            SkinValidationReport layoutReport;
            const auto layoutPackage = embedded (
                "layout-order",
                {
                    { "manifest.json", bytes (manifestFor (
                        "com.example.layout-order",
                        "\"layouts\":{\"studio\":\"layouts/studio.json\"}",
                        1, "0.1.0", "\"layouts\"")) },
                    { "layouts/studio.json", bytes (
                        "{\"apiVersion\":1,\"root\":{\"id\":\"root\","
                        "\"type\":\"visual\",\"style\":\"surface.default\"}}") }
                }, layoutReport);
            expect (layoutPackage
                    && ! SkinCompiler::compile (*layoutPackage, foundation, layoutReport));
            expect (layoutReport.hasCode ("COMPONENT004"), layoutReport.toText());
        }
    }
};

class SkinDeclarationTests final : public juce::UnitTest
{
public:
    SkinDeclarationTests() : UnitTest ("SkinDeclarations", "skin") {}

    void runTest() override
    {
        beginTest ("Only locally declared row slots raise the host version, including inactive breakpoints");
        SkinValidationReport setup;
        const auto source = SkinBuiltInPackages::create (SkinBuiltInPackages::Package::foundation, setup);
        const auto foundation = source ? SkinCompiler::compile (*source, {}, setup) : nullptr;
        expect (foundation != nullptr, setup.toText());
        if (! foundation) return;

        const auto compile = [&] (const juce::String& key, const juce::var& renderer,
                                  const juce::String& version, const juce::String& error = {},
                                  const juce::String& bindings = {})
        {
            SkinValidationReport report;
            const auto entry = bindings.isEmpty() ? juce::String (R"("renderer.json")")
                : R"({"renderer":"renderer.json","slots":{)" + bindings + "}}";
            const auto index = "{\"" + key.upToFirstOccurrenceOf (".", false, false)
                + "\":{\"" + key.fromFirstOccurrenceOf (".", false, false) + "\":" + entry + "}}";
            const auto package = embedded ("declarations", {
                { "manifest.json", bytes (manifestFor ("test.declarations", R"("components":"components/index.json")",
                                                      1, version, R"("renderers")")) },
                { "components/index.json", bytes (index) },
                { "renderer.json", bytes (juce::JSON::toString (renderer)) }
            }, report);
            const auto result = package ? SkinCompiler::compile (*package, foundation, report) : nullptr;
            expect (error.isEmpty() ? result != nullptr : ! result && report.hasCode (error),
                    key + " " + bindings + " " + version + " " + error + " " + report.toText());
            return result;
        };

        const auto panel = juce::JSON::parse (calibration013);
        compile ("outputCalibration.default", panel, "0.13.0");
        for (const bool breakpoint : { false, true })
        {
            auto renderer = panel.clone();
            auto row = renderer["rowLayout"];
            row.getDynamicObject()->setProperty ("rowHeight", 820);
            if (breakpoint)
                row.getDynamicObject()->setProperty ("breakpoints", juce::JSON::parse (
                    R"([{"when":{"minWidth":1800},"slots":{"calibration.trimDial":{"x":0,"y":730,"width":64,"height":64}}}])"));
            else
                row["slots"].getDynamicObject()->setProperty ("calibration.eqType",
                    juce::JSON::parse (R"({"x":0,"y":730,"width":88,"height":32})"));
            compile ("outputCalibration.default", renderer, "0.13.0", "COMPAT005");
            compile ("outputCalibration.default", renderer, "0.14.0");
        }

        beginTest ("0.13 renderer bindings remain usable and each later slot requires a newer host");
        const auto mixer = juce::JSON::parse (R"({"apiVersion":1,"target":"channelMixer","layers":[]})");
        const auto online = juce::JSON::parse (R"({"apiVersion":1,"target":"onlineCatalog","layers":[],
            "controlStyle":{"padding":10,"itemGap":6}})");
        compile ("channelMixer.legacy", mixer, "0.13.0", {},
            R"("row.source":"label.data","row.peak":"label.muted","row.gain":"linearSlider.default","row.mute":"toggleButton.default")");
        compile ("onlineCatalog.legacy", online, "0.13.0", {},
            R"("provider":"comboBox.default","query":"textEditor.default","action":"textButton.default",
                "action.icon":"textButton.catalogueIcon","heading":"label.section","action.primary":"textButton.primary",
                "action.secondary":"textButton.default","results":"table.default","status":"label.default")");
        compile ("textButton.legacy", juce::JSON::parse (R"({"apiVersion":1,"target":"textButton","layers":[]})"),
                 "0.13.0", {}, R"("icon.stop":"surface.icon","icon.globe":"surface.icon")");

        const auto checkNewSlots = [&] (const juce::var& renderer, std::initializer_list<const char*> slots)
        {
            const auto owner = renderer["target"].toString();
            for (const auto* slot : slots)
            {
                const auto target = skinRenderSlotTarget (*skinRenderTargetFromName (owner), slot);
                const auto binding = juce::String ("\"") + slot + "\":\"" + target.value_or ("") + ".default\"";
                compile (owner + ".later", renderer, "0.13.0", "COMPAT005", binding);
            }
        };
        checkNewSlots (mixer, { "view.tab", "strip.surface", "master.surface", "row.meter", "row.editStrip",
                                "panel.strip", "panel.closeStrip" });
        checkNewSlots (online, { "query.integrated", "toolbar.title", "play.primary", "entity.heading",
                                 "view.tab", "section.link", "album.grid" });
        checkNewSlots (panel, { "calibration.eqResponse", "calibration.eqBandLabel", "calibration.eqBand",
                                "calibration.eqBypass", "calibration.eqFrequencyLabel", "calibration.eqFrequency",
                                "calibration.eqGainLabel", "calibration.eqGain", "calibration.eqQLabel", "calibration.eqQ" });
        checkNewSlots (juce::JSON::parse (R"({"apiVersion":1,"target":"surface","layers":[]})"), { "inspector.plot" });

        beginTest ("A rotary metric can require a newer host independently of painted layers");
        auto dial = juce::JSON::parse (source->readText ("components/rotary-slider.json", setup));
        dial["controlStyle"].getDynamicObject()->setProperty ("thumbRadius",
            juce::JSON::parse (R"({"$expr":"2 + rotary.zero * 8"})"));
        compile ("rotarySlider.metrics", dial, "0.13.0", "COMPAT005");
        if (const auto skin = compile ("rotarySlider.metrics", dial, "0.14.0"))
        {
            SkinRenderContext context;
            context.bounds = context.contentBounds = { 0, 0, 64, 64 };
            context.extraLookup = [] (std::string_view path) -> std::optional<SkinExpressionValue>
            {
                if (path == "rotary.zero") return 0.25;
                return std::nullopt;
            };
            const auto controls = resolveSkinControlStyle (skin->renderers.at ("rotarySlider.metrics").renderer, context, setup);
            expect (controls && controls->thumbRadius == 4.0f, setup.toText());
        }

        beginTest ("Rotary indicator ownership belongs to the declaring renderer");
        auto plate = juce::JSON::parse (R"({
            "apiVersion":1,"target":"rotarySlider",
            "layers":[{"id":"dial","type":"ellipse","frame":{"anchor":"bounds"},"fill":"#303030FF"}],
            "variants":{"focused":{"dial.fill":"#FFFFFFFF"}}})");
        const auto knob = "rotarySlider.consoleKnob";
        if (const auto legacy = compile (knob, plate, "0.13.0"))
        {
            expect (! legacy->renderers.at (knob).renderer.ownsRotaryIndicator);
            expect (foundation->renderers.at (knob).renderer.ownsRotaryIndicator);
        }
        for (bool owns : { false, true })
        {
            plate.getDynamicObject()->setProperty ("ownsRotaryIndicator", owns);
            compile (knob, plate, "0.13.0", "COMPAT005");
            if (const auto skin = compile (knob, plate, "0.14.0"))
                expect (skin->renderers.at (knob).renderer.ownsRotaryIndicator == owns);
        }
        plate.getDynamicObject()->setProperty ("target", "linearSlider");
        compile ("linearSlider.invalid", plate, "0.14.0", "RENDER004");

        beginTest ("Help styles are invoked directly and selected topics retain visible keyboard focus");
        const auto focusStyle = [] (const char* target, const char* condition)
        {
            auto style = juce::JSON::parse (R"({
                "apiVersion":1,"layers":[{"id":"focus","type":"rect","frame":{"anchor":"bounds"},
                "visible":{"$expr":"true"},"fill":"#FFFFFFFF"}]})");
            style.getDynamicObject()->setProperty ("target", target);
            style["layers"][0]["visible"].getDynamicObject()->setProperty ("$expr", condition);
            return style;
        };
        compile ("textButton.helpTopic", focusStyle ("textButton", "state.focused"), "0.14.0");
        compile ("textButton.helpTopic", focusStyle ("textButton", "state.focused and not state.selected"), "0.14.0", "RENDER004");
        compile ("textButton.helpPrimary", focusStyle ("textButton", "slot.bypassed"), "0.14.0", "RENDER005");
        compile ("textEditor.helpSearch", focusStyle ("textEditor", "state.focused or true"), "0.14.0", "RENDER004");
        compile ("label.helpSection", focusStyle ("label", "row.playing"), "0.14.0", "RENDER005");
        compile ("textButton.studioSettingsCategory", focusStyle ("textButton", "slot.bypassed"), "0.14.0", "RENDER005");
    }
} skinDeclarationTests;

class TapeMachineLayoutTests final : public juce::UnitTest
{
public:
    TapeMachineLayoutTests() : UnitTest ("Tape machine layout", "skin") {}
    void runTest() override
    {
        beginTest ("Tape layouts compile with the bundled renderer and component contracts");
        SkinValidationReport report;
        const auto foundationPackage = SkinBuiltInPackages::create (SkinBuiltInPackages::Package::foundation, report);
        const auto foundation = foundationPackage ? SkinCompiler::compile (*foundationPackage, {}, report) : nullptr;
        const auto package = SkinBuiltInPackages::create (SkinBuiltInPackages::Package::defaultSkin, report);
        const auto defaultSkin = package && foundation ? SkinCompiler::compile (*package, foundation, report) : nullptr;
        expect (defaultSkin != nullptr, report.toText());
        beginTest ("Tape uses its own transport for media and retains the monitor controls for hardware input");
        if (defaultSkin)
            for (const auto entry : { SkinLayoutEntry::listening, SkinLayoutEntry::immersive })
                for (const auto bounds : { juce::Rectangle<float> (0, 0, 1040, 700),
                                           juce::Rectangle<float> (0, 0, 1240, 800),
                                           juce::Rectangle<float> (0, 0, 1600, 700),
                                           juce::Rectangle<float> (0, 0, 1600, 1000) })
                    for (const auto [liveInput, systemMedia] : { std::pair { false, false },
                                                                std::pair { true, true },
                                                                std::pair { true, false } })
                    {
                        SkinLayoutState state;
                        state.listeningView = ListeningView::artwork;
                        state.artworkStyle = ArtworkStyle::tapeMachine;
                        state.fullscreen = entry == SkinLayoutEntry::immersive;
                        state.liveInput = liveInput;
                        state.systemMediaAvailable = state.systemAudio = systemMedia;
                        SkinValidationReport layoutReport;
                        const auto resolve = [&]
                        {
                            return SkinLayoutEngine::resolve (defaultSkin->layouts.at (entry), bounds, 1, layoutReport,
                                                              WorkspaceMode::listening, defaultSkin.get(), state);
                        };
                        juce::Rectangle<float> dockScene;
                        for (auto style : { ArtworkStyle::cover, ArtworkStyle::vinyl, ArtworkStyle::tapeMachine })
                        {
                            state.artworkStyle = style;
                            const auto page = resolve();
                            expect (page.has_value(), layoutReport.toText());
                            if (! page) continue;
                            const auto* scene = page->component ("artwork.cover");
                            expect (scene && page->component ("artwork.ambience") && page->component ("artwork.actions"));
                            if (! scene) continue;
                            expectWithinAbsoluteError (scene->bounds.getCentreX(), bounds.getCentreX(), 1.0f);
                            if (style == ArtworkStyle::cover) dockScene = scene->bounds;
                            const bool integrated = style == ArtworkStyle::tapeMachine && (! liveInput || systemMedia);
                            if (integrated)
                            {
                                expect (scene->bounds.getHeight() > dockScene.getHeight(), "The deck reclaims the dock area");
                                for (const auto* id : { "transport.playPause", "transport.systemPlayPause",
                                                       "transport.previous", "transport.next", "transport.seek",
                                                       "transport.systemSeek", "transport.volume", "transport.title",
                                                       "transport.artwork", "transport.artist" })
                                    expect (page->component (id) == nullptr, id);
                            }
                            else
                            {
                                const auto* play = page->component (systemMedia ? "transport.systemPlayPause" : "transport.playPause");
                                const auto* level = page->component ("transport.volume");
                                expect (scene->bounds == dockScene && play && level);
                                if (play && level)
                                {
                                    expect (scene->bounds.getBottom() <= play->bounds.getY()
                                            && scene->bounds.getBottom() <= level->bounds.getY());
                                    expect (bounds.contains (level->bounds) && play->focusOrder > 0);
                                }
                                if (! liveInput)
                                    expect (page->component ("transport.seek") && page->component ("transport.title")
                                            && page->component ("transport.artist") && page->component ("queue.toggle"));
                                if (systemMedia) expect (page->component ("transport.systemSeek"));
                                if (liveInput && ! systemMedia) expect (page->component ("transport.liveLevel"));
                            }
                            if (! liveInput)
                            {
                                state.queueOpen = true;
                                const auto opened = resolve();
                                const auto* queue = opened ? opened->component ("queue.table") : nullptr;
                                expect (queue && bounds.contains (queue->bounds) && queue->focusOrder > 0);
                                state.queueOpen = false;
                            }
                            if (state.fullscreen)
                            {
                                state.controlsVisible = false;
                                const auto hidden = resolve();
                                const auto* art = hidden ? hidden->component ("artwork.cover") : nullptr;
                                expect (art && art->bounds == scene->bounds && ! hidden->component ("transport.volume"));
                                state.controlsVisible = true;
                            }
                        }
                    }

    }
} tapeMachineLayoutTests;

class SkinPopupFirstFrameTests final : public juce::UnitTest
{
public:
    SkinPopupFirstFrameTests() : UnitTest ("SkinPopupFirstFrame", "skin") {}
    void runTest() override
    {
        beginTest ("desktop popup entrance repaints without pointer or wheel input");
        for (const bool reduced : { false, true })
        {
            SkinRenderer renderer;
            JuceSkinAdapter adapter ([reduced] (const juce::Component&, SkinRenderTarget, const juce::String&)
                { return JuceSkinAdapter::RuntimeBinding { nullptr, nullptr, nullptr, reduced }; }, renderer);
            TestUiRoot window;
            struct Fill final : juce::Component
            {
                void paint (juce::Graphics& g) override { g.fillAll (juce::Colours::white); }
            } fill;
            window.setBounds (20, 20, 160, 80);
            window.setLookAndFeel (&adapter);
            fill.setBounds (window.getLocalBounds());
            window.addAndMakeVisible (fill);
            window.addToDesktop (0);
            auto* peer = dynamic_cast<TestComponentPeer*> (window.getPeer());
            expect (peer != nullptr);
            if (peer == nullptr) continue;
            bool dirty = true;
            peer->onRepaint = [&] (juce::Rectangle<int>) { dirty = true; };
            adapter.preparePopupMenuWindow (window);
            window.setVisible (true);
            juce::Image frame (juce::Image::ARGB, 160, 80, true);
            const auto deadline = juce::Time::getMillisecondCounterHiRes() + 1000;
            do
            {
                if (std::exchange (dirty, false))
                {
                    frame.clear (frame.getBounds());
                    juce::Graphics graphics (frame);
                    window.getCachedComponentImage()->paint (graphics);
                }
                juce::MessageManager::getInstance()->runDispatchLoopUntil (5);
            }
            while ((window.getAlpha() < 1.0f || dirty) && juce::Time::getMillisecondCounterHiRes() < deadline);
            expectWithinAbsoluteError (window.getAlpha(), 1.0f, 0.001f);
            expect (frame.getPixelAt (80, 40).getAlpha() >= 250,
                    "The final native surface must contain the menu without an input-triggered repaint");
            window.setVisible (false);
            window.setCachedComponentImage (nullptr);
            peer->onRepaint = {};
            window.removeFromDesktop();
            window.setLookAndFeel (nullptr);
        }
    }
} skinPopupFirstFrameTests;

class SkinSliderWheelTests final : public juce::UnitTest
{
public:
    SkinSliderWheelTests() : UnitTest ("SkinSliderWheel", "skin") {}
    void runTest() override
    {
        beginTest ("wheel input scrolls the page without changing application slider values");
        for (const auto* id : { "settings.appearance.lyrics.textSize", "settings.playback.overlap", "transport.volume", "transport.seek" })
        {
            juce::Viewport page;
            juce::Component content;
            juce::Slider slider;
            page.setBounds (0, 0, 400, 160);
            content.setBounds (0, 0, 380, 800);
            page.setViewedComponent (&content, false);
            content.addAndMakeVisible (slider);
            slider.setBounds (10, 30, 200, 32);
            slider.setRange (0, 100, 1);
            slider.setValue (50, juce::dontSendNotification);
            SkinComponentBindings bindings;
            SkinValidationReport report;
            expect (bindings.bind (id, slider, report), report.toText());
            const juce::MouseEvent event (juce::Desktop::getInstance().getMainMouseSource(),
                { 50, 15 }, {}, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, &slider, &slider,
                juce::Time::getCurrentTime(), { 50, 15 }, juce::Time::getCurrentTime(), 0, false);
            for (const bool inertial : { false, true })
                slider.mouseWheelMove (event, { 0.0f, -0.15f, false, true, inertial });
            expectWithinAbsoluteError (slider.getValue(), 50.0, 0.001);
            expect (page.getViewPositionY() > 0, "The parent page consumes scrolling over a slider");
            expect (slider.keyPressed (juce::KeyPress (juce::KeyPress::rightKey)));
            expect (slider.getValue() > 50.0, "Explicit keyboard adjustment remains available");
            page.setViewedComponent (nullptr, false);
        }
    }
} skinSliderWheelTests;

class SkinPopupSizingTests final : public juce::UnitTest
{
public:
    SkinPopupSizingTests() : UnitTest ("SkinPopupSizing", "skin") {}
    void runTest() override
    {
        beginTest ("short channel names retain their text and full skin padding");
        SkinValidationReport report;
        const auto foundationPackage = SkinBuiltInPackages::create (SkinBuiltInPackages::Package::foundation, report);
        const auto foundation = foundationPackage ? SkinCompiler::compile (*foundationPackage, {}, report) : nullptr;
        const auto package = SkinBuiltInPackages::create (SkinBuiltInPackages::Package::defaultSkin, report);
        const auto skin = package && foundation ? SkinCompiler::compile (*package, foundation, report) : nullptr;
        expect (skin != nullptr, report.toText());
        if (! skin) return;
        for (const auto style : { "popupMenu.default", "popupMenu.studio" })
        {
            SkinRenderer renderer;
            JuceSkinAdapter adapter ([&] (const juce::Component&, SkinRenderTarget target, const juce::String&)
                { return JuceSkinAdapter::RuntimeBinding { skin->resolveStyle (target, style), nullptr, nullptr, false }; }, renderer);
            for (const auto text : { "L", "R", "C", "L / R", "One channel" })
            {
                int width = 0, height = 0;
                adapter.getIdealPopupMenuItemSize (text, false, 0, width, height);
                const auto textWidth = juce::GlyphArrangement::getStringWidth (adapter.getPopupMenuFont(), text);
                expect (width >= static_cast<int> (std::ceil (textWidth + 56.0f)),
                        juce::String (text) + " includes room for the check and submenu arrow");
                width += 2 * adapter.getPopupMenuBorderSize();
                juce::Image image (juce::Image::ARGB, width, height, true);
                juce::PopupMenu::Item item;
                item.itemID = 1;
                item.text = text;
                {
                    juce::Graphics graphics (image);
                    adapter.drawPopupMenuItemWithOptions (graphics, image.getBounds(), false, item, {});
                }
                juce::RectangleList<int> inkBounds;
                image.createSolidAreaMask (inkBounds, 0.1f);
                const auto inkArea = inkBounds.getBounds();
                expect (! inkArea.isEmpty() && inkArea.getX() >= adapter.getPopupMenuBorderSize()
                        && inkArea.getX() < 24 && inkArea.getRight() < width - adapter.getPopupMenuBorderSize(),
                        juce::String (text) + " draws visible, compact text inside the padded item");
            }

            juce::PopupMenu mixed, children;
            children.addItem (1, "Play");
            mixed.addItem (1, "Play");
            SkinMenu::add (mixed, "play", 2, "Play");
            mixed.addItem (3, "Play", true, true);
            SkinMenu::subMenu (mixed, "playlistAdd", "Play", children);
            SkinMenu::alignColumns (mixed);
            const juce::PopupMenu copy (mixed);
            const auto ink = [&] (const juce::PopupMenu::Item& item, int from, int to)
            {
                juce::Image image (juce::Image::ARGB, 180, 30, true, juce::SoftwareImageType());
                juce::Graphics graphics (image);
                adapter.drawPopupMenuItemWithOptions (graphics, image.getBounds(), false, item, {});
                for (int x = from; x < to; ++x)
                    for (int y = 0; y < image.getHeight(); ++y)
                        if (image.getPixelAt (x, y).getAlpha() > 0) return x;
                return -1;
            };
            juce::PopupMenu::MenuItemIterator rows (copy);
            if (! rows.next()) { expect (false); return; }
            const int label = ink (rows.getItem(), 0, 80);
            expect (label > 30, "An undecorated sibling reserves the leading column");
            for (int i = 0; i < 3; ++i)
            {
                if (! rows.next()) { expect (false); return; }
                const auto& row = rows.getItem();
                expect (ink (row, 0, 32) >= 0, "Command images and checks survive a JUCE menu copy");
                expectEquals (ink (row, 32, 80), label, "All sibling labels align");
                expect ((ink (row, 140, 180) >= 0) == (row.subMenu != nullptr), "Submenus retain the trailing arrow");
                if (row.subMenu)
                {
                    juce::PopupMenu::MenuItemIterator child (*row.subMenu);
                    if (! child.next()) { expect (false); return; }
                    const int plain = ink (child.getItem(), 0, 80);
                    expect (plain >= adapter.getPopupMenuBorderSize() && plain < label - 16,
                            "Text-only submenus release the icon column independently");
                }
            }
        }

        beginTest ("Tooltip text and overlay shadows leave room at the edge of the window");
        for (const auto& theme : { juce::String ("studio"), juce::String ("listening") })
        {
            SkinRenderer renderer;
            JuceSkinAdapter adapter ([&] (const juce::Component&, SkinRenderTarget target, const juce::String&)
                { return JuceSkinAdapter::RuntimeBinding { skin->resolveStyle (target, "tooltip." + theme), nullptr, nullptr, false }; }, renderer);
            const juce::Rectangle<int> pane (12, 24, 280, 158);
            for (const auto& point : { pane.getTopLeft(), pane.getBottomRight() - juce::Point<int> (1, 1) })
            {
                const auto tip = adapter.getTooltipBounds ("Replace from a file or link an HTTPS script for updates.", point, pane);
                expect (pane.reduced (5).contains (tip) && tip.getHeight() > 32, theme + " wrapped tooltip");
            }
            for (const auto* surface : { "EffectDrawer", "QueueOverlay" })
            {
                const auto& style = skin->renderers.at ("surface." + theme + surface);
                const auto alpha = [&] (int x, int y) { return renderPixelWithContext (style, {}, 120, 100, x, y).getAlpha(); };
                expect (alpha (60, 50) > 220 && alpha (60, 95) > 0, theme + surface + " surface and shadow");
                expect (alpha (60, 0) == 0 && alpha (60, 99) == 0 && alpha (0, 50) == 0 && alpha (119, 50) == 0,
                        theme + surface + " shadow fades inside the layer");
            }
        }
    }
} skinPopupSizingTests;

class SkinPlaybackIndicatorTests final : public juce::UnitTest
{
public:
    SkinPlaybackIndicatorTests() : UnitTest ("SkinPlaybackIndicators", "skin") {}

    void runTest() override
    {
        beginTest ("Playback bars animate independently and stay legible when stationary");
        const auto source = juce::File (MOONWAKE_SOURCE_DIR);
        const auto temporary = juce::File::getSpecialLocation (juce::File::tempDirectory)
            .getChildFile ("moonwake-playback-indicator-" + juce::Uuid().toString());
        juce::ScopeGuard cleanup ([&] { temporary.deleteRecursively(); });
        SkinValidationReport report;
        const auto foundationPackage = SkinPackage::captureSnapshot (
            source.getChildFile ("Resources/Skins/Foundation"), temporary.getChildFile ("foundation"), report);
        const auto foundation = foundationPackage ? SkinCompiler::compile (*foundationPackage, {}, report) : nullptr;
        expect (foundation != nullptr, report.toText());
        if (! foundation) return;

        for (const auto* path : { "Resources/Skins/Default", "docs/skin-api/examples/CompleteThirdParty" })
        {
            const auto package = SkinPackage::captureSnapshot (source.getChildFile (path),
                temporary.getChildFile (juce::Uuid().toString()), report);
            const auto skin = package ? SkinCompiler::compile (*package, foundation, report) : nullptr;
            expect (skin != nullptr, report.toText());
            if (! skin) continue;
            const juce::StringArray styles = juce::String (path).contains ("CompleteThirdParty")
                ? juce::StringArray { "table.collection" }
                : juce::StringArray { "table.listeningCollection", "table.studioCollection",
                                      "table.listeningQueue", "table.studioQueue" };
            for (const auto& style : styles)
            {
                beginTest (juce::String (path) + " / " + style);
                SkinSession session (skin, false);
                SkinRenderer renderer;
                JuceSkinAdapter adapter ([&] (const juce::Component&, SkinRenderTarget target, const juce::String& requested)
                    { return JuceSkinAdapter::RuntimeBinding { skin->resolveStyle (target, requested),
                        &session.animations(), &session, true, &session }; }, renderer);
                juce::ListBox list;
                list.getProperties().set (JuceSkinAdapter::styleProperty, style);
                const bool barsInIndex = style == "table.listeningCollection" || style == "table.studioCollection";
                const JuceSkinAdapter::ListBoxRowGeometry geometry {
                    { 40, 12, 260, 40 }, {}, {}, {}, {}, { 0, 12, 40, 40 } };
                const juce::Rectangle<int> marker { barsInIndex ? 12 : 52, 24, 16, 16 };
                const auto render = [&] (bool current, bool active, bool reduced, double seconds, bool surfaceOnly = false)
                {
                    session.animations().setReduceMotionEnabled (reduced);
                    juce::Image image (juce::Image::ARGB, 380, 64, true, juce::SoftwareImageType());
                    juce::Graphics graphics (image);
                    adapter.drawListBoxRow (graphics, list, 0, 380, 64, false, "Track title", {}, {},
                        surfaceOnly ? JuceSkinAdapter::ListBoxRowGeometry {} : geometry,
                        false, false, true, "Artist", {}, current, true, 0, active, seconds);
                    return image;
                };
                const auto differentPixels = [] (const juce::Image& a, const juce::Image& b, juce::Rectangle<int> region)
                {
                    int count = 0;
                    for (int y = region.getY(); y < region.getBottom(); ++y)
                        for (int x = region.getX(); x < region.getRight(); ++x)
                            if (a.getPixelAt (x, y) != b.getPixelAt (x, y)) ++count;
                    return count;
                };
                const auto idle = render (false, true, false, 0);
                const auto paused = render (true, false, false, 0);
                // The queue tints the entire current row, including the gaps between bars.
                const auto surface = render (true, false, false, 0, true);
                const auto blank = render (false, false, false, 0, true);
                if (barsInIndex)
                    expect (differentPixels (idle, blank, geometry.index.toNearestInt()) > 0,
                            "Idle collection rows show the track number in the index column.");
                else
                    expectEquals (differentPixels (idle, blank, marker), 0);
                expectEquals (differentPixels (paused, render (true, false, false, 17), paused.getBounds()), 0,
                              "Paused bars keep their static shape when playback position changes.");
                expectEquals (differentPixels (paused, render (true, true, true, 17), paused.getBounds()), 0,
                              "Reduce Motion displays the same static shape.");
                expectEquals (differentPixels (idle, render (false, true, false, 17), idle.getBounds()), 0,
                              "Other tracks remain unmarked.");
                std::array<std::vector<int>, 4> heights;
                for (int frame = 0; frame < 24; ++frame)
                {
                    const auto image = render (true, true, false, frame * 0.05);
                    const auto changed = differentPixels (paused, image, marker);
                    expectEquals (differentPixels (paused, image, image.getBounds()), changed,
                                  "Playback leaves the title, artist and favourite in place.");
                    for (int bar = 0; bar < 4; ++bar)
                    {
                        const auto x = marker.getX() + bar * 4;
                        const auto height = differentPixels (surface, image, { x + 1, marker.getY(), 1, marker.getHeight() });
                        heights[static_cast<size_t> (bar)].push_back (height);
                        expect (height >= 5 && height <= 15, "Each animated bar retains visible height.");
                        expectEquals (differentPixels (surface, image, { x + 2, marker.getY(), 2, marker.getHeight() }), 0,
                                      "Spacing keeps the four bars visually separate.");
                    }
                }
                for (size_t bar = 0; bar < heights.size(); ++bar)
                {
                    const auto& values = heights[bar];
                    const auto [minimum, maximum] = std::minmax_element (values.begin(), values.end());
                    expect (*maximum - *minimum >= 5, "Each bar changes height across playback frames.");
                    for (size_t other = bar + 1; other < heights.size(); ++other)
                        expect (values != heights[other], "Bars use independent rhythms.");
                    const auto x = marker.getX() + static_cast<int> (bar) * 4;
                    expect (differentPixels (surface, paused, { x + 1, marker.getY(), 1, marker.getHeight() }) >= 6,
                            "Stationary bars remain vertical strokes.");
                }
                expect (! session.runtimeReport().hasErrors(), session.runtimeReport().toText());
            }
        }
    }
} skinPlaybackIndicatorTests;

class SkinPopupDisabledTests final : public juce::UnitTest
{
public:
    SkinPopupDisabledTests() : UnitTest ("SkinPopupDisabled", "skin") {}

    void runTest() override
    {
        beginTest ("Disabled menu labels, ticks and submenu arrows share their visual state");
        const auto source = juce::File (MOONWAKE_SOURCE_DIR);
        const auto temporary = juce::File::getSpecialLocation (juce::File::tempDirectory)
            .getChildFile ("moonwake-popup-disabled-" + juce::Uuid().toString());
        juce::ScopeGuard cleanup ([&] { temporary.deleteRecursively(); });
        SkinValidationReport report;
        const auto foundationPackage = SkinPackage::captureSnapshot (
            source.getChildFile ("Resources/Skins/Foundation"), temporary.getChildFile ("foundation"), report);
        const auto foundation = foundationPackage ? SkinCompiler::compile (*foundationPackage, {}, report) : nullptr;
        expect (foundation != nullptr, report.toText());
        if (! foundation) return;

        for (const auto& path : { "Resources/Skins/Foundation", "Resources/Skins/Default",
                                 "docs/skin-api/examples/CompleteThirdParty" })
        {
            const auto package = SkinPackage::captureSnapshot (source.getChildFile (path),
                temporary.getChildFile (juce::Uuid().toString()), report);
            const auto skin = package ? SkinCompiler::compile (*package, foundation, report) : nullptr;
            expect (skin != nullptr, report.toText());
            if (! skin) continue;
            for (const auto& [styleName, style] : skin->renderers)
            {
                if (style.renderer.target != SkinRenderTarget::popupMenu) continue;
                SkinRenderer renderer;
                JuceSkinAdapter adapter ([&] (const juce::Component&, SkinRenderTarget, const juce::String&)
                    { return JuceSkinAdapter::RuntimeBinding { &style, nullptr, nullptr, false }; }, renderer);
                const auto render = [&] (bool enabled, bool checked, bool hover = false)
                {
                    juce::Image image (juce::Image::ARGB, 480, 68, true, juce::SoftwareImageType());
                    juce::Graphics graphics (image);
                    graphics.addTransform (juce::AffineTransform::scale (2.0f));
                    juce::PopupMenu::Item item;
                    item.text = "Add to playlist";
                    item.itemID = 1;
                    item.isEnabled = enabled;
                    item.isTicked = checked;
                    if (! checked)
                    {
                        item.subMenu = std::make_unique<juce::PopupMenu>();
                        item.subMenu->addItem (2, "Evening");
                    }
                    adapter.drawPopupMenuItemWithOptions (graphics, { 0, 0, 240, 34 }, hover, item, {});
                    return image;
                };
                const auto maximumAlpha = [] (const juce::Image& image, juce::Rectangle<int> region)
                {
                    int alpha = 0;
                    for (int y = region.getY(); y < region.getBottom(); ++y)
                        for (int x = region.getX(); x < region.getRight(); ++x)
                            alpha = juce::jmax (alpha, static_cast<int> (image.getPixelAt (x, y).getAlpha()));
                    return alpha;
                };
                const juce::Rectangle<int> background { 350, 14, 28, 38 };
                expectEquals (maximumAlpha (render (true, true), background), 0, "A checkmark leaves the row background clear");
                expect (maximumAlpha (render (true, true, true), background) > 0, "Hover highlights a checked item");
                for (const bool checked : { false, true })
                {
                    const auto enabled = render (true, checked);
                    const auto disabled = render (false, checked, true);
                    for (const auto& region : { juce::Rectangle<int> { 90, 14, 250, 40 },
                            checked ? juce::Rectangle<int> { 24, 10, 46, 48 }
                                    : juce::Rectangle<int> { 410, 10, 60, 48 } })
                    {
                        const int enabledAlpha = maximumAlpha (enabled, region);
                        expect (enabledAlpha > 0, juce::String (path) + " / " + styleName);
                        expectWithinAbsoluteError (maximumAlpha (disabled, region), juce::roundToInt (static_cast<float> (enabledAlpha) * 0.45f), 2,
                            juce::String (path) + " / " + styleName + (checked ? " checked" : " submenu"));
                    }
                    expectEquals (maximumAlpha (disabled, { 90, 5, 250, 4 }), 0,
                                  "Disabled rows have no hover or selection highlight");
                }
            }
        }
    }
} skinPopupDisabledTests;

class SeekThumbVisibilityTests final : public juce::UnitTest
{
public:
    SeekThumbVisibilityTests() : UnitTest ("Seek thumb visibility", "skin") {}
    void runTest() override
    {
        beginTest ("Built-in seek styles compile with their animation contracts");
        SkinValidationReport report;
        const auto basePackage = SkinBuiltInPackages::create (SkinBuiltInPackages::Package::foundation, report);
        const auto base = basePackage ? SkinCompiler::compile (*basePackage, {}, report) : nullptr;
        const auto package = SkinBuiltInPackages::create (SkinBuiltInPackages::Package::defaultSkin, report);
        const auto skin = package && base ? SkinCompiler::compile (*package, base, report) : nullptr;
        expect (skin != nullptr, report.toText());
        if (! skin) return;
        for (const auto* name : { "linearSlider.listeningSeek", "linearSlider.studioSeek", "linearSlider.seek",
                                  "linearSlider.tapeSeek" })
        {
            beginTest (juce::String (name) + " fades on interaction, holds during drag, and honours reduced motion");
            const auto* style = skin->resolveStyle (SkinRenderTarget::linearSlider, name);
            expect (style != nullptr);
            if (! style) continue;
            double now = 0;
            SkinAnimationEngine animation ([&] { return now; });
            SkinRenderer renderer;
            renderer.setAssetCache (style->assets);
            SilentFaultSink sink;
            SkinRenderContext context;
            context.bounds = context.contentBounds = { 0, 0, 200, 32 };
            context.normalisedValue = 0.5;
            const auto draw = [&]
            {
                juce::Image image (juce::Image::ARGB, 200, 32, true);
                juce::Graphics graphics (image);
                expect (renderer.draw (graphics, style->renderer, context, false, sink, &animation, "seek") == SkinRenderStatus::ok);
                return image;
            };
            const auto idle = draw();
            if (style == skin->resolveStyle (SkinRenderTarget::linearSlider, "linearSlider.listeningSeek")
                || style == skin->resolveStyle (SkinRenderTarget::linearSlider, "linearSlider.studioSeek"))
            {
                JuceSkinAdapter adapter ([&] (const juce::Component&, SkinRenderTarget, const juce::String&)
                    { return JuceSkinAdapter::RuntimeBinding { style, nullptr, nullptr, false }; }, renderer);
                juce::Slider slider (juce::Slider::LinearHorizontal, juce::Slider::NoTextBox);
                slider.setBounds (idle.getBounds());
                juce::RectangleList<int> ink;
                idle.createSolidAreaMask (ink, 0.02f);
                expect (ink.getBounds() == adapter.getSliderLayout (slider).sliderBounds,
                        "The painted rail and the seek gesture span the same interval");
                const auto played = idle.getPixelAt (50, 16);
                const auto remaining = idle.getPixelAt (150, 16);
                expect (played.isOpaque() && ! remaining.isTransparent() && ! remaining.isOpaque(),
                        "Only the unplayed rail lets the cover backdrop show through");
            }
            const auto difference = [&] (const juce::Image& image)
            {
                int sum = 0;
                for (int y = 0; y < image.getHeight(); ++y)
                    for (int x = 0; x < image.getWidth(); ++x)
                    {
                        const auto actual = image.getPixelAt (x, y);
                        const auto resting = idle.getPixelAt (x, y);
                        sum += std::abs (static_cast<int> (actual.getAlpha()) - resting.getAlpha())
                             + std::abs (static_cast<int> (actual.getRed()) - resting.getRed())
                             + std::abs (static_cast<int> (actual.getGreen()) - resting.getGreen())
                             + std::abs (static_cast<int> (actual.getBlue()) - resting.getBlue());
                    }
                return sum;
            };
            context.state.hover = true; now = 1;
            expectEquals (difference (draw()), 0);
            now = 41; const auto entering = difference (draw());
            now = 501; const auto shown = difference (draw());
            expect (entering > 0 && entering < shown);
            context.state.hover = false; context.state.pressed = context.state.dragging = true; now = 502;
            expectEquals (difference (draw()), shown);
            context.state.pressed = context.state.dragging = false; now = 503;
            expectEquals (difference (draw()), shown);
            now = 543; const auto leaving = difference (draw());
            expect (leaving > 0 && leaving < shown);
            now = 1000; expectEquals (difference (draw()), 0);
            animation.setReduceMotionEnabled (true);
            context.state.focused = true;
            expect (difference (draw()) > 0);
            context.state.focused = false;
            expectEquals (difference (draw()), 0);
            expect (! animation.isTimerNeeded());
        }
    }
} seekThumbVisibilityTests;

class AppTooltipPlacementTests final : public juce::UnitTest
{
public:
    AppTooltipPlacementTests() : UnitTest ("AppTooltipPlacement", "skin") {}

    void runTest() override
    {
        beginTest ("Tooltip placement clears its target and stays within the available screen");
        SkinValidationReport report;
        const auto foundationPackage = SkinBuiltInPackages::create (SkinBuiltInPackages::Package::foundation, report);
        const auto foundation = foundationPackage ? SkinCompiler::compile (*foundationPackage, {}, report) : nullptr;
        expect (foundation != nullptr, report.toText());
        if (! foundation) return;
        SkinRenderer renderer;
        JuceSkinAdapter adapter ([&] (const juce::Component&, SkinRenderTarget target, const juce::String&)
            { return JuceSkinAdapter::RuntimeBinding { foundation->resolveStyle (target, "default"), nullptr, nullptr, false }; }, renderer);
        TestUiRoot host;
        host.setBounds (0, 0, 800, 600);
        host.addToDesktop (0);
        host.setVisible (true);
        auto button = std::make_unique<juce::TextButton> ("Player");
        host.addAndMakeVisible (*button);
        const juce::String text ("Return to the player");
        const auto available = host.getScreenBounds();
        for (const auto& bounds : { juce::Rectangle<int> { 28, 16, 84, 32 },
                                   juce::Rectangle<int> { 28, 558, 84, 32 },
                                   juce::Rectangle<int> { 680, 16, 84, 32 },
                                   juce::Rectangle<int> { 280, 380, 84, 32 },
                                   juce::Rectangle<int> { 280, 12, 84, 576 } })
        {
            button->setBounds (bounds);
            adapter.setTooltipTarget (button.get());
            const auto target = button->getScreenBounds();
            const auto tip = adapter.getTooltipBounds (text, target.getCentre(), available);
            expect (available.contains (tip));
            expect (tip.getWidth() > 84 && tip.getHeight() >= 26, "Tooltip includes its complete label and padding");
            expect (! tip.intersects (target.expanded (5)), "Tooltip retains the theme's clearance from the target");
            const auto fromLeft = adapter.getTooltipBounds (text, { target.getX() + 1, target.getCentreY() }, available);
            const auto fromRight = adapter.getTooltipBounds (text, { target.getRight() - 1, target.getCentreY() }, available);
            expect (fromLeft == fromRight, "Moving within one control keeps its tooltip anchored");
            if (target.getCentreY() > available.getCentreY())
                expect (tip.getBottom() <= target.getY() - 5,
                        "Controls in the lower half place their tooltip above when space permits");
        }
        button->setBounds (28, 16, 84, 32);
        const auto pointer = button->getScreenBounds().getCentre();
        adapter.setTooltipTarget (nullptr);
        const auto unanchored = adapter.getTooltipBounds (text, pointer, available);
        adapter.setTooltipTarget (button.get());
        button.reset();
        expect (adapter.getTooltipBounds (text, pointer, available) == unanchored,
                "Destroying the target releases its tooltip anchor");

        beginTest ("Another application window cannot leave a stale tooltip target");
        juce::TextButton first ("Player"), second ("Other window");
        host.addAndMakeVisible (first);
        first.setBounds (28, 16, 84, 32);
        TestUiRoot otherHost;
        otherHost.setBounds (900, 100, 300, 200);
        otherHost.addToDesktop (0);
        otherHost.setVisible (true);
        otherHost.addAndMakeVisible (second);
        second.setBounds (20, 20, 84, 32);
        second.setTooltip (text);
        AppTooltipWindow tooltip (host);
        expect (! tooltip.isOpaque(), "Rounded tooltip corners stay transparent in every window");
        tooltip.setLookAndFeel (&adapter);
        adapter.setTooltipTarget (&first);
        expect (tooltip.getTipFor (second).isEmpty());
        expect (adapter.getTooltipBounds (text, pointer, available) == unanchored);
        tooltip.setLookAndFeel (nullptr);

        beginTest ("Tooltip and target share owner coordinates through scaling, window movement and reparenting");
        host.setBounds (170, 110, 800, 600);
        juce::Component content, controls;
        host.addAndMakeVisible (content);
        content.setBounds (12, 24, 760, 540);
        content.addAndMakeVisible (controls);
        controls.setBounds (40, 30, 300, 220);
        juce::TextButton transportButton;
        controls.addAndMakeVisible (transportButton);
        transportButton.setBounds (120, 130, 60, 46);
        AppTooltipWindow ownedTooltip (content);
        ownedTooltip.setLookAndFeel (&adapter);
        expect (ownedTooltip.getParentComponent() == &content);
        bool acceptsClicks = true, allowsChildClicks = true;
        ownedTooltip.getInterceptsMouseClicks (acceptsClicks, allowsChildClicks);
        expect (! acceptsClicks && ! allowsChildClicks);
        for (const auto scale : { 1.0f, 1.5f, 2.0f })
        {
            controls.setTransform (juce::AffineTransform::scale (scale));
            adapter.setTooltipTarget (&transportButton, &content);
            const auto target = transportButton.getScreenBounds();
            ownedTooltip.displayTip (target.getCentre(), text);
            const auto tip = ownedTooltip.getScreenBounds();
            expect (content.getLocalBounds().contains (ownedTooltip.getBounds()));
            expect (! tip.intersects (target.expanded (5)), "The tooltip stays clear of the scaled control");
            expectWithinAbsoluteError (static_cast<float> (tip.getCentreX()),
                                       static_cast<float> (target.getCentreX()), 1.0f);
            const auto previousPosition = host.getPosition();
            host.setTopLeftPosition (previousPosition + juce::Point<int> (35, 22));
            expect (ownedTooltip.getScreenBounds() == tip.translated (35, 22),
                    "A visible tooltip moves with its native window");
            ownedTooltip.hideTip();
        }
        adapter.setTooltipTarget (&transportButton, &content);
        ownedTooltip.displayTip (transportButton.getScreenBounds().getCentre(), text);
        const auto relativePosition = ownedTooltip.getScreenPosition() - transportButton.getScreenPosition();
        otherHost.addAndMakeVisible (content);
        expect (ownedTooltip.getScreenPosition() - transportButton.getScreenPosition() == relativePosition,
                "Reparenting the content keeps the tooltip attached to the same control");
        ownedTooltip.hideTip();
        controls.setTransform ({});
        controls.setBounds (0, 0, 300, 220);
        content.setSize (300, 220);
        transportButton.setBounds (240, 174, 60, 46);
        ownedTooltip.displayTip (transportButton.getScreenBounds().getCentre(), text);
        expect (content.getLocalBounds().contains (ownedTooltip.getBounds()));
        expect (ownedTooltip.getBottom() <= transportButton.getY() - 5,
                "Bottom-edge controls place their tooltip above the control inside the window");
        ownedTooltip.hideTip();
        beginTest ("Leaving a target for another native peer dismisses its visible tooltip");
        otherHost.setSize (800, 600);
        const auto mouseTime = juce::Time::currentTimeMillis();
        otherHost.getPeer()->handleMouseEvent (juce::MouseInputSource::InputSourceType::mouse,
            otherHost.getLocalPoint (&transportButton, transportButton.getLocalBounds().getCentre()).toFloat(),
            {}, 0, 0, mouseTime);
        ownedTooltip.displayTip (transportButton.getScreenBounds().getCentre(), text);
        expect (ownedTooltip.isVisible());
        host.getPeer()->handleMouseEvent (juce::MouseInputSource::InputSourceType::mouse,
                                         { 50.0f, 32.0f }, {}, 0, 0, mouseTime + 1);
        expect (juce::Desktop::getInstance().getMainMouseSource().getComponentUnderMouse() == &first);
        expect (! ownedTooltip.isVisible(), "Cross-window hover cannot leave a tooltip on the previous window");
        ownedTooltip.setLookAndFeel (nullptr);
    }
} appTooltipPlacementTests;

class FocusPageReturnTests final : public juce::UnitTest
{
public:
    FocusPageReturnTests() : UnitTest ("FocusPageReturn", "skin") {}

    void runTest() override
    {
        beginTest ("Default keeps focus pages in its own session with one Player return control");
        const auto root = juce::File::getSpecialLocation (juce::File::tempDirectory)
            .getChildFile ("moonwake-focus-return-" + juce::Uuid().toString());
        juce::ScopeGuard cleanup ([&] { root.deleteRecursively(); });
        SkinManager manager;
        SkinValidationReport report;
        expect (manager.initialise (root, report), report.toText());
        const auto session = manager.activeSession();
        if (! session) return;
        const auto skin = session->compiledSkin();
        expectEquals (skin->manifest.id, juce::String ("builtin.default"));
        SkinRenderer renderer (skin->assets);
        SilentFaultSink sink;
        const auto draw = [&] (const SkinRenderStyleEntry& style, size_t phase, bool selected = false)
        {
            juce::Image image (juce::Image::ARGB, 84, 32, true);
            SkinRenderContext context;
            context.bounds = context.contentBounds = image.getBounds().toFloat();
            context.primaryText = "Player";
            context.state.hover = phase == 1;
            context.state.pressed = phase == 2;
            context.state.focused = phase == 3;
            context.state.selected = selected || phase == 4;
            context.state.enabled = phase != 5;
            juce::Graphics graphics (image);
            expect (renderer.draw (graphics, style.renderer, context, true, sink) == SkinRenderStatus::ok);
            return image;
        };
        const auto pixelDifference = [] (const juce::Image& a, const juce::Image& b)
        {
            int count = 0;
            for (int y = 0; y < a.getHeight(); ++y)
                for (int x = 0; x < a.getWidth(); ++x)
                    count += a.getPixelAt (x, y) != b.getPixelAt (x, y);
            return count;
        };
        std::array<std::array<juce::Image, 6>, 2> reference;
        for (size_t dark = 0; dark != reference.size(); ++dark)
        {
            const auto style = skin->renderers.find (dark ? "textButton.studioRoomBack" : "textButton.listeningRoomBack");
            expect (style != skin->renderers.end());
            if (style == skin->renderers.end()) return;
            for (size_t phase = 0; phase != 6; ++phase) reference[dark][phase] = draw (style->second, phase);
            for (const size_t phase : { size_t { 1 }, size_t { 2 }, size_t { 3 }, size_t { 5 } })
                expect (pixelDifference (reference[dark][0], reference[dark][phase]) > 0,
                        "Hover, press, keyboard focus and disabled states provide visible feedback");
        }

        beginTest ("Transparent navigation controls preserve the artwork colour through hover and press");
        for (const auto* palette : { "listening", "studio" })
            for (const auto* kind : { "AmbientMode", "RoomMode", "WorkspaceMode", "NavSettings", "ActionMore" })
            {
                const auto name = "textButton." + juce::String (palette) + kind;
                const auto& style = skin->renderers.at (name);
                const auto background = [&] (size_t phase, bool selected = false)
                {
                    return draw (style, phase, selected).getPixelAt (5, 5).getFloatAlpha();
                };
                const auto over = background (1), down = background (2);
                expect (over > background (0) && down > over && down < .2f, name);
                const auto selected = background (4);
                expect (background (1, true) >= selected && background (1, true) <= selected + .2f, name);
            }

        beginTest ("Player returns from each listening page in both window sizes");
        for (const auto entry : { SkinLayoutEntry::listening, SkinLayoutEntry::immersive })
            for (const auto size : { juce::Point<float> (1040, 700), juce::Point<float> (1240, 800) })
                for (const auto dark : { false, true })
                    for (const auto input : { 0, 1, 2, 3 })
                        for (const auto page : { 0, 1, 2, 3, 4 })
                        {
                            SkinLayoutState state;
                            state.fullscreen = entry == SkinLayoutEntry::immersive;
                            state.darkAppearance = dark;
                            state.liveInput = input != 0;
                            state.systemAudio = input >= 2;
                            state.systemMediaAvailable = input == 3;
                            state.listeningView = page < 3 ? ListeningView::artwork
                                : page == 3 ? ListeningView::lyrics : ListeningView::visualizer;
                            state.artworkStyle = page == 1 ? ArtworkStyle::vinyl
                                : page == 2 ? ArtworkStyle::tapeMachine : ArtworkStyle::cover;
                            expect (manager.sessionForListeningView (entry, state.listeningView) == session,
                                    "Changing focus pages retains the selected Default skin");
                            SkinValidationReport layoutReport;
                            const auto layout = SkinLayoutEngine::resolve (skin->layouts.at (entry),
                                { 0, 0, size.x, size.y }, 1, layoutReport, WorkspaceMode::listening, skin.get(), state);
                            expect (layout.has_value(), layoutReport.toText());
                            if (! layout) continue;
                            const auto* back = layout->component ("player.view.deck");
                            expect (back != nullptr);
                            if (! back) continue;
                            expect (back->bounds == juce::Rectangle<float> (96, 16, 84, 32), back->bounds.toString());
                            const auto firstInHeader = [&] (auto&& self, const SkinResolvedNode& node) -> void
                            {
                                if (node.componentId != back->componentId && node.focusOrder > 0
                                    && node.bounds.getY() < 64 && node.bounds.getBottom() <= 64)
                                    expect (back->focusOrder < node.focusOrder,
                                            node.componentId + " follows Player in header keyboard order");
                                for (const auto& child : node.children) self (self, child);
                            };
                            firstInHeader (firstInHeader, layout->root);
                            const auto style = skin->renderers.find (back->style);
                            expect (style != skin->renderers.end(), back->style);
                            if (style == skin->renderers.end()) continue;
                            const size_t palette = dark ? 1u : 0u;
                            for (size_t phase = 0; phase != 6; ++phase)
                                expectEquals (pixelDifference (draw (style->second, phase), reference[palette][phase]), 0,
                                              "Player uses consistent text, icon and interaction pixels across focus pages");
                            if (state.listeningView == ListeningView::visualizer)
                            {
                                expect (layout->component ("visualizer.toolbar") != nullptr);
                                expect (layout->component ("visualizer.view") != nullptr);
                            }
                            if (state.fullscreen)
                            {
                                state.controlsVisible = false;
                                const auto hidden = SkinLayoutEngine::resolve (skin->layouts.at (entry),
                                    { 0, 0, size.x, size.y }, 1, layoutReport, WorkspaceMode::listening, skin.get(), state);
                                expect (hidden.has_value(), layoutReport.toText());
                                if (hidden) expect (hidden->component ("player.view.deck") == nullptr);
                            }
                        }
    }
} focusPageReturnTests;

class SkinSettingsConditionalContentTests final : public juce::UnitTest
{
public:
    SkinSettingsConditionalContentTests() : UnitTest ("SkinSettingsConditionalContent", "skin") {}

    void runTest() override
    {
        beginTest ("Empty settings content collapses and restores its layout on state changes");
        const auto source = juce::File (MOONWAKE_SOURCE_DIR);
        const auto temporary = juce::File::getSpecialLocation (juce::File::tempDirectory)
            .getChildFile ("moonwake-settings-content-" + juce::Uuid().toString());
        juce::ScopeGuard cleanup ([&] { temporary.deleteRecursively(); });
        SkinValidationReport report;
        const auto foundationPackage = SkinPackage::captureSnapshot (
            source.getChildFile ("Resources/Skins/Foundation"), temporary.getChildFile ("foundation"), report);
        const auto foundation = foundationPackage ? SkinCompiler::compile (*foundationPackage, {}, report) : nullptr;
        expect (foundation != nullptr, report.toText());
        if (! foundation) return;

        for (const auto* path : { "Resources/Skins/Foundation", "Resources/Skins/Default",
                                  "docs/skin-api/examples/CompleteThirdParty" })
        {
            const auto package = SkinPackage::captureSnapshot (source.getChildFile (path),
                temporary.getChildFile (juce::Uuid().toString()), report);
            const auto skin = package ? SkinCompiler::compile (*package, foundation, report) : nullptr;
            expect (skin != nullptr, report.toText());
            if (! skin) continue;
            for (const auto size : { juce::Point<float> (1040, 700), juce::Point<float> (1240, 800) })
                for (const auto dark : { false, true })
                    for (const auto workspace : { WorkspaceMode::listening, WorkspaceMode::studio })
                        for (const auto input : { 0, 1, 2 })
                            for (const auto section : { SettingsSection::appearance, SettingsSection::about })
                            {
                                SkinLayoutState state;
                                state.darkAppearance = dark;
                                state.liveInput = input != 0;
                                state.systemAudio = input == 2;
                                state.settingsSection = section;
                                state.listRowCounts["settings.skins.library"] = 2;
                                const auto* optionalId = section == SettingsSection::appearance
                                    ? "settings.skins.error" : "settings.about.notes";
                                const auto* followingId = section == SettingsSection::appearance
                                    ? "settings.skins.library" : "settings.about.release";
                                juce::Rectangle<float> collapsedBounds;
                                for (const auto populated : { false, true, false })
                                {
                                    state.skinError = section == SettingsSection::appearance && populated;
                                    state.releaseNotesAvailable = section == SettingsSection::about && populated;
                                    SkinValidationReport layoutReport;
                                    const auto layout = SkinLayoutEngine::resolve (skin->layouts.at (SkinLayoutEntry::settings),
                                        { 0, 0, size.x, size.y }, 1, layoutReport, workspace, skin.get(), state);
                                    expect (layout.has_value(), juce::String (path) + ": " + layoutReport.toText());
                                    if (! layout) continue;
                                    const auto* optional = layout->component (optionalId);
                                    const auto* following = layout->component (followingId);
                                    expect (following != nullptr, followingId);
                                    expect ((optional != nullptr) == populated, optionalId);
                                    if (! following) continue;
                                    if (populated && optional && section == SettingsSection::about)
                                    {
                                        expect (following->bounds == collapsedBounds, "Actions above the notes stay in place");
                                        expect (layout->component ("settings.about.weekly")->bounds.getBottom() <= optional->bounds.getY());
                                    }
                                    else if (populated && optional)
                                    {
                                        expect (following->bounds.getY() >= collapsedBounds.getY() + optional->bounds.getHeight(),
                                                juce::String (path) + " reserves content height only while populated");
                                        expect (optional->bounds.getBottom() <= following->bounds.getY(), optionalId);
                                    }
                                    else if (collapsedBounds.isEmpty()) collapsedBounds = following->bounds;
                                    else expect (following->bounds == collapsedBounds,
                                                 juce::String (path) + " restores compact geometry when content clears");
                                }
                            }
        }
    }
} skinSettingsConditionalContentTests;

class WorkspaceHeaderTests final : public juce::UnitTest
{
public:
    WorkspaceHeaderTests() : UnitTest ("WorkspaceHeader", "skin") {}

    void runTest() override
    {
        beginTest ("workspace controls stay aligned across appearance changes");
        SkinValidationReport report;
        const auto foundationPackage = SkinBuiltInPackages::create (SkinBuiltInPackages::Package::foundation, report);
        const auto foundation = foundationPackage ? SkinCompiler::compile (*foundationPackage, {}, report) : nullptr;
        const auto package = SkinBuiltInPackages::create (SkinBuiltInPackages::Package::defaultSkin, report);
        const auto skin = package && foundation ? SkinCompiler::compile (*package, foundation, report) : nullptr;
        expect (skin != nullptr, report.toText());
        if (! skin) return;
        const auto expectTextFits = [&] (const SkinResolvedNode* node, SkinRenderTarget target, const juce::String& text,
                                         const CompiledSkin* layoutSkin = nullptr)
            -> std::optional<JuceSkinAdapter::TextStyle>
        {
            expect (node != nullptr, text);
            if (! node) return std::nullopt;
            const auto& activeSkin = layoutSkin ? *layoutSkin : *skin;
            const auto* style = activeSkin.resolveStyle (target, node->style);
            SkinRenderer renderer (activeSkin.assets);
            JuceSkinAdapter adapter ([&] (const juce::Component&, SkinRenderTarget, const juce::String&)
            { return JuceSkinAdapter::RuntimeBinding { style, nullptr, nullptr, true }; }, renderer);
            juce::Component component;
            component.setSize (juce::roundToInt (node->bounds.getWidth()), juce::roundToInt (node->bounds.getHeight()));
            SkinRenderContext context;
            context.bounds = component.getLocalBounds().toFloat();
            context.contentBounds = context.bounds;
            context.primaryText = text;
            const auto resolved = adapter.textStyleFor (component, target, context);
            expect (resolved.has_value(), node->componentId);
            if (resolved)
                expect (juce::GlyphArrangement::getStringWidth (resolved->font, text) <= resolved->bounds.getWidth(),
                        node->componentId + " must show its complete label: " + text);
            return resolved;
        };

        const auto expectConsoleToolbar = [&] (const SkinResolvedLayout& layout)
        {
            const auto* mix = layout.component ("console.mixLabel");
            const auto* views = layout.component ("console.views");
            const auto* add = layout.component ("console.addChannel");
            const auto* racks = layout.component ("console.racksMenu");
            const auto channel = expectTextFits (add, SkinRenderTarget::textButton, "Channel");
            const auto rackLabel = expectTextFits (racks, SkinRenderTarget::textButton, "View");
            expect (mix && views);
            if (! mix || ! views || ! channel || ! rackLabel) return;
            expect (views->bounds.getRight() <= mix->bounds.getX());
            expect (views->bounds.getBottom() <= add->bounds.getY() && add->bounds.getRight() <= racks->bounds.getX());
            expect (views->focusOrder < add->focusOrder && add->focusOrder < racks->focusOrder);
            expect (channel->font == rackLabel->font);
            expectWithinAbsoluteError (add->bounds.getCentreY(), racks->bounds.getCentreY(), 0.5f);
            expectWithinAbsoluteError (add->bounds.getY() + channel->bounds.getCentreY(),
                                       racks->bounds.getY() + rackLabel->bounds.getCentreY(), 0.5f);
            const auto expectToolbarText = [&] (const char* id, SkinRenderTarget target, const juce::String& text)
            {
                const auto* node = layout.component (id);
                const auto label = expectTextFits (node, target, text);
                if (! label) return;
                const juce::String key (id);
                const auto* aligned = key == "output.mode" ? add : key == "effects.preset.select" ? views
                                    : target == SkinRenderTarget::label ? mix : layout.component ("effects.outputLayout");
                expect (aligned != nullptr, key);
                if (aligned) expectWithinAbsoluteError (node->bounds.getY() + label->bounds.getCentreY(),
                                                        aligned->bounds.getCentreY(), 1.f, key);
            };
            expectToolbarText ("console.mixLabel", SkinRenderTarget::label, "Layout");
            expectToolbarText ("effects.outputLayout", SkinRenderTarget::comboBox, outputLayoutDisplayName (OutputLayout::dualMono));
            expectToolbarText ("console.monitorLabel", SkinRenderTarget::label, "Headphones");
            expectToolbarText ("console.monitoring", SkinRenderTarget::comboBox, monitorModeDisplayName (MonitorMode::apple));
            expectToolbarText ("effects.preset.select", SkinRenderTarget::comboBox, "Unsaved preset");
            expectToolbarText ("output.mode", SkinRenderTarget::comboBox, "TP/RMS");

            SkinRenderer renderer (skin->assets);
            JuceSkinAdapter adapter ([&] (const juce::Component&, SkinRenderTarget target, const juce::String& style)
                { return JuceSkinAdapter::RuntimeBinding { skin->resolveStyle (target, style) }; }, renderer);
            for (const auto* id : { "console.addChannel", "effects.preset.actions", "effects.clearTails",
                                    "effects.open", "output.reset" })
            {
                const auto* node = layout.component (id);
                expect (node != nullptr, id);
                if (! node) continue;
                juce::TextButton button (node == add ? "Channel" : "");
                SkinComponentBindings bindings;
                expect (bindings.bind (id, button, report), report.toText());
                button.getProperties().set (JuceSkinAdapter::styleProperty, node->style);
                button.setBounds (node->bounds.toNearestInt().withZeroOrigin());
                juce::Image image (juce::Image::ARGB, button.getWidth(), button.getHeight(), true);
                juce::Graphics graphics (image);
                adapter.drawButtonBackground (graphics, button, {}, false, false);
                juce::RectangleList<int> mask;
                image.createSolidAreaMask (mask, 0.1f);
                if (node == add) mask.subtract (channel->bounds.getSmallestIntegerContainer());
                const auto glyph = mask.getBounds().toFloat();
                const auto centre = button.getLocalBounds().toFloat().getCentre();
                expect (glyph.getWidth() >= 9 && glyph.getWidth() <= 16 && glyph.getHeight() <= 16, id);
                expectWithinAbsoluteError (glyph.getCentreY(), centre.y, 1.0f, id);
                if (node == add)
                    expect (glyph.getRight() + 4 <= channel->bounds.getX() && glyph.getHeight() >= 9,
                            "The add glyph is separated from the channel label");
                else
                    expectWithinAbsoluteError (glyph.getCentreX(), centre.x, 1.0f, id);
            }
        };

        const auto expectInsertPower = [&] (const SkinResolvedLayout& layout)
        {
            const auto* power = layout.component ("effects.bypassAll");
            const auto* clear = layout.component ("effects.clearTails");
            expect (power && clear);
            if (! power || ! clear) return;
            expect (power->bounds == clear->bounds.withX (power->bounds.getX()));
            expect (power->bounds.getRight() <= clear->bounds.getX());

            const auto* style = skin->resolveStyle (SkinRenderTarget::textButton, power->style);
            expect (style != nullptr);
            if (! style) return;
            SkinRenderer renderer (style->assets);
            JuceSkinAdapter adapter ([&] (const juce::Component&, SkinRenderTarget, const juce::String&)
            { return JuceSkinAdapter::RuntimeBinding { style }; }, renderer);
            juce::TextButton button ("Bypass Inserts");
            button.setBounds (power->bounds.toNearestInt().withZeroOrigin());
            const auto draw = [&] (bool bypassed, bool enabled)
            {
                button.setToggleState (bypassed, juce::dontSendNotification);
                button.setEnabled (enabled);
                juce::Image image (juce::Image::ARGB, button.getWidth(), button.getHeight(), true);
                juce::Graphics graphics (image);
                adapter.drawButtonBackground (graphics, button, {}, false, false);
                return image;
            };
            const auto bypassed = draw (true, true);
            juce::RectangleList<int> mask;
            bypassed.createSolidAreaMask (mask, 0.1f);
            const auto glyph = mask.getBounds();
            expect (glyph.contains (button.getLocalBounds().withSizeKeepingCentre (12, 12))
                    && button.getLocalBounds().withSizeKeepingCentre (16, 16).contains (glyph),
                    "Bypassed inserts keep a centred power glyph with clear padding");
            const auto background = [&] (const juce::Image& image)
            { return image.getPixelAt (button.getWidth() / 8, button.getHeight() / 2).getAlpha(); };
            const auto disabled = background (draw (false, false));
            expect (background (draw (false, true)) > disabled && disabled > background (bypassed),
                    "The power indicator dims when disabled and turns off when bypassed");
        };

        const auto expectTimeline = [&] (const SkinResolvedLayout& layout)
        {
            const auto* time = layout.component ("transport.time");
            const auto* seek = layout.component ("transport.seek");
            expect (time && seek);
            if (! time || ! seek) return;
            expectWithinAbsoluteError (time->bounds.getCentreY(), seek->bounds.getCentreY(), 1.0f);
            const auto* style = skin->resolveStyle (SkinRenderTarget::label, time->style);
            expect (style != nullptr);
            if (! style) return;
            const auto bounds = time->bounds.toNearestInt();
            juce::Image image (juce::Image::ARGB, bounds.getWidth(), bounds.getHeight(), true);
            juce::Graphics graphics (image);
            SkinRenderContext context;
            context.bounds = context.contentBounds = image.getBounds().toFloat();
            context.primaryText = "12:34";
            context.secondaryText = "59:59";
            SilentFaultSink sink;
            SkinRenderer renderer (style->assets);
            expect (renderer.draw (graphics, style->renderer, context, true, sink) == SkinRenderStatus::ok);
            juce::RectangleList<int> textPixels;
            image.createSolidAreaMask (textPixels, 0.1f);
            const auto slider = seek->bounds.toNearestInt() - bounds.getPosition();
            expect (textPixels.intersectsRectangle (image.getBounds().withRight (slider.getX())), "Elapsed time is visible");
            expect (textPixels.intersectsRectangle (image.getBounds().withLeft (slider.getRight())), "Duration is visible");
            expect (! textPixels.intersectsRectangle (slider), "Time text stays outside the seek control");
        };

        beginTest ("Live monitoring keeps its action readable alongside source playback and volume");
        for (const auto* active : { skin.get(), foundation.get() })
            for (const auto entry : { SkinLayoutEntry::studio, SkinLayoutEntry::mini })
                for (const auto dark : { false, true })
                    for (const auto media : { false, true })
                    {
                        SkinLayoutState view;
                        view.darkAppearance = dark;
                        view.liveInput = view.systemAudio = true;
                        view.systemMediaAvailable = media;
                        const auto& definition = active->layouts.at (entry);
                        const auto mini = entry == SkinLayoutEntry::mini;
                        const juce::Rectangle<float> bounds (0, 0, mini ? definition.base.common.minWidth : 1040.f,
                                                            mini ? definition.base.common.minHeight : 700.f);
                        SkinValidationReport validation;
                        const auto layout = SkinLayoutEngine::resolve (definition,
                            bounds, 1, validation, WorkspaceMode::studio, active, view);
                        expect (layout.has_value(), validation.toText());
                        if (! layout) continue;
                        const auto* monitor = layout->component ("transport.playPause");
                        for (const auto* action : { "Start monitoring", "Stop monitoring" })
                            expectTextFits (monitor, SkinRenderTarget::textButton, action, active);
                        if (! monitor) continue;
                        expect (bounds.contains (monitor->bounds));
                        if (active == skin.get() && ! mini)
                        {
                            SkinLayoutState playback;
                            playback.darkAppearance = dark;
                            const auto player = SkinLayoutEngine::resolve (definition, bounds, 1, validation,
                                WorkspaceMode::studio, active, playback);
                            const auto stable = [&] (const char* regular, const char* live)
                            {
                                const auto* a = player ? player->component (regular) : nullptr;
                                const auto* b = layout->component (live);
                                expect (a && b && a->bounds == b->bounds, live);
                            };
                            stable ("transport.volume", "transport.volume");
                            if (media)
                            {
                                stable ("transport.playPause", "transport.systemPlayPause");
                                stable ("transport.seek", "transport.systemSeek");
                                stable ("transport.title", "transport.title");
                            }
                        }
                        for (const auto* id : { "transport.volume", "transport.systemPlayPause", "app.status",
                                                "transport.liveStatus", "transport.liveLevel" })
                            if (const auto* other = layout->component (id))
                                expect (! monitor->bounds.intersects (other->bounds), id);
                    }

        beginTest ("Listening preserves reference artwork size and both queue entry points");
        for (const auto size : { juce::Point<float> (1040, 700), juce::Point<float> (1240, 800) })
            for (const auto dark : { false, true })
            {
                SkinLayoutState state;
                state.darkAppearance = dark;
                SkinValidationReport result;
                const auto layout = SkinLayoutEngine::resolve (skin->layouts.at (SkinLayoutEntry::listening),
                    { 0, 0, size.x, size.y }, 1, result, WorkspaceMode::listening, skin.get(), state);
                expect (layout.has_value(), result.toText());
                if (! layout) continue;
                const auto* cover = layout->component ("artwork.cover");
                const auto* queue = layout->component ("queue.toggle");
                const auto* open = layout->component ("queue.open");
                expect (cover && queue && open);
                if (cover)
                {
                    const auto* artwork = skin->resolveStyle (SkinRenderTarget::artwork, cover->style);
                    SkinRenderer renderer (skin->assets);
                    JuceSkinAdapter adapter ([&] (const juce::Component&, SkinRenderTarget, const juce::String&)
                    { return JuceSkinAdapter::RuntimeBinding { artwork, nullptr, nullptr, true }; }, renderer);
                    juce::Component component;
                    component.setSize (juce::roundToInt (cover->bounds.getWidth()), juce::roundToInt (cover->bounds.getHeight()));
                    const auto image = adapter.artworkImageStyleFor (component, {});
                    expect (image.has_value());
                    if (image) expectWithinAbsoluteError (image->bounds.getWidth(), 292.0f, 0.1f);
                }
                if (queue) expect (queue->bounds.getY() >= size.y - 100, "Queue toggle belongs to the transport bar");
                if (open) expect (open->bounds.getBottom() < size.y - 100, "Up next belongs to song actions");
                expect (layout->component ("effects.open") == nullptr, "Listening sidebar contains device status, not an Effects entry");
            }

        for (const auto size : { juce::Point<float> (1040, 700), juce::Point<float> (1240, 800), juce::Point<float> (1920, 1080) })
            for (const auto fullscreen : { false, true })
            {
                std::map<juce::String, juce::Rectangle<float>> anchors;
                for (const auto dark : { false, true })
                    for (const auto workspace : { WorkspaceMode::studio, WorkspaceMode::listening })
                    {
                        SkinLayoutState state;
                        state.fullscreen = fullscreen;
                        state.darkAppearance = dark;
                        const auto entry = fullscreen ? SkinLayoutEntry::immersive
                            : workspace == WorkspaceMode::studio ? SkinLayoutEntry::studio : SkinLayoutEntry::listening;
                        SkinValidationReport layoutReport;
                        const auto layout = SkinLayoutEngine::resolve (skin->layouts.at (entry),
                            { 0, 0, size.x, size.y }, 1, layoutReport, workspace, skin.get(), state);
                        expect (layout.has_value(), layoutReport.toText());
                        if (! layout) continue;
                        if (workspace == WorkspaceMode::studio)
                        {
                            expectInsertPower (*layout);
                            expectConsoleToolbar (*layout);
                            state.consoleMixing = false;
                            const auto otherView = SkinLayoutEngine::resolve (skin->layouts.at (entry),
                                layout->root.bounds, 1, layoutReport, workspace, skin.get(), state);
                            expect (otherView.has_value(), layoutReport.toText());
                            if (! otherView) continue;
                            for (const auto* id : { "console.mixLabel", "effects.outputLayout",
                                                    "console.monitorLabel", "console.monitoring" })
                            {
                                const auto* before = layout->component (id);
                                const auto* after = otherView->component (id);
                                expect (before && after && before->bounds == after->bounds, id);
                            }
                            for (const auto* id : { "console.addChannel", "console.racksMenu", "effects.preset.select", "effects.preset.actions",
                                                    "effects.bypassAll", "effects.clearTails", "effects.open", "output.mode", "output.reset" })
                                expect (otherView->component (id) == nullptr, id);
                            const auto* tabs = layout->component ("console.views");
                            const auto* otherTabs = otherView->component ("console.views");
                            expect (tabs && otherTabs && otherTabs->bounds == tabs->bounds);
                            expect (otherView->component ("console.inspector") == nullptr);
                        }
                        const auto shared = [&] (const char* id)
                        {
                            const auto* node = layout->component (id);
                            expect (node != nullptr, id);
                            if (! node) return;
                            const auto [pos, added] = anchors.emplace (id, node->bounds);
                            expect (added || pos->second == node->bounds, juce::String (id) + " moved from "
                                    + pos->second.toString() + " to " + node->bounds.toString());
                        };
                        for (const auto* id : { "nowPlaying.eyebrow", "workspace.listening", "workspace.studio",
                                               "player.mini", "player.appearance", fullscreen ? "player.restore" : "player.fullscreen",
                                               "transport.artwork", "transport.title", "transport.artist", "transport.playPause",
                                               "transport.previous", "transport.next", "transport.seek", "transport.volume",
                                               "transport.volumeValue", "queue.toggle" })
                            shared (id);
                        if (! fullscreen)
                            for (const auto* id : { "app.brand.title", "library.back", "library.forward", "library.add",
                                                   "library.open", "player.open", "settings.open", "app.deviceStatus" })
                                shared (id);
                    }
            }
        beginTest ("room views keep aligned rack headings, compact focus transport and reachable Mini artwork controls");
        for (const auto dark : { false, true })
        {
            SkinLayoutState state;
            state.darkAppearance = dark;
            SkinValidationReport layoutReport;
            for (const auto size : { juce::Point<float> (1040, 700), juce::Point<float> (1240, 800) })
            {
                const auto studio = SkinLayoutEngine::resolve (skin->layouts.at (SkinLayoutEntry::studio),
                    { 0, 0, size.x, size.y }, 1, layoutReport, WorkspaceMode::studio, skin.get(), state);
                expect (studio.has_value(), layoutReport.toText());
                if (studio)
                {
                    for (const bool queue : { false, true })
                    {
                        auto openState = state;
                        openState.queueOpen = queue;
                        openState.effectsBrowserOpen = !queue;
                        const auto drawer = SkinLayoutEngine::resolve (skin->layouts.at (SkinLayoutEntry::studio),
                            studio->root.bounds, 1, layoutReport, WorkspaceMode::studio, skin.get(), openState);
                        expect (drawer.has_value(), layoutReport.toText());
                        if (! drawer) continue;
                        for (const auto* id : { "effects.outputLayout", "console.monitoring", "effects.preset.select",
                                                "console.views", "console.addChannel", "console.racksMenu" })
                        {
                            const auto* before = studio->component (id);
                            const auto* after = drawer->component (id);
                            const auto* stripBank = drawer->component ("console.mixer");
                            if (juce::String (id) == "console.addChannel" || juce::String (id) == "console.racksMenu")
                                expect (before && after && stripBank && stripBank->bounds.contains (after->bounds)
                                        && before->bounds.withX (after->bounds.getX()) == after->bounds, id);
                            else
                                expect (before && after && before->bounds == after->bounds, id);
                        }
                        const auto* table = drawer->component (queue ? "queue.table" : "effects.browser.list");
                        const auto* mixer = drawer->component ("console.mixer");
                        if (queue)
                            expect (table && mixer && table->bounds.getX() >= mixer->bounds.getRight());
                        else
                        {
                            const auto* original = studio->component ("console.mixer");
                            expect (table && mixer && original && mixer->bounds == original->bounds,
                                    "Choosing a plug-in must keep the bank in place");
                        }
                    }
                    const auto* monitor = studio->component ("output.mode");
                    const auto* open = studio->component ("effects.open");
                    const auto* clear = studio->component ("effects.clearTails");
                    expect (monitor && open && clear);
                    if (monitor && open && clear)
                        expect (monitor->bounds.getX() - open->bounds.getRight()
                                > open->bounds.getX() - clear->bounds.getRight());
                }
                for (const auto view : { ListeningView::artwork, ListeningView::lyrics, ListeningView::visualizer })
                {
                    state.listeningView = view;
                    const auto focus = SkinLayoutEngine::resolve (skin->layouts.at (SkinLayoutEntry::listening),
                        { 0, 0, size.x, size.y }, 1, layoutReport, WorkspaceMode::listening, skin.get(), state);
                    expect (focus.has_value(), layoutReport.toText());
                    if (focus)
                    {
                        expectTextFits (focus->component ("player.view.artwork"), SkinRenderTarget::textButton, "Artwork");
                        expectTextFits (focus->component ("player.view.lyrics"), SkinRenderTarget::textButton, "Lyrics");
                        expectTimeline (*focus);
                        if (studio)
                            for (const auto* id : { "transport.title", "transport.artist", "transport.playPause",
                                                    "transport.seek", "transport.volume", "queue.toggle" })
                            {
                                const auto* a = studio->component (id);
                                const auto* b = focus->component (id);
                                expect (a && b && a->bounds == b->bounds, id);
                            }
                    }
                }
                state.listeningView = ListeningView::deck;
            }
            for (const auto expanded : { false, true })
            {
                state.miniExpanded = expanded;
                const auto size = expanded ? *skin->layouts.at (SkinLayoutEntry::mini).expandedSize
                                           : *skin->layouts.at (SkinLayoutEntry::mini).preferredSize;
                const auto mini = SkinLayoutEngine::resolve (skin->layouts.at (SkinLayoutEntry::mini),
                    { 0, 0, size.x, size.y }, 1, layoutReport, WorkspaceMode::listening, skin.get(), state);
                expect (mini.has_value(), layoutReport.toText());
                if (! mini) continue;
                expectTimeline (*mini);
                const auto* cover = mini->component ("artwork.cover");
                const auto* expand = mini->component ("player.mini.expand");
                expect (cover && expand);
                if (cover && expand) expect (cover->bounds == expand->bounds);
            }
        }

        beginTest ("page sidebars and drawers meet the transport edge without a canvas gap");
        for (const auto size : { juce::Point<float> (1040, 700), juce::Point<float> (1240, 800), juce::Point<float> (1920, 1080) })
            for (const auto dark : { false, true })
                for (const auto workspace : { WorkspaceMode::studio, WorkspaceMode::listening })
                    for (const auto queueOpen : { false, true })
                        for (const auto entry : { workspace == WorkspaceMode::studio ? SkinLayoutEntry::studio : SkinLayoutEntry::listening,
                                                 SkinLayoutEntry::library, SkinLayoutEntry::collection, SkinLayoutEntry::effects,
                                                 SkinLayoutEntry::settings, SkinLayoutEntry::immersive })
                        {
                            SkinLayoutState state;
                            state.darkAppearance = dark;
                            state.fullscreen = entry == SkinLayoutEntry::immersive;
                            state.queueOpen = queueOpen;
                            SkinValidationReport layoutReport;
                            const auto layout = SkinLayoutEngine::resolve (skin->layouts.at (entry),
                                { 0, 0, size.x, size.y }, 1, layoutReport, workspace, skin.get(), state);
                            expect (layout.has_value(), layoutReport.toText());
                            if (! layout) continue;
                            const SkinResolvedNode* transport = nullptr;
                            std::vector<const SkinResolvedNode*> panels;
                            const auto collect = [&] (auto&& self, const SkinResolvedNode& node) -> void
                            {
                                if (! node.visible) return;
                                if (node.style.endsWith ("RoomTransport")) transport = &node;
                                if (node.style.endsWith ("RoomSidebar") || node.style.endsWith ("RoomOutput")
                                    || node.style.endsWith ("RoomDrawer")) panels.push_back (&node);
                                for (const auto& child : node.children) self (self, child);
                            };
                            collect (collect, layout->root);
                            expect (transport != nullptr);
                            if (! transport) continue;
                            expectWithinAbsoluteError (transport->bounds.getBottom(), size.y, 0.1f);
                            for (const auto* panel : panels)
                            {
                                expectWithinAbsoluteError (panel->bounds.getBottom(), transport->bounds.getY(), 0.1f,
                                    panel->style + " must meet the transport surface");
                                expectWithinAbsoluteError (panel->bounds.getIntersection (panel->clipBounds).getBottom(), transport->bounds.getY(), 0.1f,
                                    panel->style + " clip must reach the transport surface");
                            }
                        }

        beginTest ("effect chooser exposes every filter and keeps actions below visible results");
        for (const auto size : { juce::Point<float> (1040, 700), juce::Point<float> (1240, 800) })
            for (const auto dark : { false, true })
                for (const auto workspace : { WorkspaceMode::studio, WorkspaceMode::listening })
                    for (const auto entry : { SkinLayoutEntry::studio, SkinLayoutEntry::effects, SkinLayoutEntry::immersive })
                    {
                        SkinLayoutState state;
                        state.darkAppearance = dark;
                        if (entry == SkinLayoutEntry::immersive && workspace == WorkspaceMode::listening) continue;
                        state.effectsBrowserOpen = true;
                        state.fullscreen = entry == SkinLayoutEntry::immersive;
                        SkinValidationReport layoutReport;
                        const auto layout = SkinLayoutEngine::resolve (skin->layouts.at (entry),
                            { 0, 0, size.x, size.y }, 1, layoutReport, workspace, skin.get(), state);
                        expect (layout.has_value(), layoutReport.toText());
                        if (! layout) continue;
                        const auto* results = layout->component ("effects.browser.list");
                        const auto* scope = layout->component ("effects.scope");
                        const auto* add = layout->component ("effects.add");
                        expect (results && scope && add);
                        if (! results || ! scope || ! add) continue;
                        expect (results->bounds.getHeight() >= 200.0f);
                        expect (results->bounds.getBottom() <= scope->bounds.getY());
                        expect (results->bounds.getBottom() <= add->bounds.getY());
                        const auto* search = layout->component ("effects.filter");
                        for (const auto* id : { "effects.filter", "effects.manufacturerFilter", "effects.typeFilter", "effects.formatFilter" })
                        {
                            const auto* filter = layout->component (id);
                            expect (filter && filter->visible, id);
                            if (! filter) continue;
                            expect (filter->bounds.getHeight() >= 28.0f, id);
                            expect (filter->clipBounds.contains (filter->bounds), id);
                            expect (filter->bounds.getBottom() <= results->bounds.getY(), id);
                            expect (! filter->bounds.intersects (scope->bounds), id);
                            if (search && filter != search)
                            {
                                expect (search->focusOrder < filter->focusOrder, id);
                                expect (filter->focusOrder < results->focusOrder, id);
                            }
                        }
                    }

        beginTest ("Studio and Effects keep window controls above their content");
        for (const auto bounds : { juce::Rectangle<float> (0, 0, 1040, 700), juce::Rectangle<float> (0, 0, 1240, 800) })
            for (const auto dark : { false, true })
                for (const auto fullscreen : { false, true })
                    for (const auto hasHistory : { false, true })
                    {
                        SkinLayoutState state;
                        state.darkAppearance = dark;
                        state.fullscreen = fullscreen;
                        state.navigationCanGoBack = hasHistory;
                        SkinValidationReport layoutReport;
                        const auto resolve = [&] (SkinLayoutEntry entry)
                        {
                            return SkinLayoutEngine::resolve (skin->layouts.at (entry), bounds, 1,
                                layoutReport, WorkspaceMode::studio, skin.get(), state);
                        };
                        const auto player = resolve (fullscreen ? SkinLayoutEntry::immersive : SkinLayoutEntry::studio);
                        const auto expanded = resolve (SkinLayoutEntry::effects);
                        expect (player && expanded, layoutReport.toText());
                        if (! player || ! expanded) continue;
                        const auto* pageTitle = player->component ("nowPlaying.eyebrow");
                        const auto* mixer = player->component ("console.mixer");
                        const auto* effectsTitle = expanded->component ("effects.title");
                        expect (pageTitle && mixer && effectsTitle);
                        if (! pageTitle || ! mixer || ! effectsTitle) continue;
                        const auto* back = player->component ("library.back");
                        const auto* effectsBack = expanded->component ("effects.close");
                        expect (effectsBack != nullptr);
                        expect (expanded->component ("library.back") == nullptr);
                        expect (pageTitle->bounds.getBottom() <= mixer->bounds.getY());
                        expect (pageTitle->bounds.getBottom() <= 64 && effectsTitle->bounds.getBottom() <= 64);
                        if (effectsBack)
                        {
                            expectEquals (effectsTitle->bounds.getX(), effectsBack->bounds.getRight() + 8.0f);
                            expect (effectsBack->focusOrder < effectsTitle->focusOrder || effectsTitle->focusOrder == 0);
                            if (! fullscreen)
                                expect (back && back->bounds.getRight() <= pageTitle->bounds.getX()
                                        && juce::approximatelyEqual (back->bounds.getCentreY(), pageTitle->bounds.getCentreY()));
                        }
                        for (const auto* id : { fullscreen ? "player.restore" : "player.fullscreen", "player.mini", "player.appearance" })
                        {
                            const auto* before = player->component (id);
                            const auto* after = expanded->component (id);
                            expect (before && after && before->bounds == after->bounds, id);
                        }
                    }

        beginTest ("dedicated Effects keeps the selected channel and level comparison above the docked rack");
        for (const auto size : { juce::Point<float> (1040, 700), juce::Point<float> (1240, 800) })
            for (const auto dark : { false, true })
            {
                SkinLayoutState state;
                state.darkAppearance = dark;
                SkinValidationReport layoutReport;
                const auto layout = SkinLayoutEngine::resolve (skin->layouts.at (SkinLayoutEntry::effects),
                    { 0, 0, size.x, size.y }, 1, layoutReport, WorkspaceMode::studio, skin.get(), state);
                expect (layout.has_value(), layoutReport.toText());
                if (! layout) continue;
                const auto* chain = layout->component ("effects.chain");
                const auto* status = layout->component ("effects.compare.status");
                const auto* bypass = layout->component ("effects.bypassAll");
                const auto* channels = layout->component ("effects.outputLayout");
                expect (chain && bypass && channels);
                expect (status != nullptr);
                for (const auto* id : { "effects.channelSelect", "console.mixLabel", "console.monitorLabel", "console.monitoring",
                                       "effects.compare.match", "effects.compare.reset" })
                    if (const auto* control = layout->component (id))
                        expect (chain && control->bounds.getBottom() <= chain->bounds.getY(), id);
                    else expect (false, id);
                const auto* title = layout->component ("effects.title");
                const auto* appearance = layout->component ("player.appearance");
                const auto* back = layout->component ("effects.close");
                expect (title && appearance && back);
                if (! chain || ! bypass || ! channels || ! title || ! appearance || ! back) continue;
                expectEquals (chain->bounds.getRight() - appearance->bounds.getRight(),
                              back->bounds.getX() - chain->bounds.getX());
                expect (title->bounds.getX() > back->bounds.getRight()
                        && title->bounds.getX() - back->bounds.getRight() <= 12.0f);
                expect (chain->bounds.getWidth() >= size.x - 220);
                expect (channels->bounds.getBottom() <= chain->bounds.getY());
                expect (layout->component ("output.stage") == nullptr);
            }

        beginTest ("The inspector stays on the right across channel counts and returns its width when collapsed");
        for (const auto size : { juce::Point<float> (1040, 700), juce::Point<float> (1240, 800) })
            for (const auto dark : { false, true })
                for (const auto entry : { SkinLayoutEntry::studio, SkinLayoutEntry::immersive })
                {
                    SkinLayoutState state;
                    state.darkAppearance = dark;
                    state.fullscreen = entry == SkinLayoutEntry::immersive;
                    SkinValidationReport layoutReport;
                    const auto resolve = [&]
                    {
                        return SkinLayoutEngine::resolve (skin->layouts.at (entry), { 0, 0, size.x, size.y },
                                                          1, layoutReport, WorkspaceMode::studio, skin.get(), state);
                    };
                    const auto expanded = resolve();
                    state.consoleSmallBank = true;
                    const auto stereo = resolve();
                    state.consoleInspectorExpanded = false;
                    const auto collapsed = resolve();
                    state.consoleInspectorExpanded = true;
                    state.effectsBrowserOpen = true;
                    const auto browser = resolve();
                    expect (expanded && stereo && collapsed && browser, layoutReport.toText());
                    if (!expanded || !stereo || !collapsed || !browser) continue;
                    for (auto* view : { &*expanded, &*stereo, &*collapsed, &*browser })
                    {
                        const auto* bank = view->component ("console.mixer");
                        const auto* inspector = view->component ("console.inspector");
                        expect (bank && inspector);
                        if (!bank || !inspector) continue;
                        expect (bank->bounds.getRight() <= inspector->bounds.getX() && bank->bounds.getWidth() >= 340);
                        expectWithinAbsoluteError (inspector->bounds.getHeight(), bank->bounds.getHeight(), 0.1f);
                        if (view == &*expanded || view == &*stereo) expect (inspector->bounds.getWidth() >= 340);
                    }
                    const auto* bank = expanded->component ("console.mixer");
                    const auto* inspector = expanded->component ("console.inspector");
                    const auto* wider = collapsed->component ("console.mixer");
                    const auto* rail = collapsed->component ("console.inspector");
                    const auto* small = stereo->component ("console.inspector");
                    if (!bank || !inspector || !wider || !rail || !small) continue;
                    expect (small->bounds == inspector->bounds);
                    expectWithinAbsoluteError (rail->bounds.getWidth(), 36.0f, 0.1f);
                    expectWithinAbsoluteError (wider->bounds.getWidth() - bank->bounds.getWidth(),
                                               inspector->bounds.getWidth() - rail->bounds.getWidth(), 0.1f);
                }
    }
} workspaceHeaderTests;

class ArtworkBrightnessContractTests final : public juce::UnitTest
{
public:
    ArtworkBrightnessContractTests() : UnitTest ("Artwork brightness contract", "skin") {}
    void runTest() override
    {
        beginTest ("Artwork brightness expressions require the 0.13 host contract");
        SkinValidationReport setup;
        const auto foundationPackage = SkinBuiltInPackages::create (SkinBuiltInPackages::Package::foundation, setup);
        const auto foundation = foundationPackage ? SkinCompiler::compile (*foundationPackage, {}, setup) : nullptr;
        expect (foundation != nullptr, setup.toText());
        if (! foundation) return;
        for (const auto* version : { "0.12.0", "0.13.0" })
        {
            SkinValidationReport report;
            const auto package = embedded ("artwork-brightness", {
                { "manifest.json", bytes (manifestFor ("test.artwork-brightness", R"("components":"components/index.json")", 1, version, R"("renderers")")) },
                { "components/index.json", bytes (R"({"artwork":{"adaptive":"components/artwork.json"}})") },
                { "components/artwork.json", bytes (R"JSON({"apiVersion":1,"target":"artwork","layers":[{"id":"image-ambience","type":"roundedRect","frame":{"anchor":"bounds"},"radius":0,"fill":"#00000000","opacity":{"$expr":"min(1, 0.20 / max(0.20, artwork.ambienceBrightness))"}}]})JSON") }
            }, report);
            const auto compiled = package ? SkinCompiler::compile (*package, foundation, report) : nullptr;
            expect ((compiled != nullptr) == (juce::String (version) == "0.13.0"), report.toText());
            expect (report.hasCode ("COMPAT005") == (juce::String (version) == "0.12.0"), report.toText());
        }
    }
} artworkBrightnessContractTests;

SkinIntegrationTests skinIntegrationTests;
} // namespace
