#include "VisualiserLayout.h"
#include <algorithm>
#include <cmath>

VisualiserLayoutNode VisualiserLayoutNode::split (VisualiserSplitAxis axis, VisualiserLayoutNode first,
                                                 VisualiserLayoutNode second, double ratio)
{
    return { {}, axis, ratio, { std::move (first), std::move (second) } };
}

juce::StringArray visualiserLayoutPanels (const VisualiserLayoutNode& node)
{
    if (node.isLeaf()) return { node.panelId };
    auto result = visualiserLayoutPanels (node.children[0]);
    result.addArray (visualiserLayoutPanels (node.children[1]));
    return result;
}

namespace
{
std::optional<VisualiserLayoutNode> prune (VisualiserLayoutNode node, juce::StringArray& remaining)
{
    if (node.isLeaf())
    {
        if (! remaining.contains (node.panelId)) return {};
        remaining.removeString (node.panelId);
        return VisualiserLayoutNode { node.panelId };
    }
    if (node.children.size() != 2) return {};
    auto first = prune (std::move (node.children[0]), remaining);
    auto second = prune (std::move (node.children[1]), remaining);
    if (! first) return second;
    if (! second) return first;
    return VisualiserLayoutNode::split (node.axis, std::move (*first), std::move (*second),
        std::isfinite (node.ratio) && node.ratio > 0.0 && node.ratio < 1.0 ? node.ratio : 0.5);
}

VisualiserLayoutNode* findPanel (VisualiserLayoutNode& node, const juce::String& id)
{
    if (node.isLeaf()) return node.panelId == id ? &node : nullptr;
    for (auto& child : node.children) if (auto* found = findPanel (child, id)) return found;
    return nullptr;
}
}

std::optional<VisualiserLayoutNode> reconcileVisualiserLayout (std::optional<VisualiserLayoutNode> layout,
                                                              const juce::StringArray& panels)
{
    if (! layout) return {};
    auto remaining = panels;
    layout = prune (std::move (*layout), remaining);
    if (! layout) return {};
    for (const auto& id : remaining)
        layout = VisualiserLayoutNode::split (VisualiserSplitAxis::vertical, std::move (*layout), { id });
    return layout;
}

bool dockVisualiserLayoutPanel (std::optional<VisualiserLayoutNode>& layout, const juce::String& panel,
                               const juce::String& target, VisualiserDockEdge edge)
{
    if (! layout || panel == target || ! findPanel (*layout, panel)
        || (target.isNotEmpty() && ! findPanel (*layout, target))) return false;
    auto remaining = visualiserLayoutPanels (*layout);
    remaining.removeString (panel);
    if (remaining.isEmpty()) return false;
    layout = prune (std::move (*layout), remaining);
    auto* destination = target.isEmpty() ? &*layout : findPanel (*layout, target);
    const auto axis = edge == VisualiserDockEdge::left || edge == VisualiserDockEdge::right
        ? VisualiserSplitAxis::horizontal : VisualiserSplitAxis::vertical;
    const bool before = edge == VisualiserDockEdge::left || edge == VisualiserDockEdge::top;
    auto previous = std::move (*destination);
    *destination = before ? VisualiserLayoutNode::split (axis, { panel }, std::move (previous))
                          : VisualiserLayoutNode::split (axis, std::move (previous), { panel });
    return true;
}
