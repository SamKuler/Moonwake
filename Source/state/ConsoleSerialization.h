#pragma once

#include "audio/ConsoleState.h"
#include "audio/OutputChannelMix.h"
#include <juce_data_structures/juce_data_structures.h>

namespace ConsoleSerialization
{
ConsoleState migrateLegacy (const std::vector<OutputChannelMix>&, const EffectChainState&,
                            OutputLayout layout = OutputLayout::stereo);
void appendTo (juce::ValueTree&, const ConsoleState&);
enum class Document { session, preset };
juce::Result read (const juce::ValueTree& parent, OutputLayout, ConsoleState&, Document = Document::session);

// Strict reader shared by imported presets and v2 console insert chains.
juce::Result readInserts (const juce::ValueTree&, EffectChainState&, Document);
}
