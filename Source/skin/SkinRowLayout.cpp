#include "SkinRowLayout.h"

#include "PlayerComponentCatalog.h"

#include <algorithm>
#include <cmath>
#include <tuple>

juce::Rectangle<float> SkinResolvedRowLayout::rowSurface (float width) const
{
    const auto surface = slots.find ("row.surface");
    return surface != slots.end() ? surface->second : juce::Rectangle<float> (width, rowHeight);
}

namespace
{
juce::Rectangle<int> editorBody (const SkinResolvedRowLayout& layout, juce::Rectangle<int> dialog,
                                 int minimumHeight, bool includeSearch)
{
    const auto slot = [&] (const char* name) { return layout.slots.at (name).toNearestInt(); };
    auto top = juce::jmax (slot ("editor.heading").getBottom(), slot ("editor.nameLabel").getBottom());
    if (includeSearch)
        top = juce::jmax (top, slot ("editor.name").getBottom(), slot ("editor.match").getBottom());
    const auto bottom = juce::jmin (slot ("editor.preview").getY(), slot ("editor.save").getY(),
                                   slot ("editor.cancel").getY());
    const auto body = dialog.withTop (top).withBottom (bottom).getIntersection (dialog);
    return body.getHeight() >= minimumHeight ? body : dialog;
}
}

std::array<SkinMetadataFieldBounds, 8> skinMetadataFields (const SkinResolvedRowLayout& layout,
                                                          juce::Rectangle<int> dialog)
{
    const auto slot = [&] (const char* name) { return layout.slots.at (name).toNearestInt(); };
    const auto name = slot ("editor.name");
    const auto custom = layout.slots.contains ("editor.metadata");
    auto area = custom ? slot ("editor.metadata")
        : name.getUnion (slot ("editor.rules")).getUnion (slot ("editor.add"));
    auto halfGap = juce::jmax (0, slot ("editor.match").getX() - name.getRight()) / 2;
    const auto hintHeight = slot ("editor.nameLabel").getHeight();
    if (! custom)
    {
        const auto minimum = PlayerComponentCatalog::dimensionsForTarget ("textEditor");
        const auto inputHeight = juce::roundToInt (minimum.minimumHeight);
        const auto safeHeight = 4 * (inputHeight + juce::jmin (hintHeight, inputHeight / 2));
        const auto line = area.getHeight() / 4;
        if (line - juce::jmin (hintHeight, line / 3) < inputHeight)
            area.setHeight (safeHeight);
        area = area.constrainedWithin (editorBody (layout, dialog, safeHeight, false));
        halfGap = juce::jmin (halfGap, area.getWidth() / 2 - juce::roundToInt (minimum.minimumWidth));
    }
    const auto column = area.getWidth() / 2;
    const auto row = area.getHeight() / 4;
    const auto labelHeight = juce::jmin (row / 3, hintHeight);
    std::array<SkinMetadataFieldBounds, 8> fields;
    for (size_t i = 0; i < fields.size(); ++i)
    {
        juce::Rectangle<int> cell (area.getX() + static_cast<int> (i % 2) * (column + halfGap),
                                   area.getY() + static_cast<int> (i / 2) * row, column - halfGap, row);
        fields[i].label = cell.removeFromTop (labelHeight);
        fields[i].input = cell.removeFromTop (name.getHeight());
    }
    return fields;
}

SkinImportReviewBounds skinImportReviewBounds (const SkinResolvedRowLayout& layout, juce::Rectangle<int> dialog)
{
    SkinImportReviewBounds result;
    const auto custom = layout.slots.contains ("editor.matches");
    result.matches = layout.slots.at (custom ? "editor.matches" : "editor.rules").toNearestInt();
    auto bar = layout.slots.at ("editor.add").toNearestInt().withWidth (result.matches.getWidth());
    const auto stride = bar.getWidth() / static_cast<int> (result.actions.size());
    auto inset = bar.getHeight() / 8;
    if (! custom)
    {
        const auto button = PlayerComponentCatalog::dimensionsForTarget ("textButton");
        const auto tableHeight = juce::roundToInt (PlayerComponentCatalog::dimensionsForTarget ("table").minimumHeight);
        const auto body = editorBody (layout, dialog, tableHeight + juce::roundToInt (button.minimumHeight), true);
        if (bar.getRight() > dialog.getRight()) bar.setX (result.matches.getX());
        bar = bar.constrainedWithin (body);
        result.matches = result.matches.constrainedWithin (body);
        if (bar.intersects (result.matches))
        {
            const auto height = juce::jmin (bar.getHeight(), body.getHeight() - tableHeight);
            bar = bar.withHeight (height).withBottomY (body.getBottom());
            result.matches = result.matches.constrainedWithin (body.withBottom (bar.getY()));
        }
        inset = juce::jmin (bar.getHeight() / 8, (stride - juce::roundToInt (button.minimumWidth)) / 2);
    }
    for (auto& button : result.actions)
        button = bar.removeFromLeft (stride).reduced (inset, 0);
    return result;
}

