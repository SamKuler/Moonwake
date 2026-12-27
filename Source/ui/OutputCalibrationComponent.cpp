#include "OutputCalibrationComponent.h"
#include "i18n/NumberFormat.h"
#include "i18n/TranslationManager.h"
#include "OutputLayoutMenu.h"
#include "EqControls.h"
#include "JuceSkinAdapter.h"

#include <cmath>

namespace
{
std::optional<double> numberInRange (const juce::String& text, double minimum, double maximum)
{
    // An edited decimal may have been entered before a language switch.
    const auto value = I18n::parseNumber (text, true);
    if (! value || *value < minimum || *value > maximum) return std::nullopt;
    return value;
}

// A locale switch does not invalidate an unchanged rounded display. Keep the
// original precision when another control in the same group is submitted.
bool isRenderedValue (const juce::TextEditor& editor, double value, int places)
{
    return editor.getText().replaceCharacter (',', '.') == juce::String (value, places);
}
}

OutputCalibrationComponent::OutputCalibrationComponent()
{
    viewport.setViewedComponent (&content, false);
    viewport.setScrollBarsShown (true, false);
    addAndMakeVisible (viewport);
    for (auto* label : { &channelLabel, &trimLabel, &delayLabel, &signalLabel, &levelLabel,
                         &frequencyLabel, &status, &eqBandLabel, &eqFrequencyLabel, &eqGainLabel, &eqQLabel })
    {
        label->setInterceptsMouseClicks (false, false);
        content.addAndMakeVisible (label);
    }
    eqQLabel.setText ("Q", juce::dontSendNotification);
    eqResponse.applySkin (*this, SkinRenderTarget::outputCalibration, "calibration.eqResponse");
    content.addAndMakeVisible (eqResponse);
    for (auto* dial : { &trimDial, &delayDial, &freqDial, &gainDial, &qDial })
        content.addAndMakeVisible (dial);
    eqResponse.onSelect = [this] (int band)
    {
        eqBand.setSelectedItemIndex (band, juce::sendNotificationSync);
        eqResponse.setSelectedBand (selectedEqBand);
    };
    eqResponse.onEdit = [this] (const OutputEqualizer& eq)
    {
        if (applyEqualizer (eq)) refreshEqBand (eq);
        else eqResponse.setEqualizer (selectedEqualizer(), sampleRate);
    };
    const auto bindDial = [this] (ConsoleKnob& dial, juce::TextEditor& editor, int places, bool isEq)
    {
        dial.onChange = [this, &editor, places, isEq] (double value)
        {
            editor.setText (I18n::decimal (value, places), false);
            const auto accepted = isEq ? commitEqualizer() : commitCalibration();
            if (! accepted) refreshChannel();
        };
    };
    bindDial (trimDial, trim, 1, false);
    bindDial (delayDial, delay, 2, false);
    bindDial (freqDial, eqFrequency, 2, true);
    gainDial.onChange = [this] (double value)
    {
        const auto band = selectedEqualizer().bands[static_cast<size_t> (selectedEqBand)];
        eqGain.setText (band.usesGain() ? I18n::decimal (value, 2) : juce::String (EqControls::slopeAt (value)), false);
        if (!commitEqualizer()) refreshChannel();
    };
    bindDial (qDial, eqQ, 3, true);
    int focus = 1;
    for (auto* control : std::array<juce::Component*, 21> {
        &channel, &trimDial, &trim, &delayDial, &delay, &polarity,
        &eqResponse, &eqBypass, &eqBand, &eqType, &eqBandBypass,
        &freqDial, &eqFrequency, &gainDial, &eqGain, &qDial, &eqQ,
        &signalKind, &level, &frequency, &startStop })
    {
        control->setExplicitFocusOrder (focus++);
        if (control->getParentComponent() == nullptr) content.addAndMakeVisible (control);
    }
    polarity.setClickingTogglesState (true);
    for (int i = 1; i <= static_cast<int> (OutputEqualizer{}.bands.size()); ++i)
        eqBand.addItem (I18n::tr ("studio.band") + juce::String (i), i);
    eqBand.setSelectedItemIndex (selectedEqBand, juce::dontSendNotification);
    for (auto* button : { &eqBypass, &eqBandBypass })
    {
        button->setClickingTogglesState (true);
        button->onClick = [this, button] { toggleEqualizerBypass (*button); };
    }
    signalKind.addItem (I18n::tr ("studio.pinkNoise"), 1);
    signalKind.addItem (I18n::tr ("studio.sineTone"), 2);
    signalKind.setSelectedId (1, juce::dontSendNotification);
    level.setText ("-30", false);
    frequency.setText ("1000", false);
    channel.onChange = [this] { if (! refreshing) selectChannel(); };
    for (auto* editor : { &trim, &delay })
    {
        editor->onReturnKey = [this] { commitCalibration(); };
        editor->onFocusLost = [this, editor]
        {
            if (! refreshing && ! editor->hasKeyboardFocus (true)) commitCalibration();
        };
        editor->onEscapeKey = [this] { escapeEditing(); };
    }
    for (auto* editor : { &level, &frequency })
    {
        editor->onReturnKey = [this] { commitTestParameters(); };
        editor->onFocusLost = [this, editor]
        {
            if (! refreshing && ! editor->hasKeyboardFocus (true)) commitTestParameters();
        };
        editor->onEscapeKey = [this] { escapeEditing(); };
    }
    for (auto* editor : { &eqFrequency, &eqGain, &eqQ })
    {
        editor->onReturnKey = [this] { commitEqualizer(); };
        editor->onFocusLost = [this, editor]
        {
            if (! refreshing && ! editor->hasKeyboardFocus (true)) commitEqualizer();
        };
        editor->onEscapeKey = [this] { escapeEditing(); };
    }
    polarity.onClick = [this] { commitCalibration(); };
    eqBand.onChange = [this] { if (! refreshing) selectEqBand(); };
    eqType.onClick = [this] { showEqTypeMenu(); };
    signalKind.onChange = [this] { if (! refreshing) commitTestParameters(); };
    startStop.onClick = [this] { toggleTest(); };
    refreshChannel();
    I18n::bind (*this, [this]
    {
        channelLabel.setText (I18n::tr ("studio.physicalSpeakerPostMasterRoomAcousticsDelay"), juce::dontSendNotification);
        trimLabel.setText (I18n::tr ("studio.trimDb"), juce::dontSendNotification);
        delayLabel.setText (I18n::tr ("studio.delayMs"), juce::dontSendNotification);
        signalLabel.setText (I18n::tr ("studio.testSignal"), juce::dontSendNotification);
        levelLabel.setText (I18n::tr ("studio.levelDbfs"), juce::dontSendNotification);
        frequencyLabel.setText (I18n::tr ("studio.toneHz"), juce::dontSendNotification);
        eqBandLabel.setText (I18n::tr ("studio.parametricEq"), juce::dontSendNotification);
        eqFrequencyLabel.setText (I18n::tr ("studio.freqHz"), juce::dontSendNotification);
        viewport.setName (I18n::tr ("studio.calibration"));
        channel.setTitle (I18n::tr ("studio.calibrationSpeaker"));
        channel.setTextWhenNoChoicesAvailable (I18n::tr ("studio.noOutputSpeakers"));
        trim.setTitle (I18n::tr ("studio.speakerTrimInDecibels"));
        trim.setTooltip (I18n::tr ("studio.24To12Db"));
        delay.setTitle (I18n::tr ("studio.speakerDelayInMilliseconds"));
        delay.setTooltip (I18n::tr ("studio.0To200Ms"));
        polarity.setTitle (I18n::tr ("studio.speakerPolarity"));
        polarity.setTooltip (I18n::tr ("studio.invertTheSelectedSpeakerSPolarity"));
        eqBand.setTitle (I18n::tr ("studio.equalizerBand"));
        eqType.setTitle (I18n::tr ("studio.equalizerBandFilterType"));
        eqBandBypass.setTitle (I18n::tr ("studio.bypassSelectedEqualizerBand"));
        eqFrequency.setTitle (I18n::tr ("studio.equalizerFrequencyInHertz"));
        eqFrequency.setTooltip (I18n::tr ("studio.20To20000Hz"));
        refreshGainLabels (gainDial.slider().getInterval() > 0);
        eqQ.setTitle (I18n::tr ("studio.equalizerQ"));
        eqQ.setTooltip (I18n::tr ("studio.01To10"));
        signalKind.setTitle (I18n::tr ("studio.calibrationTestSignal"));
        level.setTitle (I18n::tr ("studio.testSignalLevelInDbfs"));
        level.setTooltip (I18n::tr ("studio.60To12Dbfs"));
        frequency.setTitle (I18n::tr ("studio.sineFrequencyInHertz"));
        startStop.setTitle (I18n::tr ("studio.startOrStopCalibrationTestSignal"));
        const int speakerId = channel.getSelectedId();
        for (int i = 0; i < channels.size(); ++i)
            channel.changeItemText (i + 1, localisedSpeakerName (channels.getTypeOfChannel (i)));
        channel.setSelectedId (speakerId, juce::dontSendNotification);
        const int band = eqBand.getSelectedId();
        for (int i = 1; i <= eqBand.getNumItems(); ++i)
            eqBand.changeItemText (i, I18n::tr ("studio.band") + juce::String (i));
        eqBand.setSelectedId (band, juce::dontSendNotification);
        const int signal = signalKind.getSelectedId();
        signalKind.changeItemText (1, I18n::tr ("studio.pinkNoise"));
        signalKind.changeItemText (2, I18n::tr ("studio.sineTone"));
        signalKind.setSelectedId (signal, juce::dontSendNotification);
        polarity.setButtonText (polarity.getToggleState() ? I18n::tr ("studio.polarityInverted") : I18n::tr ("studio.polarityNormal"));
        const auto eq = selectedEqualizer();
        const auto& selectedBand = eq.bands[static_cast<size_t> (selectedEqBand)];
        const auto speaker = selectedCalibration();
        const auto relabel = [] (juce::TextEditor& editor, double number, int places)
        {
            if (! editor.hasKeyboardFocus (true) && isRenderedValue (editor, number, places))
                editor.setText (I18n::decimal (number, places), false);
        };
        relabel (trim, speaker.trimDb, 1);
        relabel (delay, speaker.delayMs, 2);
        relabel (level, acceptedLevelDbFS, 1);
        relabel (eqFrequency, selectedBand.frequencyHz, 2);
        if (selectedBand.usesGain()) relabel (eqGain, selectedBand.gainDb, 2);
        relabel (eqQ, selectedBand.q, 3);
        refreshEqBypass (eq);
        updateEqTypeButton (selectedBand.type);
        refreshCalibrationTitles();
        refreshTestLabels();
        resized();
    });
}

