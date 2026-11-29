#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
struct GraphRetirementResult {
 bool oldProcessed = false, rejectedOld = false, adoptedNew = false;
 juce::uint64 oldRevision = 0, newRevision = 0;
};
GraphRetirementResult exerciseRetainedGraph (juce::AudioProcessorGraph&, juce::AudioProcessorGraph::NodeID, std::function<void()> retire);
void retireGraphSequence (juce::AudioProcessorGraph&);
