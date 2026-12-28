#include "audio/GaplessAudioSource.h"
#include <complex>
#include <filesystem>

namespace
{
constexpr double testRate = 22050.;

juce::AudioBuffer<float> music (double rate, double seconds, double bpm, double note, int channels)
{
    juce::AudioBuffer<float> audio (channels,juce::roundToInt (rate*seconds));
    for (int i = 0; i < audio.getNumSamples(); ++i)
    {
        const auto time = i/rate, beat = time*bpm/60., phase = beat-std::floor (beat);
        const auto attack = std::min (1.,phase*160.)*std::exp (-phase*22.);
        const auto accent = static_cast<int> (beat)%3 == 0 ? 1. : .58;
        const auto click = attack*accent*.49*std::sin (juce::MathConstants<double>::twoPi*1100.*time);
        const auto sustain = .15*std::sin (juce::MathConstants<double>::twoPi*note*time);
        for (int c = 0; c < channels; ++c)
            audio.setSample (c,i,static_cast<float> ((sustain+click)*(1.-c*.045)));
    }
    return audio;
}

bool writeWav (juce::File f,const juce::AudioBuffer<float>& audio,double rate)
{
    const juce::TemporaryFile temporary (f);
    std::unique_ptr<juce::OutputStream> stream = temporary.getFile().createOutputStream();
    if (!stream) return false;
    auto writer = juce::WavAudioFormat{}.createWriterFor (stream,juce::AudioFormatWriterOptions{}
        .withSampleRate (rate).withNumChannels (audio.getNumChannels()).withBitsPerSample (24));
    if (!writer || !writer->writeFromAudioSampleBuffer (audio,0,audio.getNumSamples())) return false;
    writer.reset();
    return temporary.overwriteTargetFileWithTemporary();
}

class DelayedReader final : public PreparedAudioReader
{
public:
    DelayedReader (juce::AudioChannelSet target, double frequency) : layout(target), hz(frequency) {}
    PreparedAudioFormat format() const override
    {
        if (polls.fetch_add(1) < 2) return {};
        return {layout,48000.,48000*12,false,{},{},layout.size()};
    }
    juce::String error() const override { return {}; }
    PreparedRead read (juce::AudioBuffer<float>& dst, juce::int64 start,int count) override
    {
        if (pagePolls.fetch_add(1) < 3) return PreparedRead::pending;
        for (int ch = 0; ch < layout.size(); ++ch)
            for (int i = 0; i < count; ++i)
                dst.setSample(ch,i,static_cast<float>(.2*std::sin(juce::MathConstants<double>::twoPi*hz*static_cast<double>(start+i)/48000.+.24*ch)));
        return PreparedRead::ready;
    }
private:
    juce::AudioChannelSet layout;
    double hz;
    mutable std::atomic_int polls {0};
    std::atomic_int pagePolls {0};
};

class PolyphonicPulseReader final : public PreparedAudioReader
{
public:
    explicit PolyphonicPulseReader (juce::AudioChannelSet channels) : layout(channels) {}
    PreparedAudioFormat format() const override
    { return {layout,testRate,static_cast<juce::int64>(testRate*16),false,{},{},layout.size()}; }
    juce::String error() const override { return {}; }
    PreparedRead read (juce::AudioBuffer<float>& dest,juce::int64 at,int count) override
    {
        for (int i = 0; i < count; ++i)
        {
            const auto t = static_cast<double>(at+i)/testRate;
            const auto beat = t*116./60.;
            const auto phase = beat-std::floor(beat);
            const auto pulse = .49*(static_cast<int>(beat)%3 == 0 ? 1. : .58)
                *std::min(1.,phase*160.)*std::exp(-phase*22.)*std::sin(juce::MathConstants<double>::twoPi*1100.*t);
            for (int ch = 0; ch < layout.size(); ++ch)
                dest.setSample(ch,i,static_cast<float>(pulse+.15*std::sin(juce::MathConstants<double>::twoPi*220.*t+.19*ch)));
        }
        return PreparedRead::ready;
    }
private:
    juce::AudioChannelSet layout;
};

class SongTransitionTests final : public juce::UnitTest
{
public:
    SongTransitionTests() : UnitTest ("Song transitions","song-transition") {}
    void runTest() override
    {
        beginTest ("Measured pulse, tempo ambiguity and source clock");
        const auto a = analyseSongTransition (music (11025,16,120,220,1),11025);
        const auto b = analyseSongTransition (music (11025,16,116,220,1),11025);
        expectWithinAbsoluteError (a.bpm,120.,1.5);
        expectWithinAbsoluteError (b.bpm,116.,1.5);
        expect (a.beatConfidence > .55 && b.beatConfidence > .55);
        auto p = planSongTransition ({SongTransitionMode::intelligent,5.,6.},a,b);
        expectWithinAbsoluteError (p.incomingSpeed,120./116.,.012);
        expectWithinAbsoluteError (a.duration-p.seconds+p.incomingAlignedBeat/p.incomingSpeed,p.outgoingAlignedBeat,.0001);
        expectWithinAbsoluteError (p.sourceTime (p.seconds+.1)-p.sourceTime(p.seconds),.1,1.e-6);
        auto doubled = b; doubled.bpm *= 2;
        expectWithinAbsoluteError (planSongTransition ({SongTransitionMode::intelligent,5.,6.},a,doubled).incomingSpeed,p.incomingSpeed,.001);
        auto free = b; free.tempoVariation = .12;
        expectEquals (planSongTransition ({SongTransitionMode::intelligent,5.,6.},a,free).incomingSpeed,1.);
        auto conflict = b; auto tonal = a;
        tonal.key = 0; tonal.keyConfidence = 1; conflict.key = 6; conflict.keyConfidence = 1;
        expectEquals (planSongTransition ({SongTransitionMode::intelligent,5.,6.},tonal,conflict).incomingSpeed,1.);

        const auto temp = juce::File (std::filesystem::temp_directory_path().string()).getNonexistentChildFile ("moonwake-transition","",false);
        expect (temp.createDirectory().wasOk());
        const juce::ScopeGuard cleanup {[&]{ temp.deleteRecursively(); }};
        const auto first = temp.getChildFile ("first.wav"), second = temp.getChildFile ("second.wav");
        expect (writeWav (first,music(testRate,16,120,220,2),testRate));
        expect (writeWav (second,music(24000,16,116,220,2),24000));
        const auto exportPath = juce::SystemStats::getEnvironmentVariable ("MOONWAKE_TRANSITION_EXPORT",{});
        if (exportPath.isNotEmpty())
        {
            const juce::File directory (exportPath);
            directory.createDirectory();
            first.copyFileTo (directory.getChildFile ("source-120.wav"));
            second.copyFileTo (directory.getChildFile ("source-116.wav"));
        }
        beginTest ("Multichannel pitch-preserving render and coherent routing");
        for (const bool highQuality : { false, true })
        for (const auto layout : { OutputLayout::stereo,OutputLayout::fiveOne,OutputLayout::fiveOneTwo,OutputLayout::sevenOneTwo })
        {
            SongTransitionPreparation worker;
            const auto channels = toAudioChannelSet (layout);
            worker.request ({first,1},{second,2},channels,{SongTransitionMode::intelligent,5.,6.},testRate,highQuality);
            auto r = worker.ready();
            const auto deadline = juce::Time::getMillisecondCounterHiRes()+16000.;
            while (!r && juce::Time::getMillisecondCounterHiRes()<deadline) { juce::Thread::sleep(5); r = worker.ready(); }
            expect (r != nullptr);
            if (!r) continue;
            expectWithinAbsoluteError (r->plan.incomingSpeed,120./116.,.012);
            expectEquals (r->incoming.getNumChannels(),channels.size());
            expectWithinAbsoluteError (r->incomingResumeSeconds,r->plan.sourceTime(r->incoming.getNumSamples()/testRate),1.e-6);
            for (int ch = 2; ch < channels.size(); ++ch) expect (r->incoming.getMagnitude(ch,0,r->incoming.getNumSamples()) < .0001f);
            // Compare the fundamental to two neighbouring semitones in a sustained interval.
            const auto energy = [&] (double hz)
            {
                std::complex<double> sum {};
                for (int i = 0; i < static_cast<int> (.25*testRate); ++i)
                    sum += static_cast<double>(r->incoming.getSample(0,static_cast<int>(.65*testRate)+i))
                           *std::polar (1.,juce::MathConstants<double>::twoPi*hz*i/testRate);
                return std::abs(sum);
            };
            expect (energy(220.) > 4*std::max (energy(207.65),energy(233.08)));
            worker.cancel();
            expect (worker.ready() == nullptr);
        }
        beginTest ("Pending remote pages retain independent multichannel phase above outgoing Nyquist");
        for (const auto layout : { OutputLayout::stereo,OutputLayout::fiveOne,OutputLayout::fiveOneTwo,OutputLayout::sevenOneTwo })
        {
            const auto target = toAudioChannelSet(layout);
            AudioPlaybackItem remote;
            remote.openRemote = [] (auto channels) { return std::make_shared<DelayedReader>(channels,15000.); };
            SongTransitionPreparation worker;
            worker.request({first,1},remote,target,{SongTransitionMode::crossfade,3.,6.},48000.);
            auto result = worker.ready();
            const auto until = juce::Time::getMillisecondCounterHiRes()+5000.;
            while (!result && juce::Time::getMillisecondCounterHiRes()<until) { juce::Thread::sleep(4); result=worker.ready(); }
            expect(result != nullptr);
            if (!result) continue;
            for (int ch = 0; ch < target.size(); ++ch)
            {
                const auto predicted = .2*std::sin(juce::MathConstants<double>::twoPi*15000.*491/48000.+.24*ch);
                expectWithinAbsoluteError(static_cast<double>(result->incoming.getSample(ch,491)),predicted,.0001);
            }
        }
        beginTest ("The high-quality overlap and continuation reject tones above output Nyquist");
        {
            AudioPlaybackItem remote;
            remote.openRemote = [] (auto channels) { return std::make_shared<DelayedReader> (channels, 15000.); };
            SongTransitionPreparation worker;
            worker.request ({first, 1}, remote, juce::AudioChannelSet::stereo(),
                            {SongTransitionMode::crossfade, 3., 6.}, testRate, true);
            const auto until = juce::Time::getMillisecondCounterHiRes() + 5000.;
            while (! worker.ready() && juce::Time::getMillisecondCounterHiRes() < until) juce::Thread::sleep (4);
            const auto result = worker.ready();
            expect (result != nullptr);
            if (result)
            {
                expect (result->incoming.getMagnitude (128, result->incoming.getNumSamples() - 128) < .00001f);
                expect (result->continuation.getMagnitude (0, result->continuation.getNumSamples()) < .00001f);
                expectWithinAbsoluteError (result->incomingResumeSeconds, 3., .00001);
            }
        }
        beginTest ("One multichannel stretch preserves interspeaker phase on a sustained tone");
        const auto target = toAudioChannelSet(OutputLayout::sevenOneTwo);
        AudioPlaybackItem phased;
        phased.openRemote = [] (auto channels) { return std::make_shared<PolyphonicPulseReader>(channels); };
        SongTransitionPreparation phaseWorker;
        phaseWorker.request({first,1},phased,target,{SongTransitionMode::intelligent,5.,6.},testRate);
        auto phasedResult = phaseWorker.ready();
        const auto phaseDeadline = juce::Time::getMillisecondCounterHiRes()+15000.;
        while (!phasedResult && juce::Time::getMillisecondCounterHiRes()<phaseDeadline)
        { juce::Thread::sleep(5); phasedResult = phaseWorker.ready(); }
        expect(phasedResult != nullptr);
        if (phasedResult)
        {
            expectWithinAbsoluteError(phasedResult->plan.incomingSpeed,120./116.,.012);
            const auto phasor = [&] (int channel)
            {
                std::complex<double> value {};
                for (int i = 0; i < static_cast<int>(testRate*.25); ++i)
                    value += static_cast<double>(phasedResult->incoming.getSample(channel,static_cast<int>(.65*testRate)+i))
                        *std::polar(1.,-juce::MathConstants<double>::twoPi*220.*i/testRate);
                return value;
            };
            const auto reference = phasor(0);
            for (int ch = 1; ch < target.size(); ++ch)
            {
                const auto relative = phasor(ch)/reference;
                expectWithinAbsoluteError(std::abs(relative),1.,.03);
                expectWithinAbsoluteError(std::arg(relative),.19*ch,.05);
            }
        }
        beginTest ("Consumed PCM hands off once at incoming source time");
        juce::AudioFormatManager formats; formats.registerBasicFormats();
        juce::TimeSliceThread thread ("Transition test"); thread.startThread();
        GaplessAudioSource source (formats,thread);
        source.prepareToPlay (256,testRate);
        source.setSongTransitionSettings ({SongTransitionMode::intelligent,5.,6.});
        expect (source.loadPlan ({{{first,1},{second,2}},-1}));
        juce::AudioBuffer<float> block (2,256), rendered (2,juce::roundToInt(32*testRate));
        int frames = 0, handoffs = 0;
        uint64_t token = 1;
        double resumed = 0;
        int underruns = 0;
        // Simulate a buffered pause while analysis runs independently of the consumption clock.
        juce::Thread::sleep (500);
        const auto initial = source.progress();
        expectEquals (initial.positionSeconds,0.);
        expect (source.displayClock().incomingToken == 0);
        double lastIncoming = 0, lastWeight = 0, midpoint = 0;
        bool monotonic = true;
        const auto deadline = juce::Time::getMillisecondCounterHiRes()+9000.;
        while (!source.progress().finished && frames+256<=rendered.getNumSamples() && juce::Time::getMillisecondCounterHiRes()<deadline)
        {
            const auto before = source.getNextReadPosition();
            source.getNextAudioBlock ({ &block,0,256 });
            const auto consumed = static_cast<int> (source.getNextReadPosition()-before);
            for (int ch = 0; ch < 2; ++ch) rendered.copyFrom (ch,frames,block,ch,0,consumed);
            frames += consumed;
            const auto clock = source.displayClock();
            const auto progress = clock.current;
            if (clock.incomingToken != 0)
            {
                monotonic &= clock.incomingToken == 2 && progress.token == 1 && clock.incomingLength > 15.99
                    && clock.incomingPosition >= lastIncoming && clock.overlap >= lastWeight;
                if (lastWeight < .5 && clock.overlap >= .5) midpoint = progress.positionSeconds;
                lastIncoming = clock.incomingPosition;
                lastWeight = clock.overlap;
            }
            if (progress.token != token) { ++handoffs; resumed = progress.positionSeconds; token = progress.token; }
            if (consumed < 256 && !progress.finished) ++underruns;
            juce::Thread::sleep(1);
        }
        expect (source.progress().finished);
        expectEquals (handoffs,1);
        expect (monotonic && lastWeight > .99 && midpoint > 13.4 && midpoint < 14.6);
        expectWithinAbsoluteError (lastIncoming, resumed, .02);
        expectEquals (underruns,0);
        expect (resumed > 2. && resumed < 5.5);
        expectWithinAbsoluteError (frames/testRate,32.-resumed,.025);
        expect (rendered.getMagnitude (0,0,frames) <= 1.0001f);
        if (exportPath.isNotEmpty())
        {
            rendered.setSize (2,frames,true);
            writeWav (juce::File(exportPath).getChildFile("intelligent-transition.wav"),rendered,testRate);
        }
        expect (source.seekToSeconds (2.));
        expectWithinAbsoluteError (source.progress().positionSeconds,2.,1./testRate);
        beginTest ("Queue replacement during an audible overlap preserves the outgoing cursor");
        source.setSongTransitionSettings ({SongTransitionMode::crossfade,4.,0.});
        auto firstGain = std::make_shared<std::atomic<float>>(0.f);
        expect(source.loadPlan({{{first,1,firstGain},{second,2}},-1},9.));
        juce::Thread::sleep(100);
        const auto until = juce::Time::getMillisecondCounterHiRes()+6000.;
        while (source.progress().positionSeconds < 14. && juce::Time::getMillisecondCounterHiRes()<until)
        { source.getNextAudioBlock({&block,0,256}); juce::Thread::sleep(1); }
        const auto beforeEdit = source.progress();
        const auto beforeDisplay = source.displayClock();
        expect (beforeDisplay.incomingToken == 2);
        expectWithinAbsoluteError (beforeDisplay.overlap, .5, .01);
        expect (source.setUpcoming ({{second, 5}}, -1, beforeEdit));
        expect (source.displayClock().incomingToken == 5);
        expectWithinAbsoluteError (source.displayClock().incomingPosition, beforeDisplay.incomingPosition, .001);
        const auto lastSample = block.getSample(0,255);
        AudioPlaybackItem replacement {first,3,std::make_shared<std::atomic<float>>(0.f)};
        expect(source.setUpcoming({replacement},-1,source.progress()));
        expect (source.displayClock().incomingToken == 0);
        expect(source.setUpcoming({replacement,{second,4}},-1,source.progress()));
        expectWithinAbsoluteError(source.progress().positionSeconds,beforeEdit.positionSeconds,.001);
        source.getNextAudioBlock({&block,0,256});
        expect(std::abs(block.getSample(0,0)-lastSample)<.12f);
        expect(block.getRMSLevel(0,0,256) > .02f);
        firstGain->store(1.f);
        while (source.progress().token == 1 && juce::Time::getMillisecondCounterHiRes()<until)
        { source.getNextAudioBlock({&block,0,256}); juce::Thread::sleep(1); }
        expectEquals(static_cast<int>(source.progress().token),3);
        expect(source.progress().positionSeconds < .05);
        beginTest ("Changing the representation behind a track ID discards its previously pinned cursor");
        AudioPlaybackItem oldRepresentation {second,2};
        oldRepresentation.trackIdentity = "same-id";
        oldRepresentation.representationIdentity = "quality-1";
        expect(source.loadPlan({{{first,1},oldRepresentation},-1},9.));
        juce::Thread::sleep(100);
        const auto representationDeadline = juce::Time::getMillisecondCounterHiRes()+6000.;
        while (source.progress().positionSeconds < 14. && juce::Time::getMillisecondCounterHiRes()<representationDeadline)
        { source.getNextAudioBlock({&block,0,256}); juce::Thread::sleep(1); }
        auto changed = oldRepresentation;
        changed.representationIdentity = "quality-2";
        changed.token = 7;
        expect(source.setUpcoming({changed},-1,source.progress()));
        while (source.progress().token == 1 && juce::Time::getMillisecondCounterHiRes()<representationDeadline)
        { source.getNextAudioBlock({&block,0,256}); juce::Thread::sleep(1); }
        expectEquals(static_cast<int>(source.progress().token),7);
        expect(source.progress().positionSeconds < .05);
        beginTest ("A resampled handoff retains the incoming signal while the live cursor settles");
        const auto silenceFile = temp.getChildFile("silence.wav");
        const auto constantFile = temp.getChildFile("constant.wav");
        juce::AudioBuffer<float> constant(2,220500);
        constant.clear();
        expect(writeWav(silenceFile,constant,22050.));
        for (int ch = 0; ch < 2; ++ch) std::fill_n(constant.getWritePointer(ch),constant.getNumSamples(),.4f);
        expect(writeWav(constantFile,constant,22050.));
        source.clear();
        source.prepareToPlay(256,48000.);
        source.setSongTransitionSettings({SongTransitionMode::crossfade,2.,0.});
        expect(source.loadPlan({{{silenceFile,1},{constantFile,2}},-1},5.));
        juce::Thread::sleep(100);
        float maximumError = 0;
        const auto spliceDeadline = juce::Time::getMillisecondCounterHiRes()+6000.;
        while (source.getNextReadPosition() < 240512 && juce::Time::getMillisecondCounterHiRes()<spliceDeadline)
        {
            const auto at = source.getNextReadPosition();
            source.getNextAudioBlock({&block,0,256});
            for (int i = 0; i < 256; ++i)
                if (std::abs(at+i-240000) < 480)
                    maximumError = std::max(maximumError,std::abs(block.getSample(0,i)-.4f));
            juce::Thread::sleep(1);
        }
        expect(source.getNextReadPosition() >= 240512);
        expect(maximumError < .002f,juce::String(maximumError,6));

        beginTest ("A late normalization update continues smoothly through the incoming handoff");
        auto incomingGain = std::make_shared<std::atomic<float>> (.25f);
        expect (source.loadPlan ({{{silenceFile, 1}, {constantFile, 2, incomingGain}}, -1}, 5.));
        juce::Thread::sleep (100);
        const auto gainDeadline = juce::Time::getMillisecondCounterHiRes() + 6000.;
        while (source.getNextReadPosition() < 239500 && juce::Time::getMillisecondCounterHiRes() < gainDeadline)
        {
            source.getNextAudioBlock ({&block, 0, 256});
            juce::Thread::sleep (1);
        }
        expectEquals (static_cast<int> (source.progress().token), 1);
        auto previous = block.getSample (0, 255);
        expectWithinAbsoluteError (previous, .1f, .001f);
        incomingGain->store (1.f);
        float largestStep = 0;
        for (int i = 0; i < 6; ++i)
        {
            source.getNextAudioBlock ({&block, 0, 256});
            for (int n = 0; n < 256; ++n)
            {
                const auto current = block.getSample (0, n);
                largestStep = std::max (largestStep, std::abs (current - previous));
                previous = current;
            }
            juce::Thread::sleep (1);
        }
        expectEquals (static_cast<int> (source.progress().token), 2);
        expect (largestStep < .0005f, juce::String (largestStep, 6));
        expectWithinAbsoluteError (previous, .4f, .001f);
        source.clear();

        beginTest ("Spatial playback preserves incoming surround channels throughout a crossfade");
        const auto surround = juce::AudioChannelSet::create5point1();
        const auto rearChannel = surround.getChannelIndexForType (juce::AudioChannelSet::rightSurround);
        AudioPlaybackItem surroundTrack { {}, 3 };
        surroundTrack.openRemote = [surround] (auto) { return std::make_shared<PolyphonicPulseReader> (surround); };
        Spatial::Settings point;
        point.mode = Spatial::Mode::point;
        source.setSpatialSettings (point);
        source.setDestinationLayout (surround);
        source.prepareToPlay (256, testRate);
        expect (source.loadPlan ({{{silenceFile, 1}, surroundTrack}, -1}, 2.));
        juce::AudioBuffer<float> output (surround.size(), 256);
        juce::Thread::sleep (150);
        const auto timeout = juce::Time::getMillisecondCounterHiRes() + 6000;
        float incomingLevel = 0;
        while (source.progress().positionSeconds < 9.8 && source.progress().token == 1
               && juce::Time::getMillisecondCounterHiRes() < timeout)
        {
            source.getNextAudioBlock ({ &output, 0, 256 });
            if (source.progress().token == 1)
                incomingLevel = std::max (incomingLevel, output.getRMSLevel (rearChannel, 0, 256));
            juce::Thread::sleep (1);
        }
        expect (incomingLevel > .06f, source.getSongTransitionStatus().previous.decision);
        source.clear();
    }
};
static SongTransitionTests tests;
}