OutputCalibrationComponent::~OutputCalibrationComponent()
{
    refreshing = true;
    for (auto* editor : { &trim, &delay, &level, &frequency, &eqFrequency, &eqGain, &eqQ })
    {
        editor->onReturnKey = {}; editor->onFocusLost = {}; editor->onEscapeKey = {};
    }
    viewport.setViewedComponent (nullptr, false);
}

juce::AudioChannelSet::ChannelType OutputCalibrationComponent::selectedChannel() const
{
    if (headphoneEq) return juce::AudioChannelSet::unknown;
    const auto index = channel.getSelectedItemIndex();
    return index >= 0 && index < channels.size() ? channels.getTypeOfChannel (index) : juce::AudioChannelSet::unknown;
}

void OutputCalibrationComponent::refreshGainLabels (bool slope)
{
    gainDial.setTitle (slope ? I18n::tr ("studio.bandSlope") : I18n::tr ("studio.bandGain"));
    gainDial.slider().setTitle (gainDial.getTitle());
    eqGainLabel.setText (slope ? I18n::tr ("studio.slopeDb") : I18n::tr ("studio.gainDb"), juce::dontSendNotification);
    eqGain.setTitle (slope ? I18n::tr ("studio.slopeTitle") : I18n::tr ("studio.equalizerGainInDecibels"));
    eqGain.setTooltip (slope ? I18n::tr ("studio.slopeValues") : I18n::tr ("studio.18To18Db"));
    gainDial.setHelp (eqGain.getTooltip());
}

