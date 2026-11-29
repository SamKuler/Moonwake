#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_audio_processors_headless/format_types/VST3_SDK/pluginterfaces/vst/ivsteditcontroller.h>
#include <juce_audio_processors_headless/format_types/VST3_SDK/pluginterfaces/vst/ivstaudioprocessor.h>
#include "GraphStatusTests.h"
#include "NativeFixture.h"
#include <dlfcn.h>
#include <iostream>
#include <thread>
#include <vector>
#include <algorithm>
#include <array>
using Format=juce::VST3PluginFormatHeadless;
namespace {
int failures=0;
void check(bool yes,const char* name){if(!yes){++failures;std::cerr<<"FAIL "<<name<<'\n';}}
bool pump(const std::function<bool()>& done){const auto end=juce::Time::getMillisecondCounterHiRes()+2000;while(!done()&&juce::Time::getMillisecondCounterHiRes()<end)juce::MessageManager::getInstance()->runDispatchLoopUntil(2);return done();}
struct Native {
 void(*busConfiguration)(int,int,bool)=nullptr;
 void* handle=nullptr; int(*request)(void*,int)=nullptr;void(*mode)(void*,int)=nullptr;int(*read)(void*,int)=nullptr;void(*release)(void*)=nullptr;int(*destroyed)()=nullptr;int(*cleanupResult)()=nullptr;void(*latency)(void*,int)=nullptr;int(*dirtyCalls)()=nullptr;int(*dirtyResult)()=nullptr;void(*setCallback)(void*,int,moonwakeFixture::Callback,void*)=nullptr;void(*setNextStateRestore)(moonwakeFixture::Callback,void*)=nullptr;int(*initialisations)()=nullptr;int(*initialiseHostReferences)()=nullptr;
 explicit Native(const char* bundle=MOONWAKE_RESTART_FIXTURE_PATH){handle=dlopen((std::string(bundle)+"/Contents/MacOS/MoonwakeRestartFixture").c_str(),RTLD_NOW);if(!handle)throw std::runtime_error(dlerror());
 #define LOAD(member,name) member=reinterpret_cast<decltype(member)>(dlsym(handle,name));if(!member)throw std::runtime_error(name)
 LOAD(busConfiguration,"fixtureSetNextBusConfiguration");LOAD(request,"fixtureRequest");LOAD(mode,"fixtureMode");LOAD(read,"fixtureRead");LOAD(release,"fixtureRelease");LOAD(destroyed,"fixtureDestroyed");LOAD(cleanupResult,"fixtureCleanupResult");LOAD(latency,"fixtureLatency");LOAD(dirtyCalls,"fixtureDirtyCalls");LOAD(dirtyResult,"fixtureDirtyResult");LOAD(setCallback,"fixtureSetCallback");LOAD(initialisations,"fixtureInitialisations");LOAD(initialiseHostReferences,"fixtureInitialiseHostReferences");
 setNextStateRestore=reinterpret_cast<decltype(setNextStateRestore)>(dlsym(handle,"fixtureSetNextStateRestoreCallback"));
 #undef LOAD
 }
 ~Native(){dlclose(handle);}
};
void* component(juce::AudioPluginInstance& p){struct V:juce::ExtensionsVisitor {void* value=nullptr;void visitVST3Client(const VST3Client& c)override{value=c.getIComponentPtr();}} v;p.getExtensions(v);return v.value;}
struct Handler:Format::RestartHandler {
 bool defer=false;int before=0,after=0,leases=0;std::function<void()> destroyed;
 ~Handler()override{check(leases==0,"handler destruction follows lease closure");if(destroyed)destroyed();}bool pendingBefore=false,pendingAfter=false;int lastFlags=0;Format::RestartResult result;
 std::function<void()> beforeAction,afterAction;
 std::atomic<bool>* admission=nullptr;std::atomic<int>* active=nullptr;
 Decision beforeRestart(juce::AudioPluginInstance& p,juce::int32 flags)noexcept override{
  ++before;pendingBefore=Format::hasPendingRestart(p);lastFlags=flags;
  if(beforeAction)beforeAction();if(defer)return Decision::defer;
  if(admission){admission->store(false);while(active->load()!=0)std::this_thread::yield();}
  ++leases;return Decision::proceed;
 }
 void afterRestart(juce::AudioPluginInstance& p,juce::int32 flags,const Format::RestartResult& r)noexcept override{
  ++after;result=r;lastFlags=flags;pendingAfter=Format::hasPendingRestart(p);if(afterAction)afterAction();if(admission)admission->store(true);--leases;
 }
};
struct Instance {
 juce::AudioProcessorGraph graph;juce::AudioProcessorGraph::Node::Ptr node;juce::AudioPluginInstance* plugin=nullptr;void* native=nullptr;
 Instance(juce::AudioPluginFormatManager& manager,const juce::PluginDescription& d,int channels=2){
  juce::String error;auto instance=manager.createPluginInstance(d,48000,64,error);if(!instance)throw std::runtime_error(error.toStdString());plugin=instance.get();native=component(*plugin);
  const auto layout=channels==1?juce::AudioChannelSet::mono():channels==2?juce::AudioChannelSet::stereo():channels==6?juce::AudioChannelSet::create5point1():channels==8?juce::AudioChannelSet::create5point1point2():juce::AudioChannelSet::create7point1point2();
  auto buses=plugin->getBusesLayout();buses.inputBuses.getReference(0)=layout;buses.outputBuses.getReference(0)=layout;check(plugin->setBusesLayout(buses),"fixture native layout");
  graph.setPlayConfigDetails(channels,channels,48000,64);
  auto input=graph.addNode(std::make_unique<juce::AudioProcessorGraph::AudioGraphIOProcessor>(juce::AudioProcessorGraph::AudioGraphIOProcessor::audioInputNode));
  node=graph.addNode(std::move(instance));auto output=graph.addNode(std::make_unique<juce::AudioProcessorGraph::AudioGraphIOProcessor>(juce::AudioProcessorGraph::AudioGraphIOProcessor::audioOutputNode));
  for(int c=0;c<channels;++c){graph.addConnection({{input->nodeID,c},{node->nodeID,c}});graph.addConnection({{node->nodeID,c},{output->nodeID,c}});}
  graph.prepareToPlay(48000,64);juce::AudioBuffer<float> b(channels,64);b.clear();juce::MidiBuffer midi;graph.processBlockIfCurrent(b,midi,graph.getPublishedRenderRevision());
 }
 ~Instance(){if(node)check(Format::retireRestartHandler(*plugin),"instance retirement drained");graph.clear();node=nullptr;}
};
void testRestarts(Native& n,juce::AudioPluginFormatManager& m,const juce::PluginDescription& d){
 using namespace Steinberg::Vst;
 Handler h;Instance a(m,d);check(Format::setRestartHandler(*a.plugin,&h),"attach handler");
 std::array<int,9> backendBefore {};for(int i=0;i<9;++i)backendBefore[i]=n.read(a.native,i);
 h.defer=true;const auto setup=n.read(a.native,0);n.request(a.native,kIoChanged);check(h.before==1&&h.after==0&&n.read(a.native,0)==setup,"defer executes no backend work");check(Format::hasPendingRestart(*a.plugin),"deferred pending visible");for(int i=0;i<9;++i)check(n.read(a.native,i)==backendBefore[i],"defer performs zero native operations");
 Format::resumePendingRestart(*a.plugin);pump([&]{return h.before==2;});check(h.after==0&&n.read(a.native,0)==setup,"deferred resume still gated");
 h.defer=false;Format::resumePendingRestart(*a.plugin);check(pump([&]{return h.after==1;}),"deferred resumes automatically when woken");check(h.result.completed&&h.result.operation==nullptr&&h.pendingBefore&&h.pendingAfter,"success envelope pending/result");
 auto before=h.before;auto after=h.after;Format::resumePendingRestart(*a.plugin);juce::MessageManager::getInstance()->runDispatchLoopUntil(5);check(h.before==before&&h.after==after,"resume does not fabricate request");
 bool nested=false;h.beforeAction=[&]{if(!nested){nested=true;n.request(a.native,kReloadComponent);}};
 n.request(a.native,kIoChanged);check(h.after==after+1,"reentry dispatch is not recursive");check(pump([&]{return h.after==after+2;}),"reentry flags consumed on next dispatch");h.beforeAction={};
 bool afterNested=false;h.afterAction=[&]{if(!afterNested){afterNested=true;n.request(a.native,kReloadComponent);}};
 after=h.after;n.request(a.native,kIoChanged);check(h.after==after+1,"after reentry is not recursive");check(pump([&]{return h.after==after+2;}),"after reentry retained");h.afterAction={};
 before=h.before;after=h.after;std::thread background([&]{n.request(a.native,kIoChanged);});background.join();check(Format::hasPendingRestart(*a.plugin)&&h.before==before,"off-thread ingress visible before dispatch");check(pump([&]{return h.after==after+1;}),"off-thread ingress dispatches on message thread");
 n.mode(a.native,12);after=h.after;n.request(a.native,kIoChanged);check(h.after==after+1,"native setup reentry is postponed");check(pump([&]{return h.after==after+2;}),"native setup reentry completes once");
 struct LatencyObserver:juce::AudioProcessorListener{int changes=0;void audioProcessorParameterChanged(juce::AudioProcessor*,int,float)override{}void audioProcessorChanged(juce::AudioProcessor*,const ChangeDetails& d)override{if(d.latencyChanged)++changes;}} observer;
 a.plugin->addListener(&observer);
 before=h.before;after=h.after;n.latency(a.native,17);n.request(a.native,kLatencyChanged);n.request(a.native,kLatencyChanged);check(h.before==before&&h.after==after&&a.plugin->getLatencySamples()==17,"latency-only follows query without envelope");check(observer.changes==1,"repeated same latency reports no new change");a.plugin->removeListener(&observer);
 n.request(a.native,kIoChanged|kLatencyChanged|kMidiCCAssignmentChanged);check(h.after==after+1&&h.result.completed,"mixed flags and absent MIDI mapping finish one envelope");
 Handler other;Instance b(m,d);Format::setRestartHandler(*b.plugin,&other);h.defer=true;n.request(a.native,kIoChanged);n.request(b.native,kIoChanged);check(other.after==1&&Format::hasPendingRestart(*a.plugin),"instances keep independent pending state");
 int late=0;std::thread queued([&]{n.request(a.native,kIoChanged);});queued.join();check(Format::retireRestartHandler(*a.plugin),"inactive retirement drained");std::thread ingress([&]{late=n.request(a.native,kIoChanged);});ingress.join();check(late!=0&&!Format::hasPendingRestart(*a.plugin),"retirement rejects native background ingress");before=h.before;Format::resumePendingRestart(*a.plugin);juce::MessageManager::getInstance()->runDispatchLoopUntil(5);check(h.before==before,"retired pending never reaches handler");check(!Format::setRestartHandler(*a.plugin,&h),"retirement is permanent");
}
void testResults(Native& n,juce::AudioPluginFormatManager& m,const juce::PluginDescription& d){
 using namespace Steinberg::Vst;
 struct Case{int mode;const char* operation;bool success;};
 for(auto c:{Case{1,"setupProcessing",false},{2,"activateBus",false},{3,"setActive",false},{4,"setActive",false},{5,"setProcessing",false},{6,"setProcessing",false},{7,nullptr,true},{8,nullptr,true},{9,"setBusArrangements",false},{10,"restart",false}}){
  Handler h;Instance a(m,d);Format::setRestartHandler(*a.plugin,&h);n.mode(a.native,c.mode);n.request(a.native,kIoChanged);
  check(h.before==1&&h.after==1,"one after for mandatory native result");check(h.result.completed==c.success,"native result completed flag");check(c.operation? h.result.operation&&std::string(h.result.operation)==c.operation:h.result.operation==nullptr,"first failing native operation");check(h.result.nativeResult==(c.success?Steinberg::kResultOk:c.mode==9?Steinberg::kResultFalse:Steinberg::kInternalError),"native failure retains exact result");check(n.read(a.native,9)==1,"native prepare remains on message thread");
  std::cout<<"ABI mode="<<c.mode<<" completed="<<h.result.completed<<" result="<<h.result.nativeResult<<" operation="<<(h.result.operation?h.result.operation:"success")<<" arrangement_result="<<n.read(a.native,13)<<" actual_in="<<n.read(a.native,11)<<" actual_out="<<n.read(a.native,12)<<'\n';
 }
 for(auto mode:{3,4,5,6}){Handler h;Instance a(m,d);Format::setRestartHandler(*a.plugin,&h);n.mode(a.native,mode);n.request(a.native,kReloadComponent);check(h.after==1&&!h.result.completed,"reset native failures collected");}
 {Handler h;Instance a(m,d);Format::setRestartHandler(*a.plugin,&h);n.mode(a.native,7);n.request(a.native,kReloadComponent);check(h.after==1&&h.result.completed,"reset accepts optional setProcessing");}
 {juce::String error;auto p=m.createPluginInstance(d,48000,64,error);p->prepareToPlay(48000,64);auto* c=component(*p);n.mode(c,15);p.reset();check(n.cleanupResult()!=0,"cleanup closes ingress before releaseResources");}
 Instance unmanaged(m,d);n.mode(unmanaged.native,1);check(n.request(unmanaged.native,kIoChanged)==0,"unmanaged request accepted");check(n.read(unmanaged.native,2)>1,"unmanaged legacy continues after ignored setup result");check(n.read(unmanaged.native,9)==1,"unmanaged thread preserved");
}
void testRetirement(Native& n,juce::AudioPluginFormatManager& m,const juce::PluginDescription& d){
 Handler h;Instance a(m,d);const auto unchanged=a.graph.getPublishedRenderRevision();a.graph.rebuild();check(a.graph.getPublishedRenderRevision()==unchanged,"unchanged signature retains revision");Format::setRestartHandler(*a.plugin,&h);h.defer=true;n.request(a.native,Steinberg::Vst::kIoChanged);const auto deaths=n.destroyed();
 int retiredProcessCount=0;const auto outcome=exerciseRetainedGraph(a.graph,a.node->nodeID,[&]{retiredProcessCount=n.read(a.native,7);check(Format::retireRestartHandler(*a.plugin),"removed node retirement drained");check(n.request(a.native,Steinberg::Vst::kIoChanged)!=0,"retained native rejects late restart");});
 check(outcome.oldProcessed&&outcome.rejectedOld&&outcome.adoptedNew,"old sequence normal processing and required revision boundary");check(n.read(a.native,7)==retiredProcessCount,"required revision never executes retained old native node");check(n.destroyed()==deaths,"Node ptr keeps retired wrapper alive");retireGraphSequence(a.graph);check(n.destroyed()==deaths,"external Node ptr outlives retired sequence");a.node=nullptr;a.plugin=nullptr;check(n.destroyed()==deaths+1,"JUCE node ownership destroys retired wrapper");
 std::cout<<"retire: deferred -> removed -> old-valid -> ingress-closed -> required-rejected -> adopted -> sequence-retired -> node-destroyed\n";
}
void testReviewRegressions(Native& n,juce::AudioPluginFormatManager& m,const juce::PluginDescription& d){
 using namespace Steinberg::Vst;
 for(auto channels:{1,2}){Instance a(m,d,channels);const auto setup=n.read(a.native,0),stopped=n.read(a.native,3);check(!a.plugin->getBus(true,1)->isEnabled()&&a.plugin->checkBusesLayoutSupported(a.plugin->getBusesLayout()),"active mono/stereo preflight ignores disabled auxiliary");check(n.read(a.native,0)==setup&&n.read(a.native,3)==stopped,"preflight preserves prepared tails and native state");}
 {Handler h;Instance a(m,d);Format::setRestartHandler(*a.plugin,&h);struct R{juce::AudioPluginInstance* plugin;bool drained=true;} retirement{a.plugin};n.setCallback(a.native,moonwakeFixture::stateOperation,[](void* data){auto& r=*static_cast<R*>(data);r.drained=Format::retireRestartHandler(*r.plugin);},&retirement);juce::MemoryBlock state;a.plugin->getStateInformation(state);check(!retirement.drained&&h.before==0&&h.after==0&&Format::retireRestartHandler(*a.plugin),"getState native lifetime prevents premature retirement completion");}
 for(int entry=0;entry<4;++entry){
  Handler h;Instance a(m,d);Format::setRestartHandler(*a.plugin,&h);h.defer=true;
  if(entry==0||entry==3)a.plugin->releaseResources();
  struct Request{Native* n;void* p;} request{&n,a.native};
  const auto trigger=[](void* context){auto& r=*static_cast<Request*>(context);r.n->request(r.p,kReloadComponent);};
  n.setCallback(a.native,entry==0?moonwakeFixture::setupOperation:entry==3?moonwakeFixture::arrangementOperation:moonwakeFixture::processingOffOperation,trigger,&request);
  if(entry==0)a.plugin->prepareToPlay(48000,64);
  if(entry==1)a.plugin->releaseResources();
  if(entry==2)a.plugin->reset();
  if(entry==3)check(a.plugin->checkBusesLayoutSupported(a.plugin->getBusesLayout()),"ordinary layout remains supported");
  check(h.before==0&&h.after==0&&Format::hasPendingRestart(*a.plugin),"ordinary native control stack postpones managed before");
  const auto activated=n.read(a.native,2);h.defer=false;check(pump([&]{return h.after==1;}),"ordinary native stack dispatches safely after unlock");check(h.before==1&&h.result.completed&&!h.result.cancelled&&h.leases==0&&n.read(a.native,2)==activated+1,"ordinary deferred restart executes native reset once");
 }
 {auto h=std::make_unique<Handler>();Instance a(m,d);Format::setRestartHandler(*a.plugin,h.get());const auto setups=n.read(a.native,0);bool drained=true;int deaths=0;h->destroyed=[&]{++deaths;};h->beforeAction=[&]{drained=Format::retireRestartHandler(*a.plugin);};n.request(a.native,kIoChanged);check(!drained&&n.read(a.native,0)==setups&&h->after==1&&h->leases==0&&h->result.cancelled&&!h->result.completed,"before retirement cancels backend and closes acquired lease once");check(Format::retireRestartHandler(*a.plugin),"before retirement drains after outer stack");h.reset();check(deaths==1,"owner releases retired handler after drain");}
 {Handler h;Instance a(m,d);Format::setRestartHandler(*a.plugin,&h);h.defer=true;bool drained=true;h.beforeAction=[&]{drained=Format::retireRestartHandler(*a.plugin);};n.request(a.native,kIoChanged);check(!drained&&h.after==0&&h.leases==0&&Format::retireRestartHandler(*a.plugin),"before defer retirement owes no lease closure");}
 for(auto operation:{moonwakeFixture::setupOperation,moonwakeFixture::activeOffOperation}){
  auto h=std::make_unique<Handler>();Instance a(m,d);Format::setRestartHandler(*a.plugin,h.get());
  struct Retirement{juce::AudioPluginInstance* plugin;bool drained=true;int calls=0;} retirement{a.plugin};
  n.setCallback(a.native,operation,[](void* context){auto& r=*static_cast<Retirement*>(context);++r.calls;r.drained=Format::retireRestartHandler(*r.plugin);},&retirement);
  h->afterAction=[&]{check(a.plugin->checkBusesLayoutSupported(a.plugin->getBusesLayout()),"retired attempt closes lease after backend lock unlocks");};
  n.request(a.native,kIoChanged);check(retirement.calls==1&&!retirement.drained&&h->after==1&&h->leases==0&&h->result.cancelled&&h->result.completed,"native retirement retains handler until post-lock lease closure");check(Format::retireRestartHandler(*a.plugin),"native retirement drains after callback stack");h.reset();
 }
 {Handler h;Instance a(m,d);Format::setRestartHandler(*a.plugin,&h);struct L:juce::AudioProcessorListener{bool drained=true;int calls=0;void audioProcessorParameterChanged(juce::AudioProcessor*,int,float)override{}void audioProcessorChanged(juce::AudioProcessor* p,const ChangeDetails& d)override{if(d.latencyChanged){++calls;drained=Format::retireRestartHandler(*static_cast<juce::AudioPluginInstance*>(p));}}} listener;
  a.plugin->addListener(&listener);n.latency(a.native,17);n.request(a.native,kIoChanged);a.plugin->removeListener(&listener);check(listener.calls==1&&!listener.drained&&h.after==1&&h.leases==0&&h.result.cancelled&&Format::retireRestartHandler(*a.plugin),"synchronous listener retirement closes lease after native lock");}
 {Handler h;Instance a(m,d);Format::setRestartHandler(*a.plugin,&h);struct L:juce::AudioProcessorListener{bool drained=true;void audioProcessorParameterChanged(juce::AudioProcessor*,int,float)override{}void audioProcessorChanged(juce::AudioProcessor* p,const ChangeDetails& d)override{if(d.latencyChanged)drained=Format::retireRestartHandler(*static_cast<juce::AudioPluginInstance*>(p));}} listener;a.plugin->addListener(&listener);n.latency(a.native,23);n.request(a.native,kLatencyChanged);a.plugin->removeListener(&listener);check(!listener.drained&&h.before==0&&h.after==0&&Format::retireRestartHandler(*a.plugin),"pure latency preserves synchronous lifetime without an envelope");}
 {Handler h;Instance a(m,d);Format::setRestartHandler(*a.plugin,&h);bool drained=true;h.afterAction=[&]{drained=Format::retireRestartHandler(*a.plugin);};n.request(a.native,kIoChanged);check(!drained&&h.after==1&&h.leases==0&&Format::retireRestartHandler(*a.plugin),"after retirement waits for callback return");}
 {Handler h;Instance a(m,d);Format::setRestartHandler(*a.plugin,&h);n.mode(a.native,18);n.request(a.native,kIoChanged);check(!a.plugin->getBus(true,1)->isEnabled()&&h.result.completed,"disabled auxiliary arrangement does not reject active main bus");}
 {Handler h;Instance a(m,d);Format::setRestartHandler(*a.plugin,&h);n.mode(a.native,20);n.request(a.native,kIoChanged);check(!h.result.completed&&h.result.nativeResult==0,"layout mismatch retains successful SDK code");check(h.result.layoutMismatch&&h.result.layoutMismatch->input&&h.result.layoutMismatch->busIndex==0&&h.result.layoutMismatch->requested==SpeakerArr::kStereo&&h.result.layoutMismatch->actual==SpeakerArr::kMono,"first active bus mismatch carries native arrangements");}
 {Instance a(m,d);n.mode(a.native,19);n.request(a.native,kIoChanged);check(n.read(a.native,18)==1,"unmanaged nested latency remains synchronous");const auto queries=n.read(a.native,8);juce::MessageManager::getInstance()->runDispatchLoopUntil(5);check(n.read(a.native,8)==queries,"unmanaged nested latency is not replayed");}
 {Instance a(m,d);struct L:juce::AudioProcessorListener{juce::AudioProcessorGraph* graph=nullptr;int events=0;void audioProcessorParameterChanged(juce::AudioProcessor*,int,float)override{}void audioProcessorChanged(juce::AudioProcessor*,const ChangeDetails& d)override{if(d.latencyChanged&&events++==0)graph->addNode(std::make_unique<juce::AudioProcessorGraph::AudioGraphIOProcessor>(juce::AudioProcessorGraph::AudioGraphIOProcessor::midiInputNode),{},juce::AudioProcessorGraph::UpdateKind::sync);}} observer;
  observer.graph=&a.graph;a.graph.addListener(&observer);n.latency(a.native,17);n.request(a.native,kLatencyChanged);a.graph.rebuild();a.graph.removeListener(&observer);
  juce::AudioBuffer<float> buffer(2,64);juce::MidiBuffer midi;const auto required=a.graph.getPublishedRenderRevision();const auto result=a.graph.processBlockIfCurrent(buffer,midi,required);check(result.processed&&result.sequenceRevision==required,"nested graph latency publication adopts newest revision");
 }
}

void testLayoutCandidates(Native& n,juce::AudioPluginFormatManager& manager,const juce::PluginDescription& description){
 juce::String error;auto plugin=manager.createPluginInstance(description,48000,64,error);check(plugin!=nullptr,"candidate fixture created");if(!plugin)return;
 plugin->prepareToPlay(48000,64);auto* native=component(*plugin);const auto current=plugin->getBusesLayout();
 std::vector<juce::AudioProcessor::BusesLayout> candidates{current,current,current,current,current};
 candidates[1].inputBuses.getReference(0)=juce::AudioChannelSet::discreteChannels(2);
 candidates[2].outputBuses.getReference(0)=juce::AudioChannelSet::discreteChannels(2);
 candidates[3].inputBuses.getReference(1)=juce::AudioChannelSet::discreteChannels(2);
 candidates[4].inputBuses.getReference(0)=juce::AudioChannelSet::channelSetWithChannels({juce::AudioChannelSet::left,static_cast<juce::AudioChannelSet::ChannelType>(juce::AudioChannelSet::discreteChannel0+1)});
 const auto setup=n.read(native,0),deactivated=n.read(native,3),arranged=n.read(native,6),activation=n.read(native,1);
 std::array<bool,5> active{},inactive{};
 for(size_t i=0;i<candidates.size();++i){active[i]=plugin->checkBusesLayoutSupported(candidates[i]);check(active[i]==(i==0),"active preflight checks candidate enabled arrangement");}
 check(plugin->getBusesLayout()==current&&n.read(native,0)==setup&&n.read(native,3)==deactivated&&n.read(native,6)==arranged&&n.read(native,1)==activation,"active candidate checks leave layout and native state untouched");
 plugin->releaseResources();const auto stopped=n.read(native,3);
 for(size_t i=0;i<candidates.size();++i){inactive[i]=plugin->checkBusesLayoutSupported(candidates[i]);check(inactive[i]==(i==0)&&inactive[i]==active[i],"inactive and active representability decisions agree");}
 check(n.read(native,0)==setup&&n.read(native,3)==stopped,"candidate queries never prepare or deactivate");
 std::cout<<"layout_candidates: active=";for(auto value:active)std::cout<<value;std::cout<<" inactive=";for(auto value:inactive)std::cout<<value;std::cout<<'\n';
}
void testLayoutFallbacks(Native& n,juce::AudioPluginFormatManager& manager,const juce::PluginDescription& description){
 using namespace Steinberg::Vst;
 for(auto enabled:{false,true}){
  n.busConfiguration(2,1,enabled);juce::String error;auto plugin=manager.createPluginInstance(description,48000,64,error);check(plugin!=nullptr,"unqueryable auxiliary fixture created");if(!plugin)continue;auto* native=component(*plugin);
  check(plugin->getBus(true,1)->getLastEnabledLayout()==juce::AudioChannelSet::discreteChannels(2)&&plugin->getBus(true,1)->isEnabled()==enabled,"native auxiliary query failure creates real discrete fallback");
  Handler h;Format::setRestartHandler(*plugin,&h);n.request(native,kIoChanged);
  check(h.before==1&&h.after==1&&h.leases==0,"fallback restart closes lease once");
  check(n.read(native,20)==2&&n.read(native,11)==2&&n.read(native,12)==2,"unrepresentable auxiliary preserves main native arrangements and bus count");
  check(h.result.completed==!enabled&&h.result.nativeResult==0,"only enabled unrepresentable request fails with actual SDK result");
  check(!h.result.layoutMismatch,"unrepresentable request does not invent a requested native arrangement");
  if(enabled){
   check(h.result.operation&&std::string(h.result.operation)=="setBusArrangements","unrepresentable active request identifies arrangement operation");
   n.mode(native,8);n.request(native,kIoChanged);check(h.after==2&&!h.result.completed&&h.result.nativeResult==Steinberg::kResultFalse&&!h.result.layoutMismatch,"unrepresentable active request retains nonzero SDK result");
  }
  else {
   check(plugin->checkBusesLayoutSupported(plugin->getBusesLayout()),"disabled unrepresentable auxiliary passes active candidate query");
   plugin->releaseResources();check(plugin->checkBusesLayoutSupported(plugin->getBusesLayout()),"disabled unrepresentable auxiliary passes inactive candidate query");
   n.mode(native,20);n.request(native,kIoChanged);check(!h.result.completed&&h.result.nativeResult==0&&h.result.layoutMismatch&&h.result.layoutMismatch->busIndex==0&&h.result.layoutMismatch->requested==SpeakerArr::kStereo&&h.result.layoutMismatch->actual==SpeakerArr::kMono,"unrepresentable auxiliary leaves main mismatch diagnostics intact");
  }
  std::cout<<"layout_fallback: auxiliary_enabled="<<enabled<<" native_input_count="<<n.read(native,20)<<" after="<<h.after<<'\n';check(Format::retireRestartHandler(*plugin),"fallback handler retirement drains");
 }
 n.busConfiguration(0,-1,false);juce::String error;auto plugin=manager.createPluginInstance(description,48000,64,error);check(plugin!=nullptr,"zero-input fixture created");if(!plugin)return;Handler h;Format::setRestartHandler(*plugin,&h);auto* native=component(*plugin);n.request(native,kIoChanged);check(plugin->getBusCount(true)==0&&n.read(native,20)==0&&h.result.completed&&h.after==1,"zero input direction remains valid without an unknown request");check(Format::retireRestartHandler(*plugin),"zero-input retirement drains");std::cout<<"layout_zero_input: completed="<<h.result.completed<<" native_input_count="<<n.read(native,20)<<'\n';
}

void testTeardownDirty(Native& n,juce::AudioPluginFormatManager& m,const juce::PluginDescription& d){
 struct L:juce::AudioProcessorListener{int changed=0;void audioProcessorParameterChanged(juce::AudioProcessor*,int,float)override{}void audioProcessorChanged(juce::AudioProcessor*,const ChangeDetails&)override{++changed;}} listener;
 juce::String error;auto p=m.createPluginInstance(d,48000,64,error);p->prepareToPlay(48000,64);p->addListener(&listener);const auto notifications=listener.changed;const auto calls=n.dirtyCalls();n.mode(component(*p),21);p.reset();check(n.dirtyCalls()==calls+1&&n.dirtyResult()==0&&listener.changed==notifications,"teardown setDirty succeeds without late host notification");
}
void testFixtureTermination(juce::AudioPluginFormatManager& manager,const juce::PluginDescription& description){
 struct Host final:Steinberg::Vst::IComponentHandler {
  Steinberg::uint32 references=1;
  Steinberg::tresult PLUGIN_API queryInterface(const Steinberg::TUID id,void** out)override{*out=nullptr;if(std::memcmp(id,Steinberg::FUnknown::iid,16)==0||std::memcmp(id,Steinberg::Vst::IComponentHandler::iid,16)==0){*out=this;addRef();return Steinberg::kResultOk;}return Steinberg::kNoInterface;}
  Steinberg::uint32 PLUGIN_API addRef()override{return ++references;}
  Steinberg::uint32 PLUGIN_API release()override{return --references;}
  Steinberg::tresult PLUGIN_API beginEdit(Steinberg::Vst::ParamID)override{return Steinberg::kResultOk;}
  Steinberg::tresult PLUGIN_API performEdit(Steinberg::Vst::ParamID,Steinberg::Vst::ParamValue)override{return Steinberg::kResultOk;}
  Steinberg::tresult PLUGIN_API endEdit(Steinberg::Vst::ParamID)override{return Steinberg::kResultOk;}
  Steinberg::tresult PLUGIN_API restartComponent(Steinberg::int32)override{return Steinberg::kResultOk;}
 } host;
 juce::String error;auto plugin=manager.createPluginInstance(description,48000,64,error);check(plugin!=nullptr,"termination fixture created");if(!plugin)return;
 auto* native=static_cast<Steinberg::Vst::IComponent*>(component(*plugin));void* raw=nullptr;check(native->queryInterface(Steinberg::Vst::IEditController::iid,&raw)==Steinberg::kResultOk,"fixture exposes its controller");if(!raw)return;
 auto* controller=static_cast<Steinberg::Vst::IEditController*>(raw);controller->setComponentHandler(&host);check(host.references==2,"native fixture retains its host interface");native->terminate();const auto after=host.references;check(after==1,"terminate releases retained host interfaces before destruction");controller->setComponentHandler(nullptr);controller->release();plugin.reset();check(host.references==1,"cleanup does not release host interface twice");
 std::cout<<"fixture_termination: references_after_terminate="<<after<<" references_after_destruction="<<host.references<<'\n';
}
void testStateRestoreCallback(Native& n,juce::AudioPluginFormatManager& manager,const juce::PluginDescription& description){
 check(n.setNextStateRestore!=nullptr,"next native setState hook is available");if(!n.setNextStateRestore)return;
 juce::String error;auto original=manager.createPluginInstance(description,48000,64,error);check(original!=nullptr,"state source is created");if(!original)return;
 juce::MemoryBlock state;original->getStateInformation(state);check(state.getSize()>0,"wrapper state is serializable");
 struct Restore{juce::AudioPluginInstance* target=nullptr;juce::MemoryBlock* state;int calls=0;bool reentered=false;} restore{nullptr,&state};
 n.setNextStateRestore([](void* context){auto& r=*static_cast<Restore*>(context);++r.calls;if(r.target){r.reentered=true;r.target->setStateInformation(r.state->getData(),static_cast<int>(r.state->getSize()));}},&restore);
 auto target=manager.createPluginInstance(description,48000,64,error);check(target!=nullptr&&restore.calls==0,"instance creation leaves next restore callback pending");if(!target){n.setNextStateRestore(nullptr,nullptr);return;}
 restore.target=target.get();target->setStateInformation(state.getData(),static_cast<int>(state.getSize()));
 check(restore.calls==1&&restore.reentered,"native restore clears callback before reentrant setState");
 target->setStateInformation(state.getData(),static_cast<int>(state.getSize()));check(restore.calls==1,"component/controller and later restore consume callback once");
 n.setNextStateRestore([](void* context){++*static_cast<int*>(context);},&restore.calls);n.setNextStateRestore(nullptr,nullptr);target->setStateInformation(state.getData(),static_cast<int>(state.getSize()));check(restore.calls==1,"next restore callback can be disarmed");
 std::cout<<"state_restore: calls="<<restore.calls<<" reentered="<<restore.reentered<<'\n';
}
void testStateModes(Native& n,juce::AudioPluginFormatManager& m,const juce::PluginDescription& d){
 Handler h;Instance a(m,d);Format::setRestartHandler(*a.plugin,&h);
 const auto before=n.read(a.native,moonwakeFixture::stateCallsCounter);
 n.mode(a.native,moonwakeFixture::restartDuringState);
 juce::MemoryBlock state;a.plugin->getStateInformation(state);a.plugin->getStateInformation(state);
 check(n.read(a.native,moonwakeFixture::stateCallsCounter)>before,"native state calls observable");
 check(n.read(a.native,moonwakeFixture::stateRestartsCounter)==1&&n.read(a.native,moonwakeFixture::stateRestartResultCounter)==0&&h.before==1&&h.after==1,"getState restart occurs synchronously once");
 n.mode(a.native,moonwakeFixture::blockDuringState);int blocks=0;bool pcm=true;
 juce::AudioBuffer<float> buffer(2,64);juce::MidiBuffer midi;
 std::thread audio([&]{
  while(n.read(a.native,moonwakeFixture::stageCounter)!=1)std::this_thread::yield();
  for(int i=0;i<64;++i){for(int c=0;c<2;++c)std::fill_n(buffer.getWritePointer(c),64,1.0f);const auto rendered=a.graph.processBlockIfCurrent(buffer,midi,0);pcm=pcm&&rendered.processed&&buffer.getSample(0,63)==0.5f&&buffer.getSample(1,63)==0.5f;++blocks;}
  n.release(a.native);
 });
 a.plugin->getStateInformation(state);audio.join();
 check(blocks==64&&pcm&&n.read(a.native,moonwakeFixture::stageCounter)==2,"getState barrier permits independent native audio processing");
 std::cout<<"state: synchronous_restarts="<<n.read(a.native,moonwakeFixture::stateRestartsCounter)<<" barrier_callbacks="<<blocks<<" stage="<<n.read(a.native,moonwakeFixture::stageCounter)<<'\n';
}
void testBarrier(Native& n,juce::AudioPluginFormatManager& m,const juce::PluginDescription& d){
 for(auto channels:{2,6,8,10}){
  Handler h;Instance a(m,d,channels);std::atomic<bool> admission{true};std::atomic<int> active{0};h.admission=&admission;h.active=&active;Format::setRestartHandler(*a.plugin,&h);n.mode(a.native,11);
  std::vector<double> durations(64);int blocks=0;bool allChannels=true;juce::AudioBuffer<float> buffer(channels,64);juce::MidiBuffer midi;
  std::thread audio([&]{while(n.read(a.native,10)!=1)std::this_thread::yield();
   for(int block=0;block<64;++block){for(int c=0;c<channels;++c)std::fill_n(buffer.getWritePointer(c),64,static_cast<float>(c+1));const auto start=juce::Time::getMillisecondCounterHiRes();
    if(admission.load()){++active;if(admission.load())a.graph.processBlockIfCurrent(buffer,midi,0);--active;}
    durations[block]=juce::Time::getMillisecondCounterHiRes()-start;for(int c=0;c<channels;++c)allChannels=allChannels&&buffer.getSample(c,63)==c+1;++blocks;
   }n.release(a.native);
  });n.request(a.native,Steinberg::Vst::kIoChanged);audio.join();
  check(blocks==64&&allChannels&&h.after==1&&h.result.completed,"callbacks complete while real prepare barrier is held");std::sort(durations.begin(),durations.end());std::cout<<"barrier channels="<<channels<<" callbacks="<<blocks<<" max_ms="<<durations.back()<<" p95_ms="<<durations[60]<<" p99_ms="<<durations[63]<<'\n';
 }
}
}
int main(int argc,char** argv){
 juce::ScopedJuceInitialiser_GUI init;
 if(argc==4&&std::string(argv[1])=="--scan"){
  Native native(argv[2]);juce::VST3PluginFormat format;juce::OwnedArray<juce::PluginDescription> found;format.findAllTypesForFile(found,argv[2]);juce::KnownPluginList known;for(auto* d:found)known.addType(*d);
  check(native.initialisations()==1&&native.destroyed()==1,"slow scan constructs and destroys its native component");
  check(native.initialiseHostReferences()==1,"slow scanner adopts the host context initial reference");
  std::cout<<"slow_scan: initialisations="<<native.initialisations()<<" native_destroyed="<<native.destroyed()<<" host_refs="<<native.initialiseHostReferences()<<'\n';
  const auto written=known.createXml()->writeTo(juce::File(argv[3]));return failures||found.isEmpty()||!written;
 }
 try{
  const auto xml=juce::XmlDocument::parse(juce::File(MOONWAKE_RESTART_DESCRIPTIONS));if(!xml)throw std::runtime_error("scanner descriptions missing");juce::KnownPluginList known;known.recreateFromXml(*xml);if(known.getTypes().isEmpty())throw std::runtime_error("no fixture");
  Native native;juce::AudioPluginFormatManager manager;manager.addFormat(std::make_unique<juce::VST3PluginFormat>());const auto d=known.getTypes()[0];
  if(argc==2&&std::string(argv[1])=="--layout-candidates"){testLayoutCandidates(native,manager,d);return failures?1:0;}
  if(argc==2&&std::string(argv[1])=="--layout-fallbacks"){testLayoutFallbacks(native,manager,d);return failures?1:0;}
  if(argc==2&&std::string(argv[1])=="--fixture-termination"){testFixtureTermination(manager,d);return failures?1:0;}
  if(argc==2&&std::string(argv[1])=="--state-restore"){testStateRestoreCallback(native,manager,d);return failures?1:0;}
  if(argc==2&&std::string(argv[1])=="--teardown"){testTeardownDirty(native,manager,d);return failures?1:0;}
  testReviewRegressions(native,manager,d);testRestarts(native,manager,d);testResults(native,manager,d);testRetirement(native,manager,d);testStateModes(native,manager,d);testBarrier(native,manager,d);
 }catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 2;}
 std::cout<<"failures="<<failures<<'\n';return failures?1:0;
}
