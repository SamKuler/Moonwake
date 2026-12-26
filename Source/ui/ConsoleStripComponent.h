#pragma once

#include "i18n/TranslationManager.h"
#include "ConsoleMixerComponent.h"
#include "SkinScrollViewport.h"

class ConsoleStripComponent final : public juce::Component, public juce::DragAndDropTarget
{
  public:
    ConsoleStripComponent (ConsoleMixerComponent&, ConsoleChannelId);
    ~ConsoleStripComponent () override;
    void refresh ();
    void refreshMeter ();
    static const juce::NormalisableRange<double>& meterRange();
    static void drawMeterScale (juce::Graphics&, juce::Rectangle<int> meter, juce::Rectangle<int> scale,
                                const juce::Font&, juce::Colour, bool narrow, bool detailed);
    void resized () override;
    void paint (juce::Graphics&) override;
    void paintOverChildren (juce::Graphics&) override;
    void mouseDown (const juce::MouseEvent&) override;
    bool isInterestedInDragSource (const SourceDetails&) override;
    void itemDropped (const SourceDetails&) override;
    const ConsoleChannelId id;

  private:
    class InsertRow;
    class SendRow;
    class Fader;
    class Thumbnail;
    class PeakReadout;
    class SoloSwitch;
    class Name;
    void showRackActions ();
    void layoutSlots (juce::Rectangle<int>, bool showInserts, bool showSends);
    void channelMenu ();
    void routeMenu (const juce::String& sendId, bool addSend);
    void select (bool expand = false);
    void mix (float gain, bool muted, bool solo, bool safe);
    const ConsoleChannelState* state () const;
    void addInsert (int replace = 0);
    int indexOf (int slotId) const;
    void skinChildren ();
    juce::String gainText (float value) const;
    ConsoleMixerComponent& owner;
    std::unique_ptr<Name> name;
    std::unique_ptr<Fader> fader;
    std::unique_ptr<Thumbnail> miniEq;
    std::unique_ptr<SoloSwitch> solo;
    std::unique_ptr<PeakReadout> peak;
    juce::TextButton reference, pre, route, addEffect, addSend, dim, mono;
    juce::TextButton rackActions{juce::String::fromUTF8("⋯")};
    juce::ToggleButton mute{"M"};
    juce::Label gain;
    SkinScrollViewport rack{I18n::tr ("studio.insertsAndSends")};
    juce::Component rackContent;
    std::vector<std::unique_ptr<InsertRow>> inserts;
    std::vector<std::unique_ptr<SendRow>> sends;
    ConsoleMeterReading meter;
    OutputEqualizer displayedEq;
    double displayedRate = 0;
    juce::Rectangle<int> meterBounds, scaleBounds;
};
