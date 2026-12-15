#include "SpatialControls.h"
#include "SpatialRoomView.h"
#include "ConsoleMixerComponent.h"
#include "JuceSkinAdapter.h"
#include "audio/VirtualSpeakers.h"

using Spatial::Input;
using Spatial::Layout;
using Spatial::Mode;
using Spatial::Motion;
using Spatial::Renderer;
using Spatial::TrackingState;

juce::String SpatialControls::formatAzimuth (float degrees)
{
    const auto tenths = juce::roundToInt (degrees * 10.0f);
    return (tenths > 0 ? "+" : "") + juce::String (tenths * 0.1, 1) + juce::String::fromUTF8 ("°");
}

SpatialControls::SpatialControls (ConsoleMixerComponent& owner, const SpatialRoom::Style& roomStyle)
    : mixer (owner), style (roomStyle)
{
    setComponentID ("spatial.controls");
    setTitle ("Spatial audio");
    int order = 1;
    const auto add = [&] (juce::Component& child, const char* id)
    {
        child.setComponentID (id);
        child.setExplicitFocusOrder (order++);
        addAndMakeVisible (child);
    };
    const auto button = [&] (juce::TextButton& key, const char* id, const char* tip)
    {
        add (key, id);
        key.setTitle (key.getButtonText());
        key.setTooltip (tip);
    };
    const auto choice = [&] (juce::TextButton& key, const char* id, const char* tip, int group,
                             auto& parameter, auto value)
    {
        button (key, id, tip);
        key.setRadioGroupId (group);
        key.onClick = [this, &parameter, value]
        {
            parameter = value;
            publish();
        };
    };
    const auto knob = [&] (ConsoleKnob& control, const char* id, float& parameter, float scale = 1.0f)
    {
        add (control, id);
        control.onChange = [this, &parameter, scale] (double value)
        {
            parameter = static_cast<float> (value) / scale;
            publish();
        };
    };

    button (direct, "spatial.direct", "Keep the original L/R channels and bypass spatial processing");
    button (virtualStereo, "spatial.virtualStereo", "Listen through two virtual speakers on headphones");
    button (spatial, "spatial.source", "Move a point or a stereo pair");
    for (auto* key : { &direct, &virtualStereo, &spatial }) key->setRadioGroupId (1);
    direct.onClick = [this]
    {
        settings.mode = ! stereo && settings.headphones ? Mode::virtualStereo : Mode::direct;
        if (stereo) settings.headphones = false;
        publish();
    };
    virtualStereo.onClick = [this] { settings.mode = Mode::virtualStereo; settings.headphones = true; publish(); };
    spatial.onClick = [this]
    {
        settings.mode = lastMovable;
        publish();
    };
    choice (stereoMix, "spatial.speakers", "Send the stereo mix to the output without headphone processing",
            5, settings.headphones, false);
    choice (headphones, "spatial.headphones", "Render the sound field for headphones using HRTF filters",
            5, settings.headphones, true);
    add (angle, "spatial.speakerAngle");
    angle.onChange = [this] (double degrees)
    {
        settings.speakerAngle = static_cast<float> (degrees);
        auto& roomMap = settings.map (OutputLayout::stereo, true);
        for (auto& slot : roomMap.slots) slot = { 0, 0, false, slot.feed };
        publish();
    };

    button (reset, "spatial.reset", "Reset placement and room, and stop motion. Saved paths are kept.");
    reset.onClick = [this]
    {
        settings.centre = {};
        settings.width = Spatial::Settings {}.width;
        settings.rotation = settings.room = 0;
        selectMotion (Motion::still);
    };
    choice (point, "spatial.point", "Pan both channels as one source", 4, settings.mode, Mode::point);
    choice (pair, "spatial.pair", "Pan left and right together with adjustable width", 4, settings.mode, Mode::pair);
    choice (automatic, "spatial.renderer.auto", "Use native objects when available", 2, settings.renderer, Renderer::automatic);
    choice (speakers, "spatial.renderer.speakers", "Render the mix through virtual speakers", 2, settings.renderer, Renderer::speakers);
    choice (native, "spatial.renderer.native", "Use the positions encoded in the object track", 2, settings.renderer, Renderer::native);
    choice (source, "spatial.layout.source", "Follow the source speaker layout", 3, settings.layout, Layout::source);
    choice (fiveOne, "spatial.layout.fiveOne", "Virtual 5.1 surround", 3, settings.layout, Layout::fiveOne);
    choice (sevenOneFour, "spatial.layout.sevenOneFour", "Virtual 7.1.4 with four height channels", 3, settings.layout, Layout::sevenOneFour);
    choice (nineOneSix, "spatial.layout.nineOneSix", "Virtual 9.1.6 with six height channels", 3, settings.layout, Layout::nineOneSix);
    button (moreLayouts, "spatial.layout.more", "Choose any virtual speaker layout");
    moreLayouts.setRadioGroupId (3);
    moreLayouts.onClick = [this]
    {
        juce::PopupMenu menu;
        menu.setLookAndFeel (&moreLayouts.getLookAndFeel());
        menu.addItem (1, "Source", true, settings.layout == Layout::source);
        menu.addSeparator();
        for (const auto& item : Spatial::virtualLayouts())
            menu.addItem (1 + static_cast<int> (item.choice), outputLayoutDisplayName (item.target), true,
                          settings.layout == item.choice);
        menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&moreLayouts),
                            [safe = juce::Component::SafePointer<SpatialControls> (this)] (int id)
        {
            if (! safe || ! safe->moreLayouts.isShowing() || id == 0) return;
            safe->settings.layout = static_cast<Layout> (id - 1);
            safe->publish();
        });
    };

    knob (azimuth, "spatial.azimuth", settings.centre.azimuth);
    knob (elevation, "spatial.elevation", settings.centre.elevation);
    knob (distance, "spatial.distance", settings.centre.distance);
    knob (width, "spatial.width", settings.width);
    knob (rotation, "spatial.rotation", settings.rotation);
    knob (room, "spatial.room", settings.room, 100.0f);
    knob (period, "spatial.period", settings.period);
    add (motion, "spatial.motion");
    motion.setTitle ("Motion");
    const auto preset = [&] (juce::TextButton& key, Motion value, const char* id, const char* tip)
    {
        key.setComponentID (id);
        key.setTitle (key.getButtonText());
        key.setTooltip (tip);
        key.setExplicitFocusOrder (motion.getNumChildComponents() + 1);
        motion.addAndMakeVisible (key);
        key.setRadioGroupId (1);
        key.onClick = [this, value] { selectMotion (value); };
    };
    preset (still, Motion::still, "spatial.motion.still", "Hold the source in place");
    preset (orbit, Motion::orbit, "spatial.motion.orbit", "Circle the listener");
    preset (flyBy, Motion::flyBy, "spatial.motion.flyBy", "Pass the listener from left to right");
    preset (pendulum, Motion::pendulum, "spatial.motion.pendulum", "Swing around the centre azimuth");
    button (custom, "spatial.motion.custom", "Loop the saved path");
    custom.setToggleable (true);
    custom.onClick = [this] { selectMotion (Motion::custom); };
    add (draw, "spatial.draw");
    draw.setToggleable (true);
    draw.onClick = [this] { selectMotion (previousMotion.value_or (Motion::custom), ! drawing()); };
    button (clear, "spatial.clear", "Remove the saved path");
    clear.setTitle ("Clear custom path");
    clear.onClick = [this]
    {
        settings.pathSize = 0;
        selectMotion (settings.motion == Motion::custom ? Motion::still : settings.motion);
    };

   #if JUCE_MAC
    button (track, "spatial.trackHead", "Select your headphones as output, then face forward. Supports LinkBuds S and compatible AirPods.");
    track.setToggleable (true);
    track.onClick = [this] { if (onTrack) onTrack (pose.state == TrackingState::off); };
   #endif
    button (recenter, "spatial.recenter", "Face forward and level the listener's head");
    recenter.setTitle ("Recenter listener");
    recenter.onClick = [this]
    {
        if (pose.live() && onRecenter) onRecenter();
        else { settings.yaw = settings.pitch = 0; publish(); }
    };
    knob (yaw, "spatial.yaw", settings.yaw);
    knob (pitch, "spatial.pitch", settings.pitch);
    updateControls();
}