void OutputCalibrationComponent::refreshCalibrationTitles()
{
    const bool headphones = headphoneEq.has_value();
    setTitle (headphones ? I18n::tr ("studio.headphoneEq") : I18n::tr ("studio.roomCalibration"));
    eqResponse.setTitle (headphones ? I18n::tr ("studio.headphoneEqResponse") : I18n::tr ("studio.speakerEqResponse"));
    eqBypass.setTitle (headphones ? I18n::tr ("studio.bypassHeadphoneEqualizer") : I18n::tr ("studio.bypassSpeakerEqualizer"));
    eqBypass.setTooltip (headphones ? I18n::tr ("studio.toggleEqBypassForBothEars") : I18n::tr ("studio.toggleEqBypassForTheSelectedSpeaker"));
}

void OutputCalibrationComponent::updateCalibrationMode()
{
    refreshCalibrationTitles();
    const bool headphones = headphoneEq.has_value();
    for (auto* control : std::array<juce::Component*, 16> {
             &channelLabel, &channel, &trimLabel, &trimDial, &trim, &delayLabel, &delayDial, &delay, &polarity,
             &signalLabel, &signalKind, &levelLabel, &level, &frequencyLabel, &frequency, &startStop })
        control->setVisible (! headphones);
    resized();
    viewport.setViewPosition (0, 0);
}

void OutputCalibrationComponent::setHeadphoneState (const OutputEqualizer& next, double outputSampleRate)
{
    const juce::ScopedValueSetter<bool> guard (refreshing, true);
    const auto modeChanged = ! headphoneEq;
    const auto rateChanged = ! juce::exactlyEqual (sampleRate, outputSampleRate);
    sampleRate = outputSampleRate;
    if (headphoneEq != next)
    {
        headphoneEq = next;
        testSignal = {};
        if (modeChanged) updateCalibrationMode();
        refreshChannel();
        refreshTest();
    }
    else if (rateChanged) eqResponse.setEqualizer (next, sampleRate);
}

void OutputCalibrationComponent::setState (OutputLayout layout, const std::vector<OutputChannelCalibration>& next,
                                           CalibrationTestSignal signal, double outputSampleRate)
{
    const juce::ScopedValueSetter<bool> guard (refreshing, true);
    const bool modeChanged = headphoneEq.has_value();
    if (modeChanged)
    {
        headphoneEq.reset();
        updateCalibrationMode();
    }
    const auto nextChannels = toAudioChannelSet (layout);
    const auto previousChannel = selectedChannel();
    const auto changed = nextChannels != channels;
    const auto calibrationChanged = settings != next;
    const auto rateChanged = ! juce::exactlyEqual (sampleRate, outputSampleRate);
    sampleRate = outputSampleRate;
    settings = next;
    if (changed)
    {
        channels = nextChannels;
        channel.clear (juce::dontSendNotification);
        int selection = 1;
        for (int index = 0; index < channels.size(); ++index)
        {
            const auto speaker = channels.getTypeOfChannel (index);
            channel.addItem (localisedSpeakerName (speaker), index + 1);
            if (speaker == previousChannel) selection = index + 1;
        }
        channel.setSelectedId (channels.isDisabled() ? 0 : selection, juce::dontSendNotification);
    }
    const auto testChanged = signal.kind != testSignal.kind || signal.channel != testSignal.channel
        || ! juce::exactlyEqual (signal.levelDbFS, testSignal.levelDbFS)
        || ! juce::exactlyEqual (signal.frequencyHz, testSignal.frequencyHz);
    testSignal = signal;
    if (modeChanged || changed || calibrationChanged) refreshChannel();
    else if (rateChanged) eqResponse.setEqualizer (selectedCalibration().equalizer, sampleRate);
    if (signal.kind != CalibrationTestSignal::Kind::off && testChanged)
    {
        const auto levelUnchanged = isRenderedValue (level, acceptedLevelDbFS, 1)
            || numberInRange (level.getText(), acceptedLevelDbFS, acceptedLevelDbFS).has_value();
        const auto frequencyUnchanged = frequency.getText() == juce::String (acceptedFrequencyHz, 0)
            || numberInRange (frequency.getText(), acceptedFrequencyHz, acceptedFrequencyHz).has_value();
        acceptedSignalKind = signal.kind;
        acceptedLevelDbFS = signal.levelDbFS;
        acceptedFrequencyHz = signal.frequencyHz;
        signalKind.setSelectedId (signal.kind == CalibrationTestSignal::Kind::pinkNoise ? 1 : 2, juce::dontSendNotification);
        if (levelUnchanged) level.setText (I18n::decimal (signal.levelDbFS, 1), false);
        if (frequencyUnchanged) frequency.setText (juce::String (signal.frequencyHz, 0), false);
    }
    if (modeChanged || rateChanged)
    {
        const auto maximum = CalibrationTestSignal::maximumFrequencyHz (sampleRate);
        // A disabled tone field must not block pink noise after a device change.
        if (signal.kind == CalibrationTestSignal::Kind::off && acceptedSignalKind == CalibrationTestSignal::Kind::pinkNoise
            && acceptedFrequencyHz > maximum && frequency.getText() == juce::String (acceptedFrequencyHz, 0))
        {
            acceptedFrequencyHz = juce::jmin (1000.0, maximum);
            frequency.setText (juce::String (acceptedFrequencyHz, 0), false);
        }
        if (validationErrorId != nullptr && juce::String (validationErrorId) == "studio.frequencyEnter20To20000Hz"
            && numberInRange (frequency.getText(), 20.0, maximum))
            validationErrorId = nullptr;
    }
    if (modeChanged || testChanged || changed) refreshTest();
    else if (rateChanged) refreshTestLabels();
}

