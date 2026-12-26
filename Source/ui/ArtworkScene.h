#pragma once

#include "app/PlayerViewMode.h"
#include "audio/SourceEffects.h"
#include "ui/TapeMachineArtwork.h"

class ArtworkScene
{
public:
    using Rect = juce::Rectangle<float>;
    enum class Part
    {
        none, sleeve, previous, play, next, volume, ruler, supply, takeup, record, pickup,
        shuffle, repeat, queue, processing, reference, rpm, pitch, lock, lamp, cue
    };
    struct Materials
    {
        std::optional<juce::Colour> paper, ink, tapeIndicator, tapeNeedle, tapeOxide, tapeText;
        juce::Colour shadow { juce::Colours::black }, reflection { juce::Colours::white };
        juce::Colour vinylIndicator { 0xffff8357 };
        juce::Colour tapeEngraving { 0xffc7c8c5 }, tapeRoller { 0xff3f4143 };
        bool operator== (const Materials&) const = default;
    };
    struct Layer
    {
        const char* slot;
        const char* name;
        Part control = Part::none;
        double value = 0;
        bool selected = false;
        juce::String labelText {};
    };
    using LayerPainter = std::function<bool (juce::Graphics&, Layer, Rect, juce::AffineTransform)>;
    LayerPainter paintLayer;
    bool drawLayer (juce::Graphics& g, Layer layer, Rect bounds, juce::AffineTransform pose = {}) const
    {
        return paintLayer && paintLayer (g, layer, bounds, pose);
    }
    void setMaterials (const Materials&);
    struct Panel
    {
        juce::Colour surface;
        Part hover = Part::none, pressed = Part::none;
        float gain = .8f;
        double duration = 0, progress = 0;
        bool playing = false, shuffled = false, repeating = false, repeatOne = false, queueOpen = false;
        bool systemSource = false, processing = false;
        bool canShuffle = false, canRepeat = false, canOpen = false, canCalibrate = false;
        int reference = 2;
    } panel;
    struct Turntable
    {
        VinylSource vinyl;
        bool illuminated = false, speedEnabled = false;
        float selector = 0, key = 0, lamp = 0, latch = 0, pilot = 0;
    } deck;
    struct Geometry
    {
        Rect previous, play, next, volume, ruler, shuffle, repeat, queue, processing, reference;
        Rect rpm, pitch, carriage, lock, lamp, cue;
        TapeMachineArtwork::ReelPlanes reels;
        juce::AffineTransform record;
        juce::Path pickup, sleeve, imageClip;
        float sleeveSize = 0;
        juce::Point<float> stylus;
        bool tape = false, vinyl = false;

        bool insideClip (juce::Point<float> p) const { return imageClip.isEmpty() || imageClip.contains (p); }
        Part partAt (juce::Point<float>) const;
        juce::Point<float> onDisc (Part, juce::Point<float>) const;
    } geometry;

    juce::Point<float> sleevePose;

    void setSource (juce::String, juce::Image);
    void setAlternateCover (const juce::Image&, float opacity);
    bool setCredits (const juce::String& album, const juce::String& artist);
    void drawSleeve (juce::Graphics&, Rect, ArtworkStyle, bool threeDimensional, float opacity = 1.f);
    void drawCover (juce::Graphics&, Rect label, float rotation) const;
    Rect compose (juce::Graphics&, Rect, ArtworkStyle, ArtworkPresentation);
    void drawRecordSpindle (juce::Graphics&, Rect disc, bool playing);
    void drawTape (juce::Graphics&, Rect, TapeMachineArtwork&, const TapeMachineArtwork::Frame&,
                   juce::Point<float> levels, bool physical);
    void drawTurntable (juce::Graphics&, Rect, float rotation, float angle, float lift);
private:
    void drawPrint (juce::Graphics&, float side, bool back);
    void renderSleeve (int pixels, bool box);
    struct SleeveCache
    {
        juce::Image frame, print;
        juce::Path outline;
        juce::Point<float> pose;
        bool box = false, back = false;
    } sleeveCache;
    Rect drawTapeDisplay (juce::Graphics&, Rect, const TapeMachineArtwork::Frame&, bool physical);
    void drawTapeThumbnail (juce::Graphics&, Rect, juce::AffineTransform);
    const juce::Image& tapeThumbnail();
    void drawPhysicalPanel (juce::Graphics&, const TapeMachineArtwork::ControlPanel&, const TapeMachineArtwork::Frame&,
                            juce::Point<float> levels, juce::AffineTransform);
    void drawFlatTape (juce::Graphics&, Rect, const TapeMachineArtwork::Frame&);
    bool drawTapeButton (juce::Graphics&, Rect, Part, const char* icon, bool enabled, bool selected,
                         juce::Colour highlight, bool physical);
    const juce::Image& reelLabel();
    juce::Colour colour();
    juce::String title, album, artist;
    juce::Image cover, label, reel, thumbnail, turntableBase;
    std::unique_ptr<ArtworkScene> otherSleeve;
    float alternateOpacity = 0;
    bool fastLabel = false;
    std::optional<juce::Colour> accent;
    Materials materials;
};