void SpatialControls::sync (const Spatial::Settings& next, bool canPan, Input current, const juce::String& actual,
                            const SourceMonitorReadings& levels)
{
    readings = levels;
    const bool stereoOutput = mixer.masterMeter().outputLayout() == OutputLayout::stereo;
    if (next == settings && stereoOutput == stereo && canPan == stereoSource && current == input && status == actual)
    {
        if (showsLevels()) repaint (guide);
        return;
    }
    stereoSource = canPan;
    settings = next;
    stereo = stereoOutput;
    input = current;
    status = actual;
    updateControls();
}

void SpatialControls::setStereoOutputs (std::array<juce::String, 2> ports)
{
    outputPorts = std::move (ports);
    repaint();
}

void SpatialControls::setTracking (Spatial::HeadPose sample)
{
    if (pose == sample) return;
    const bool changed = pose.state != sample.state;
    pose = sample;
    if (changed) updateControls();
    else if (pose.live())
    {
        yaw.setValue (pose.yawDegrees());
        pitch.setValue (pose.pitchDegrees());
    }
}

void SpatialControls::publish()
{
    if (drawing() && ! panning()) settings.motion = *previousMotion;
    updateControls();
    if (onChange) onChange (settings);
}

void SpatialControls::selectMotion (Motion choice, bool startDrawing)
{
    if (startDrawing) previousMotion = settings.motion;
    else previousMotion.reset();
    settings.motion = choice;
    publish();
}