const SkinRenderPropertyDescriptor& skinRowLayoutMetricDescriptor (juce::StringRef name)
{
    static const auto descriptors = []
    {
        std::map<juce::String, SkinRenderPropertyDescriptor> result;
        for (const auto* key : { "rowHeight", "rowGap", "headerHeight" })
        {
            SkinRenderPropertyDescriptor property;
            property.path = key;
            property.type = SkinRenderValueType::number;
            property.minimum = juce::String (key) == "rowHeight" ? 1.0 : 0.0;
            property.maximum = 100000.0;
            property.fallback.literal = *property.minimum;
            result.emplace (key, std::move (property));
        }
        return result;
    }();
    return descriptors.at (juce::String (name));
}

const SkinRenderPropertyDescriptor& skinRowLayoutFrameDescriptor (juce::StringRef name)
{
    static const auto descriptors = []
    {
        std::map<juce::String, SkinRenderPropertyDescriptor> result;
        for (const auto* key : { "x", "y", "width", "height" })
        {
            auto property = *skinRenderPropertyDescriptor (
                SkinPrimitive::rectangle, "frame." + juce::String (key));
            property.minimum = juce::String (key) == "x" || juce::String (key) == "y" ? -100000.0 : 0.0;
            property.maximum = 100000.0;
            result.emplace (key, std::move (property));
        }
        return result;
    }();
    return descriptors.at (juce::String (name));
}

std::map<juce::String, SkinExpressionType> skinRowLayoutContextTypes (
    SkinRenderTarget target, bool slotFrame)
{
    auto contexts = skinRenderContextForTarget (target);
    contexts.emplace ("table.rowCount", SkinExpressionType::number);
    contexts.emplace ("table.columnCount", SkinExpressionType::number);
    contexts.emplace ("container.width", SkinExpressionType::number);
    contexts.emplace ("container.height", SkinExpressionType::number);
    if (target == SkinRenderTarget::table)
        contexts.emplace ("table.presentation", SkinExpressionType::string);
    if (slotFrame)
        for (const auto* field : { "layout.rowHeight", "layout.rowGap", "layout.headerHeight" })
            contexts.emplace (field, SkinExpressionType::number);
    return contexts;
}

