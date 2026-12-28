#include "SongTransition.h"
#include "audio/PlaybackFormats.h"
#include "GaplessAudioSource.h"
#include "PlaybackSinc.h"
#include <signalsmith-stretch.h>
#include <juce_dsp/juce_dsp.h>
#include <juce_cryptography/juce_cryptography.h>
#include <cstring>
#include <numeric>
#include <deque>
#include <thread>
#include <condition_variable>

SongTransitionSettings SongTransitionSettings::sanitised() const noexcept
{
    return { mode == SongTransitionMode::crossfade || mode == SongTransitionMode::intelligent ? mode : SongTransitionMode::gapless,
             juce::jlimit (1., 12., std::isfinite (overlapSeconds) ? overlapSeconds : 5.),
             juce::jlimit (0., 12., std::isfinite (maximumTempoChangePercent) ? maximumTempoChangePercent : 6.) };
}

double SongTransitionPlan::sourceTime (double t) const noexcept
{
    t = std::max (0., t);
    const auto ramp = restoreEnd - restoreStart;
    const auto during = juce::jlimit (0., std::max (0., ramp), t - restoreStart);
    return t + (incomingSpeed - 1.) * (std::min (t, restoreStart) + during
                - (ramp > 0 ? during * during / (2. * ramp) : 0.));
}

namespace
{
constexpr double featureRate = 11025.;
constexpr int fftSize = 1024, hop = 110;
using Cancel = std::function<bool()>;

double correlation (const std::vector<float>& flux, int lag, int first, int last)
{
    double product = 0, left = 0, right = 0;
    for (int i = first + lag; i < last; ++i)
    {
        const double a = flux[static_cast<size_t> (i)], b = flux[static_cast<size_t> (i - lag)];
        product += a*b; left += a*a; right += b*b;
    }
    return product / std::sqrt (std::max (1.e-20, left * right));
}

int bestLag (const std::vector<float>& flux, int first, int last, int low, int high)
{
    int best = low;
    double strength = -1;
    for (int lag = low; lag <= high; ++lag)
    {
        const auto score = correlation (flux, lag, first, last);
        if (score > strength) { strength = score; best = lag; }
    }
    return best;
}
}