void SpatialControls::finishDrawing()
{
    if (! drawing()) return;
    if (settings.pathSize == 0)
    {
        selectMotion (*previousMotion);
        return;
    }
    previousMotion.reset();
    updateControls();
}

void SpatialControls::updateControls()
{
    const bool chooseOutput = stereo && (! stereoSource || panning());
    const bool objects = stereo && settings.headphones && input == Input::objects;
    const bool layout = stereo && settings.headphones && (input == Input::surround || (objects && settings.renderer == Renderer::speakers));
    const bool path = settings.motion == Motion::custom;
    const bool saved = settings.pathSize > 0;
    if (! panning() || ! path) previousMotion.reset();

    if (Spatial::movable (settings.mode)) lastMovable = settings.mode;
    const auto select = [] (juce::TextButton& key, bool visible, bool selected)
    {
        key.setVisible (visible);
        key.setToggleState (selected, juce::dontSendNotification);
    };
    select (direct, stereoSource, ! panning() && ! virtualPair());
    select (virtualStereo, stereoSource && stereo, virtualPair());
    select (spatial, stereoSource, panning());
    select (stereoMix, chooseOutput, ! settings.headphones);
    select (headphones, chooseOutput, settings.headphones);
    stereoMix.setButtonText (stereoSource ? "Speakers" : "Stereo downmix");
    stereoMix.setTitle (stereoMix.getButtonText());
    headphones.setDescription (status);
    select (point, panning(), settings.mode == Mode::point);
    select (pair, panning(), settings.mode == Mode::pair);
    reset.setVisible (panning());
    select (automatic, objects, settings.renderer == Renderer::automatic);
    select (speakers, objects, settings.renderer == Renderer::speakers);
    select (native, objects, settings.renderer == Renderer::native);
    select (source, layout, settings.layout == Layout::source);
    select (fiveOne, layout, settings.layout == Layout::fiveOne);
    select (sevenOneFour, layout, settings.layout == Layout::sevenOneFour);
    select (nineOneSix, layout, settings.layout == Layout::nineOneSix);
    const bool other = settings.layout > Layout::nineOneSix;
    select (moreLayouts, layout, other);
    moreLayouts.setButtonText (other ? outputLayoutDisplayName (Spatial::virtualLayout (OutputLayout::stereo, settings.layout))
                                    : juce::String::fromUTF8 ("More…"));

    const auto show = [] (ConsoleKnob& knob, float value, bool visible)
    {
        knob.setVisible (visible);
        if (visible) knob.setValue (value);
    };
    const bool listening = settings.headphones && stereo && (! stereoSource || panning() || virtualPair());
    show (angle, settings.speakerAngle, virtualPair());
    const bool centre = panning() && ! (path && saved);
    const bool paired = panning() && settings.mode == Mode::pair;
    show (azimuth, settings.centre.azimuth, centre);
    show (elevation, settings.centre.elevation, centre);
    show (distance, settings.centre.distance, centre);
    show (width, settings.width, paired);
    show (rotation, settings.rotation, paired);
    show (room, settings.room * 100.0f, panning() || listening);
    room.setExplicitFocusOrder ((panning() ? rotation : pitch).getExplicitFocusOrder() + 1);
    show (period, settings.period, panning() && settings.motion != Motion::still && (! path || settings.pathSize > 1));
    motion.setVisible (panning());
    still.setToggleState (settings.motion == Motion::still || (path && ! saved && ! drawing()), juce::dontSendNotification);
    orbit.setToggleState (settings.motion == Motion::orbit, juce::dontSendNotification);
    flyBy.setToggleState (settings.motion == Motion::flyBy, juce::dontSendNotification);
    pendulum.setToggleState (settings.motion == Motion::pendulum, juce::dontSendNotification);
    select (custom, panning() && saved && ! drawing(), path);
    select (draw, panning(), drawing());
    clear.setVisible (custom.isVisible());
    draw.setButtonText (drawing() ? "Cancel drawing" : saved ? "Redraw" : "Draw path");
    draw.setTitle (drawing() ? "Cancel path drawing" : saved ? "Redraw custom path" : "Draw custom path");
    draw.setTooltip (drawing() ? "Cancel drawing" : "Drag in the room to draw a new path");
    recenter.setVisible (listening);
   #if JUCE_MAC
    track.setVisible (listening);
    track.setToggleState (pose.state != TrackingState::off, juce::dontSendNotification);
    track.setButtonText (pose.live() ? "Tracking" : pose.state == TrackingState::off ? "Track head" : "Stop tracking");
    track.setDescription (hint());
   #endif
    recenter.setTooltip (pose.live() ? "Set the current head pose as forward" : "Face forward and level the listener's head");
    yaw.setEnabled (! pose.live());
    pitch.setEnabled (! pose.live());
    show (yaw, pose.live() ? pose.yawDegrees() : settings.yaw, listening);
    show (pitch, pose.live() ? pose.pitchDegrees() : settings.pitch, listening);
    setDescription (hint());
    resized();
    repaint();
}