bool OutputCalibrationComponent::selectSpeaker (juce::AudioChannelSet::ChannelType speaker)
{
    if (headphoneEq) return false;
    const auto index = channels.getChannelIndexForType (speaker);
    if (index < 0) return false;
    if (selectedChannel() == speaker) return true;

    const auto previous = channel.getSelectedId();
    channel.setSelectedItemIndex (index, juce::dontSendNotification);
    if (selectChannel()) return true;

    channel.setSelectedId (previous, juce::dontSendNotification);
    return false;
}

bool OutputCalibrationComponent::selectChannel()
{
    if (testSignal.kind != CalibrationTestSignal::Kind::off)
    {
        auto stopped = testSignal;
        stopped.kind = CalibrationTestSignal::Kind::off;
        if (! sendTest (stopped)) return false;
    }
    const auto lfe = selectedChannel() == juce::AudioChannelSet::LFE || selectedChannel() == juce::AudioChannelSet::LFE2;
    acceptedSignalKind = lfe ? CalibrationTestSignal::Kind::sine : CalibrationTestSignal::Kind::pinkNoise;
    signalKind.setSelectedId (lfe ? 2 : 1, juce::dontSendNotification);
    acceptedFrequencyHz = lfe ? 60.0 : 1000.0;
    frequency.setText (juce::String (acceptedFrequencyHz, 0), false);
    refreshChannel();
    refreshTest();
    if (onSpeakerChanged) onSpeakerChanged (selectedChannel());
    return true;
}

void OutputCalibrationComponent::discardEdits()
{
    const juce::ScopedValueSetter<bool> guard (refreshing, true);
    refreshChannel();
    signalKind.setSelectedId (acceptedSignalKind == CalibrationTestSignal::Kind::pinkNoise ? 1 : 2, juce::dontSendNotification);
    level.setText (I18n::decimal (acceptedLevelDbFS, 1), false);
    frequency.setText (juce::String (acceptedFrequencyHz, 0), false);
    refreshTest();
}

void OutputCalibrationComponent::escapeEditing()
{
    if (testSignal.kind != CalibrationTestSignal::Kind::off)
    {
        auto stopped = testSignal;
        stopped.kind = CalibrationTestSignal::Kind::off;
        if (! sendTest (stopped)) return;
    }
    discardEdits();
}

OutputChannelCalibration OutputCalibrationComponent::selectedCalibration() const
{
    const auto speaker = selectedChannel();
    const auto found = std::find_if (settings.begin(), settings.end(), [speaker] (const auto& value)
        { return value.channel == speaker; });
    return found == settings.end() ? OutputChannelCalibration { speaker } : *found;
}

bool OutputCalibrationComponent::hasActiveProcessing (juce::AudioChannelSet::ChannelType speaker) const
{
    const auto found = std::find_if (settings.begin(), settings.end(), [speaker] (const auto& value)
        { return value.channel == speaker; });
    if (found == settings.end()) return false;
    const auto& value = *found;
    if (std::abs (value.trimDb) >= 0.05f || value.delayMs >= 0.005 || value.inverted) return true;
    return !value.equalizer.bypassed && std::ranges::any_of (value.equalizer.bands, &OutputEqBand::isActive);
}

void OutputCalibrationComponent::refreshChannel()
{
    const auto value = selectedCalibration();
    trimDial.setValue (value.trimDb);
    delayDial.setValue (value.delayMs);
    trim.setText (I18n::decimal (value.trimDb, 1), false);
    delay.setText (I18n::decimal (value.delayMs, 2), false);
    polarity.setToggleState (value.inverted, juce::dontSendNotification);
    polarity.setButtonText (value.inverted ? I18n::tr ("studio.polarityInverted") : I18n::tr ("studio.polarityNormal"));
    const auto eq = headphoneEq.value_or (value.equalizer);
    refreshEqBand (eq);
    eqResponse.cancelGesture();
    eqResponse.setSelectedBand (selectedEqBand);
    eqResponse.setEqualizer (eq, sampleRate);
    const bool available = headphoneEq || value.channel != juce::AudioChannelSet::unknown;
    for (auto* control : std::array<juce::Component*, 11> {
        &trim, &delay, &polarity, &eqBand, &eqType, &eqBandBypass, &eqBypass, &eqFrequency,
        &signalKind, &level, &startStop })
        control->setEnabled (available);
    for (auto* dial : { &trimDial, &delayDial, &freqDial })
        dial->setEnabled (available);
    eqResponse.setEnabled (available);
}