namespace
{
bool interactiveSlotTarget (const juce::String& target)
{
    return target == "textButton" || target == "toggleButton" || target == "linearSlider"
        || target == "rotarySlider" || target == "comboBox" || target == "textEditor"
        || target == "smartPlaylistRuleList";
}

bool validateEditorRegions (SkinResolvedRowLayout& layout, juce::Rectangle<int> bounds,
                            SkinValidationReport& report, SkinRowLayoutMode mode)
{
    const auto fits = [&] (juce::Rectangle<int> frame, const SkinComponentDimensions& minimum)
    {
        return static_cast<float> (frame.getWidth()) >= minimum.minimumWidth
            && static_cast<float> (frame.getHeight()) >= minimum.minimumHeight && bounds.contains (frame);
    };
    const auto validate = [&] (const char* slot, const auto& controlsFit)
    {
        const auto region = layout.slots.find (slot);
        if (region == layout.slots.end()) return true;
        if (bounds.contains (region->second.getSmallestIntegerContainer()) && controlsFit()) return true;
        const auto pointer = juce::String ("/slots/") + slot;
        const auto* message = "The editor region and its controls must fit inside the dialog and meet control minimum sizes.";
        if (mode == SkinRowLayoutMode::validate)
        {
            report.addError ("RENDER004", "rowLayout", pointer, message);
            return false;
        }
        report.addWarning ("RENDER004", "rowLayout", pointer, message);
        layout.slots.erase (region);
        return true;
    };
    return validate ("editor.metadata", [&]
    {
        const auto fields = skinMetadataFields (layout, bounds);
        const auto minimum = PlayerComponentCatalog::dimensionsForTarget ("textEditor");
        return std::all_of (fields.begin(), fields.end(), [&] (const auto& field) { return fits (field.input, minimum); });
    }) && validate ("editor.matches", [&]
    {
        const auto review = skinImportReviewBounds (layout, bounds);
        const auto minimum = PlayerComponentCatalog::dimensionsForTarget ("textButton");
        return fits (review.matches, PlayerComponentCatalog::dimensionsForTarget ("table"))
            && std::all_of (review.actions.begin(), review.actions.end(), [&] (auto button) { return fits (button, minimum); });
    });
}

SkinExpressionContext expressionContextFor (const SkinRenderContext& context,
                                           const SkinResolvedRowLayout* row = nullptr,
                                           std::optional<juce::Rectangle<float>> container = {})
{
    return { [&context, row, containerBounds = container.value_or (context.bounds)]
        (std::string_view path) -> std::optional<SkinExpressionValue>
    {
        const auto rectangleValue = [&] (std::string_view prefix, juce::Rectangle<float> bounds)
            -> std::optional<SkinExpressionValue>
        {
            if (! path.starts_with (prefix)) return std::nullopt;
            const auto field = path.substr (prefix.size());
            if (field == "x") return static_cast<double> (bounds.getX());
            if (field == "y") return static_cast<double> (bounds.getY());
            if (field == "width") return static_cast<double> (bounds.getWidth());
            if (field == "height") return static_cast<double> (bounds.getHeight());
            return std::nullopt;
        };
        if (const auto value = rectangleValue ("bounds.", context.bounds)) return value;
        if (const auto value = rectangleValue ("contentBounds.", context.contentBounds)) return value;
        if (path == "container.width") return static_cast<double> (containerBounds.getWidth());
        if (path == "container.height") return static_cast<double> (containerBounds.getHeight());
        if (path == "scaleFactor") return static_cast<double> (context.scaleFactor);
        if (path == "appearance.accentLight") return context.accentLight;
        if (path == "appearance.onAccentLight") return context.onAccentLight;
        if (path == "appearance.accentDark") return context.accentDark;
        if (path == "appearance.onAccentDark") return context.onAccentDark;
        if (path == "table.rowCount") return static_cast<double> (context.tableRowCount);
        if (path == "table.columnCount") return static_cast<double> (context.tableColumnCount);
        if (path == "chain.slotCount")
        {
            if (context.extraLookup)
                if (const auto value = context.extraLookup (path)) return value;
            return static_cast<double> (context.repeatItemCount);
        }
        if (path == "menu.part") return context.menuPart;
        if (path == "menu.itemIndex") return static_cast<double> (context.menuItemIndex);
        if (path == "state.enabled") return context.state.enabled;
        if (path == "state.hover") return context.state.hover;
        if (path == "state.pressed") return context.state.pressed;
        if (path == "state.focused") return context.state.focused;
        if (path == "state.selected") return context.state.selected;
        if (path == "state.dragging") return context.state.dragging;
        if (path == "value.normalized") return context.normalisedValue;
        if (path == "value.minimum") return context.minimum;
        if (path == "value.maximum") return context.maximum;
        if (path == "value.display") return context.displayValue;
        if (path == "text.primary") return context.primaryText;
        if (path == "text.secondary") return context.secondaryText;
        if (path == "text.align") return context.textAlignment;
        if (path == "icon.name") return context.iconName;
        if (path == "icon.path") return context.iconPathData;
        if (row != nullptr)
        {
            if (path == "layout.rowHeight") return static_cast<double> (row->rowHeight);
            if (path == "layout.rowGap") return static_cast<double> (row->rowGap);
            if (path == "layout.headerHeight") return static_cast<double> (row->headerHeight);
        }
        return context.extraLookup ? context.extraLookup (path) : std::nullopt;
    } };
}

std::optional<float> resolveNumber (const SkinRenderPropertyBinding& binding,
                                    const SkinExpressionContext& context,
                                    SkinValidationReport& report, const juce::String& pointer)
{
    std::optional<double> number;
    if (const auto* literal = std::get_if<SkinCompiledRenderValue> (&binding.value))
    {
        if (const auto* value = std::get_if<double> (literal)) number = *value;
    }
    else if (const auto value = std::get<SkinExpression> (binding.value).evaluate (context, &report))
    {
        if (const auto* result = std::get_if<double> (&*value)) number = *result;
    }
    const auto* descriptor = binding.descriptor;
    if (! number || ! std::isfinite (static_cast<float> (*number))
        || (descriptor != nullptr && descriptor->minimum && *number < *descriptor->minimum)
        || (descriptor != nullptr && descriptor->maximum && *number > *descriptor->maximum))
    {
        report.addError ("RENDER004", "rowLayout", pointer,
                         "Row layout value must be finite and within its numeric range.");
        return std::nullopt;
    }
    return static_cast<float> (*number);
}
} // namespace