juce::String SpatialControls::hint() const
{
    if (drawing()) return "Drag in the room to draw a loop.";
    if (recenter.isVisible())
    {
        switch (pose.state)
        {
            case TrackingState::permission: return "Allow Motion & Fitness access for Moonwake.";
            case TrackingState::denied: return "Motion access denied. Check Privacy & Security.";
            case TrackingState::hidDenied: return "Check Input Monitoring in Privacy & Security.";
            case TrackingState::waiting: return "Select the headphones and wear both earbuds.";
            case TrackingState::unavailable: return "Head tracking requires macOS 14 or later.";
            case TrackingState::failed: return "Motion stopped. Check headphones and retry.";
            case TrackingState::tracking: return "Face forward and press Recenter to calibrate.";
            case TrackingState::off: break;
        }
    }
    if (! stereo && ! panning())
        return stereoSource ? "Original stereo feeds the front L/R channels." : "Levels follow the speaker output mix.";
    if (virtualPair())
    {
        const auto& edits = settings.map (OutputLayout::stereo, true).slots;
        return edits[0].moved || edits[1].moved ? "Turn the dial to restore symmetry."
                                              : "Use Edit speakers for independent angles.";
    }
    if (stereoSource && ! panning()) return "Edit speakers to assign output ports.";
    if (panning())
    {
        if (settings.motion == Motion::custom && settings.pathSize > 0)
            return juce::String::fromUTF8 ("Drag path points  ·  Shift-drag for height");
        if (settings.motion != Motion::still) return "Drag the source to stop motion and move it.";
        if (settings.mode == Mode::pair) return juce::String::fromUTF8 ("Drag L/R for width  ·  Shift-drag for height");
        return juce::String::fromUTF8 ("Drag to move  ·  Shift-drag for height");
    }
    if (input == Input::none) return "Play a track to hear your settings.";
    if (stereo && ! settings.headphones) return "Select Headphones for binaural sound.";
    return "Double-click a dial to reset it.";
}