void OutputCalibrationComponent::refreshEqBand (const OutputEqualizer& equalizer)
{
    const auto& band = equalizer.bands[static_cast<size_t> (selectedEqBand)];
    updateEqTypeButton (band.type);
    refreshEqBypass (equalizer);
    const bool available = headphoneEq || selectedChannel() != juce::AudioChannelSet::unknown;
    const auto slope = !band.usesGain();
    auto& dial = gainDial.slider();
    if (slope != (dial.getInterval() > 0))
    {
        if (slope) EqControls::configureSlope (dial);
        else
        {
            dial.textFromValueFunction = {};
            ConsoleKnob::configureInput (dial, "dB");
            dial.setRange (minimumOutputEqGainDb, maximumOutputEqGainDb, 0);
            dial.setDoubleClickReturnValue (true, 0);
        }
        refreshGainLabels (slope);
    }
    gainDial.setEnabled (available);
    eqGain.setEnabled (available);
    eqGainLabel.setEnabled (available);
    eqQ.setEnabled (available && band.usesQ());
    eqQLabel.setEnabled (eqQ.isEnabled());
    qDial.setEnabled (eqQ.isEnabled());
    freqDial.setValue (band.frequencyHz);
    gainDial.setValue (slope ? EqControls::slopeIndex (band.slopeDbPerOctave) : band.gainDb);
    qDial.setValue (band.q);
    for (auto* knob : { &freqDial, &gainDial, &qDial }) knob->setAccent (eqResponse.bandColour (selectedEqBand));
    eqFrequency.setText (I18n::decimal (band.frequencyHz, 2), false);
    eqGain.setText (slope ? juce::String (band.slopeDbPerOctave) : I18n::decimal (band.gainDb, 2), false);
    eqQ.setText (I18n::decimal (band.q, 3), false);
}

void OutputCalibrationComponent::refreshEqBypass (const OutputEqualizer& equalizer)
{
    const auto& band = equalizer.bands[static_cast<size_t> (selectedEqBand)];
    EqControls::setPower (eqBypass, !equalizer.bypassed);
    EqControls::setPower (eqBandBypass, !band.bypassed);
    eqBandBypass.setTooltip ((band.bypassed ? I18n::tr ("studio.enableBand") : I18n::tr ("studio.bypassBand")) + juce::String (selectedEqBand + 1));
}

void OutputCalibrationComponent::updateEqTypeButton (OutputEqType type)
{
    const auto name = EqControls::typeName (type);
    const auto label = eqType.getWidth() >= 100 ? name : EqControls::abbreviation (type);
    eqType.setButtonText (label);
    JuceSkinAdapter::setButtonMark (eqType, eqType.getWidth() >= 58 ? JuceSkinAdapter::ButtonMark::menu
                                                                    : JuceSkinAdapter::ButtonMark::none);
    eqType.setTooltip (I18n::tr ("studio.changeFilterType") + name + ")");
}

void OutputCalibrationComponent::showEqTypeMenu()
{
    if (!commitEqualizer()) return;
    const auto index = static_cast<size_t> (selectedEqBand);
    EqControls::showTypeMenu (eqType, selectedEqualizer().bands[index].type,
        [safe = juce::Component::SafePointer<OutputCalibrationComponent> (this),
         speaker = selectedChannel(), index] (OutputEqType type)
        {
            if (!safe || safe->selectedChannel() != speaker || static_cast<size_t> (safe->selectedEqBand) != index)
                return;
            auto eq = safe->selectedEqualizer();
            eq.bands[index].type = type;
            if (!safe->applyEqualizer (eq)) return;
            safe->eqResponse.cancelGesture();
            safe->eqResponse.setEqualizer (eq, safe->sampleRate);
            safe->refreshEqBand (eq);
        });
}

void OutputCalibrationComponent::selectEqBand()
{
    const auto next = eqBand.getSelectedItemIndex();
    if (next < 0 || next == selectedEqBand) return;
    if (! commitEqualizer())
    {
        eqBand.setSelectedItemIndex (selectedEqBand, juce::dontSendNotification);
        return;
    }
    selectedEqBand = next;
    eqResponse.setSelectedBand (selectedEqBand);
    refreshEqBand (selectedEqualizer());
}

void OutputCalibrationComponent::showError (juce::String message, const char* validationId)
{
    backendError = std::move (message);
    validationErrorId = validationId;
    refreshTestLabels();
    SkinScrollViewport::revealInViewports (status);
}

bool OutputCalibrationComponent::commitCalibration()
{
    if (refreshing || selectedChannel() == juce::AudioChannelSet::unknown) return false;
    const auto trimValue = numberInRange (trim.getText(), minimumCalibrationTrimDb, maximumCalibrationTrimDb);
    const auto delayValue = numberInRange (delay.getText(), 0.0, maximumCalibrationDelayMs);
    if (! trimValue) { showError ({}, "studio.trimEnter24To12Db"); return false; }
    if (! delayValue) { showError ({}, "studio.delayEnter0To200Ms"); return false; }
    auto value = selectedCalibration();
    if (! isRenderedValue (trim, value.trimDb, 1)) value.trimDb = static_cast<float> (*trimValue);
    if (! isRenderedValue (delay, value.delayMs, 2)) value.delayMs = *delayValue;
    value.inverted = polarity.getToggleState();
    if (! applyCalibration (value)) return false;
    polarity.setButtonText (value.inverted ? I18n::tr ("studio.polarityInverted") : I18n::tr ("studio.polarityNormal"));
    trimDial.setValue (value.trimDb);
    delayDial.setValue (value.delayMs);
    refreshTest();
    return true;
}

