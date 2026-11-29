#include "GraphStatusTests.h"
namespace juce {
class MoonwakeGraphRenderStatusTests {
public:
 static GraphRetirementResult exercise (AudioProcessorGraph& graph,AudioProcessorGraph::NodeID removed,std::function<void()> retire) {
  GraphRetirementResult out;
  AudioBuffer<float> audio(2,64);MidiBuffer midi;
  out.oldRevision=graph.getPublishedRenderRevision();
  graph.processBlockIfCurrent(audio,midi,out.oldRevision);
  graph.removeNode(removed,AudioProcessorGraph::UpdateKind::sync);
  out.newRevision=graph.getPublishedRenderRevision();
  WaitableEvent locked,release;
  std::thread holder([&]{const SpinLock::ScopedLockType lock(graph.pimpl->renderSequenceExchange.mutex);locked.signal();release.wait();});
  locked.wait();
  const auto normal=graph.processBlockIfCurrent(audio,midi,0);
  out.oldProcessed=normal.processed&&normal.sequenceRevision==out.oldRevision;
  retire();
  const auto held=graph.processBlockIfCurrent(audio,midi,out.newRevision);
  out.rejectedOld=!held.processed&&held.sequenceRevision==out.oldRevision;
  release.signal();holder.join();
  const auto next=graph.processBlockIfCurrent(audio,midi,out.newRevision);
  out.adoptedNew=next.processed&&next.sequenceRevision==out.newRevision;
  return out;
 }
 static void retire(AudioProcessorGraph& graph){graph.pimpl->renderSequenceExchange.timerCallback();}
};
}
GraphRetirementResult exerciseRetainedGraph(juce::AudioProcessorGraph& graph,juce::AudioProcessorGraph::NodeID removed,std::function<void()> retire){return juce::MoonwakeGraphRenderStatusTests::exercise(graph,removed,std::move(retire));}
void retireGraphSequence(juce::AudioProcessorGraph& graph){juce::MoonwakeGraphRenderStatusTests::retire(graph);}