std::optional<SkinResolvedRowLayout> resolveSkinRowLayout (
    const SkinRenderProgram& program, const SkinRenderContext& context, SkinValidationReport& report,
    SkinRowLayoutMode mode)
{
    if (! program.rowLayout) return std::nullopt;
    auto values = program.rowLayout->base;
    for (const auto& breakpoint : program.rowLayout->breakpoints)
    {
        if ((breakpoint.minWidth && context.bounds.getWidth() < *breakpoint.minWidth)
            || (breakpoint.maxWidth && context.bounds.getWidth() > *breakpoint.maxWidth)) continue;
        if (breakpoint.values.rowHeight) values.rowHeight = breakpoint.values.rowHeight;
        if (breakpoint.values.rowGap) values.rowGap = breakpoint.values.rowGap;
        if (breakpoint.values.headerHeight) values.headerHeight = breakpoint.values.headerHeight;
        for (const auto& [name, frame] : breakpoint.values.slots) values.slots.insert_or_assign (name, frame);
    }
    if (program.target == SkinRenderTarget::effectChain || program.target == SkinRenderTarget::channelMixer
        || program.target == SkinRenderTarget::playlistGrid
        || program.target == SkinRenderTarget::smartPlaylistEditor
        || program.target == SkinRenderTarget::smartPlaylistRuleList || program.target == SkinRenderTarget::outputCalibration)
        for (const auto& component : PlayerComponentCatalog::descriptors())
            if (component.defaultRendererTarget == skinRenderTargetName (program.target))
                for (const auto& slot : component.slots)
                    if ((interactiveSlotTarget (slot.rendererTarget) || program.target == SkinRenderTarget::playlistGrid
                         || program.target == SkinRenderTarget::smartPlaylistEditor
                         || program.target == SkinRenderTarget::smartPlaylistRuleList || program.target == SkinRenderTarget::outputCalibration)
                        && slot.requiredInRowLayout && ! values.slots.contains (slot.name))
                    {
                        report.addError ("RENDER004", "rowLayout", "/slots/" + slot.name,
                                         "Row layout must place every interactive slot and all playlist card, smart editor and calibration slots.");
                        return std::nullopt;
                    }
    SkinResolvedRowLayout result;
    const auto metrics = expressionContextFor (context);
    const auto height = resolveNumber (*values.rowHeight, metrics, report, "/rowHeight");
    if (! height) return std::nullopt;
    result.rowHeight = program.target == SkinRenderTarget::smartPlaylistEditor
        ? juce::jmin (*height, context.bounds.getHeight()) : *height;
    for (const auto& [name, binding, destination] : {
             std::tuple { "rowGap", &values.rowGap, &result.rowGap },
             std::tuple { "headerHeight", &values.headerHeight, &result.headerHeight } })
        if (*binding)
        {
            const auto value = resolveNumber (**binding, metrics, report, "/" + juce::String (name));
            if (! value) return std::nullopt;
            *destination = *value;
        }
    auto rowContext = context;
    rowContext.bounds = { 0.0f, 0.0f, context.bounds.getWidth(), result.rowHeight };
    rowContext.contentBounds = rowContext.bounds;
    const auto frameContext = expressionContextFor (rowContext, &result, context.bounds);
    for (const auto& [name, frame] : values.slots)
    {
        const auto pointer = "/slots/" + name;
        const auto x = resolveNumber (frame.x, frameContext, report, pointer + "/x");
        const auto y = resolveNumber (frame.y, frameContext, report, pointer + "/y");
        const auto width = resolveNumber (frame.width, frameContext, report, pointer + "/width");
        const auto heightValue = resolveNumber (frame.height, frameContext, report, pointer + "/height");
        if (! x || ! y || ! width || ! heightValue)
        {
            if (mode == SkinRowLayoutMode::runtime && program.target == SkinRenderTarget::smartPlaylistEditor
                && (name == "editor.matches" || name == "editor.metadata")) continue;
            return std::nullopt;
        }
        const auto target = skinRenderSlotTarget (program.target, name).value_or (juce::String{});
        const juce::Rectangle<float> slotBounds (*x, *y, *width, *heightValue);
        if (interactiveSlotTarget (target))
        {
            const auto minimum = PlayerComponentCatalog::dimensionsForTarget (target);
            if (*width < minimum.minimumWidth || *heightValue < minimum.minimumHeight)
            {
                report.addError ("RENDER004", "rowLayout", pointer,
                                 "Interactive row slot is smaller than its catalog minimum size.");
                return std::nullopt;
            }
            const auto nativeBounds = program.target == SkinRenderTarget::effectChain && name == "chain.add"
                ? rowContext.bounds.withHeight (juce::jmax (result.rowHeight, slotBounds.getBottom()))
                : rowContext.bounds;
            if (! nativeBounds.toNearestInt().contains (slotBounds.getSmallestIntegerContainer()))
            {
                report.addError ("RENDER004", "rowLayout", pointer,
                                 "Interactive row slot must fit inside its row's native bounds.");
                return std::nullopt;
            }
        }
        result.slots.emplace (name, slotBounds);
    }
    if (program.target == SkinRenderTarget::smartPlaylistEditor)
    {
        const auto dialog = rowContext.bounds.getIntersection (context.bounds.withPosition (0, 0));
        if (! validateEditorRegions (result, dialog.toNearestInt(), report, mode)) return std::nullopt;
    }
    return result;
}