void SpatialControls::applySkin (JuceSkinAdapter& skin)
{
    constexpr auto target = SkinRenderTarget::channelMixer;
    for (auto* button : { &direct, &virtualStereo, &spatial, &point, &pair, &stereoMix, &headphones, &automatic, &speakers, &native,
                          &source, &fiveOne, &sevenOneFour, &nineOneSix, &still, &orbit, &flyBy, &pendulum, &custom })
        skin.applySlotStyle (*button, mixer, target, "master.speakers", "strip.action");
    for (auto* button : { &reset, &moreLayouts, &draw, &clear, &track, &recenter })
        skin.applySlotStyle (*button, mixer, target, "strip.action");

    constexpr auto surface = SkinRenderTarget::surface;
    for (auto* knob : { &angle, &azimuth, &elevation, &distance, &width, &rotation, &room, &period, &yaw, &pitch })
    {
        knob->applySkin (*this, surface, "inspector.knob", "inspector.field", "inspector.label");
        knob->setAccent (knob == &yaw || knob == &pitch ? style.height : knob == &period ? style.bass : style.bed);
    }
}

int SpatialControls::minimumHeight() const
{
    if (panning())
        return 352 + (headphones.isVisible() ? 30 : 0) + (recenter.isVisible() ? 74 : 0);
    if (recenter.isVisible() && showsLevels()) return 456;
    return 414;
}

