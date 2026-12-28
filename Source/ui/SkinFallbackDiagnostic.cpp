#include "i18n/TranslationManager.h"
#include "SkinFallbackDiagnostic.h"

SkinFallbackDiagnostic::SkinFallbackDiagnostic()
{
    messageLabel.setLookAndFeel (&fallbackLookAndFeel);
    messageLabel.setJustificationType (juce::Justification::centred);
    addAndMakeVisible (messageLabel);
}

SkinFallbackDiagnostic::~SkinFallbackDiagnostic()
{
    messageLabel.setLookAndFeel (nullptr);
}

void SkinFallbackDiagnostic::setMessage (const juce::String& message)
{
    messageLabel.setText (I18n::tr ("player.thePlayerSkinCouldNotBeLoaded") + message,
                          juce::dontSendNotification);
}

juce::String SkinFallbackDiagnostic::makeStartupStatusText (
    const SkinValidationReport& report, const juce::String& normalStatus)
{
    if (! report.hasErrors())
        return normalStatus;

    for (const auto& diagnostic : report.getDiagnostics())
        if (diagnostic.severity == SkinDiagnosticSeverity::error)
            return I18n::tr ("player.skinFallbackActive") + diagnostic.message
                 + " [" + diagnostic.code + "]";

    return I18n::tr ("player.skinFallbackActiveLabel");
}

void SkinFallbackDiagnostic::paint (juce::Graphics& graphics)
{
    graphics.fillAll (fallbackLookAndFeel.findColour (
        juce::ResizableWindow::backgroundColourId));
}

void SkinFallbackDiagnostic::resized()
{
    messageLabel.setBounds (getLocalBounds().reduced (32));
}
