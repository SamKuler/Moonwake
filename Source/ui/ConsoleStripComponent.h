#pragma once

#include "ConsoleMixerComponent.h"
#include "SkinScrollViewport.h"

class ConsoleStripComponent final : public juce::Component, public juce::DragAndDropTarget
{
  public:
    ConsoleStripComponent (ConsoleMixerComponent&, ConsoleChannelId);
    ~ConsoleStripComponent () override;
    void refresh ();
    void refreshMeter ();
    const ConsoleMeterReading& reading() const noexcept { return meter; }
    void revealInsert (int slotId);
    static const juce::NormalisableRange<double>& meterRange();
    bool showSharedScale() const { return id != "master" && owner.stripWidth < 96; }
    juce::Rectangle<int> overviewMeter() const { return meterBounds; }
    static void drawOverviewScale (juce::Graphics&, juce::Rectangle<int> column, const juce::Font&,
                                   juce::Colour, bool hideTop);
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
    class Action final : public juce::TextButton
    {
      public:
        explicit Action(ConsoleStripComponent& ownerStrip, const juce::String& label = {})
            : juce::TextButton(label), strip(ownerStrip) {}
        void paintButton(juce::Graphics&, bool over, bool down) override;
      private:
        ConsoleStripComponent& strip;
    };
    class Field final : public juce::Label
    {
      public:
        explicit Field(ConsoleStripComponent&);
        void paint(juce::Graphics&) override;
        void mouseDown(const juce::MouseEvent&) override;
        void mouseDrag(const juce::MouseEvent&) override;
        void mouseUp(const juce::MouseEvent&) override;
        std::function<double()> value;
        std::function<void(double)> change;
        std::function<void()> click;
      private:
        ConsoleStripComponent& strip;
        double initial = 0.0;
    };
    juce::Font stripFont(const char* family, const char* size) const;
    void showRackActions ();
    void layoutSlots (juce::Rectangle<int>, bool showInserts, bool showSends);
    bool isNarrow () const;
    void layoutOverview ();
    void layoutInserts(juce::Rectangle<int> well, int slotHeight, int depth);
    void layoutSends(juce::Rectangle<int> before, juce::Rectangle<int> after);
    void channelMenu ();
    void routeMenu (const juce::String& sendId, bool addSend);
    using Section = ConsoleMixerComponent::Section;
    void select (Section = Section::none);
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
    Action reference{*this}, phase{*this, juce::String::fromUTF8("Ø")}, route{*this}, insertSummary{*this},
           addEffect{*this}, addSend{*this}, dim{*this, "Dim"}, mono{*this, "Mono"};
    Action rackActions{*this, juce::String::fromUTF8("⋯")};
    juce::ToggleButton mute{"M"};
    Field gain{*this}, pre{*this};
    SkinScrollViewport rack{"Inserts and sends"};
    juce::Component rackContent;
    juce::Viewport postRack{"Post-fader sends"};
    juce::Component postContent;
    std::vector<std::unique_ptr<InsertRow>> inserts;
    std::vector<std::unique_ptr<SendRow>> sends;
    ConsoleMeterReading meter;
    OutputEqualizer displayedEq;
    double displayedRate = 0;
    juce::Rectangle<int> meterBounds, scaleBounds, namePlate, insertWell;
};