bool OutputCalibrationComponent::commitEqualizer()
{
    if (refreshing || (! headphoneEq && selectedChannel() == juce::AudioChannelSet::unknown)) return false;
    auto eq = selectedEqualizer();
    auto& band = eq.bands[static_cast<size_t> (selectedEqBand)];
    const auto hz = numberInRange (eqFrequency.getText(), minimumOutputEqFrequencyHz, maximumOutputEqFrequencyHz);
    const auto q = numberInRange (eqQ.getText(), minimumOutputEqQ, maximumOutputEqQ);
    if (! hz) { showError ({}, "studio.eqFrequencyEnter20To20000Hz"); return false; }
    if (! q) { showError ({}, "studio.eqQEnter01To10"); return false; }

    if (!band.usesGain())
    {
        const auto index = EqControls::parseSlope (eqGain.getText());
        if (! index) { showError ({}, "studio.slopeError"); return false; }
        band.slopeDbPerOctave = EqControls::slopeAt (*index);
    }
    else if (! isRenderedValue (eqGain, band.gainDb, 2))
    {
        const auto gain = numberInRange (eqGain.getText(), minimumOutputEqGainDb, maximumOutputEqGainDb);
        if (! gain) { showError ({}, "studio.eqGainEnter18To18Db"); return false; }
        band.gainDb = *gain;
    }
    if (! isRenderedValue (eqFrequency, band.frequencyHz, 2)) band.frequencyHz = *hz;
    if (band.usesQ() && ! isRenderedValue (eqQ, band.q, 3)) band.q = *q;
    if (! applyEqualizer (eq)) return false;
    eqResponse.setEqualizer (eq, sampleRate);
    freqDial.setValue (band.frequencyHz);
    if (band.usesGain()) gainDial.setValue (band.gainDb);
    else refreshEqBand (eq);
    qDial.setValue (band.q);
    refreshTest();
    return true;
}

void OutputCalibrationComponent::toggleEqualizerBypass (juce::TextButton& button)
{
    auto eq = selectedEqualizer();
    auto& bypassed = &button == &eqBypass ? eq.bypassed : eq.bands[static_cast<size_t> (selectedEqBand)].bypassed;
    bypassed = button.getToggleState();
    if (applyEqualizer (eq))
    {
        eqResponse.setEqualizer (eq, sampleRate);
        refreshTest();
    }
    else eq = selectedEqualizer();
    refreshEqBypass (eq);
}

OutputEqualizer OutputCalibrationComponent::selectedEqualizer() const
{
    return headphoneEq ? *headphoneEq : selectedCalibration().equalizer;
}

bool OutputCalibrationComponent::applyEqualizer (const OutputEqualizer& eq)
{
    if (! headphoneEq)
    {
        auto value = selectedCalibration();
        value.equalizer = eq;
        return applyCalibration (value);
    }
    if (*headphoneEq != eq && onHeadphoneChange)
    {
        const auto result = onHeadphoneChange (eq);
        if (result.failed()) { showError (result.getErrorMessage()); return false; }
    }
    headphoneEq = eq;
    return true;
}

bool OutputCalibrationComponent::applyCalibration (const OutputChannelCalibration& value)
{
    auto found = std::find_if (settings.begin(), settings.end(), [&] (const auto& entry) { return entry.channel == value.channel; });
    const auto changed = found == settings.end() || *found != value;
    if (changed && onChange)
    {
        const auto result = onChange (value);
        if (result.failed()) { showError (result.getErrorMessage()); return false; }
    }
    found = std::find_if (settings.begin(), settings.end(), [&] (const auto& entry) { return entry.channel == value.channel; });
    if (found != settings.end()) *found = value; else settings.push_back (value);
    return true;
}

bool OutputCalibrationComponent::commitTestParameters (bool starting)
{
    const auto levelValue = numberInRange (level.getText(), -60.0, -12.0);
    const auto frequencyValue = numberInRange (frequency.getText(), 20.0, CalibrationTestSignal::maximumFrequencyHz (sampleRate));
    const auto requestedKind = signalKind.getSelectedId() == 1 ? CalibrationTestSignal::Kind::pinkNoise : CalibrationTestSignal::Kind::sine;
    const auto active = starting || testSignal.kind != CalibrationTestSignal::Kind::off;
    auto proposed = testSignal;
    auto result = juce::Result::ok();
    const char* validationId = ! levelValue ? "studio.levelEnter60To12Dbfs"
                             : ! frequencyValue ? "studio.frequencyEnter20To20000Hz" : nullptr;
    if (validationId == nullptr)
    {
        proposed.levelDbFS = isRenderedValue (level, acceptedLevelDbFS, 1)
            ? acceptedLevelDbFS : static_cast<float> (*levelValue);
        proposed.frequencyHz = frequency.getText() == juce::String (acceptedFrequencyHz, 0)
            ? acceptedFrequencyHz : *frequencyValue;
        if (active)
        {
            proposed.kind = requestedKind;
            if (starting) proposed.channel = selectedChannel();
            result = onTestChange ? onTestChange (proposed, starting) : juce::Result::fail (I18n::tr ("studio.testSignalIsUnavailable"));
        }
    }
    if (validationId != nullptr || result.failed())
    {
        signalKind.setSelectedId (acceptedSignalKind == CalibrationTestSignal::Kind::pinkNoise ? 1 : 2, juce::dontSendNotification);
        showError (result.getErrorMessage(), validationId);
        return false;
    }
    if (active) testSignal = proposed;
    acceptedSignalKind = active && proposed.kind != CalibrationTestSignal::Kind::off ? proposed.kind : requestedKind;
    acceptedLevelDbFS = proposed.levelDbFS;
    acceptedFrequencyHz = proposed.frequencyHz;
    signalKind.setSelectedId (acceptedSignalKind == CalibrationTestSignal::Kind::pinkNoise ? 1 : 2, juce::dontSendNotification);
    level.setText (I18n::decimal (acceptedLevelDbFS, 1), false);
    frequency.setText (juce::String (acceptedFrequencyHz, 0), false);
    refreshTest();
    return true;
}