TransitionFeatures analyseSongTransition (const juce::AudioBuffer<float>& mono, double rate, const Cancel& cancelled)
{
    TransitionFeatures f;
    if (mono.getNumChannels() < 1 || rate <= 0) return f;
    const auto n = mono.getNumSamples();
    f.duration = n / rate;
    f.rms = mono.getRMSLevel (0, 0, n);
    const float* x = mono.getReadPointer (0);
    const auto threshold = std::max (1.e-5, f.rms * .025);
    int start = 0, end = n;
    while (start < end && std::abs (x[start]) < threshold) ++start;
    while (end > start && std::abs (x[end-1]) < threshold) --end;
    f.audibleStart = start / rate; f.audibleEnd = end / rate;
    if (end == start) return f;

    juce::dsp::FFT fft (10);
    juce::dsp::WindowingFunction<float> window (fftSize, juce::dsp::WindowingFunction<float>::hann);
    std::array<float, fftSize*2> bins {};
    std::array<float, fftSize/2> previous {};
    std::array<double, 12> chroma {};
    std::vector<float> flux;
    for (int pos = 0; pos + fftSize <= n; pos += hop)
    {
        if (cancelled && cancelled()) return {};
        std::copy_n (x + pos, fftSize, bins.begin());
        window.multiplyWithWindowingTable (bins.data(), fftSize);
        fft.performFrequencyOnlyForwardTransform (bins.data(), true);
        double rise = 0;
        for (int bin = 1; bin < fftSize/2 - 1; ++bin)
        {
            const auto index = static_cast<size_t> (bin);
            const auto magnitude = std::log1p (bins[index]);
            rise += std::max (0.f, magnitude - previous[index]);
            previous[index] = magnitude;
            const auto hz = bin * rate / fftSize;
            if (hz < 65 || hz > 2200 || bins[index] <= bins[index-1] || bins[index] < bins[index+1]) continue;
            const auto correction = .5 * (bins[index-1] - bins[index+1]) /
                std::min (-1.e-12, static_cast<double> (bins[index-1] - 2*bins[index] + bins[index+1]));
            const auto midi = std::lround (69. + 12. * std::log2 ((bin + correction) * rate / (fftSize * 440.)));
            chroma[static_cast<size_t> ((midi % 12 + 12) % 12)] += bins[index];
        }
        flux.push_back (pos == 0 ? 0.f : static_cast<float> (rise));
        f.envelope.push_back (mono.getRMSLevel (0, pos, fftSize));
    }
    constexpr std::array<double, 12> major {6.35,2.23,3.48,2.33,4.38,4.09,2.52,5.19,2.39,3.66,2.29,2.88};
    constexpr std::array<double, 12> minor {6.33,2.68,3.52,5.38,2.60,3.53,2.54,4.75,3.98,2.69,3.34,3.17};
    double best = -2, second = -2;
    const auto mean = std::accumulate (chroma.begin(), chroma.end(), 0.) / 12.;
    for (int key = 0; key < 24; ++key)
    {
        const auto& profile = key < 12 ? major : minor;
        const auto avg = std::accumulate (profile.begin(), profile.end(), 0.) / 12.;
        double num = 0, a2 = 0, b2 = 0;
        for (int note = 0; note < 12; ++note)
        {
            auto a = chroma[static_cast<size_t> ((note + key) % 12)] - mean, b = profile[static_cast<size_t> (note)] - avg;
            num += a*b; a2 += a*a; b2 += b*b;
        }
        const auto score = num / std::sqrt (std::max (1.e-18, a2*b2));
        if (score > best) { second = best; best = score; f.key = key; }
        else second = std::max (second, score);
    }
    f.keyConfidence = juce::jlimit (0., 1., std::max (0., best) * (best-second) * 5.);
    const auto frames = static_cast<int> (flux.size());
    const auto step = hop / rate;
    if (frames < 8 || f.duration < 3.) return f;
    const auto meanFlux = std::accumulate (flux.begin(), flux.end(), 0.) / frames;
    std::vector<float> strengths;
    for (int i = 1; i+1 < frames; ++i)
    {
        const auto index = static_cast<size_t> (i);
        if (flux[index] < meanFlux*1.4 || flux[index] < .0001f || flux[index] < flux[index-1] || flux[index] <= flux[index+1]) continue;
        const auto time = (i * hop + fftSize*.5) / rate;
        if (! f.onsets.empty() && time-f.onsets.back() < .085)
        {
            if (flux[index] > strengths.back()) { strengths.back() = flux[index]; f.onsets.back() = time; }
        }
        else { f.onsets.push_back (time); strengths.push_back (flux[index]); }
    }
    f.onsetDensity = static_cast<double> (f.onsets.size()) / f.duration;
    if (f.onsets.size() < 5) return f;
    const auto low = static_cast<int> (.33 / step), high = static_cast<int> (.90 / step);
    const auto lag = bestLag (flux, 0, frames, low, high);
    double period = lag * step;
    // Refine frame-quantised periodicity using observed onsets spanning several beats.
    std::vector<double> periods;
    for (size_t i = 0; i < f.onsets.size(); ++i)
        for (size_t j = i+1; j < f.onsets.size(); ++j)
        {
            const auto delta = f.onsets[j]-f.onsets[i];
            const auto beats = std::round (delta/period);
            if (beats >= 2 && std::abs (delta-beats*period) < .05) periods.push_back (delta/beats);
        }
    if (! periods.empty()) { auto mid = periods.begin()+static_cast<ptrdiff_t> (periods.size()/2); std::nth_element (periods.begin(), mid, periods.end()); period = *mid; }
    std::complex<double> phase {};
    double total = 0;
    for (size_t i = 0; i < f.onsets.size(); ++i)
    {
        phase += std::polar (static_cast<double> (strengths[i]), juce::MathConstants<double>::twoPi*f.onsets[i]/period);
        total += strengths[i];
    }
    f.beatPhase = std::fmod (std::arg (phase) / juce::MathConstants<double>::twoPi * period + period, period);
    f.bpm = 60./period;
    const auto localLag = [&] (int from, int to)
    { return bestLag (flux, from, to, std::max (low, int (lag*.8)), std::min (high, int (lag*1.2))); };
    f.tempoVariation = std::abs (localLag (0, frames/2) - localLag (frames/2, frames)) / static_cast<double> (lag);
    f.beatConfidence = std::sqrt (std::max (0., correlation (flux, lag, 0, frames))*std::abs (phase)/std::max (1.e-12,total));
    for (int meter : {3, 4})
    {
        if (f.duration < 3*meter*period) continue;
        std::vector<double> energy (static_cast<size_t> (meter)), counts (static_cast<size_t> (meter));
        for (size_t i = 0; i < f.onsets.size(); ++i)
        {
            const auto beat = std::round ((f.onsets[i]-f.beatPhase)/period);
            if (std::abs (f.onsets[i] - f.beatPhase - beat*period) > .06) continue;
            const auto b = static_cast<size_t> ((static_cast<int> (beat)%meter+meter)%meter);
            energy[b] += strengths[i]; ++counts[b];
        }
        if (*std::min_element (counts.begin(), counts.end()) < 3) continue;
        for (size_t i = 0; i < energy.size(); ++i) energy[i] /= counts[i];
        const auto peak = static_cast<int> (std::max_element (energy.begin(), energy.end())-energy.begin());
        const auto top = energy[static_cast<size_t> (peak)]; energy[static_cast<size_t> (peak)] = 0;
        const auto contrast = (top-*std::max_element (energy.begin(),energy.end()))/std::max (1.e-12,top);
        if (contrast > f.accentConfidence) { f.accentConfidence = contrast; f.accentPeriod = period*meter; f.accentPhase = f.beatPhase + peak*period; }
    }
    // A bar accent is insufficient to infer a phrase. Look for a sustained
    // envelope change across complete neighbouring bars at that same phase.
    if (f.accentConfidence > .32 && f.accentPeriod > 0)
    {
        const auto level = [&] (double begin, double finish)
        {
            const auto lo = static_cast<size_t> (juce::jlimit(0,frames-1,juce::roundToInt(begin/step)));
            const auto hi = static_cast<size_t> (juce::jlimit(0,frames,juce::roundToInt(finish/step)));
            return hi > lo ? std::accumulate(f.envelope.begin()+static_cast<ptrdiff_t>(lo),
                f.envelope.begin()+static_cast<ptrdiff_t>(hi),0.)/static_cast<double>(hi-lo) : 0.;
        };
        for (double bar = f.accentPhase + f.accentPeriod; bar+f.accentPeriod < f.duration; bar += f.accentPeriod)
        {
            const auto half = f.accentPeriod*.5;
            const auto a = level(bar-2*half,bar-half), b = level(bar-half,bar);
            const auto c = level(bar,bar+half), d = level(bar+half,bar+2*half);
            const auto change = std::min(std::abs(c-b),std::abs(d-a));
            const auto variation = std::abs(a-b)+std::abs(c-d)+f.rms*.15+.0001;
            if ((c-b)*(d-a) <= 0 || change < 2.*variation) continue;
            f.phraseBoundaries.push_back(bar);
            f.phraseConfidence = std::max (f.phraseConfidence, change/(change+variation)*f.beatConfidence);
        }
    }
    return f;
}