void SpatialControls::resized()
{
    if (getLocalBounds().isEmpty()) return;
    const int gap = juce::jlimit (4, 10, (getHeight() - 400) / 26);
    const int key = juce::jlimit (24, 32, getHeight() / 19);
    auto area = getLocalBounds().reduced (12, gap + 2);
    const int third = area.getWidth() / 3;
    header = area.removeFromTop (std::min (key, 28));
    area.removeFromTop (gap);
    footer = area.removeFromBottom (18);
    area.removeFromBottom (gap);

    const auto triplet = [] (juce::Rectangle<int> row, ConsoleKnob& a, ConsoleKnob& b, ConsoleKnob& c)
    {
        const int columnWidth = row.getWidth() / 3;
        for (auto* knob : { &a, &b, &c })
        {
            const auto cell = row.removeFromLeft (columnWidth);
            const auto size = std::min (columnWidth, std::max (72, cell.getHeight()));
            knob->setBounds (cell.withSizeKeepingCentre (size, cell.getHeight()));
        }
    };
    if (recenter.isVisible())
    {
        if (panning())
        {
            auto row = area.removeFromBottom (30 + 2 * gap);
            yaw.setBounds (row.removeFromLeft (row.getWidth() / 2));
            pitch.setBounds (row);
        }
        else
            triplet (area.removeFromBottom (juce::jlimit (86, 128, getHeight() - 400)), yaw, pitch, room);
        area.removeFromBottom (gap / 2);
        listenerHeader = area.removeFromBottom (26);
        recenter.setBounds (listenerHeader.withWidth (third).withRightX (area.getRight()));
        if (track.isVisible()) track.setBounds (listenerHeader.withWidth (third - gap).withRightX (recenter.getX() - gap));
        area.removeFromBottom (gap * 2);
    }

    const auto pairOfButtons = [&] (juce::TextButton& left, juce::TextButton& right, int indent)
    {
        auto row = area.removeFromTop (key + 2).withTrimmedLeft (indent);
        left.setBounds (row.removeFromLeft (row.getWidth() / 2));
        right.setBounds (row);
        area.removeFromTop (gap);
    };
    if (stereoSource)
    {
        auto modes = area.removeFromTop (key + 2);
        const int segmentWidth = modes.getWidth() / (stereo ? 3 : 2);
        direct.setBounds (modes.removeFromLeft (segmentWidth));
        if (stereo) virtualStereo.setBounds (modes.removeFromLeft (segmentWidth));
        spatial.setBounds (modes);
        area.removeFromTop (gap);
    }
    if (headphones.isVisible())
        pairOfButtons (stereoMix, headphones, panning() ? third : 0);

    if (! panning())
    {
        area.removeFromTop (2 * gap);
        if (showsLevels() && ! source.isVisible())
        {
            guide = area;
            return;
        }
        sourceHeader = area.removeFromTop (28);
        area.removeFromTop (gap);
        guide = area;
        if (virtualPair())
        {
            auto dial = guide.removeFromLeft (area.getWidth() / 3);
            angle.setBounds (dial.withSizeKeepingCentre (dial.getWidth(), std::min (124, dial.getHeight())));
        }
        if (automatic.isVisible())
        {
            auto options = area.removeFromTop (key + 2);
            automatic.setBounds (options.removeFromLeft (options.getWidth() / 5));
            speakers.setBounds (options.removeFromLeft (options.getWidth() * 44 / 100));
            native.setBounds (options);
            guide = area.removeFromTop (34);
        }
        if (source.isVisible())
        {
            if (automatic.isVisible())
            {
                area.removeFromTop (gap);
                layoutHeader = area.removeFromTop (24);
                area.removeFromTop (gap);
            }
            else layoutHeader = sourceHeader;
            moreLayouts.setBounds (layoutHeader.withWidth (84).withRightX (area.getRight()));
            auto options = area.removeFromTop (key + 2);
            const int column = options.getWidth() / 4;
            source.setBounds (options.removeFromLeft (column));
            fiveOne.setBounds (options.removeFromLeft (column));
            sevenOneFour.setBounds (options.removeFromLeft (column));
            nineOneSix.setBounds (options);
            if (! automatic.isVisible()) guide = area.withTrimmedTop (2 * gap);
        }
        return;
    }

    pairOfButtons (point, pair, third);
    reset.setBounds (header.withWidth (third).withRightX (header.getRight()));
    auto tools = area.removeFromBottom (key);
    if (custom.isVisible())
    {
        custom.setBounds (tools.removeFromLeft (tools.getWidth() * 42 / 100));
        tools.removeFromLeft (gap);
        clear.setBounds (tools.removeFromRight (tools.getWidth() * 46 / 100));
        tools.removeFromRight (gap);
    }
    draw.setBounds (tools);
    area.removeFromBottom (gap);
    motion.setBounds (area.removeFromBottom (key));
    auto presets = motion.getLocalBounds();
    const int column = presets.getWidth() / 5;
    still.setBounds (presets.removeFromLeft (column));
    orbit.setBounds (presets.removeFromLeft (column));
    flyBy.setBounds (presets.removeFromLeft (column * 5 / 4));
    pendulum.setBounds (presets);
    area.removeFromBottom (gap);
    motionHeader = area.removeFromBottom (getHeight() < 620 ? 35 : 46);
    period.setBounds (motionHeader.withWidth (motionHeader.getWidth() / 2).withRightX (area.getRight()));
    area.removeFromBottom (2 * gap);

    const int height = juce::jmin (132, (area.getHeight() - gap) / 2);
    area = area.withSizeKeepingCentre (area.getWidth(), height * 2 + gap);
    auto top = area.removeFromTop (height);
    if (azimuth.isVisible() && ! width.isVisible())
    {
        area.removeFromTop (gap);
        azimuth.setBounds (top.removeFromLeft (top.getWidth() / 2));
        elevation.setBounds (top);
        distance.setBounds (area.removeFromLeft (area.getWidth() / 2));
        room.setBounds (area);
        return;
    }
    if (azimuth.isVisible()) triplet (top, azimuth, elevation, distance);
    else guide = top;
    area.removeFromTop (gap);
    if (width.isVisible()) triplet (area, width, rotation, room);
    else room.setBounds (area.withSizeKeepingCentre (area.getWidth() / 3, height));
}

