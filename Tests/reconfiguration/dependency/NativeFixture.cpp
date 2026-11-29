#include "NativeFixture.h"
#include <pluginterfaces/base/ipluginbase.h>
#include <pluginterfaces/vst/ivstaudioprocessor.h>
#include <pluginterfaces/vst/ivsteditcontroller.h>
#include <pluginterfaces/vst/vsttypes.h>
#include <CoreFoundation/CoreFoundation.h>
#include <atomic>
#include <chrono>
#include <cstring>
#include <thread>
#include <pthread.h>
#include <stdexcept>
#include <utility>
using namespace Steinberg;
using namespace Steinberg::Vst;
namespace {
constexpr char cid[16] = { 'M','o','o','n','w','a','k','e','R','e','s','t','a','r','t','1' };
std::atomic<int> destroyed { 0 }, cleanupRestartResult { 0 }, dirtyCalls {0}, dirtyResult {-1}, initialisations {0}, initialiseHostReferences {0};
struct StateRestoreCallback { moonwakeFixture::Callback callback = nullptr; void* context = nullptr; };
StateRestoreCallback nextStateRestore;
struct BusConfiguration { int inputs=2, unavailableInput=-1; bool auxiliaryEnabled=false; };
BusConfiguration nextBusConfiguration;
void copy16 (TChar* out, const char* text) { while (*text) *out++ = static_cast<TChar>(*text++); *out = 0; }
bool same (const char* a,const char* b) { return std::memcmp(a,b,16)==0; }
class Fixture final : public IComponent, public IAudioProcessor, public IEditController {
public:
 const BusConfiguration buses=std::exchange(nextBusConfiguration, {});
 int lastInputCount=-1;
 std::atomic<uint32> refs { 1 };
 std::atomic<int> mode {0}, stage {0}, releaseBarrier {0};
 std::atomic<int> counters[10] {};
 std::atomic<int> stateCalls {0}, stateRestarts {0}, stateRestartResult {0};
 IComponentHandler* handler = nullptr;
 SpeakerArrangement input = SpeakerArr::kStereo, output = SpeakerArr::kStereo, auxiliary = SpeakerArr::kStereo;
 int nestedLatencyObservations=-1;
 moonwakeFixture::Callback callback=nullptr; void* callbackContext=nullptr; int callbackOperation=0;
 void invoke(int operation){if(callback&&callbackOperation==operation){auto fn=callback;callback=nullptr;fn(callbackContext);}}
 double rate = 48000; int32 latency = 0; int lastArrangementResult = kResultOk;
 ~Fixture() { if(handler) handler->release(); ++destroyed; }
 tresult PLUGIN_API queryInterface (const TUID id,void** p) override {
  *p=nullptr;
  if(same(id,FUnknown::iid)||same(id,IComponent::iid)||same(id,IPluginBase::iid)) *p=static_cast<IComponent*>(this);
  else if(same(id,IAudioProcessor::iid)) *p=static_cast<IAudioProcessor*>(this);
  else if(same(id,IEditController::iid)) *p=static_cast<IEditController*>(this);
  if(*p) { addRef();return kResultOk; } return kNoInterface;
 }
 uint32 PLUGIN_API addRef() override { return ++refs; }
 uint32 PLUGIN_API release() override { auto r=--refs;if(!r)delete this;return r; }
 tresult PLUGIN_API initialize(FUnknown* context) override {
  ++initialisations;
  context->addRef();
  initialiseHostReferences=static_cast<int>(context->release());
  return kResultOk;
 }
 tresult PLUGIN_API terminate() override { setComponentHandler(nullptr); return kResultOk; }
 tresult PLUGIN_API getControllerClassId(TUID) override { return kResultFalse; }
 tresult PLUGIN_API setIoMode(IoMode) override {return kResultOk;}
 int32 PLUGIN_API getBusCount(MediaType media,BusDirection direction) override {return media==kAudio?(direction==kInput?buses.inputs:1):0;}
 tresult PLUGIN_API getBusInfo(MediaType media,BusDirection d,int32 i,BusInfo& b) override {
  if(media!=kAudio||i<0||i>=(d==kInput?buses.inputs:1))return kInvalidArgument;
  if(i==1){b.mediaType=media;b.direction=d;b.channelCount=SpeakerArr::getChannelCount(auxiliary);b.busType=kAux;b.flags=buses.auxiliaryEnabled?BusInfo::kDefaultActive:0;copy16(b.name,"Aux");return kResultOk;}
  b.mediaType=media;b.direction=d;b.channelCount=SpeakerArr::getChannelCount(d==kInput?input:output);b.busType=kMain;b.flags=BusInfo::kDefaultActive;copy16(b.name,d==kInput?"Input":"Output");return kResultOk;
 }
 tresult PLUGIN_API getRoutingInfo(RoutingInfo&,RoutingInfo&) override {return kNotImplemented;}
 tresult PLUGIN_API activateBus(MediaType,BusDirection,int32,TBool) override {++counters[1];return mode==2?kInternalError:kResultOk;}
 tresult PLUGIN_API setActive(TBool active) override {++counters[active?2:3];if(!active)invoke(moonwakeFixture::activeOffOperation);if(mode==21&&!active&&handler){void* p=nullptr;if(handler->queryInterface(IComponentHandler2::iid,&p)==kResultOk){auto* dirty=static_cast<IComponentHandler2*>(p);++dirtyCalls;dirtyResult=dirty->setDirty(true);dirty->release();}}if(mode==15&&!active&&handler)cleanupRestartResult=handler->restartComponent(kReloadComponent);return (mode==3&&active)||(mode==4&&!active)?kInternalError:kResultOk;}
 tresult PLUGIN_API setState(IBStream*) override {
  const auto pending = std::exchange(nextStateRestore, {});
  if(pending.callback) pending.callback(pending.context);
  return kResultOk;
 }
 tresult PLUGIN_API getState(IBStream*) override {
  ++stateCalls;invoke(moonwakeFixture::stateOperation);
  const auto requested = mode.load();
  if(requested == moonwakeFixture::restartDuringState || requested == moonwakeFixture::blockDuringState) mode=0;
  if(requested == moonwakeFixture::restartDuringState && handler) {
   ++stateRestarts;
   stateRestartResult=handler->restartComponent(kIoChanged);
  }
  if(requested == moonwakeFixture::blockDuringState) {
   stage=1;
   const auto until=std::chrono::steady_clock::now()+std::chrono::milliseconds(80);
   while(!releaseBarrier || std::chrono::steady_clock::now()<until) std::this_thread::yield();
   stage=2;
  }
  return kResultOk;
 }
 tresult PLUGIN_API setBusArrangements(SpeakerArrangement* in,int32 ni,SpeakerArrangement* out,int32 no) override {
  ++counters[6];lastInputCount=ni;invoke(moonwakeFixture::arrangementOperation);if(ni!=buses.inputs||no!=1)return lastArrangementResult=kInvalidArgument;
  if(ni==0){output=out[0];return lastArrangementResult=kResultOk;}
  if(mode==18){input=in[0];output=out[0];auxiliary=SpeakerArr::kMono;return lastArrangementResult=kResultFalse;}
  if(mode==20){input=output=SpeakerArr::kMono;return lastArrangementResult=kResultOk;}
  if(ni>1)auxiliary=in[1];
  if(mode==9){input=output=SpeakerArr::kMono;return lastArrangementResult=kResultFalse;}
  if(mode==8)return lastArrangementResult=kResultFalse;
  input=in[0];output=out[0];return lastArrangementResult=kResultOk;
 }
 tresult PLUGIN_API getBusArrangement(BusDirection d,int32 i,SpeakerArrangement& a) override {if(d==kInput&&i==buses.unavailableInput)return kResultFalse;if(i==1&&d==kInput){a=auxiliary;return kResultOk;}if(i)return kInvalidArgument;a=d==kInput?input:output;return kResultOk;}
 tresult PLUGIN_API canProcessSampleSize(int32 size) override {return size==kSample32?kResultOk:kResultFalse;}
 uint32 PLUGIN_API getLatencySamples() override {++counters[8];return static_cast<uint32>(latency);}
 tresult PLUGIN_API setupProcessing(ProcessSetup& setup) override {
  ++counters[0];invoke(moonwakeFixture::setupOperation);rate=setup.sampleRate;counters[9]=pthread_main_np();
  if(mode==1)return kInternalError;
  if(mode==10)throw std::runtime_error("fixture prepare exception");
  if(mode==11){ stage=1; const auto until=std::chrono::steady_clock::now()+std::chrono::milliseconds(80);while(!releaseBarrier||std::chrono::steady_clock::now()<until)std::this_thread::yield(); stage=2; }
  if(mode==19&&handler){mode=0;const auto before=counters[8].load();handler->restartComponent(kLatencyChanged);nestedLatencyObservations=counters[8]-before;}
  if(mode==12 && handler){mode=0;handler->restartComponent(kReloadComponent);}
  return kResultOk;
 }
 tresult PLUGIN_API setProcessing(TBool active) override {++counters[active?4:5];if(!active)invoke(moonwakeFixture::processingOffOperation);if(mode==7)return kNotImplemented;return (mode==5&&active)||(mode==6&&!active)?kInternalError:kResultOk;}
 tresult PLUGIN_API process(ProcessData& d) override {++counters[7];for(int b=0;b<d.numOutputs;++b)for(int ch=0;ch<d.outputs[b].numChannels;++ch)for(int n=0;n<d.numSamples;++n)d.outputs[b].channelBuffers32[ch][n]=b<d.numInputs&&ch<d.inputs[b].numChannels?d.inputs[b].channelBuffers32[ch][n]*0.5f:0.f;return kResultOk;}
 uint32 PLUGIN_API getTailSamples() override {return 0;}
 tresult PLUGIN_API setComponentState(IBStream*) override {return kResultOk;}
 int32 PLUGIN_API getParameterCount() override {return 0;}
 tresult PLUGIN_API getParameterInfo(int32,ParameterInfo&) override {return kResultFalse;}
 tresult PLUGIN_API getParamStringByValue(ParamID,ParamValue,String128) override {return kResultFalse;}
 tresult PLUGIN_API getParamValueByString(ParamID,TChar*,ParamValue&) override {return kResultFalse;}
 ParamValue PLUGIN_API normalizedParamToPlain(ParamID,ParamValue value) override {return value;}
 ParamValue PLUGIN_API plainParamToNormalized(ParamID,ParamValue value) override {return value;}
 ParamValue PLUGIN_API getParamNormalized(ParamID) override {return 0;}
 tresult PLUGIN_API setParamNormalized(ParamID,ParamValue) override {return kResultOk;}
 tresult PLUGIN_API setComponentHandler(IComponentHandler* h) override {if(h)h->addRef();if(handler)handler->release();handler=h;return kResultOk;}
 IPlugView* PLUGIN_API createView(FIDString) override {return nullptr;}
};
class Factory final : public IPluginFactory {
 std::atomic<uint32> refs {1};
public:
 tresult PLUGIN_API queryInterface(const TUID id,void** p) override {*p=nullptr;if(same(id,FUnknown::iid)||same(id,IPluginFactory::iid)){*p=this;addRef();return kResultOk;}return kNoInterface;}
 uint32 PLUGIN_API addRef() override {return ++refs;}
 uint32 PLUGIN_API release() override {return --refs;}
 tresult PLUGIN_API getFactoryInfo(PFactoryInfo* i) override {*i=PFactoryInfo("Moonwake Tests","","",PFactoryInfo::kUnicode);return kResultOk;}
 int32 PLUGIN_API countClasses() override {return 1;}
 tresult PLUGIN_API getClassInfo(int32 i,PClassInfo* info) override {if(i)return kInvalidArgument;*info=PClassInfo(cid,PClassInfo::kManyInstances,kVstAudioEffectClass,"Moonwake Restart Fixture");return kResultOk;}
 tresult PLUGIN_API createInstance(FIDString requested,FIDString iid,void** p) override {if(!same(requested,cid))return kResultFalse;auto* f=new Fixture;auto result=f->queryInterface(iid,p);f->release();return result;}
};
Fixture* fixture(void* p){return static_cast<Fixture*>(static_cast<IComponent*>(p));}
}
#define EXPORT extern "C" __attribute__((visibility("default")))
EXPORT IPluginFactory* GetPluginFactory(){static Factory f;return &f;}
EXPORT bool bundleEntry(CFBundleRef){return true;}
EXPORT bool bundleExit(){return true;}
EXPORT int fixtureRequest(void* p,int flags){auto* f=fixture(p);return f->handler?f->handler->restartComponent(flags):kResultFalse;}
EXPORT void fixtureMode(void* p,int mode){auto* f=fixture(p);f->mode=mode;f->stage=0;f->releaseBarrier=0;}
EXPORT int fixtureRead(void* p,int counter){auto* f=fixture(p);if(counter==20)return f->lastInputCount;if(counter==18)return f->nestedLatencyObservations;if(counter==19)return SpeakerArr::getChannelCount(f->auxiliary);if(counter<10)return f->counters[counter].load();if(counter==11)return SpeakerArr::getChannelCount(f->input);if(counter==12)return SpeakerArr::getChannelCount(f->output);if(counter==13)return f->lastArrangementResult;if(counter==moonwakeFixture::stateCallsCounter)return f->stateCalls.load();if(counter==moonwakeFixture::stateRestartsCounter)return f->stateRestarts.load();if(counter==moonwakeFixture::stateRestartResultCounter)return f->stateRestartResult.load();return f->stage.load();}
EXPORT void fixtureRelease(void* p){fixture(p)->releaseBarrier=1;}
EXPORT int fixtureDestroyed(){return destroyed.load();}
EXPORT void fixtureLatency(void* p,int value){fixture(p)->latency=value;}

EXPORT int fixtureCleanupResult(){return cleanupRestartResult.load();}

EXPORT int fixtureDirtyCalls(){return dirtyCalls.load();}
EXPORT int fixtureDirtyResult(){return dirtyResult.load();}
EXPORT void fixtureSetCallback(void* p,int operation,moonwakeFixture::Callback callback,void* context){auto* f=fixture(p);f->callbackOperation=operation;f->callback=callback;f->callbackContext=context;}

EXPORT void fixtureSetNextStateRestoreCallback(moonwakeFixture::Callback callback,void* context){nextStateRestore={callback,context};}

EXPORT int fixtureInitialisations(){return initialisations.load();}
EXPORT int fixtureInitialiseHostReferences(){return initialiseHostReferences.load();}

EXPORT void fixtureSetNextBusConfiguration(int inputBuses,int unavailableInputBus,bool auxiliaryEnabled){nextBusConfiguration={inputBuses,unavailableInputBus,auxiliaryEnabled};}