SongTransitionPlan planSongTransition (SongTransitionSettings settings, const TransitionFeatures& tail, const TransitionFeatures& head)
{
    settings = settings.sanitised();
    SongTransitionPlan p;
    if (settings.mode == SongTransitionMode::gapless) return p;
    if (std::min(tail.duration,head.duration) < 6.)
    { p.decision = "Gapless: short track"; return p; }
    p.seconds = std::min ({settings.overlapSeconds, tail.duration*.45, head.duration*.45});
    if (p.seconds < .5) { p.seconds = 0; return p; }
    p.decision = "Crossfade";
    if (settings.mode == SongTransitionMode::crossfade) return p;
    const auto shorter = [&] (const char* why)
    { p.seconds = std::min (p.seconds, 2.); p.decision = why; return p; };
    if (tail.duration-tail.audibleEnd > p.seconds*.7 || head.audibleStart > p.seconds*.7)
        return shorter ("Crossfade: quiet boundary");
    if (tail.onsetDensity > std::max(2.,head.onsetDensity*3.) || head.onsetDensity > std::max(2.,tail.onsetDensity*3.))
        return shorter ("Crossfade: contrasting onset density");
    if (tail.beatConfidence < .55 || head.beatConfidence < .55 || tail.tempoVariation > .06 || head.tempoVariation > .06)
        return shorter ("Crossfade: uncertain or varying pulse");
    if (tail.keyConfidence > .38 && head.keyConfidence > .38)
    {
        const auto a = (tail.key%12 + (tail.key >= 12 ? 3 : 0))%12;
        const auto b = (head.key%12 + (head.key >= 12 ? 3 : 0))%12;
        const auto interval = (a-b+12)%12;
        if (interval != 0 && interval != 5 && interval != 7) return shorter ("Crossfade: tonal conflict");
    }
    double ratio = tail.bpm/head.bpm;
    for (double candidate : {ratio*.5, ratio*2})
        if (std::abs (std::log2 (candidate)) < std::abs (std::log2 (ratio))) ratio = candidate;
    if (std::abs (ratio-1.) > settings.maximumTempoChangePercent*.01)
        return shorter ("Crossfade: tempo difference exceeds limit");
    const auto beat = 60./tail.bpm;
    // Align a pair of observed beats by moving the start of the overlap, preserving both source endpoints.
    auto best = std::numeric_limits<double>::infinity();
    for (const auto a : tail.onsets)
        for (const auto b : head.onsets)
        {
            if (b > p.seconds*.45) break;
            if (std::abs (std::remainder (a-tail.beatPhase, beat)) > .055 ||
                std::abs (std::remainder (b-head.beatPhase, 60./head.bpm)) > .055) continue;
            const auto seconds = tail.duration-a+b/ratio;
            if (seconds > p.seconds || seconds < p.seconds*.60) continue;
            auto score = (p.seconds-seconds)/p.seconds;
            if (tail.accentConfidence > .35 && head.accentConfidence > .35)
                score += .2 * (std::abs (std::remainder (a-tail.accentPhase,tail.accentPeriod))/tail.accentPeriod
                             + std::abs (std::remainder (b-head.accentPhase,head.accentPeriod))/head.accentPeriod);
            if (!tail.envelope.empty() && !head.envelope.empty())
            {
                const auto level = [] (const TransitionFeatures& f, double t)
                { return f.envelope[std::min (f.envelope.size()-1, static_cast<size_t> (t/f.duration*static_cast<double> (f.envelope.size())))]; };
                score += .04 * std::abs (std::log ((.001+level(tail,a))/(.001+level(head,b))));
            }
            if (score < best) { best = score; p.outgoingAlignedBeat = a; p.incomingAlignedBeat = b; }
        }
    if (! std::isfinite (best)) return shorter ("Crossfade: insufficient aligned beats");
    p.seconds = tail.duration-p.outgoingAlignedBeat+p.incomingAlignedBeat/ratio;
    p.incomingSpeed = ratio;
    p.restoreStart = std::max (p.incomingAlignedBeat/ratio, p.seconds*.48);
    if (head.accentConfidence > .35)
    {
        const auto accent = head.accentPhase + std::ceil ((p.restoreStart*ratio-head.accentPhase)/head.accentPeriod)*head.accentPeriod;
        if (accent/ratio < p.seconds*.74) p.restoreStart = accent/ratio;
    }
    if (head.phraseConfidence > .55)
        for (auto phrase : head.phraseBoundaries)
            if (phrase/ratio >= p.incomingAlignedBeat/ratio && phrase/ratio >= p.seconds*.35 && phrase/ratio <= p.seconds*.78)
            { p.restoreStart = phrase/ratio; break; }
    p.restoreEnd = std::max (p.restoreStart, p.seconds*.90);
    p.decision = "Beat-aligned overlap";
    return p;
}

