#pragma once

#include "ConsoleMixerComponent.h"
#include "SkinScrollViewport.h"

struct SkinRenderContext;
enum class SkinRenderTarget;
class JuceSkinAdapter;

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
    void itemDragEnter (const SourceDetails&) override;
    void itemDragMove (const SourceDetails&) override;
    void itemDragExit (const SourceDetails&) override;
    void itemDropped (const SourceDetails&) override;
    const ConsoleChannelId id;

  private:
    class InsertRow;
    class SendRow;
    class Fader;
    class Thumbnail;
    class PeakReadout;
    struct HoverListener final : juce::MouseListener
    {
        explicit HoverListener(ConsoleStripComponent& ownerStrip) : strip(ownerStrip) {}
        void mouseEnter(const juce::MouseEvent& e) override
        {
            position = e.getEventRelativeTo(&strip).getPosition();
            strip.repaint();
        }
        void mouseExit(const juce::MouseEvent&) override
        {
            position = {-1, -1};
            strip.repaint();
        }
        void mouseMove(const juce::MouseEvent& e) override
        {
            const auto next = e.getEventRelativeTo(&strip).getPosition();
            for (const auto& area : parts)
                if (area.contains(position) != area.contains(next)) strip.repaint(area);
            position = next;
        }
        ConsoleStripComponent& strip;
        juce::Point<int> position{-1, -1};
        juce::Array<juce::Rectangle<int>> parts;
    };
    class Switch final : public juce::ToggleButton
    {
      public:
        Switch(ConsoleStripComponent& ownerStrip, const juce::String& text)
            : juce::ToggleButton(text), strip(ownerStrip) {}
        void paintButton(juce::Graphics&, bool over, bool down) override;
        void clicked(const juce::ModifierKeys&) override;
      private:
        ConsoleStripComponent& strip;
    };
    class Name;
    class Action final : public juce::TextButton
    {
      public:
        Action(ConsoleStripComponent& ownerStrip, const char* slotName, const char* partName,
               const juce::String& label = {}, const juce::String& key = {})
            : juce::TextButton(label), strip(ownerStrip), slot(slotName), part(partName), instance(key) {}
        void paintButton(juce::Graphics&, bool over, bool down) override;
      private:
        ConsoleStripComponent& strip;
        const char* slot;
        const char* part;
        juce::String instance;
    };
    class StripLabel : public juce::Label
    {
      public:
        StripLabel(ConsoleStripComponent&, const char* slotName, const char* partName, const juce::String& key = {});
        void paint(juce::Graphics&) override;
        void focusOfChildComponentChanged(FocusChangeType) override { repaint(); }
        juce::TextEditor* createEditorComponent() override;
        void editorShown(juce::TextEditor*) override;
      protected:
        ConsoleStripComponent& strip;
      private:
        const char* slot;
        const char* part;
        juce::String instance;
    };
    class Field final : public StripLabel
    {
      public:
        Field(ConsoleStripComponent&, const char* partName, const juce::String& key = {});
        void mouseDown(const juce::MouseEvent&) override;
        void mouseDrag(const juce::MouseEvent&) override;
        void mouseUp(const juce::MouseEvent&) override;
        std::function<double()> value;
        std::function<void(double)> change;
        std::function<void()> click;
      private:
        double initial = 0.0;
    };
    void setSlotContext(SkinRenderContext&, const juce::Component&, const char* part,
                        bool editing = false, const InsertRow* = nullptr) const;
    void drawLabelSlot(juce::Graphics&, JuceSkinAdapter&, const char* slot, SkinRenderContext,
                       const juce::String& key, bool editing = false) const;
    bool drawPart(juce::Graphics&, JuceSkinAdapter&, const char* slot, SkinRenderTarget, const char* part,
                  juce::Rectangle<int>, const juce::String& text = {});
    struct InsertDrop
    {
        ConsoleChannelId source;
        int from, to, beforeRow;
        PlayerController::InsertTransfer transfer;
    };
    std::optional<InsertDrop> resolveDrop(const SourceDetails&) const;
    int insertPosition(juce::Point<int>) const;
    void setDropPosition(int);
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
    void addInsert (juce::Component& anchor, int replace = 0);
    int indexOf (int slotId) const;
    void skinChildren ();
    juce::String gainText (float value) const;
    ConsoleMixerComponent& owner;
    HoverListener hoverListener{*this};
    std::unique_ptr<Name> name;
    std::unique_ptr<Fader> fader;
    std::unique_ptr<Thumbnail> miniEq;
    std::unique_ptr<PeakReadout> peak;
    Action reference{*this, "strip.route", "reference"}, phase{*this, "strip.route", "polarity", juce::String::fromUTF8("Ø")},
           route{*this, "strip.route", "output"}, insertSummary{*this, "strip.insertSlot", "overflow"},
           addEffect{*this, "strip.insertSlot", "addInsert"}, addSend{*this, "strip.sendSlot", "addSend"},
           dim{*this, "strip.action", "dim", "Dim"}, mono{*this, "strip.action", "mono", "Mono"};
    Action rackActions{*this, "strip.route", "rackMenu", juce::String::fromUTF8("⋯")};
    Switch mute{*this, "M"}, solo{*this, "S"};
    Field gain{*this, "gain"}, pre{*this, "trim"};
    SkinScrollViewport rack{"Inserts and sends"};
    juce::Component rackContent;
    juce::Viewport postRack{"Post-fader sends"};
    juce::Component postContent;
    std::vector<std::unique_ptr<InsertRow>> inserts;
    std::vector<std::unique_ptr<SendRow>> sends;
    int dropPosition = -1;
    ConsoleMeterReading meter;
    OutputEqualizer displayedEq;
    double displayedRate = 0;
    juce::Rectangle<int> meterBounds, scaleBounds, namePlate, insertWell;
};
