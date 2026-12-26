#pragma once

#include <juce_graphics/juce_graphics.h>

class TapeMachineArtwork : private juce::ChangeListener
{
public:
    TapeMachineArtwork();
    ~TapeMachineArtwork() override;

    // Request shared preparation on the message thread; completion is delivered there too.
    void prepare();
    [[nodiscard]] bool isReady() const;
    std::function<void()> onReady;

    struct Frame
    {
        double progress = 0.0;
        double supplyAngle = 0.0, takeupAngle = 0.0;
        // Angles are radians; travel is tape length divided by the machine width.
        double travel = 0.0;
        double positionSeconds = 0.0;
        float engagement = 0.0f;
        bool hasPosition = false, playing = false;
    };

    struct ControlPanel
    {
        juce::Image atlas;
        juce::var layout;
    };
    [[nodiscard]] ControlPanel controlPanel() const;
    static constexpr float panelHeight = 200.0f;
    static constexpr double travelPerSecond = 0.24;
    static constexpr float reelLabelRadius = 1.07f;
    // Maps each unit disc to the painted flange in the caller's coordinates.
    using ReelPlanes = std::array<juce::AffineTransform, 2>;
    enum class Surface { deck, head, reel, hub };
    using SurfacePainter = std::function<bool (Surface, bool right, juce::Rectangle<float>, juce::AffineTransform)>;
    ReelPlanes draw (juce::Graphics&, juce::Rectangle<float>, const Frame&, const juce::Image& reelLabel = {},
                     const SurfacePainter& = {});
    [[nodiscard]] static double tapeRadius (double progress, bool supply);

private:
    void changeListenerCallback (juce::ChangeBroadcaster*) override;
    struct Resources;
    juce::SharedResourcePointer<Resources> resources;
    JUCE_DECLARE_NON_COPYABLE (TapeMachineArtwork)
};