namespace
{
struct Input
{
    std::unique_ptr<ChannelMappedAudioSource> source;
    double rate = 0;
    juce::int64 frames = 0;
    juce::String cacheKey;
    juce::File file;
    TrackFileStamp stamp;
    bool valid() const { return stamp.identity.isEmpty() || stamp.matches (file); }
};

Input openInput (const AudioPlaybackItem& item, juce::AudioChannelSet layout, juce::AudioFormatManager& formats, const Cancel& cancelled)
{
    Input in;
    if (item.usesPreparedReader())
    {
        auto reader = item.openRemote (layout);
        if (! reader || reader->error().isNotEmpty()) return {};
        auto f = reader->format();
        while (f.frames == 0 && !cancelled() && reader->error().isEmpty())
        { juce::Thread::sleep (8); f = reader->format(); }
        if (f.frames <= 0 || f.sampleRate <= 0 || (f.targetSpecific && f.layout != layout)
            || (item.programme.isNotEmpty() && item.programme != f.programme)) return {};
        in.rate = f.sampleRate; in.frames = f.frames;
        in.source = std::make_unique<ChannelMappedAudioSource> (std::move (reader), layout);
    }
    else
    {
        in.file = item.file; in.stamp = trackFileStamp (item.file);
        if (in.stamp.identity.isEmpty() || (item.ordinaryVersion && *item.ordinaryVersion != in.stamp)) return {};
        std::unique_ptr<juce::AudioFormatReader> reader (formats.createReaderFor (item.file));
        if (! reader || reader->sampleRate <= 0 || reader->lengthInSamples <= 0) return {};
        if (item.cueRange && ! item.cueRange->restrictReader (reader)) return {};
        in.rate = reader->sampleRate; in.frames = reader->lengthInSamples;
        in.cacheKey = in.stamp.identity + ":" + juce::String (in.stamp.size) + ":" + juce::String (in.stamp.modifiedAtMs)
            + ":" + juce::String (reader->bitsPerSample) + ":" + juce::String (in.rate) + ":" + layout.getDescription();
        if (item.cueRange) in.cacheKey += ":cue:" + item.cueRange->key();
        in.source = std::make_unique<ChannelMappedAudioSource> (std::move (reader), layout);
    }
    in.source->prepareToPlay (2048, in.rate);
    return in;
}

// Keep pending pages distinguishable from silence during JUCE sample-rate conversion.
struct ReadWindow final : juce::AudioSource
{
    ReadWindow (ChannelMappedAudioSource& s, const Cancel& cancel) : source (s), cancelled (cancel) {}
    void prepareToPlay (int, double) override {}
    void releaseResources() override {}
    void getNextAudioBlock (const juce::AudioSourceChannelInfo& info) override
    {
        const auto at = source.getNextReadPosition();
        auto status = source.readBlock (info);
        while (status == PreparedRead::pending && !cancelled())
        {
            juce::Thread::sleep (8);
            source.setNextReadPosition (at);
            status = source.readBlock (info);
        }
        failed = failed || status != PreparedRead::ready;
    }
    ChannelMappedAudioSource& source;
    const Cancel& cancelled;
    bool failed = false;
};

enum class WindowMode { analysis, standard, highQuality };

bool readWindow (Input& input, juce::int64 at, double outputRate, int frames, int channels,
                 WindowMode mode, juce::AudioBuffer<float>& output, const Cancel& cancelled)
{
    input.source->setNextReadPosition (at);
    ReadWindow reader (*input.source,cancelled);
    const bool mono = mode == WindowMode::analysis;
    output.setSize (mono ? 1 : channels, frames);
    if (mode == WindowMode::highQuality && ! juce::exactlyEqual (input.rate, outputRate))
    {
        const auto ratio = input.rate / outputRate;
        PlaybackSinc sinc;
        sinc.prepare (ratio);
        const auto margin = sinc.lookahead();
        juce::AudioBuffer<float> window (channels, static_cast<int> (std::ceil (1024 * ratio)) + 2 * margin + 1);
        double first = 0;
        int retained = 0;
        for (int pos = 0; pos < frames; pos += 1024)
        {
            if (cancelled()) return false;
            const auto count = std::min (1024, frames - pos);
            const auto end = static_cast<int> (std::ceil (first + count * ratio)) + margin;
            reader.getNextAudioBlock ({ &window, retained, end - retained });
            if (reader.failed) return false;
            juce::AudioBuffer<float> dest (output.getArrayOfWritePointers(), channels, pos, count);
            sinc.render (window, end, first, ratio, dest, count, channels);
            first += count * ratio;
            const auto discard = std::max (0, static_cast<int> (first) - margin);
            retained = end - discard;
            for (int ch = 0; ch < channels; ++ch)
                std::memmove (window.getWritePointer (ch), window.getReadPointer (ch, discard),
                              static_cast<size_t> (retained) * sizeof (float));
            first -= discard;
        }
        return true;
    }
    juce::ResamplingAudioSource converted (&reader, false, channels);
    auto* source = static_cast<juce::AudioSource*> (&reader);
    if (! juce::exactlyEqual (input.rate, outputRate))
    {
        converted.setResamplingRatio (input.rate/outputRate);
        converted.prepareToPlay (1024, outputRate);
        source = &converted;
    }
    juce::AudioBuffer<float> scratch (channels,1024);
    int analysisChannel = 0;
    for (int pos = 0; pos < frames; pos += 1024)
    {
        if (cancelled()) return false;
        const auto count = std::min (1024,frames-pos);
        source->getNextAudioBlock ({ &scratch,0,count });
        if (reader.failed) return false;
        if (mono)
        {
            // Stable selection prevents opposite-phase speakers from cancelling
            // and avoids artificial onsets when equally loud channels alternate.
            auto level = scratch.getRMSLevel(analysisChannel,0,count);
            for (int ch = 0; ch < channels; ++ch)
            {
                const auto candidate = scratch.getRMSLevel(ch,0,count);
                if (candidate > level*1.414214f)
                {
                    level = candidate;
                    analysisChannel = ch;
                }
            }
            output.copyFrom (0,pos,scratch,analysisChannel,0,count);
        }
        else for (int ch = 0; ch < channels; ++ch) output.copyFrom (ch,pos,scratch,ch,0,count);
    }
    return true;
}

bool renderIncoming (Input& head, const SongTransitionPlan& plan, double rate, int channels,
                     RenderedSongTransition& result, const Cancel& cancelled, bool highQuality)
{
    const auto frames = juce::roundToInt (plan.seconds*rate);
    const auto mode = highQuality ? WindowMode::highQuality : WindowMode::standard;
    result.incomingResumeSeconds = plan.sourceTime (frames/rate);
    const auto bridge = std::max(2,juce::roundToInt(.04*rate));
    result.continuation.setSize(channels,bridge);
    const auto saveContinuation = [&] (const juce::AudioBuffer<float>& source, int at)
    {
        for (int ch = 0; ch < channels; ++ch)
            result.continuation.copyFrom(ch,0,source,ch,at,bridge);
    };
    if (std::abs (plan.incomingSpeed-1.) < 1.e-8)
    {
        if (! readWindow (head, 0, rate, frames + bridge, channels, mode, result.incoming, cancelled)) return false;
        saveContinuation(result.incoming,frames);
        result.incoming.setSize(channels,frames,true,false,true);
        return true;
    }
    signalsmith::stretch::SignalsmithStretch<float> stretch (149);
    stretch.presetDefault (channels, static_cast<float> (rate));
    const auto latency = stretch.outputLatency(), pre = stretch.inputLatency();
    const auto resumeFrame = juce::roundToInt(result.incomingResumeSeconds*rate);
    const auto needed = std::max(resumeFrame+bridge,juce::roundToInt (plan.sourceTime ((frames+latency)/rate)*rate)+pre+2);
    juce::AudioBuffer<float> input;
    if (! readWindow (head, 0, rate, needed, channels, mode, input, cancelled)) return false;
    saveContinuation(input,resumeFrame);
    stretch.seek (input.getArrayOfReadPointers(),pre,plan.incomingSpeed);
    result.incoming.setSize (channels, frames);
    juce::AudioBuffer<float> scratch (channels,256);
    std::vector<const float*> pointers (static_cast<size_t> (channels));
    const auto blendSamples = std::min (frames/12, juce::roundToInt (.08*rate));
    for (int pos = 0; pos < frames+latency; pos += 256)
    {
        if (cancelled()) return false;
        const auto count = std::min (256,frames+latency-pos);
        const auto from = juce::roundToInt (plan.sourceTime (pos/rate)*rate);
        const auto end = juce::roundToInt (plan.sourceTime ((pos+count)/rate)*rate);
        for (int ch = 0; ch < channels; ++ch) pointers[static_cast<size_t> (ch)] = input.getReadPointer (ch,pre+from);
        stretch.process (pointers,end-from,scratch.getArrayOfWritePointers(),count);
        for (int i = std::max (0, latency-pos); i < count; ++i)
        {
            const auto frame = pos+i-latency;
            const auto alpha = juce::jlimit (0.,1.,static_cast<double> (frame-(frames-blendSamples))/std::max (1,blendSamples-1));
            const auto direct = juce::roundToInt (plan.sourceTime (frame/rate)*rate);
            for (int ch = 0; ch < channels; ++ch)
                result.incoming.setSample (ch,frame,static_cast<float> ((1.-alpha)*scratch.getSample(ch,i)+alpha*input.getSample(ch,direct)));
        }
    }
    return true;
}
}