bool OutputCalibrationComponent::sendTest (CalibrationTestSignal proposed)
{
    const auto result = onTestChange ? onTestChange (proposed, false) : juce::Result::fail (I18n::tr ("studio.testSignalIsUnavailable"));
    if (result.failed()) { showError (result.getErrorMessage()); return false; }
    testSignal = proposed;
    refreshTest();
    return true;
}

void OutputCalibrationComponent::toggleTest()
{
    if (testSignal.kind != CalibrationTestSignal::Kind::off)
    {
        auto proposed = testSignal;
        proposed.kind = CalibrationTestSignal::Kind::off;
        sendTest (proposed);
    }
    else if (commitCalibration() && commitEqualizer()) commitTestParameters (true);
}

void OutputCalibrationComponent::refreshTest()
{
    validationErrorId = nullptr;
    backendError.clear();
    refreshTestLabels();
}

void OutputCalibrationComponent::refreshTestLabels()
{
    const auto limit = juce::String (std::floor (CalibrationTestSignal::maximumFrequencyHz (sampleRate)), 0);
    frequency.setTooltip (I18n::format ("studio.20To20000HzLfeStartsAt", {{ "max", limit }}));
    const auto active = testSignal.kind != CalibrationTestSignal::Kind::off;
    startStop.setButtonText (active ? I18n::tr ("studio.stopTest") : I18n::tr ("studio.startTest"));
    frequency.setEnabled (selectedChannel() != juce::AudioChannelSet::unknown && signalKind.getSelectedId() == 2);
    if (validationErrorId != nullptr || backendError.isNotEmpty())
    {
        status.setText (validationErrorId != nullptr ? I18n::format (validationErrorId, {{ "max", limit }})
                                                     : I18n::diagnostic (backendError), juce::dontSendNotification);
        status.setTooltip (status.getText());
        status.setTitle (I18n::tr ("studio.calibrationError") + status.getText());
        return;
    }
    const auto speaker = active ? testSignal.channel : selectedChannel();
    status.setText (headphoneEq ? I18n::tr ("studio.linkedLRSavedPerDevice")
        : speaker == juce::AudioChannelSet::unknown ? I18n::tr ("studio.noOutputSpeakerAvailable")
        : (active ? I18n::tr ("studio.testing") : I18n::tr ("studio.ready")) + localisedSpeakerName (speaker), juce::dontSendNotification);
    status.setTitle (status.getText());
    status.setTooltip (status.getText());
}