void SpatialControls::drawSpeakerLevels (juce::Graphics& g, juce::Rectangle<int> rows, bool fromSource) const
{
    const auto& meter = mixer.masterMeter();
    const auto layout = fromSource ? readings.layout : meter.outputLayout();
    const auto channels = toAudioChannelSet (layout).getChannelTypes();
    const auto label = ! fromSource ? juce::String ("Output levels")
                     : outputLayoutDisplayName (layout) + (input == Input::objects ? " reference" : " input");
    auto title = rows.removeFromTop (26);
    g.setFont (style.heading);
    g.setColour (style.ink);
    g.drawText (label, title, juce::Justification::centredLeft);
    g.setFont (style.font);
    g.setColour (style.muted);
    g.drawText ("Sample peak  /  dBFS", title, juce::Justification::centredRight);

    g.setFont (style.peak);
    const auto plan = fromSource ? SpeakerMeterLayout (channels) : meter.speakerLayout();
    const bool split = rows.getHeight() < channels.size() * 19;
    const int rowsPerColumn = split ? (channels.size() + 1) / 2 : channels.size();
    const int gap = ! split && plan.bankRows == 2 ? 8 : 0;
    const int height = std::min (36, (rows.getHeight() - gap) / rowsPerColumn);
    const int columnWidth = split ? (rows.getWidth() - 16) / 2 : rows.getWidth();
    for (int i = 0; i < channels.size(); ++i)
    {
        const auto index = static_cast<size_t> (i);
        const auto peak = fromSource ? readings.peaks[index] : meter.samplePeak (index);
        const auto db = juce::Decibels::gainToDecibels (peak, -60.f);
        const auto& speaker = plan.speakers[index];
        const auto colour = channels[i] == juce::AudioChannelSet::LFE ? style.bass
                          : speaker.bankRow == 1 ? style.height : style.bed;
        const int order = speaker.bankIndex + (speaker.bankRow == 1 ? channels.size() - speaker.bankCount : 0);
        auto row = rows.withSize (columnWidth, height).translated ((order / rowsPerColumn) * (columnWidth + 16),
                       (order % rowsPerColumn) * height + speaker.bankRow * gap);
        g.setColour (colour);
        const auto name = channels[i] == juce::AudioChannelSet::LFE ? "LFE"
            : juce::AudioChannelSet::getAbbreviatedChannelTypeName (channels[i]);
        g.drawText (name, row.removeFromLeft (split ? 29 : 42), juce::Justification::centredLeft);
        g.setColour (db > 0 ? style.clip : style.ink);
        g.drawText (db <= -60 ? juce::String::fromUTF8 ("−∞") : juce::String (db, 1),
                    row.removeFromRight (split ? 38 : 46), juce::Justification::centredRight);
        const auto bar = row.withSizeKeepingCentre (row.getWidth(), 4).toFloat();
        g.setColour (style.ink.withAlpha (.12f));
        g.fillRoundedRectangle (bar, 2);
        g.setColour (db > 0 ? style.clip : colour);
        g.fillRoundedRectangle (bar.withWidth (bar.getWidth() * std::clamp ((db + 60) / 60, 0.f, 1.f)), 2);
    }
}