struct SongTransitionPreparation::Impl
{
    struct Pair { AudioPlaybackItem out, in; juce::AudioChannelSet layout; SongTransitionSettings settings; double rate; bool highQuality; uint64_t serial; };
    std::mutex mutex;
    std::condition_variable wake;
    std::optional<Pair> pending;
    std::atomic_uint64_t serial { 0 };
    std::shared_ptr<const RenderedSongTransition> result;
    juce::String status;
    bool stopping = false;
    std::deque<std::pair<juce::String,TransitionFeatures>> cache;
    std::thread worker;
    Impl() : worker ([this] { run(); }) {}
    ~Impl()
    {
        { const std::lock_guard lock (mutex); stopping = true; ++serial; }
        wake.notify_one(); worker.join();
    }
    void run()
    {
        juce::AudioFormatManager formats;
        registerPlaybackFormats (formats);
        for (;;)
        {
            std::unique_lock lock (mutex);
            wake.wait (lock,[this] { return stopping || pending.has_value(); });
            if (stopping) return;
            auto pair = std::move (*pending); pending.reset(); lock.unlock();
            const double deadline = juce::Time::getMillisecondCounterHiRes()+15000.;
            const Cancel cancelled = [&] { return pair.serial != serial.load() || juce::Time::getMillisecondCounterHiRes() > deadline; };
            juce::String outcome = "Preparing source audio";
            const juce::ScopeGuard publishStatus {[&]
            {
                if (!lock.owns_lock()) lock.lock();
                if (pair.serial == serial.load())
                    status = cancelled() ? "Preparation timed out" : outcome;
            }};
            try
            {
            auto out = openInput (pair.out,pair.layout,formats,cancelled);
            if (!out.source || cancelled()) continue;
            auto in = openInput (pair.in,pair.layout,formats,cancelled);
            if (!in.source || cancelled()) continue;
            outcome = "Audio analysis unavailable";
            const auto channels = pair.layout.size();
            const Cancel analysisCancelled = [&] { return cancelled() || juce::Time::getMillisecondCounterHiRes() > deadline-5000.; };
            const auto features = [&] (Input& source, bool isTail)
            {
                const auto duration = static_cast<double> (source.frames)/source.rate;
                TransitionFeatures f;
                f.duration = std::min (30.,duration);
                if (pair.settings.mode == SongTransitionMode::crossfade) return f;
                auto key = source.cacheKey + (isTail ? ":tail:v1" : ":head:v1");
                if (source.cacheKey.isNotEmpty())
                    for (const auto& entry : cache) if (entry.first == key) return entry.second;
                const auto at = isTail ? std::max (juce::int64{},source.frames-static_cast<juce::int64>(std::llround(f.duration*source.rate))) : 0;
                juce::AudioBuffer<float> mono;
                if (! readWindow (source, at, featureRate, juce::roundToInt (f.duration * featureRate),
                                  channels, WindowMode::analysis, mono, analysisCancelled)) return TransitionFeatures{};
                if (source.cacheKey.isEmpty())
                {
                    key += juce::SHA256 (mono.getReadPointer(0),static_cast<size_t>(mono.getNumSamples())*sizeof(float)).toHexString()
                           + ":" + juce::String(source.rate) + ":" + juce::String(source.frames) + ":" + pair.layout.getDescription();
                    for (const auto& entry : cache) if (entry.first == key) return entry.second;
                }
                f = analyseSongTransition (mono,featureRate,analysisCancelled);
                if (!analysisCancelled())
                { cache.emplace_front (key,f); if (cache.size() > 48) cache.pop_back(); }
                return f;
            };
            const auto tail = features(out,true), head = features(in,false);
            if (cancelled()) continue;
            auto prepared = std::make_shared<RenderedSongTransition>();
            prepared->plan = planSongTransition (pair.settings,tail,head);
            if (tail.duration <= 0. || head.duration <= 0.)
            {
                auto fallbackSettings = pair.settings;
                fallbackSettings.mode = SongTransitionMode::crossfade;
                fallbackSettings.overlapSeconds = std::min(2.,fallbackSettings.overlapSeconds);
                TransitionFeatures a, b;
                a.duration = static_cast<double>(out.frames)/out.rate;
                b.duration = static_cast<double>(in.frames)/in.rate;
                prepared->plan = planSongTransition(fallbackSettings,a,b);
                prepared->plan.decision = "Crossfade: analysis unavailable";
            }
            if (prepared->plan.seconds <= 0) { outcome = prepared->plan.decision; continue; }
            if (channels*pair.rate*prepared->plan.seconds > 14000000.) { outcome = "Overlap exceeds memory budget"; continue; }
            outcome = "Incoming render unavailable";
            const bool stretch = std::abs(prepared->plan.incomingSpeed-1.) > 1.e-8;
            const Cancel renderCancelled = [&] { return cancelled() || (stretch && juce::Time::getMillisecondCounterHiRes() > deadline-2500.); };
            if (!renderIncoming (in,prepared->plan,pair.rate,channels,*prepared,renderCancelled,pair.highQuality))
            {
                if (!stretch || cancelled()) continue;
                prepared->plan = {};
                prepared->plan.seconds = std::min(2.,pair.settings.overlapSeconds);
                prepared->plan.decision = "Crossfade: stretch unavailable";
                if (!renderIncoming(in,prepared->plan,pair.rate,channels,*prepared,cancelled,pair.highQuality)) continue;
            }
            outcome = "Source changed during preparation";
            if (!out.valid() || !in.valid() || cancelled()) continue;
            prepared->outgoingStart = out.frames-static_cast<juce::int64> (std::llround (prepared->incoming.getNumSamples()*out.rate/pair.rate));
            prepared->incomingRate = in.rate;
            prepared->incomingFrames = in.frames;
            prepared->incomingCursor = std::move (in.source);
            prepared->stillCurrent = [a=out.file,sa=out.stamp,b=in.file,sb=in.stamp]
            { return (sa.identity.isEmpty() || sa.matches(a)) && (sb.identity.isEmpty() || sb.matches(b)); };
            lock.lock();
            outcome = prepared->plan.decision;
            if (pair.serial == serial.load()) result = std::move (prepared);
            }
            catch (const std::exception& e) { outcome = "Preparation failed: " + juce::String(e.what()); }
        }
    }
};

SongTransitionPreparation::SongTransitionPreparation() : impl (std::make_unique<Impl>()) {}
SongTransitionPreparation::~SongTransitionPreparation() = default;
void SongTransitionPreparation::request (const AudioPlaybackItem& a,const AudioPlaybackItem& b,
                                        juce::AudioChannelSet layout, SongTransitionSettings settings,double outputRate,
                                        bool highQualityResampling)
{
    const std::lock_guard lock (impl->mutex);
    impl->result.reset();
    impl->status = "Preparing transition";
    impl->pending.emplace (Impl::Pair { a,b,std::move(layout),settings,outputRate,highQualityResampling,++impl->serial });
    impl->wake.notify_one();
}
void SongTransitionPreparation::cancel()
{
    const std::lock_guard lock (impl->mutex);
    ++impl->serial; impl->pending.reset(); impl->result.reset();
}
std::shared_ptr<const RenderedSongTransition> SongTransitionPreparation::ready() const
{
    const std::lock_guard lock (impl->mutex);
    return impl->result;
}

SongTransitionStatus SongTransitionPreparation::status() const
{
    const std::lock_guard lock (impl->mutex);
    return { impl->status, 0.0, false, impl->result != nullptr };
}
