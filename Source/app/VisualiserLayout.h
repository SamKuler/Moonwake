#pragma once

#include <juce_core/juce_core.h>
#include <optional>
#include <vector>

enum class VisualiserSplitAxis { horizontal, vertical };
enum class VisualiserDockEdge { left, right, top, bottom };

struct VisualiserLayoutNode
{
    juce::String panelId;
    VisualiserSplitAxis axis = VisualiserSplitAxis::horizontal;
    double ratio = 0.5;
    std::vector<VisualiserLayoutNode> children {};

    bool operator== (const VisualiserLayoutNode& other) const
    {
        return panelId == other.panelId && axis == other.axis
            && juce::exactlyEqual (ratio, other.ratio) && children == other.children;
    }
    bool isLeaf() const { return children.empty(); }
    static VisualiserLayoutNode split (VisualiserSplitAxis, VisualiserLayoutNode, VisualiserLayoutNode, double ratio = 0.5);
};

juce::StringArray visualiserLayoutPanels (const VisualiserLayoutNode&);
std::optional<VisualiserLayoutNode> reconcileVisualiserLayout (std::optional<VisualiserLayoutNode>, const juce::StringArray& panels);
bool dockVisualiserLayoutPanel (std::optional<VisualiserLayoutNode>&, const juce::String& panel,
                               const juce::String& target, VisualiserDockEdge);