void SpatialControls::paint (juce::Graphics& g)
{
    const auto line = style.ink.withMultipliedAlpha (.10f);
    const auto label = [&] (const juce::String& text, juce::Rectangle<int> bounds, const juce::Font& face,
                            juce::Colour colour, juce::Justification align = juce::Justification::centredLeft)
    {
        g.setFont (face);
        g.setColour (colour);
        g.drawText (text, bounds, align);
    };
    const auto rule = [&] (juce::Rectangle<int> above)
    {
        g.setColour (line);
        const int gap = juce::jlimit (4, 10, (getHeight() - 400) / 26);
        g.fillRect (header.getX(), above.getY() - gap, header.getWidth(), 1);
    };
    label (stereoSource ? "Stereo playback" : stereo ? "Output" : "Speaker output",
           header, style.title, style.ink);
    if (! panning() && status.isNotEmpty())
        label (status, header.withTrimmedLeft (stereoSource || ! stereo ? 132 : 76),
               style.font, style.bed, juce::Justification::centredRight);
    if (! panning())
    {
        rule (showsLevels() && ! source.isVisible() ? guide : sourceHeader);
        if (virtualPair())
            label ("Virtual speakers", sourceHeader, style.heading, style.ink);
        else if (automatic.isVisible())
            label ("Object renderer", sourceHeader, style.heading, style.ink);
        else if (stereoSource && stereo)
            label ("Output ports", sourceHeader, style.heading, style.ink);
        if (source.isVisible())
            label ("Virtual layout", layoutHeader, style.heading, style.ink);
    }
    if (panning())
    {
        if (headphones.isVisible())
            label ("Output", stereoMix.getBounds().withLeft (header.getX()).withWidth (63), style.heading, style.ink);
        label ("Source", point.getBounds().withLeft (header.getX()).withWidth (63), style.heading, style.ink);
        rule (motionHeader);
        auto headingArea = motionHeader.withRight (period.getX());
        const bool saved = settings.pathSize > 0;
        label ("Motion", saved ? headingArea.removeFromTop (24) : headingArea, style.heading, style.ink);
        if (saved)
        {
            const auto count = juce::String (settings.pathSize) + (settings.pathSize == 1 ? " point" : " points");
            label (count, headingArea, style.font, style.muted);
        }
        if (! azimuth.isVisible())
        {
            label ("Path controls position", guide.withHeight (guide.getHeight() / 2), style.font,
                   style.bass, juce::Justification::centredBottom);
            label ("Choose Still to place the source manually.", guide.withTrimmedTop (guide.getHeight() / 2 + 3),
                   style.font, style.muted, juce::Justification::centredTop);
        }
    }
    else if (showsLevels())
    {
        auto rows = guide;
        const bool hasInput = stereo && readings.available && readings.discreteChannels == 0;
        if (! stereo || ! settings.headphones)
        {
            if (hasInput)
            {
                drawSpeakerLevels (g, rows.removeFromBottom (100), false);
                rows.removeFromBottom (14);
            }
            else drawSpeakerLevels (g, rows, false);
        }
        if (hasInput) drawSpeakerLevels (g, rows, true);
    }
    else if (virtualPair())
    {
        auto rows = guide.withTrimmedLeft (10);
        rows = rows.withSizeKeepingCentre (rows.getWidth(), 90);
        const auto& edits = settings.map (OutputLayout::stereo, true).slots;
        const bool moved = edits[0].moved || edits[1].moved;
        label (moved ? juce::String ("Custom angles") : juce::String (settings.speakerAngle * 2, 1) + juce::String::fromUTF8 ("° apart"),
               rows.removeFromTop (32), style.title, style.bed);
        const auto positions = Spatial::sources (settings, {});
        for (size_t i = 0; i < positions.size(); ++i)
        {
            const auto side = edits[i].position (positions[i]);
            const auto channel = edits[i].input (static_cast<int> (i));
            auto row = rows.removeFromTop (26);
            label (i == 0 ? "Left" : "Right", row.removeFromLeft (42), style.font, style.ink);
            label (channel < 0 ? "Muted" : channel == 0 ? "L input" : "R input",
                   row.removeFromRight (58), style.font, channel < 0 ? style.bass : style.muted, juce::Justification::centredRight);
            label (formatAzimuth (side.azimuth), row, style.gain, style.ink, juce::Justification::centred);
        }
    }
    else if (stereoSource)
    {
        auto rows = guide;
        for (size_t i = 0; i < outputPorts.size(); ++i)
        {
            auto row = rows.removeFromTop (34);
            label (i == 0 ? "L" : "R", row.removeFromLeft (24), style.heading, i == 0 ? style.height : style.bed);
            label (i == 0 ? "Left" : "Right", row.removeFromLeft (55), style.font, style.ink);
            label (outputPorts[i].isEmpty() ? juce::String ("Unavailable") : outputPorts[i],
                   row, style.font, style.muted, juce::Justification::centredRight);
        }
        rows.removeFromTop (12);
        label ("Spatial processing is off.", rows.removeFromTop (24), style.font, style.muted);
    }
    else if (automatic.isVisible())
    {
        label (automatic.getToggleState() ? "Use object positions when available."
             : speakers.getToggleState() ? "Render the mix through virtual speakers."
                                          : "Follow the recorded object positions.", guide, style.font, style.muted);
    }

    if (recenter.isVisible())
    {
        rule (listenerHeader);
        label ("Listener", listenerHeader, style.heading, style.ink);
    }
    const bool issue = pose.state == TrackingState::denied || pose.state == TrackingState::hidDenied || pose.state == TrackingState::failed
                    || pose.state == TrackingState::unavailable;
    g.setFont (style.font);
    g.setColour (drawing() || pose.live() ? style.bed : issue ? style.bass : style.muted);
    g.drawFittedText (getDescription(), footer, juce::Justification::centred, 1);
}