void OutputCalibrationComponent::resized()
{
    viewport.setBounds (getLocalBounds());
    if (getLocalBounds().isEmpty()) return;
    auto* adapter = dynamic_cast<JuceSkinAdapter*> (&getLookAndFeel());
    if (adapter == nullptr) return;
    SkinRenderContext context;
    context.bounds = getLocalBounds().toFloat();
    const auto resolve = [&]
    {
        auto row = adapter->rowLayoutFor (*this, SkinRenderTarget::outputCalibration, context);
        if (row && headphoneEq)
        {
            // Keep each skin's band controls and response graph together without the speaker rows.
            juce::Rectangle<float> eq;
            for (const auto& [name, area] : row->slots)
                if (name.startsWith ("calibration.eq")) eq = eq.getUnion (area);
            for (auto& [name, area] : row->slots)
                if (name.startsWith ("calibration.eq")) area.translate (0, -eq.getY());
            auto& footer = row->slots["calibration.status"];
            footer.setY (eq.getHeight() + row->rowGap);
            row->rowHeight = footer.getBottom();
        }
        return row;
    };
    auto layout = resolve();
    if (! layout) return;
    auto width = getWidth();
    if (juce::roundToInt (layout->rowHeight) > getHeight())
    {
        width = juce::jmax (0, width - viewport.getScrollBarThickness());
        context.bounds.setWidth (static_cast<float> (width));
        layout = resolve();
        if (! layout) return;
    }
    content.setSize (width, juce::roundToInt (layout->rowHeight));
    constexpr auto target = SkinRenderTarget::outputCalibration;
    std::map<juce::String, juce::Rectangle<int>> frames;
    for (const auto& [slot, area] : layout->slots)
        frames.emplace (slot, area.getSmallestIntegerContainer());

    // Older layouts share the heading and selector rows with these actions.
    if (! frames.contains ("calibration.eqMasterBypass"))
    {
        auto& label = frames["calibration.eqBandLabel"];
        auto heading = label;
        label = heading.removeFromLeft (juce::jlimit (0, 94, heading.getWidth() - 30));
        frames["calibration.eqMasterBypass"] = heading.removeFromLeft (30);
    }
    auto& selector = frames["calibration.eqBand"];
    if (! frames.contains ("calibration.eqType"))
    {
        auto& bypass = frames["calibration.eqBypass"];
        auto controls = bypass;
        if (selector.getY() == controls.getY() && selector.getRight() <= controls.getX())
        {
            controls.setLeft (selector.getX());
            const auto typeWidth = juce::jlimit (58, 114, controls.getWidth() / 2 - 24);
            selector = controls.removeFromLeft (juce::jmax (0, controls.getWidth() - typeWidth - 36));
            controls.removeFromLeft (4);
        }
        bypass = controls.removeFromRight (28);
        frames["calibration.eqType"] = controls.withTrimmedRight (4);
    }

    const auto neutral = adapter->colourTokenFor (*this, target, "colors.console.bevel",
                                                  findColour (juce::Label::textColourId).withMultipliedAlpha (0.6f));
    const auto accent = eqResponse.bandColour (selectedEqBand);
    struct DialPlacement { ConsoleKnob& dial; const char* slot; const char* field; };
    for (const auto& [dial, slot, field] : std::array<DialPlacement, 5> {{
        { trimDial, "calibration.trimDial", "calibration.trim" },
        { delayDial, "calibration.delayDial", "calibration.delay" },
        { freqDial, "calibration.eqFrequencyDial", "calibration.eqFrequency" },
        { gainDial, "calibration.eqGainDial", "calibration.eqGain" },
        { qDial, "calibration.eqQDial", "calibration.eqQ" }
    }})
    {
        const auto placed = frames.find (slot);
        juce::Rectangle<int> area;
        if (placed != frames.end())
            area = placed->second;
        else
        {
            auto& fieldArea = frames[field];
            auto& labelArea = frames[juce::String (field) + "Label"];
            const int diameter = juce::jmin (fieldArea.getHeight(), fieldArea.getWidth() - 62);
            if (diameter >= 20)
            {
                area = fieldArea.removeFromLeft (diameter);
                fieldArea.removeFromLeft (6);
            }
            else if (labelArea.getWidth() >= 60 && labelArea.getHeight() >= 16)
                area = labelArea.removeFromRight (juce::jmin (22, labelArea.getHeight()));
        }
        const bool acoustic = &dial == &trimDial || &dial == &delayDial;
        dial.setBounds (area);
        dial.setVisible (! area.isEmpty() && (! headphoneEq || ! acoustic));
        dial.applySkin (*this, target, adapter->hasSlotStyle (*this, target, slot) ? slot : "", {}, {}, placed != frames.end());
        dial.setAccent (acoustic ? neutral : accent);
    }

    struct Placement { juce::Component* control; const char* slot; const char* fallback = ""; };
    for (const auto& [control, slot, fallback] : std::array<Placement, 27> {{
        { &channelLabel, "calibration.channelLabel" }, { &channel, "calibration.channel" },
        { &trimLabel, "calibration.trimLabel" }, { &trim, "calibration.trim" },
        { &delayLabel, "calibration.delayLabel" }, { &delay, "calibration.delay" },
        { &polarity, "calibration.polarity" },
        { &eqBandLabel, "calibration.eqBandLabel" }, { &eqBand, "calibration.eqBand" },
        { &eqBandBypass, "calibration.eqBypass" },
        { &eqBypass, "calibration.eqMasterBypass", "calibration.eqBypass" },
        { &eqType, "calibration.eqType", "calibration.polarity" },
        { &eqFrequencyLabel, "calibration.eqFrequencyLabel" }, { &eqFrequency, "calibration.eqFrequency" },
        { &eqGainLabel, "calibration.eqGainLabel" }, { &eqGain, "calibration.eqGain" },
        { &eqQLabel, "calibration.eqQLabel" }, { &eqQ, "calibration.eqQ" },
        { &eqResponse, "calibration.eqResponse" },
        { &signalLabel, "calibration.signalLabel" },
        { &signalKind, "calibration.signal" }, { &levelLabel, "calibration.levelLabel" },
        { &level, "calibration.level" }, { &frequencyLabel, "calibration.frequencyLabel" },
        { &frequency, "calibration.frequency" }, { &startStop, "calibration.startStop" }, { &status, "calibration.status" }
    }})
    {
        adapter->applySlotStyle (*control, *this, target, slot, fallback);
        control->setBounds (frames[slot]);
    }
    // The model index can lag behind a queued ComboBox notification.
    const auto liveBand = eqBand.getSelectedId();
    for (int i = 1; i <= eqBand.getNumItems(); ++i)
        eqBand.changeItemText (i, (selector.getWidth() < 88 ? "#" : I18n::tr ("studio.band")) + juce::String (i));
    eqBand.setSelectedId (liveBand, juce::dontSendNotification);
    updateEqTypeButton (selectedEqualizer().bands[static_cast<size_t> (selectedEqBand)].type);
    for (auto* editor : { &trim, &delay, &level, &frequency, &eqFrequency, &eqGain, &eqQ })
        adapter->configureTextEditor (*editor);
}

void OutputCalibrationComponent::paint (juce::Graphics& graphics)
{
    if (auto* adapter = dynamic_cast<JuceSkinAdapter*> (&getLookAndFeel()))
        static_cast<void> (adapter->drawCustomComponent (graphics, *this, SkinRenderTarget::outputCalibration, {}));
}
