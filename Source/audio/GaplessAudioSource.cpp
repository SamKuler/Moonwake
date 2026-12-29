#include "audio/ObjectAudioReader.h"
#include "GaplessAudioSource.h"
#include "HeadphonePage.h"
#include "PlaybackSinc.h"
#include "SpatialChannels.h"

#include <juce_dsp/juce_dsp.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <deque>
#include <limits>
#include <map>
#include <optional>
#include <stdexcept>
#include <unordered_map>

namespace
{
static_assert (std::atomic<uint64_t>::is_always_lock_free);
static_assert (std::atomic<double>::is_always_lock_free);
static_assert (std::numeric_limits<long double>::digits <= 2 * std::numeric_limits<double>::digits);
using Page = Spatial::HeadphonePage;
constexpr auto unknownEnd = std::numeric_limits<juce::int64>::max() / 4;
}

struct GaplessAudioSource::PlaybackBuffer
{
    // A decoder may already be on the next song when its PCM reaches the device.
    // The worker and presentation thread own these references. The callback only
    // publishes its existing sequence and source clock.
    using Timeline = std::shared_ptr<const ObjectAudio::SceneTimeline>;
    mutable std::mutex sceneMutex;
    std::map<uint64_t, Timeline> scenes;
    struct Overlap
    {
        uint64_t token;
        int frames;
        double length;
        SongTransitionPlan plan;
    };
    std::map<uint64_t, Overlap> overlaps;

    void bindOverlap (uint64_t occurrence, uint64_t token, const RenderedSongTransition& transition)
    {
        const std::lock_guard lock (sceneMutex);
        overlaps.erase (overlaps.begin(), overlaps.lower_bound (sequence.load()));
        overlaps.insert_or_assign (occurrence, Overlap { token, transition.incoming.getNumSamples(),
            static_cast<double> (transition.incomingFrames) / transition.incomingRate, transition.plan });
    }

    void bindScene (uint64_t occurrence, Timeline timeline)
    {
        const std::lock_guard lock (sceneMutex);
        scenes.erase (scenes.begin(), scenes.lower_bound (sequence.load()));
        scenes.insert_or_assign (occurrence, std::move (timeline));
    }

    Timeline sceneFor (uint64_t occurrence) const
    {
        const std::lock_guard lock (sceneMutex);
        const auto found = scenes.find (occurrence);
        return found == scenes.end() ? nullptr : found->second;
    }

    struct Snapshot
    {
        AudioPlaybackProgress progress;
        juce::int64 frame = 0;
        Boundary boundary;
    };

    struct MixFrame
    {
        const std::atomic<float>* gain = nullptr;
        float outgoing = 1.f, incoming = 0.f;
        bool retiring = false, preserveLayout = false;
    };
    std::vector<MixFrame> mix = std::vector<MixFrame> (bufferFrames+1);
    juce::AudioBuffer<float> incoming {maximumOutputChannels,bufferFrames+1};
    std::atomic_bool hasMixed {false};
    // A revoked overlap may finish its short fade while its previous plan is being destroyed.
    std::shared_ptr<std::atomic<float>> retiringGain;
    juce::AbstractFifo audioFifo { bufferFrames + 1 }, boundaryFifo { bufferFrames + 1 };
    juce::AudioBuffer<float> audio { maximumOutputChannels, bufferFrames + 1 };
    std::vector<Boundary> boundaries = std::vector<Boundary> (bufferFrames + 1);
    juce::int64 baseFrame = 0, nextReadFrame = 0;
    Boundary activeBoundary;
    uint64_t generation = 0;
    double sampleRate = 44100.0;
    std::atomic<juce::int64> finalFrame { unknownEnd };
    std::atomic_bool readFailed { false }, waitingForRemote { false }, targetSpecific { false }, stereoSource { false };
    // The producer owns the references. The callback reads only the raw
    // pointers until the matching audioFifo region is released.
    std::vector<std::shared_ptr<const Page>> pages { bufferFrames + 1 };
    std::atomic<uint8_t> inputPlanes { 0 };
    std::atomic<OutputLayout> sourceLayout { OutputLayout::stereo };
    std::atomic<uint64_t> progressVersion { 0 }, sequence { 0 }, token { 0 };
    std::atomic<juce::int64> reportedFrame { 0 }, boundaryFrame { 0 };
    std::atomic<double> position { 0.0 }, length { 0.0 }, startFrame { 0.0 };
    // Two double atomics preserve the render clock without a locking atomic<long double>.
    std::atomic<double> renderedEndHigh { 0.0 }, renderedEndLow { 0.0 };

    void reset (uint64_t nextGeneration, double rate, juce::int64 firstFrame, Boundary first)
    {
        scenes.clear();
        overlaps.clear();
        std::fill (pages.begin(), pages.end(), nullptr);
        audioFifo.reset();
        boundaryFifo.reset();
        retiringGain.reset();
        hasMixed.store(false);
        generation = nextGeneration;
        sampleRate = rate;
        baseFrame = nextReadFrame = firstFrame;
        activeBoundary = first;
        finalFrame.store (unknownEnd);
        readFailed.store (false);
        waitingForRemote.store (false);
        publish (first, firstFrame);
    }

    void publish (const Boundary& boundary, juce::int64 frame) noexcept
    {
        progressVersion.fetch_add (1, std::memory_order_acq_rel);
        reportedFrame.store (frame, std::memory_order_relaxed);
        sequence.store (boundary.sequence, std::memory_order_relaxed);
        targetSpecific.store (boundary.targetSpecific, std::memory_order_relaxed);
        stereoSource.store (boundary.stereoSource, std::memory_order_relaxed);
        inputPlanes.store (boundary.inputPlanes, std::memory_order_relaxed);
        sourceLayout.store (boundary.sourceLayout, std::memory_order_relaxed);
        token.store (boundary.token, std::memory_order_relaxed);
        length.store (boundary.lengthSeconds, std::memory_order_relaxed);
        boundaryFrame.store (boundary.streamOffset, std::memory_order_relaxed);
        startFrame.store (boundary.startFrame, std::memory_order_relaxed);
        const auto high = static_cast<double> (boundary.renderedEnd);
        renderedEndHigh.store (high, std::memory_order_relaxed);
        renderedEndLow.store (static_cast<double> (boundary.renderedEnd - static_cast<long double> (high)),
                              std::memory_order_relaxed);
        position.store (juce::jlimit (0.0, boundary.lengthSeconds,
            (boundary.startFrame + static_cast<double> (frame - boundary.streamOffset)) / sampleRate),
            std::memory_order_relaxed);
        progressVersion.fetch_add (1, std::memory_order_release);
    }

    Snapshot snapshot() const noexcept
    {
        Snapshot result;
        for (;;)
        {
            const auto before = progressVersion.load (std::memory_order_acquire);
            if ((before & 1u) != 0) continue;
            result.progress.generation = generation;
            result.progress.sequence = sequence.load (std::memory_order_relaxed);
            result.progress.token = token.load (std::memory_order_relaxed);
            result.progress.positionSeconds = position.load (std::memory_order_relaxed);
            result.progress.lengthSeconds = length.load (std::memory_order_relaxed);
            result.progress.targetSpecific = targetSpecific.load (std::memory_order_relaxed);
            result.frame = reportedFrame.load (std::memory_order_relaxed);
            result.boundary = { boundaryFrame.load (std::memory_order_relaxed),
                startFrame.load (std::memory_order_relaxed), result.progress.sequence,
                result.progress.token, result.progress.lengthSeconds,
                static_cast<long double> (renderedEndHigh.load (std::memory_order_relaxed))
                    + static_cast<long double> (renderedEndLow.load (std::memory_order_relaxed)) };
            result.boundary.targetSpecific = result.progress.targetSpecific;
            result.boundary.stereoSource = result.progress.stereoSource = stereoSource.load (std::memory_order_relaxed);
            result.boundary.inputPlanes = inputPlanes.load (std::memory_order_relaxed);
            result.boundary.sourceLayout = result.progress.sourceLayout = sourceLayout.load (std::memory_order_relaxed);
            result.progress.finished = result.frame >= finalFrame.load (std::memory_order_acquire);
            result.progress.readError = readFailed.load (std::memory_order_acquire);
            result.progress.buffering = waitingForRemote.load() && audioFifo.getNumReady() == 0;
            std::atomic_thread_fence (std::memory_order_acquire);
            if (progressVersion.load (std::memory_order_acquire) == before) return result;
        }
    }
};

struct GaplessAudioSource::CachedTrack
{
    bool targetSpecific = false, stereoSource = false;
    uint8_t inputPlanes = 0;
    OutputLayout sourceLayout = OutputLayout::stereo;
    PlaybackBuffer::Timeline timeline;
    juce::AudioBuffer<float> samples;
    double sampleRate = 0.0;
};

struct GaplessAudioSource::Decoder
{
    std::unique_ptr<ChannelMappedAudioSource> source;
    PlaybackBuffer::Timeline timeline;
    std::shared_ptr<const CachedTrack> cached;
    juce::String openError;
    Boundary boundary;
    double sampleRate = 0.0;
    juce::int64 lengthFrames = 0;
    juce::int64 emittedFrames = 0;
    juce::int64 firstFrame = 0;
    std::shared_ptr<const RenderedSongTransition> transition;
    bool transitionRejected = false;


};

struct GaplessAudioSource::RenderState
{
    AudioPlaybackPlan plan;
    // Seeking and output changes can rewind the producer past a failed read-ahead.
    std::unordered_map<uint64_t, uint64_t> firstUnplayed;
    bool unavailable (uint64_t token, uint64_t sequence) const
    {
        const auto failed = firstUnplayed.find (token);
        return failed != firstUnplayed.end() && sequence >= failed->second;
    }
    std::vector<std::shared_ptr<CachedTrack>> cachedTracks;
    int cachedFrames = 0;
    std::shared_ptr<PreparedAudioReader> opening;
    std::unique_ptr<Decoder> decoder;
    std::unique_ptr<NativeStream> nativeStream;
    std::unique_ptr<juce::ResamplingAudioSource> resampler;
    uint64_t generation = 0, producerSequence = 0;
    juce::int64 producedFrames = 0;
    PlaybackBuffer* queue = nullptr;
    std::optional<long double> futureCutoverFrame;
    std::optional<double> pendingStartSeconds;
    double nextStartSeconds = 0;
    std::unique_ptr<SongTransitionPreparation> preparation;
    std::shared_ptr<const RenderedSongTransition> handoff;
    double mixCorrelation = 0;
    std::map<uint64_t,std::shared_ptr<const RenderedSongTransition>> activeTransitions;
    mutable std::mutex statusMutex;
    SongTransitionStatus lastTransition;
    juce::String nextStatus;
    bool showPreparation = false;
};

// The worker joins native PCM before a single resampler. Track boundaries describe
// the same continuous clock as the PCM, including fractional device frames.
struct GaplessAudioSource::NativeStream final : juce::AudioSource
{
    // JUCE holds up to four rounded input frames ahead of the media clock.
    static constexpr int history = PlaybackSinc::maximumRadius + 4;

    struct Span
    {
        Boundary boundary;
        long double outputStart = 0.0L, outputEnd = 0.0L;
        double sampleRate = 0.0;
        juce::int64 nativeStart = 0;
        std::shared_ptr<const RenderedSongTransition> transition, incomingHandoff;
        bool preserveIncomingLayout = false;
    };

    explicit NativeStream (GaplessAudioSource& source) : owner (source),
        samples (maximumOutputChannels, chunkFrames * 2 + history)
    {
        qualityMix.reset (owner.deviceSampleRate, .005);
        qualityMix.setCurrentAndTargetValue (source.getHighQualityResampling() ? 1.f : 0.f);
    }
    void prepareToPlay (int, double) override {}
    void releaseResources() override {}
    void getNextAudioBlock (const juce::AudioSourceChannelInfo& info) override
    {
        const auto count = juce::jmin (info.numSamples, available);
        for (int channel = 0; channel < samples.getNumChannels(); ++channel)
            info.buffer->copyFrom (channel, info.startSample, samples, channel, offset, count);
        for (int channel = samples.getNumChannels(); channel < info.buffer->getNumChannels(); ++channel)
            info.buffer->clear (channel, info.startSample, count);
        if (count < info.numSamples)
            info.buffer->clear (info.startSample + count, info.numSamples - count);
        offset += count;
        available -= count;
    }

    bool fill (int minimumFrames, long double throughOutputFrame, bool preparedOnly);
    double ratioAcrossBoundary (long double outputFrame) const
    {
        const auto end = outputFrame + 1.0L;
        long double distance = 0.0L;
        for (const auto& span : spans)
        {
            const auto through = juce::jmin (end, span.outputEnd);
            if (through <= outputFrame) continue;
            distance += (through - outputFrame) * span.sampleRate / owner.deviceSampleRate;
            outputFrame = through;
            if (outputFrame >= end) break;
        }
        if (outputFrame < end)
            distance += (end - outputFrame) * spans.back().sampleRate / owner.deviceSampleRate;
        return static_cast<double> (distance);
    }

    GaplessAudioSource& owner;
    std::deque<Span> spans;
    juce::AudioBuffer<float> samples;
    int offset = 0, available = 0;
    PlaybackSinc sinc;
    juce::SmoothedValue<float> qualityMix;
    double nativePosition = 0; // Relative to offset, including JUCE's buffered lookahead.
    juce::int64 nativeWritten = 0;
    long double decodedOutputFrames = 0.0L;
    bool ended = false, pending = false;
    std::optional<uint64_t> writtenSequence;
};

// Consume already decoded PCM on the media clock. The device, console and
// plug-ins always receive a full block at the device rate.
struct GaplessAudioSource::Varispeed
{
    static constexpr int taps = 64, phases = 256, block = 512;
    using Kernel = std::array<float, taps>;
    using Bank = std::array<Kernel, phases>;
    static constexpr std::array limits { 1., 1.04, 1.08, 1.16, 1.24, 1.32, 1.40, 1.46 };

    struct Filters
    {
        std::array<Bank, limits.size()> banks;
        Filters()
        {
            for (size_t b = 0; b < limits.size(); ++b)
            {
                const auto sinc = juce::dsp::FilterDesign<float>::designFIRLowpassWindowMethod (
                    static_cast<float> (.469 / limits[b]), phases, taps * phases,
                    juce::dsp::WindowingFunction<float>::blackman);
                for (size_t p = 0; p < phases; ++p)
                {
                    auto& kernel = banks[b][p];
                    float dc = 0;
                    for (size_t i = 0; i < taps; ++i)
                    {
                        kernel[i] = sinc->getRawCoefficients()[(i + 1) * phases - p];
                        dc += kernel[i];
                    }
                    for (auto& coefficient : kernel) coefficient /= dc;
                }
            }
        }
    };

    static const Filters& sharedFilters()
    {
        static const Filters table;
        return table;
    }

    const Filters& filters = sharedFilters();
    juce::AudioBuffer<float> input { maximumOutputChannels, taps + 2 * block };
    juce::SmoothedValue<double> ratio, mix;
    double fraction = 0;
    bool fresh = true;

    void reset (double sampleRate)
    {
        input.clear();
        fraction = 0;
        fresh = true;
        ratio.reset (sampleRate, .085);
        mix.reset (sampleRate, .008);
    }

    void process (GaplessAudioSource& source, const juce::AudioSourceChannelInfo& output)
    {
        const auto target = source.getPlaybackRate();
        const bool normal = juce::approximatelyEqual (target, 1.0);
        const auto channels = std::min (output.buffer->getNumChannels(), maximumOutputChannels);
        if (fresh)
        {
            ratio.setCurrentAndTargetValue (target);
            mix.setCurrentAndTargetValue (normal ? 0 : 1);
            fresh = false;
        }
        ratio.setTargetValue (target);
        if (normal && ! ratio.isSmoothing() && mix.getCurrentValue() <= 0)
        {
            const auto read = source.renderFrames (output);
            // Prime the causal filter for a later speed change without altering the dry output.
            const int retained = std::min (read, taps);
            for (int ch = 0; ch < channels; ++ch)
            {
                auto* history = input.getWritePointer (ch);
                if (retained < taps)
                    std::memmove (history, history + retained, static_cast<size_t> (taps - retained) * sizeof (float));
                juce::FloatVectorOperations::copy (history + taps - retained,
                    output.buffer->getReadPointer (ch, output.startSample + read - retained), retained);
            }
            fraction = 0;
            return;
        }

        output.clearActiveBufferRegion();
        juce::AudioBuffer<float> pcm (input.getArrayOfWritePointers(), channels, input.getNumSamples());
        double startSeconds = 0;
        int trackOffset = -1;
        for (int dest = 0; dest < output.numSamples;)
        {
            const int n = std::min (block, output.numSamples - dest);
            const auto r = ratio.getCurrentValue();
            mix.setTargetValue (normal && ! ratio.isSmoothing() ? 0 : 1);
            double offsets[block + 1];
            offsets[0] = fraction;
            for (int i = 0; i < n; ++i)
                offsets[i + 1] = offsets[i] + ratio.getNextValue();

            const auto request = static_cast<int> (offsets[n]);
            const auto count = source.renderFrames ({ &pcm, taps, request });
            if (dest == 0) startSeconds = source.lastBlockStartPositionSeconds;
            if (source.lastBlockTrackStart >= 0)
                trackOffset = dest + static_cast<int> (std::lower_bound (offsets, offsets + n,
                                                            source.lastBlockTrackStart) - offsets);
            const auto bank = static_cast<size_t> (std::lower_bound (limits.begin(), limits.end(),
                std::max (r, ratio.getCurrentValue())) - limits.begin());
            const auto& coefficients = filters.banks[std::min (bank, limits.size() - 1)];
            for (int i = 0; i < n; ++i)
            {
                if (count < request && offsets[i] >= count) break;
                const int frame = static_cast<int> (offsets[i]);
                const auto phase = static_cast<size_t> ((offsets[i] - frame) * phases);
                const auto& kernel = coefficients[phase];
                const auto wet = static_cast<float> (mix.getNextValue());
                for (int ch = 0; ch < channels; ++ch)
                {
                    const auto* x = pcm.getReadPointer (ch, frame);
                    float filtered = 0;
                    for (size_t k = 0; k < taps; ++k) filtered += x[k] * kernel[k];
                    const auto dry = pcm.getSample (ch, taps + std::min (frame, request - 1));
                    output.buffer->setSample (ch, output.startSample + dest + i, dry + (filtered - dry) * wet);
                }
            }
            for (int ch = 0; ch < channels; ++ch)
                std::memmove (input.getWritePointer (ch), input.getReadPointer (ch, count), taps * sizeof (float));
            fraction = count == request ? offsets[n] - request : 0;
            if (count < request) break;
            dest += n;
        }
        source.lastBlockStartPositionSeconds = startSeconds;
        source.lastBlockTrackStart = trackOffset;
    }
};

void GaplessAudioSource::setPlaybackRate (double value) noexcept
{
    requestedRate.store (std::isfinite (value) ? std::clamp (value, .92, 1.458) : 1., std::memory_order_relaxed);
}

GaplessAudioSource::GaplessAudioSource (juce::AudioFormatManager& formatsToUse,
                                        juce::TimeSliceThread& threadToUse)
    : speed (std::make_unique<Varispeed>()), formats (formatsToUse), readAheadThread (threadToUse)
{
    speed->reset (deviceSampleRate);
    panner.prepare (destinationLayout, deviceSampleRate);
    for (auto& buffer : buffers) buffer = std::make_unique<PlaybackBuffer>();
    rendering = std::make_unique<RenderState>();
    rendering->queue = buffers.front().get();
}

GaplessAudioSource::~GaplessAudioSource()
{
    stopPreparing();
}

void GaplessAudioSource::stopPreparing()
{
    readAheadThread.removeTimeSliceClient (this);
    rendering->opening.reset();
    rendering->pendingStartSeconds.reset();
    rendering->nextStartSeconds = 0;
    rendering->handoff.reset();
    rendering->activeTransitions.clear();
    if (rendering->preparation) rendering->preparation->cancel();
    rendering->resampler.reset();
    rendering->nativeStream.reset();
    rendering->futureCutoverFrame.reset();
}

int AudioPlaybackPlan::indexForSequence (uint64_t sequence) const noexcept
{
    if (sequence < items.size())
        return static_cast<int> (sequence);
    if (repeatFrom < 0) return -1;
    const auto cycleSize = items.size() - static_cast<size_t> (repeatFrom);
    return repeatFrom + static_cast<int> ((sequence - items.size()) % cycleSize);
}

int GaplessAudioSource::indexForSequence (uint64_t sequence) const noexcept
{
    return rendering->plan.indexForSequence (sequence);
}

void GaplessAudioSource::recordFailure (uint64_t sequence, const juce::String& error,
                                        bool hadBufferedAudio, std::function<juce::String()> describeError)
{
    const auto index = indexForSequence (sequence);
    if (index < 0) return;
    const auto token = rendering->plan.items[static_cast<size_t> (index)].token;
    AudioPreparationFailure failure { rendering->generation, sequence, token, error, hadBufferedAudio, std::move (describeError) };
    const auto first = failure.firstUnplayedSequence();
    const auto [entry, inserted] = rendering->firstUnplayed.try_emplace (token, first);
    if (! inserted) entry->second = std::min (entry->second, first);
    const std::lock_guard lock (failureMutex);
    failures.push_back (std::move (failure));
}

bool AudioPlaybackItem::discardChangedVersion()
{
    if (! ordinaryVersion || ordinaryVersion->matches (file)) return false;
    ordinaryVersion.reset();
    localSampleRate = 0;
    localFrames = 0;
    return true;
}

bool GaplessAudioSource::openLocal (Decoder& track, AudioPlaybackItem& item)
{
    if (! item.ordinaryVersion && ObjectAudio::requiresProbe (item.file))
    {
        const auto version = trackFileStamp (item.file);
        track.openError = ObjectAudio::unpreparedSourceError (item.file);
        if (track.openError.isNotEmpty()) return false;
        item.ordinaryVersion = version;
    }
    std::unique_ptr<juce::AudioFormatReader> reader (formats.createReaderFor (item.file));
    // The path may have been replaced during the JUCE open. Only publish the verified version.
    if (item.discardChangedVersion())
    {
        track.openError = "The local file changed while opening for playback.";
        return false;
    }
    if (! reader || reader->sampleRate <= 0 || reader->lengthInSamples <= 0) return false;
    if (item.cueRange && ! item.cueRange->restrictReader (reader))
    {
        track.openError = "The CUE range no longer fits this audio file. Import the cue sheet again.";
        return false;
    }
    if (track.lengthFrames > 0 && (reader->lengthInSamples != track.lengthFrames
        || ! juce::approximatelyEqual (reader->sampleRate, track.sampleRate))) return false;
    track.sampleRate = item.localSampleRate = reader->sampleRate;
    track.lengthFrames = item.localFrames = reader->lengthInSamples;
    track.source = std::make_unique<ChannelMappedAudioSource> (std::move (reader), destinationLayout);
    track.source->prepareToPlay (chunkFrames, track.sampleRate);
    track.source->setNextReadPosition (track.emittedFrames);
    return true;
}

bool GaplessAudioSource::prepareDecoder (uint64_t sequence, double startSeconds, bool deferLocal)
{
    const auto index = indexForSequence (sequence);
    if (index < 0) return false;
    auto& item = rendering->plan.items[static_cast<size_t> (index)];
    const bool openReader = rendering->decoder && rendering->decoder->boundary.sequence == sequence
                            && rendering->decoder->source;
    // A moved file still has a readable cursor. If another file takes its
    // place, validate the new identity before reusing the decoder or cache.
    const bool detached = openReader && item.ordinaryVersion && ! item.file.existsAsFile();
    const bool changed = ! detached && item.discardChangedVersion();
    auto& cached = rendering->cachedTracks[static_cast<size_t> (index)];
    if (changed && cached)
    {
        rendering->cachedFrames -= cached->samples.getNumSamples();
        cached.reset();
    }
    auto next = std::make_unique<Decoder>();
    if (openReader && ! changed)
    {
        next->sampleRate = rendering->decoder->sampleRate;
        next->lengthFrames = rendering->decoder->lengthFrames;
        next->source = std::move (rendering->decoder->source);
        next->source->setDestinationLayout (destinationLayout);
    }
    else if (rendering->handoff)
    {
        const auto& handoff = *rendering->handoff;
        next->source = handoff.incomingCursor->forkForLayout (destinationLayout);
        next->sampleRate = handoff.incomingRate;
        next->lengthFrames = handoff.incomingFrames;
    }
    else if (cached)
    {
        next->cached = cached;
        next->sampleRate = cached->sampleRate;
        next->lengthFrames = cached->samples.getNumSamples();
    }
    else if (item.usesPreparedReader())
    {
        auto& opening = rendering->opening;
        if (! opening) opening = item.openRemote (destinationLayout);
        if (! opening)
        {
            recordFailure (sequence, "The remote playback service is unavailable.");
            return false;
        }
        if (const auto error = opening->error(); error.isNotEmpty())
        {
            recordFailure (sequence, error, false, opening->errorDescription());
            opening.reset();
            return false;
        }
        const auto format = opening->format();
        if (format.frames == 0)
        {
            rendering->nativeStream->pending = true;
            return false;
        }
        if (item.programme.isNotEmpty() && item.programme != format.programme)
        {
            recordFailure (sequence, "The indexed audio programme changed during playback.");
            opening.reset();
            return false;
        }
        item.programme = format.programme;
        next->sampleRate = format.sampleRate;
        next->lengthFrames = format.frames;
        next->source = std::make_unique<ChannelMappedAudioSource> (std::move (opening), destinationLayout);
        next->source->prepareToPlay (chunkFrames, next->sampleRate);
    }
    else if (deferLocal && item.localFrames > 0)
    {
        next->sampleRate = item.localSampleRate;
        next->lengthFrames = item.localFrames;
    }
    else
    {
        next->sampleRate = item.localSampleRate;
        next->lengthFrames = item.localFrames;
        if (! openLocal (*next, item))
        {
            if (item.usesPreparedReader()) return prepareDecoder (sequence, startSeconds);
            recordFailure (sequence, next->openError.isNotEmpty() ? next->openError : "Could not prepare audio file: " + item.file.getFullPathName());
            return false;
        }
    }
    const auto lengthSeconds = static_cast<double> (next->lengthFrames) / next->sampleRate;
    startSeconds = juce::jlimit (0.0, lengthSeconds, startSeconds);
    next->firstFrame = next->emittedFrames = juce::jlimit (juce::int64{}, next->lengthFrames,
        static_cast<juce::int64> (std::llround (startSeconds * next->sampleRate)));
    if (next->source)
        next->source->setNextReadPosition (next->firstFrame);
    const auto start = rendering->nativeStream->decodedOutputFrames;
    const auto offset = static_cast<juce::int64> (std::llround (start));
    const auto end = start + static_cast<long double> (next->lengthFrames - next->firstFrame)
                               * deviceSampleRate / next->sampleRate;
    next->boundary = { offset,
        startSeconds * deviceSampleRate + static_cast<double> (static_cast<long double> (offset) - start),
        sequence, item.token, lengthSeconds, end, item.normalizationGain.get(),
        next->cached ? next->cached->targetSpecific : next->source && next->source->hasRenderedTarget() };
    next->boundary.stereoSource = next->cached ? next->cached->stereoSource
        : next->source && ! next->boundary.targetSpecific
            && next->source->getSourceLayout() == juce::AudioChannelSet::stereo();
    if (next->cached)
    {
        next->boundary.sourceLayout = next->cached->sourceLayout;
        next->boundary.inputPlanes = next->cached->inputPlanes;
    }
    else if (next->source)
    {
        const auto& layout = next->source->getSourceLayout();
        const auto* speakers = Spatial::speakerLayout (layout);
        if (layout.size() == 1)
            next->boundary.sourceLayout = OutputLayout::mono;
        else if (speakers)
            next->boundary.sourceLayout = speakers->layout;

        // Reuse the routed planes when they already carry the canonical input.
        // Target-specific decoders supply their own reference speaker render.
        const bool direct = (next->boundary.stereoSource && destinationLayout.size() >= 2)
                         || (layout == destinationLayout && (layout.size() == 1 || (speakers && layout == speakers->channels)));
        if (! direct && ! next->boundary.targetSpecific)
            next->boundary.inputPlanes = static_cast<uint8_t> (next->source->inputPlaneCount());
    }
    auto& spans = rendering->nativeStream->spans;
    const NativeStream::Span span { next->boundary, start, end, next->sampleRate, rendering->nativeStream->nativeWritten, {}, rendering->handoff };
    if (! spans.empty() && spans.back().boundary.sequence == sequence) spans.back() = span;
    else spans.push_back (span);
    rendering->decoder = std::move (next);
    requestTransition (sequence);
    return true;
}

SongTransitionReport GaplessAudioSource::getSongTransitionStatus() const
{
    const std::lock_guard lock (rendering->statusMutex);
    const auto next = rendering->showPreparation && rendering->preparation
        ? rendering->preparation->status() : SongTransitionStatus { rendering->nextStatus };
    return { rendering->lastTransition, next };
}

void GaplessAudioSource::setSongTransitionSettings (SongTransitionSettings settings)
{
    settings = settings.sanitised();
    if (settings == transitionSettings) return;
    readAheadThread.removeTimeSliceClient (this);
    transitionSettings = settings;
    if (rendering->decoder && !rendering->decoder->transition)
        requestTransition (rendering->decoder->boundary.sequence);
    if (isLoaded() && rendering->queue->finalFrame.load() == unknownEnd)
        readAheadThread.addTimeSliceClient (this);
}

void GaplessAudioSource::requestTransition (uint64_t sequence)
{
    const std::lock_guard statusLock (rendering->statusMutex);
    rendering->showPreparation = false;
    rendering->nextStatus.clear();
    if (!transitionsEnabled())
    {
        if (rendering->preparation) rendering->preparation->cancel();
        return;
    }
    if (!rendering->preparation) rendering->preparation = std::make_unique<SongTransitionPreparation>();
    auto& transitionPreparation = rendering->preparation;
    const auto current = indexForSequence (sequence), next = indexForSequence (sequence+1);
    if (current < 0 || next < 0) { rendering->decoder->transitionRejected = true; transitionPreparation->cancel(); return; }
    const auto& a = rendering->plan.items[static_cast<size_t> (current)];
    const auto& b = rendering->plan.items[static_cast<size_t> (next)];
    if (rendering->unavailable (b.token, sequence + 1))
    {
        rendering->decoder->transitionRejected = true;
        transitionPreparation->cancel();
        return;
    }
    const bool sameFile = a.file != juce::File{} && a.file == b.file;
    const bool repeated = current == next || (a.trackIdentity.isNotEmpty() && a.trackIdentity == b.trackIdentity)
                       || (sameFile && a.cueRange == b.cueRange);
    const bool contiguous = sameFile && a.cueRange && b.cueRange && a.cueRange->endSample == b.cueRange->startSample;
    const bool albumSequence = a.albumIdentity.isNotEmpty() && a.albumIdentity == b.albumIdentity
        && ((a.trackNumber > 0 && a.discNumber == b.discNumber && b.trackNumber == a.trackNumber+1)
            || (a.discNumber > 0 && b.discNumber == a.discNumber+1 && b.trackNumber == 1));
    const bool unnumberedAlbum = a.albumIdentity.isNotEmpty() && a.albumIdentity == b.albumIdentity
                              && (a.trackNumber <= 0 || b.trackNumber <= 0);
    if (repeated || contiguous || albumSequence || unnumberedAlbum)
    {
        rendering->decoder->transitionRejected = true;
        rendering->nextStatus = repeated ? "Gapless repeat" : "Keeping album continuity";
        transitionPreparation->cancel(); return;
    }
    rendering->decoder->transitionRejected = false;
    rendering->showPreparation = true;
    transitionPreparation->request (a,b,destinationLayout,transitionSettings,deviceSampleRate,getHighQualityResampling());
}

void GaplessAudioSource::activateTransition (Decoder& track, int count)
{
    if (!rendering->preparation || track.transitionRejected || track.transition) return;
    if (static_cast<double> (track.lengthFrames-track.emittedFrames-count)/track.sampleRate > transitionSettings.overlapSeconds) return;
    auto candidate = rendering->preparation->ready();
    if (!candidate)
    {
        if (track.emittedFrames+count >= track.lengthFrames)
        {
            const std::lock_guard lock (rendering->statusMutex);
            rendering->lastTransition = { rendering->preparation->status().decision, 0.0, true };
        }
        return;
    }
    if (track.emittedFrames+count <= candidate->outgoingStart) return;
    if (candidate->outgoingStart < track.emittedFrames || !candidate->stillCurrent())
    {
        track.transitionRejected = true;
        const std::lock_guard lock (rendering->statusMutex);
        rendering->lastTransition = { "Gapless: overlap window elapsed or source changed" };
        return;
    }
    track.transition = std::move (candidate);
    {
        const std::lock_guard lock (rendering->statusMutex);
        rendering->lastTransition = { track.transition->plan.decision, track.transition->plan.seconds };
    }
    auto& span = rendering->nativeStream->spans.back();
    span.transition = track.transition;
    const auto& incoming = *track.transition->incomingCursor;
    span.preserveIncomingLayout = incoming.hasRenderedTarget()
                               || incoming.getSourceLayout() != juce::AudioChannelSet::stereo();
    const auto audible = rendering->queue->sequence.load();
    std::erase_if (rendering->activeTransitions,[audible] (const auto& entry) { return entry.first < audible; });
    rendering->activeTransitions[track.boundary.sequence] = track.transition;
    const auto partner = indexForSequence (track.boundary.sequence + 1);
    rendering->queue->bindOverlap (track.boundary.sequence, rendering->plan.items[static_cast<size_t> (partner)].token,
                                   *track.transition);
}

bool GaplessAudioSource::NativeStream::fill (int minimumFrames, long double throughOutputFrame, bool preparedOnly)
{
    pending = false;
    while (! ended && (available < minimumFrames || decodedOutputFrames < throughOutputFrame))
    {
        if (! owner.rendering->decoder)
        {
            auto& state = *owner.rendering;
            const auto& plan = state.plan;
            auto index = plan.indexForSequence (state.producerSequence);
            size_t skippedInCycle = 0;
            while (index >= 0 && state.unavailable (plan.items[static_cast<size_t> (index)].token,
                                                     state.producerSequence))
            {
                // Once a whole cycle is blocked, later passes cannot become playable.
                if (plan.repeatFrom >= 0 && index >= plan.repeatFrom
                    && ++skippedInCycle == plan.items.size() - static_cast<size_t> (plan.repeatFrom))
                {
                    index = -1;
                    break;
                }
                index = plan.indexForSequence (++state.producerSequence);
            }
            if (index < 0)
            {
                ended = true;
                break;
            }
            if (preparedOnly) { pending = true; return false; }
            if (! owner.prepareDecoder (owner.rendering->producerSequence, owner.rendering->nextStartSeconds))
            {
                if (pending) return false;
                owner.rendering->nextStartSeconds = 0;
                ++owner.rendering->producerSequence;
                continue;
            }
            owner.rendering->nextStartSeconds = 0;
            owner.rendering->handoff.reset();
        }
        auto& track = *owner.rendering->decoder;
        const auto count = static_cast<int> (juce::jmin (
            track.lengthFrames - track.emittedFrames, static_cast<juce::int64> (chunkFrames)));
        if (count == 0)
        {
            owner.rendering->handoff = track.transition;
            owner.rendering->nextStartSeconds = track.transition ? track.transition->incomingResumeSeconds : 0.;
            owner.rendering->decoder.reset();
            ++owner.rendering->producerSequence;
            continue;
        }
        // Compact only when necessary, retaining the left half of the sinc window.
        if (offset > history && offset + available + count > samples.getNumSamples())
        {
            for (int channel = 0; channel < samples.getNumChannels(); ++channel)
                std::memmove (samples.getWritePointer (channel), samples.getReadPointer (channel, offset - history),
                              static_cast<size_t> (history + available) * sizeof (float));
            offset = history;
        }
        const auto write = offset + available;
        // The resampler spans the queue, but ordinary tracks only need the
        // routed output and their own input channels in the decoding window.
        const auto outputs = owner.destinationLayout.size();
        const auto planes = track.boundary.targetSpecific ? Page::planes (outputs) : outputs + track.boundary.inputPlanes;
        const auto size = samples.getNumSamples();
        if (write + count > size || planes > samples.getNumChannels())
            samples.setSize (std::max (planes, samples.getNumChannels()),
                             write + count > size ? std::max (write + count, size * 2) : size, true, true);
        if (track.cached)
        {
            if (track.cached->timeline && track.emittedFrames == track.firstFrame)
                owner.rendering->queue->bindScene (track.boundary.sequence, track.cached->timeline);
            for (int channel = 0; channel < planes; ++channel)
                samples.copyFrom (channel, write, track.cached->samples, channel,
                                  static_cast<int> (track.emittedFrames), count);
            for (int channel = planes; channel < samples.getNumChannels(); ++channel)
                samples.clear (channel, write, count);
        }
        else
        {
            auto& item = owner.rendering->plan.items[static_cast<size_t> (owner.indexForSequence (owner.rendering->producerSequence))];
            if (preparedOnly && ! item.usesPreparedReader()) { pending = true; return false; }
            const bool canRead = track.source != nullptr;
            if (! canRead)
            {
                // Resolve a deferred open through the same version and timing decision as first activation.
                if (owner.prepareDecoder (owner.rendering->producerSequence,
                                          static_cast<double> (track.emittedFrames) / track.sampleRate)) continue;
                if (pending) return false;
            }
            const auto result = canRead ? track.source->readBlock ({ &samples, write, count },
                                                                     track.boundary.inputPlanes > 0)
                                        : PreparedRead::failed;
            if (result == PreparedRead::pending) { pending = true; return false; }
            if (result == PreparedRead::failed)
            {
                const auto isCurrent = owner.rendering->producerSequence == owner.rendering->queue->snapshot().progress.sequence;
                if (canRead) owner.recordFailure (owner.rendering->producerSequence, track.source->error(),
                    isCurrent ? owner.rendering->producedFrames > track.boundary.streamOffset
                              : track.emittedFrames > track.firstFrame, track.source->errorDescription());
                spans.back().outputEnd = decodedOutputFrames;
                if (track.emittedFrames == track.firstFrame)
                    spans.pop_back();
                if (isCurrent)
                {
                    owner.rendering->queue->readFailed.store (true);
                    ended = true;
                    return false;
                }
                owner.rendering->decoder.reset();
                ++owner.rendering->producerSequence;
                continue;
            }
            if (track.boundary.targetSpecific)
            {
                const auto timeline = track.source->objectTimeline();
                if (timeline && timeline != track.timeline)
                {
                    track.timeline = timeline;
                    owner.rendering->queue->bindScene (track.boundary.sequence, timeline);
                }
            }
            if (track.timeline)
            {
                for (int pos = 0; pos < count;)
                {
                    const auto frame = track.timeline->headphonesAt (track.emittedFrames + pos);
                    if (! frame) break;
                    const int first = static_cast<int> (track.emittedFrames + pos - frame->start);
                    const auto block = std::min (count - pos, frame->speakers.getNumSamples() - first);
                    for (int ch = 0; ch < frame->speakers.getNumChannels(); ++ch)
                        samples.copyFrom (outputs + ch, write + pos, frame->speakers, ch, first, block);
                    for (int ch = 0; ch < frame->base.getNumChannels(); ++ch)
                        samples.copyFrom (Page::baseOffset (outputs) + ch, write + pos, frame->base, ch, first, block);
                    for (int ch = 0; ch < frame->native.getNumChannels(); ++ch)
                        samples.copyFrom (outputs + maximumOutputChannels + ch, write + pos, frame->native, ch, first, block);
                    pos += block;
                }
            }
            if (! owner.rendering->futureCutoverFrame && track.emittedFrames == 0 && count == track.lengthFrames
                && owner.rendering->cachedFrames + count <= bufferFrames)
            {
                auto cached = std::make_shared<CachedTrack>();
                cached->samples.setSize (planes, count);
                for (int channel = 0; channel < planes; ++channel)
                    cached->samples.copyFrom (channel, 0, samples, channel, write, count);
                cached->sampleRate = track.sampleRate;
                cached->targetSpecific = track.boundary.targetSpecific;
                cached->stereoSource = track.boundary.stereoSource;
                cached->inputPlanes = track.boundary.inputPlanes;
                cached->sourceLayout = track.boundary.sourceLayout;
                cached->timeline = track.timeline;
                owner.rendering->cachedTracks[static_cast<size_t> (owner.indexForSequence (owner.rendering->producerSequence))]
                    = std::move (cached);
                owner.rendering->cachedFrames += count;
            }
        }
        if (!preparedOnly) owner.activateTransition (track,count);
        track.emittedFrames += count;
        nativeWritten += count;
        available += count;
        decodedOutputFrames = spans.back().outputStart
            + static_cast<long double> (track.emittedFrames - track.firstFrame)
                * owner.deviceSampleRate / track.sampleRate;
    }
    return true;
}

bool GaplessAudioSource::resetAt (uint64_t sequence, double startSeconds, PlaybackBuffer* target)
{
    if (target == nullptr)
    {
        speed->reset (deviceSampleRate);
        panner.reset();
    }
    const auto previous = progress();
    stopPreparing();
    rendering->queue = target != nullptr ? target : playbackBuffer();
    rendering->producedFrames = 0;
    consumedFrames.store (0);
    rendering->producerSequence = sequence;
    const auto index = indexForSequence (sequence);
    rendering->queue->reset (rendering->generation, deviceSampleRate, 0,
        { 0, 0, sequence, index >= 0 ? rendering->plan.items[static_cast<size_t> (index)].token : 0, 0.0 });
    rendering->nativeStream = std::make_unique<NativeStream> (*this);
    const bool remoteDependency = std::any_of (rendering->plan.items.begin(), rendering->plan.items.end(),
        [] (const auto& item) { return item.usesPreparedReader(); });
    if (! prepareDecoder (sequence, startSeconds, remoteDependency))
    {
        if (rendering->nativeStream->pending && target == nullptr)
        {
            rendering->pendingStartSeconds = startSeconds;
            rendering->queue->waitingForRemote.store (true);
            loaded.store (true);
            readAheadThread.addTimeSliceClient (this);
            return true;
        }
        rendering->queue->readFailed.store (true);
        loaded.store (false);
        rendering->queue->finalFrame.store (0);
        if (previous.generation == rendering->generation && previous.sequence == sequence)
        {
            const auto position = juce::jlimit (0.0, previous.lengthSeconds, startSeconds);
            rendering->queue->publish ({ 0, position * deviceSampleRate, sequence,
                previous.token, previous.lengthSeconds, 0.0L }, 0);
        }
        return false;
    }
    prepareCurrentResampler();
    rendering->queue->activeBoundary = rendering->decoder->boundary;
    rendering->queue->publish (rendering->decoder->boundary, 0);
    loaded.store (true);
    if (remoteDependency)
    {
        rendering->queue->waitingForRemote.store (true);
        if (rendering->plan.items[static_cast<size_t> (index)].usesPreparedReader())
        {
            // Stage the already-decoded pages before the first device burst.
            // preparedOnly stops at pending input and at the next occurrence.
            constexpr int startupFrames = 4 * chunkFrames;
            while (rendering->queue->audioFifo.getNumReady() < startupFrames && produceChunk (true)) {}
        }
        readAheadThread.addTimeSliceClient (this);
        return ! rendering->queue->readFailed.load();
    }
    readAheadThread.addTimeSliceClient (this);

    const auto deadline = juce::Time::getMillisecondCounterHiRes() + 1000.0;
    while (rendering->queue->audioFifo.getNumReady() < chunkFrames * 2
           && rendering->queue->finalFrame.load() == unknownEnd && ! rendering->queue->readFailed.load()
           && juce::Time::getMillisecondCounterHiRes() < deadline)
        juce::Thread::sleep (1);
    return ! rendering->queue->readFailed.load();
}

void GaplessAudioSource::prepareCurrentResampler()
{
    rendering->resampler = std::make_unique<juce::ResamplingAudioSource> (
        rendering->nativeStream.get(), false, Page::planes (destinationLayout.size()));
    rendering->resampler->setResamplingRatio (rendering->decoder->sampleRate / deviceSampleRate);
    rendering->resampler->prepareToPlay (chunkFrames, deviceSampleRate);
}

bool GaplessAudioSource::loadPlan (AudioPlaybackPlan nextPlan, double startSeconds)
{
    if (nextPlan.items.empty() || nextPlan.repeatFrom < -1
        || nextPlan.repeatFrom >= static_cast<int> (nextPlan.items.size()))
        return false;
    stopPreparing();
    rendering->decoder.reset();
    rendering->plan = std::move (nextPlan);
    rendering->firstUnplayed.clear();
    rendering->cachedTracks.clear();
    rendering->cachedTracks.resize (rendering->plan.items.size());
    rendering->cachedFrames = 0;
    rendering->generation = nextAudioPlaybackGeneration();
    return resetAt (0, startSeconds);
}

GaplessAudioSource::PlaybackBuffer* GaplessAudioSource::playbackBuffer() const noexcept
{
    return buffers[static_cast<size_t> ((bufferState.load (std::memory_order_acquire) >> 1) & 1u)].get();
}

void GaplessAudioSource::prepareFutureRenderer (long double firstFrame)
{
    rendering->resampler.reset();
    rendering->nativeStream.reset();
    rendering->decoder.reset();
    rendering->futureCutoverFrame.reset();
    rendering->producedFrames = static_cast<juce::int64> (std::llround (firstFrame));
    rendering->producerSequence = 1;
    rendering->nativeStream = std::make_unique<NativeStream> (*this);
    rendering->nativeStream->decodedOutputFrames = firstFrame;
    rendering->nativeStream->writtenSequence = 0;
    rendering->resampler = std::make_unique<juce::ResamplingAudioSource> (
        rendering->nativeStream.get(), false, Page::planes (destinationLayout.size()));
    rendering->resampler->prepareToPlay (chunkFrames, deviceSampleRate);
}

bool GaplessAudioSource::setUpcoming (std::vector<AudioPlaybackItem> upcoming,
                                      int repeatFrom, std::optional<AudioPlaybackProgress> expected)
{
    if (! isLoaded() || repeatFrom < -1 || repeatFrom > static_cast<int> (upcoming.size())) return false;
    readAheadThread.removeTimeSliceClient (this);
    auto& previous = *playbackBuffer();
    const auto current = previous.snapshot();
    const auto index = indexForSequence (current.progress.sequence);
    const auto matches = [] (const AudioPlaybackProgress& a, const AudioPlaybackProgress& b)
    { return a.generation == b.generation && a.sequence == b.sequence && a.token == b.token; };
    if (rendering->pendingStartSeconds || index < 0 || (expected && ! matches (*expected, current.progress)))
    {
        if (previous.finalFrame.load() == unknownEnd) readAheadThread.addTimeSliceClient (this);
        return false;
    }
    const auto nextIndex = indexForSequence(current.progress.sequence+1);
    const auto active = rendering->activeTransitions.find(current.progress.sequence);
    const auto activeTransition = active == rendering->activeTransitions.end() ? nullptr : active->second;
    const auto* oldPartner = nextIndex >= 0 ? &rendering->plan.items[static_cast<size_t>(nextIndex)] : nullptr;
    const auto* newPartner = !upcoming.empty() ? &upcoming.front() : repeatFrom == 0 ? &rendering->plan.items[static_cast<size_t>(index)] : nullptr;
    const bool samePartner = oldPartner && newPartner
        && oldPartner->cueRange == newPartner->cueRange
        && oldPartner->representationIdentity == newPartner->representationIdentity
        && (!activeTransition || activeTransition->stillCurrent()) &&
        ((oldPartner->trackIdentity.isNotEmpty() && oldPartner->trackIdentity == newPartner->trackIdentity)
        || (oldPartner->file != juce::File{} && oldPartner->file == newPartner->file));
    auto& next = *buffers[&previous == buffers[0].get() ? 1 : 0];
    const auto exactEnd = current.boundary.renderedEnd;
    const auto currentEnd = static_cast<juce::int64> (std::llround (exactEnd));
    const auto completedCurrent = rendering->producedFrames >= currentEnd;
    const auto reachedFuture = rendering->producerSequence > current.progress.sequence
        || (! rendering->nativeStream->spans.empty()
            && rendering->nativeStream->spans.back().boundary.sequence > current.progress.sequence);
    const auto preservedEnd = juce::jmin (rendering->producedFrames, currentEnd);
    auto boundary = current.boundary;
    boundary.normalizationGain = rendering->plan.items[static_cast<size_t> (index)].normalizationGain.get();
    boundary.sequence = 0;
    next.reset (nextAudioPlaybackGeneration(), deviceSampleRate, current.frame, boundary);
    if (samePartner && activeTransition)
        next.bindOverlap (0, newPartner->token, *activeTransition);
    if (auto timeline = previous.sceneFor (current.progress.sequence))
        next.bindScene (0, std::move (timeline));
    const auto preserved = static_cast<int> (juce::jmax (juce::int64{}, preservedEnd - current.frame));
    const auto sourceOffset = static_cast<int> ((current.frame - previous.baseFrame) % (bufferFrames + 1));
    const auto first = juce::jmin (preserved, bufferFrames + 1 - sourceOffset);
    for (int channel = 0; channel < maximumOutputChannels; ++channel)
    {
        next.audio.copyFrom (channel, 0, previous.audio, channel, sourceOffset, first);
        next.audio.copyFrom (channel, first, previous.audio, channel, 0, preserved - first);
    }
    for (int i = 0; i < preserved; ++i)
    {
        const auto slot = (sourceOffset+i)%(bufferFrames+1);
        next.pages[static_cast<size_t> (i)] = previous.pages[static_cast<size_t> (slot)];
        next.mix[static_cast<size_t>(i)] = {};
        if (!previous.hasMixed.load() || !samePartner) continue;
        const auto mix = previous.mix[static_cast<size_t>(slot)];
        if (mix.incoming == 0.f) continue;
        next.hasMixed.store(true);
        const bool retiring = mix.retiring;
        if (retiring) next.retiringGain = previous.retiringGain;
        auto& retained = next.mix[static_cast<size_t> (i)];
        retained = mix;
        if (! retiring) retained.gain = newPartner->normalizationGain.get();
        for (int ch = 0; ch < maximumOutputChannels; ++ch) next.incoming.setSample(ch,i,previous.incoming.getSample(ch,slot));
    }
    next.audioFifo.finishedWrite (preserved);

    auto prior = std::move (rendering);
    rendering = std::make_unique<RenderState>();
    rendering->queue = &next;
    rendering->generation = next.generation;
    upcoming.insert (upcoming.begin(), prior->plan.items[static_cast<size_t> (index)]);
    rendering->plan = { std::move (upcoming), repeatFrom };
    rendering->cachedTracks.resize (rendering->plan.items.size());
    rendering->cachedTracks[0] = prior->cachedTracks[static_cast<size_t> (index)];
    rendering->cachedFrames = rendering->cachedTracks[0] ? rendering->cachedTracks[0]->samples.getNumSamples() : 0;
    if (samePartner && activeTransition)
        rendering->activeTransitions[0] = activeTransition;
    if (completedCurrent)
    {
        prepareFutureRenderer (exactEnd);
        if (samePartner && activeTransition)
        {
            rendering->handoff = activeTransition;
            rendering->nextStartSeconds = activeTransition->incomingResumeSeconds;
        }
    }
    else
    {
        // No decoding occurs before commit on this path, so a rejected publication
        // can return the exact current reader/resampler and its clock to the old queue.
        rendering->decoder = std::move (prior->decoder);
        rendering->nativeStream = std::move (prior->nativeStream);
        rendering->resampler = std::move (prior->resampler);
        rendering->producedFrames = prior->producedFrames;
        rendering->futureCutoverFrame = prior->futureCutoverFrame;
        rendering->producerSequence = prior->producerSequence - current.progress.sequence;
        if (rendering->decoder) rendering->decoder->boundary.sequence -= current.progress.sequence;
        for (auto& span : rendering->nativeStream->spans) span.boundary.sequence -= current.progress.sequence;
        rendering->nativeStream->writtenSequence = 0;

    }
    const auto reject = [&]
    {
        if (! completedCurrent)
        {
            if (rendering->decoder) rendering->decoder->boundary.sequence += current.progress.sequence;
            for (auto& span : rendering->nativeStream->spans) span.boundary.sequence += current.progress.sequence;
            rendering->nativeStream->writtenSequence = current.progress.sequence;
            prior->decoder = std::move (rendering->decoder);
            prior->nativeStream = std::move (rendering->nativeStream);
            prior->resampler = std::move (rendering->resampler);
        }
        {
            const std::lock_guard lock (failureMutex);
            std::erase_if (failures, [&] (const auto& failure) { return failure.generation == next.generation; });
        }
        rendering = std::move (prior);
        if (previous.finalFrame.load() == unknownEnd && ! previous.readFailed.load())
            readAheadThread.addTimeSliceClient (this);
        return false;
    };
    const bool mixed = std::any_of (rendering->plan.items.begin(), rendering->plan.items.end(),
        [] (const auto& item) { return item.usesPreparedReader(); });
    for (;;)
    {
        auto state = bufferState.load (std::memory_order_acquire);
        if ((state & 1u) != 0) { juce::Thread::sleep (1); continue; }
        const auto latest = previous.snapshot();
        if (! matches (latest.progress, current.progress)) return reject();
        // Cover the current read clock as well as the normal prefill window.
        if (completedCurrent && ! mixed && next.finalFrame.load() == unknownEnd && ! next.readFailed.load()
            && rendering->producedFrames < latest.frame + chunkFrames * 2
            && next.audioFifo.getFreeSpace() > 0)
        {
            if (produceChunk()) continue;
        }
        if (!samePartner && previous.hasMixed.load() && latest.frame < preservedEnd)
        {
            const auto start = static_cast<int>(latest.frame-current.frame);
            const auto fade = std::max(1,std::min(preserved-start,juce::roundToInt(.025*deviceSampleRate)));
            if (previous.mix[static_cast<size_t>((sourceOffset+start)%(bufferFrames+1))].incoming > 0.f)
            {
                const auto oldGain = previous.mix[static_cast<size_t>((sourceOffset+start)%(bufferFrames+1))].gain;
                next.retiringGain = oldGain == previous.retiringGain.get() ? previous.retiringGain
                                  : oldPartner ? oldPartner->normalizationGain : nullptr;
                next.hasMixed.store(true);
                for (int i = start; i < std::min(preserved,start+fade); ++i)
                {
                    const auto slot = (sourceOffset+i)%(bufferFrames+1);
                    auto mix = previous.mix[static_cast<size_t>(slot)];
                    const auto t = static_cast<float>(i-start)/static_cast<float>(std::max(1,fade-1));
                    mix.incoming *= 1.f-t;
                    mix.outgoing += t*(1.f-mix.outgoing);
                    mix.gain = next.retiringGain.get();
                    mix.retiring = true;
                    next.mix[static_cast<size_t>(i)] = mix;
                    for (int ch = 0; ch < maximumOutputChannels; ++ch) next.incoming.setSample(ch,i,previous.incoming.getSample(ch,slot));
                }
            }
        }
        next.publish (boundary, latest.frame);
        // The serial changes at every callback entry/exit. A callback that started
        // after the snapshot forces a recheck, without ever waiting on the audio thread.
        if (bufferState.compare_exchange_weak (state, (state + 4u) ^ 2u,
                                              std::memory_order_acq_rel))
            break;
    }
    if (! completedCurrent && reachedFuture)
    {
        // Keep the current span's unconsumed native PCM. Its interpolation lookahead now comes from the new tail.
        auto& stream = *rendering->nativeStream;
        const auto future = std::find_if (stream.spans.begin(), stream.spans.end(),
                                         [exactEnd] (const auto& span) { return span.outputStart >= exactEnd; });
        if (future != stream.spans.end())
        {
            const auto discarded = stream.nativeWritten - future->nativeStart;
            if (discarded > stream.available) rendering->futureCutoverFrame = exactEnd;
            stream.available -= static_cast<int> (juce::jmin (static_cast<juce::int64> (stream.available), discarded));
            stream.nativeWritten = future->nativeStart;
            stream.spans.erase (future, stream.spans.end());
        }
        stream.decodedOutputFrames = exactEnd;
        stream.ended = stream.pending = false;
        rendering->decoder.reset();
        rendering->producerSequence = 1;
    }
    if (!completedCurrent)
    {
        if (!samePartner)
        {
            if (rendering->decoder) { rendering->decoder->transition.reset(); rendering->decoder->transitionRejected = false; }
            for (auto& span : rendering->nativeStream->spans) span.transition.reset();
        }
        if (reachedFuture && samePartner && activeTransition)
        {
            rendering->handoff = activeTransition;
            rendering->nextStartSeconds = activeTransition->incomingResumeSeconds;
        }
        if (rendering->decoder && !rendering->decoder->transition) requestTransition(rendering->decoder->boundary.sequence);
    }
    if (next.finalFrame.load() == unknownEnd && ! next.readFailed.load())
        readAheadThread.addTimeSliceClient (this);
    return true;
}

bool GaplessAudioSource::seekToSeconds (double seconds)
{
    if (! isLoaded() || ! std::isfinite (seconds)) return false;
    const auto current = progress();
    return resetAt (current.sequence, seconds);
}

void GaplessAudioSource::clear()
{
    stopPreparing();
    rendering->decoder.reset();
    loaded.store (false);
    rendering->plan = {};
    rendering->firstUnplayed.clear();
    rendering->cachedTracks.clear();
    rendering->cachedFrames = 0;
    rendering->producedFrames = 0;
    consumedFrames.store (0);
    rendering->queue = playbackBuffer();
    rendering->queue->reset (rendering->generation, deviceSampleRate, 0, {});
    rendering->queue->finalFrame.store (0);
}

void GaplessAudioSource::setDestinationLayout (juce::AudioChannelSet layout)
{
    if (destinationLayout == layout) return;
    const auto current = progress();
    stopPreparing();
    destinationLayout = std::move (layout);
    panner.prepare (destinationLayout, deviceSampleRate);
    for (auto& cached : rendering->cachedTracks) cached.reset();
    rendering->cachedFrames = 0;
    if (isLoaded())
        static_cast<void> (resetAt (current.sequence, current.positionSeconds));
}

juce::Result GaplessAudioSource::reconfigureOutput (juce::AudioChannelSet layout, double sampleRate,
                                                   const std::function<juce::Result()>& prepareOutput,
                                                   std::shared_ptr<PreparedAudioReader> replacement)
{
    if (! std::isfinite (sampleRate) || sampleRate <= 0.0)
        return juce::Result::fail ("The output sample rate is invalid.");
    if (destinationLayout == layout && juce::approximatelyEqual (deviceSampleRate, sampleRate))
        return prepareOutput ? prepareOutput() : juce::Result::ok();

    if (! isLoaded())
    {
        if (prepareOutput)
            if (const auto result = prepareOutput(); result.failed()) return result;
        deviceSampleRate = sampleRate;
        if (destinationLayout != layout) setDestinationLayout (std::move (layout));
        else panner.prepare (destinationLayout, sampleRate);
        return juce::Result::ok();
    }

    readAheadThread.removeTimeSliceClient (this);
    const auto previousProgress = progress();
    const auto previousLayout = destinationLayout;
    const auto previousRate = deviceSampleRate;
    const auto previousConsumed = consumedFrames.load();
    std::vector<AudioPreparationFailure> previousFailures;
    {
        const std::lock_guard lock (failureMutex);
        previousFailures = failures;
    }
    auto previous = std::move (rendering);
    bool committed = false;
    const juce::ScopeGuard restorePrevious { [&]
    {
        if (committed) return;
        readAheadThread.removeTimeSliceClient (this);
        rendering = std::move (previous);
        destinationLayout = previousLayout;
        deviceSampleRate = previousRate;
        consumedFrames.store (previousConsumed);
        loaded.store (true);
        {
            const std::lock_guard lock (failureMutex);
            failures = std::move (previousFailures);
        }
        if (rendering->queue->finalFrame.load() == unknownEnd && ! rendering->queue->readFailed.load())
            readAheadThread.addTimeSliceClient (this);
    } };

    rendering = std::make_unique<RenderState>();
    rendering->plan = previous->plan;
    rendering->generation = previous->generation;
    rendering->firstUnplayed = previous->firstUnplayed;
    rendering->cachedTracks.resize (previous->cachedTracks.size());
    if (layout == previousLayout)
    {
        rendering->cachedTracks = previous->cachedTracks;
        rendering->cachedFrames = previous->cachedFrames;
    }
    if (replacement)
    {
        const auto f = replacement->format();
        const auto& item = rendering->plan.items[static_cast<size_t> (indexForSequence (previousProgress.sequence))];
        if (item.programme.isNotEmpty() && f.programme != item.programme)
            return juce::Result::fail ("The indexed audio programme changed while preparing the new speaker layout.");
        if (f.frames == 0 || (f.targetSpecific && f.layout != layout))
            return juce::Result::fail ("The replacement audio presentation is unprepared.");
        auto& next = rendering->decoder = std::make_unique<Decoder>();
        next->source = std::make_unique<ChannelMappedAudioSource> (replacement, layout);
        next->source->prepareToPlay (chunkFrames, f.sampleRate);
        next->sampleRate = f.sampleRate;
        next->lengthFrames = f.frames;
        next->boundary.sequence = previousProgress.sequence;
    }
    else if (previousProgress.targetSpecific)
        return juce::Result::fail ("Prepare the object-audio presentation for the requested speaker layout.");
    else if (previous->decoder && previous->decoder->source
        && previous->decoder->boundary.sequence == previousProgress.sequence)
    {
        auto& decoder = rendering->decoder = std::make_unique<Decoder>();
        decoder->source = previous->decoder->source->forkForLayout (layout);
        decoder->sampleRate = previous->decoder->sampleRate;
        decoder->lengthFrames = previous->decoder->lengthFrames;
        decoder->boundary = previous->decoder->boundary;
    }
    destinationLayout = std::move (layout);
    deviceSampleRate = sampleRate;
    const auto active = bufferState.load (std::memory_order_acquire);
    jassert ((active & 1u) == 0);
    auto* stagingBuffer = buffers[static_cast<size_t> (((active >> 1) & 1u) ^ 1u)].get();
    if (! resetAt (previousProgress.sequence, previousProgress.positionSeconds, stagingBuffer))
        return juce::Result::fail ("The playback source could not prepare the requested output format. Previous audio was restored.");
    if (replacement && stagingBuffer->audioFifo.getNumReady() == 0
        && previousProgress.positionSeconds < previousProgress.lengthSeconds)
        return juce::Result::fail ("The replacement presentation has not buffered the current playback position.");
    if (prepareOutput)
        if (const auto result = prepareOutput(); result.failed()) return result;

    // The callback is suspended. Publish only after preparation succeeds, keeping
    // the old PCM, resampler and decoder available throughout the transaction.
    speed->reset (sampleRate);
    panner.prepare (destinationLayout, sampleRate);
    bufferState.store ((active + 4u) ^ 2u, std::memory_order_release);
    committed = true;
    return juce::Result::ok();
}

bool GaplessAudioSource::isLoaded() const noexcept
{
    return loaded.load (std::memory_order_acquire);
}

void GaplessAudioSource::prepareToPlay (int, double sampleRate)
{
    if (sampleRate <= 0.0) return;
    if (! juce::approximatelyEqual (deviceSampleRate, sampleRate))
    {
        const auto result = reconfigureOutput (destinationLayout, sampleRate);
        if (result.failed()) throw std::runtime_error (result.getErrorMessage().toStdString());
    }
    else if (isLoaded())
    {
        readAheadThread.removeTimeSliceClient (this);
        if (rendering->queue->finalFrame.load() == unknownEnd)
            readAheadThread.addTimeSliceClient (this);
    }
}

void GaplessAudioSource::releaseResources()
{
    readAheadThread.removeTimeSliceClient (this);
}

bool GaplessAudioSource::produceChunk (bool preparedOnly)
{
    auto throughFrame = std::numeric_limits<juce::int64>::max();
    if (rendering->futureCutoverFrame)
    {
        const auto cut = static_cast<juce::int64> (std::llround (*rendering->futureCutoverFrame));
        if (rendering->producedFrames >= cut)
            prepareFutureRenderer (*rendering->futureCutoverFrame);
        else
            throughFrame = juce::jmin (throughFrame, cut);
    }
    auto& stream = *rendering->nativeStream;
    auto& queue = *rendering->queue;
    const auto available = juce::jmin (chunkFrames, queue.audioFifo.getFreeSpace());
    const auto maximum = static_cast<int> (juce::jmin (static_cast<juce::int64> (available),
                                                     throughFrame - rendering->producedFrames));
    if (maximum == 0 || queue.boundaryFifo.getFreeSpace() == 0) return false;
    const juce::ScopeGuard updateBuffering { [&] { if (! preparedOnly) queue.waitingForRemote.store (stream.pending); } };
    if (! stream.fill (0, static_cast<long double> (rendering->producedFrames) + maximum + 1, preparedOnly))
    {
        if (! stream.pending)
        {
            queue.finalFrame.store (rendering->producedFrames);
            return false;
        }
        if (stream.spans.empty() || stream.decodedOutputFrames <= static_cast<long double> (rendering->producedFrames)) return false;
    }
    const auto endFrame = static_cast<juce::int64> (std::llround (stream.decodedOutputFrames));
    if (stream.ended && rendering->producedFrames >= endFrame)
    {
        queue.finalFrame.store (rendering->producedFrames);
        return false;
    }
    while (stream.spans.size() > 1 && stream.spans[1].outputStart <= static_cast<long double> (rendering->producedFrames))
        stream.spans.pop_front();
    if (stream.spans.empty())
    {
        queue.finalFrame.store (rendering->producedFrames);
        return false;
    }
    const auto& span = stream.spans.front();
    auto count = static_cast<int> (juce::jmin (static_cast<juce::int64> (maximum),
        static_cast<juce::int64> (std::floor (span.outputEnd)) - rendering->producedFrames));
    auto ratio = span.sampleRate / deviceSampleRate;
    if (count <= 0)
    {
        // A rate boundary may lie inside one device-frame interval. Advance by
        // its actual native distance so the next track inherits the same phase.
        count = 1;
        ratio = stream.ratioAcrossBoundary (static_cast<long double> (rendering->producedFrames));
    }
    if (stream.ended)
        count = static_cast<int> (juce::jmin (static_cast<juce::int64> (count), endFrame - rendering->producedFrames));
    const bool convert = ! juce::exactlyEqual (span.sampleRate, deviceSampleRate);
    const auto quality = getHighQualityResampling() ? 1.f : 0.f;
    if (convert) stream.qualityMix.setTargetValue (quality);
    else stream.qualityMix.setCurrentAndTargetValue (quality);
    const auto useSinc = convert && (stream.qualityMix.isSmoothing() || quality > 0.f);
    if (useSinc) stream.sinc.prepare (span.sampleRate / deviceSampleRate);
    const auto lookahead = useSinc ? stream.sinc.lookahead() : 3;
    if (! stream.fill (juce::roundToInt (count * ratio) + lookahead, 0.0L, preparedOnly))
    {
        if (! stream.pending)
        {
            queue.finalFrame.store (rendering->producedFrames);
            return false;
        }
        count = juce::jmin (count, static_cast<int> (std::floor ((stream.available - lookahead) / ratio)));
        if (count <= 0) return false;
    }
    auto boundary = span.boundary;
    for (const auto& candidate : stream.spans)
    {
        if (candidate.boundary.streamOffset > rendering->producedFrames) break;
        boundary = candidate.boundary;
    }
    const auto outputs = destinationLayout.size();
    std::shared_ptr<Page> page;
    int voices = 0, baseChannels = 0;
    if (boundary.inputPlanes > 0 || boundary.targetSpecific)
    {
        page = std::make_shared<Page>();
        page->start = rendering->producedFrames;
        page->token = boundary.token;
        page->layout = boundary.sourceLayout;
        if (boundary.targetSpecific)
        {
            const auto scene = queue.sceneFor (boundary.sequence);
            page->controls.reserve (static_cast<size_t> ((count + Page::stride - 1) / Page::stride));
            const double first = boundary.startFrame + static_cast<double> (page->start - boundary.streamOffset);
            for (int i = 0; scene && i < count; i += Page::stride)
            {
                const auto sample = static_cast<int64_t> (std::llround ((first + i) * span.sampleRate / deviceSampleRate));
                auto frame = scene->headphonesAt (sample);
                if (! frame) break;
                const auto index = static_cast<int> ((sample - frame->start) / Page::stride);
                if (i == 0)
                {
                    page->layout = frame->layout;
                    page->baseLayout = frame->baseLayout;
                    page->baseDiscreteChannels = frame->baseDiscreteChannels;
                    baseChannels = frame->base.getNumChannels();
                }
                else if (baseChannels != frame->base.getNumChannels() || page->baseLayout != frame->baseLayout
                         || page->baseDiscreteChannels != frame->baseDiscreteChannels)
                    baseChannels = 0;
                voices = std::max (voices, frame->native.getNumChannels());
                page->controls.push_back ({ std::move (frame), index });
            }
            if (static_cast<int> (page->controls.size()) * Page::stride < count) page.reset();
        }
    }

    // Physical JOC outputs are already the unedited speaker reference. Only
    // stereo uses an additional virtual room. Resample the active planes only.
    const bool primaryReference = boundary.targetSpecific && outputs > 2;
    const int references = ! page ? 0 : boundary.targetSpecific ? getChannelCount (page->layout) : boundary.inputPlanes;
    const int mainPlanes = outputs + (voices > 0 ? maximumOutputChannels + voices : primaryReference ? 0 : references);
    const int planes = page && baseChannels > 0 ? std::max (mainPlanes, Page::baseOffset (outputs) + baseChannels)
                                                : mainPlanes;
    renderBuffer.setSize (std::max (maximumOutputChannels, planes), chunkFrames, false, false, true);
    // Keep JUCE's input cursor and filter state warm during a quality change.
    // Both renderers read the same native frames, advancing the stream just once.
    const auto firstNative = stream.offset + stream.nativePosition;
    rendering->resampler->setResamplingRatio (ratio);
    rendering->resampler->getNextAudioBlock ({ &renderBuffer, 0, count });
    if (useSinc)
        stream.sinc.render (stream.samples, stream.offset + stream.available, firstNative, ratio,
                            renderBuffer, count, planes, &stream.qualityMix);
    stream.nativePosition = firstNative + count * ratio - stream.offset;
    if (page)
    {
        page->pcm.setSize (voices > 0 ? maximumOutputChannels + voices : references, count);
        if (baseChannels > 0)
        {
            page->base.setSize (baseChannels, count);
            for (int ch = 0; ch < baseChannels; ++ch)
                page->base.copyFrom (ch, 0, renderBuffer, Page::baseOffset (outputs) + ch, 0, count);
        }
        const int referenceOffset = primaryReference ? 0 : outputs;
        for (int ch = 0; ch < references; ++ch)
            page->pcm.copyFrom (ch, 0, renderBuffer, referenceOffset + ch, 0, count);
        for (int v = 0; v < voices; ++v)
            page->pcm.copyFrom (maximumOutputChannels + v, 0, renderBuffer, outputs + maximumOutputChannels + v, 0, count);
        for (int ch = outputs; ch < maximumOutputChannels; ++ch)
            renderBuffer.clear (ch, 0, count);
    }
    if (span.incomingHandoff)
    {
        // The shared source resampler carries a few outgoing filter/input
        // samples across a boundary. Continue the already-rendered incoming
        // signal until the playback cursor has its own steady filter history.
        const auto& bridge = span.incomingHandoff->continuation;
        const auto offset = rendering->producedFrames-span.boundary.streamOffset;
        if (offset >= 0 && offset < bridge.getNumSamples())
        {
            const auto first = static_cast<int>(offset);
            const auto length = std::min(count,bridge.getNumSamples()-first);
            for (int i = 0; i < length; ++i)
            {
                const auto x = static_cast<double>(first+i)/(bridge.getNumSamples()-1);
                const auto blend = static_cast<float>(.5-.5*std::cos(juce::MathConstants<double>::pi*x));
                for (int ch = 0; ch < bridge.getNumChannels(); ++ch)
                {
                    const auto direct = bridge.getSample(ch,first+i);
                    renderBuffer.setSample(ch,i,direct+blend*(renderBuffer.getSample(ch,i)-direct));
                }
            }
        }
    }
    if (stream.writtenSequence != boundary.sequence)
    {
        const auto write = queue.boundaryFifo.write (1);
        queue.boundaries[static_cast<size_t> (write.startIndex1)] = boundary;
        stream.writtenSequence = boundary.sequence;
    }
    const auto write = queue.audioFifo.write (count);
    auto transition = span.transition;
    const int partner = transition ? indexForSequence (span.boundary.sequence+1) : -1;
    const auto overlapStart = transition ? static_cast<juce::int64> (std::llround (span.outputEnd))-transition->incoming.getNumSamples() : 0;
    if (partner >= 0) queue.hasMixed.store(true,std::memory_order_release);
    for (int i = 0; i < count; ++i)
    {
        const int slot = (write.startIndex1+i)%(bufferFrames+1);
        queue.pages[static_cast<size_t> (slot)] = page;
        auto& mix = queue.mix[static_cast<size_t>(slot)];
        mix = {};
        const auto frame = rendering->producedFrames+i-overlapStart;
        if (partner < 0 || frame < 0 || frame >= transition->incoming.getNumSamples()) continue;
        const auto n = static_cast<int>(frame);
        const auto phase = juce::MathConstants<double>::halfPi*n/std::max(1,transition->incoming.getNumSamples()-1);
        const auto outgoing = std::cos(phase), incoming = std::sin(phase);
        double cross = 0, e1 = 0, e2 = 0;
        for (int ch = 0; ch < queue.incoming.getNumChannels(); ++ch)
        {
            const auto x = renderBuffer.getSample(ch,i), y = ch < transition->incoming.getNumChannels() ? transition->incoming.getSample(ch,n) : 0.f;
            queue.incoming.setSample(ch,slot,y);
            cross += x*y; e1 += x*x; e2 += y*y;
        }
        const auto coefficient = 1.-std::exp(-1./(.025*deviceSampleRate));
        rendering->mixCorrelation += coefficient*(cross/std::sqrt(std::max(1.e-20,e1*e2))-rendering->mixCorrelation);
        const auto scale = 1./std::sqrt(1.+2.*outgoing*incoming*std::max(0.,rendering->mixCorrelation));
        mix = {rendering->plan.items[static_cast<size_t>(partner)].normalizationGain.get(),
               static_cast<float>(outgoing*scale),static_cast<float>(incoming*scale), false, span.preserveIncomingLayout};
    }
    for (int channel = 0; channel < queue.audio.getNumChannels(); ++channel)
    {
        queue.audio.copyFrom (channel, write.startIndex1,
                              renderBuffer.getReadPointer (channel), write.blockSize1);
        queue.audio.copyFrom (channel, write.startIndex2,
                              renderBuffer.getReadPointer (channel) + write.blockSize1, write.blockSize2);
    }
    rendering->producedFrames += count;
    return true;
}

int GaplessAudioSource::useTimeSlice()
{
    if (rendering->pendingStartSeconds)
    {
        rendering->nativeStream->pending = false;
        if (! prepareDecoder (rendering->producerSequence, *rendering->pendingStartSeconds))
        {
            if (rendering->nativeStream->pending) return 2;
            rendering->queue->readFailed.store (true);
            rendering->queue->finalFrame.store (0);
            rendering->queue->waitingForRemote.store (false);
            rendering->pendingStartSeconds.reset();
            return -1;
        }
        rendering->pendingStartSeconds.reset();
        prepareCurrentResampler();
    }
    for (int operation = 0; operation < 1024; ++operation)
    {
        const auto advanced = produceChunk();
        if (rendering->queue->readFailed.load() || rendering->queue->finalFrame.load() != unknownEnd) return -1;
        if (! advanced) return 2;
    }
    return 0;
}

AudioPlaybackProgress GaplessAudioSource::progress() const noexcept
{
    auto result = playbackBuffer()->snapshot().progress;
    result.finished = isLoaded() && result.finished;
    return result;
}

PlaybackDisplayClock GaplessAudioSource::displayClock() const
{
    const auto* queue = playbackBuffer();
    const auto clock = queue->snapshot();
    PlaybackDisplayClock result { clock.progress };
    const std::lock_guard lock (queue->sceneMutex);
    const auto found = queue->overlaps.find (clock.progress.sequence);
    if (found == queue->overlaps.end()) return result;
    const auto& mix = found->second;
    const auto elapsed = clock.frame - (std::llround (clock.boundary.renderedEnd) - mix.frames);
    if (elapsed <= 0) return result;
    result.incomingToken = mix.token;
    result.incomingLength = mix.length;
    result.incomingPosition = mix.plan.sourceTime (static_cast<double> (elapsed) / queue->sampleRate);
    result.overlap = std::min (1., static_cast<double> (elapsed) / mix.frames);
    return result;
}

Spatial::Monitor GaplessAudioSource::spatialMonitor() const noexcept
{
    const auto state = progress();
    auto result = dualMono.load() ? Spatial::Monitor {} : panner.status();
    result.input = state.targetSpecific ? Spatial::Input::objects
                 : state.stereoSource ? Spatial::Input::stereo
                 : state.sourceLayout == OutputLayout::mono ? Spatial::Input::mono
                 : state.sourceLayout != OutputLayout::stereo
                     ? Spatial::Input::surround : Spatial::Input::none;
    if (! result.binaural) result.layout = state.sourceLayout;
    return result;
}

ObjectAudio::Scene GaplessAudioSource::objectScene() const
{
    const auto* queue = playbackBuffer();
    const auto current = queue->snapshot();
    if (! current.progress.targetSpecific || current.progress.finished) return {};
    if (const auto timeline = queue->sceneFor (current.progress.sequence))
        return timeline->at (current.progress.positionSeconds, current.boundary.startFrame / queue->sampleRate);
    return {};
}

std::vector<AudioPreparationFailure> GaplessAudioSource::drainPreparationFailures()
{
    const std::lock_guard lock (failureMutex);
    std::vector<AudioPreparationFailure> result;
    result.swap (failures);
    return result;
}

void GaplessAudioSource::getNextAudioBlock (const juce::AudioSourceChannelInfo& info)
{
    speed->process (*this, info);
}

int GaplessAudioSource::renderFrames (const juce::AudioSourceChannelInfo& info)
{
    info.clearActiveBufferRegion();
    auto state = bufferState.load (std::memory_order_acquire);
    while (! bufferState.compare_exchange_weak (state, state | 1u, std::memory_order_acq_rel)) {}
    auto& queue = *buffers[static_cast<size_t> ((state >> 1) & 1u)];
    const auto position = consumedFrames.load (std::memory_order_relaxed);
    const auto skip = static_cast<int> (juce::jmin (
        juce::jmax (juce::int64{}, position - queue.nextReadFrame),
        static_cast<juce::int64> (queue.audioFifo.getNumReady())));
    const auto count = juce::jmin (info.numSamples, queue.audioFifo.getNumReady() - skip);
    const auto offset = static_cast<int> ((queue.nextReadFrame + skip - queue.baseFrame) % (bufferFrames + 1));
    const auto first = juce::jmin (count, bufferFrames + 1 - offset);
    for (int channel = 0; channel < juce::jmin (maximumOutputChannels, info.buffer->getNumChannels()); ++channel)
    {
        info.buffer->copyFrom (channel, info.startSample, queue.audio, channel, offset, first);
        info.buffer->copyFrom (channel, info.startSample + first, queue.audio, channel, 0, count - first);
    }
    const auto end = position + count;
    auto firstBoundary = queue.activeBoundary;
    lastBlockTrackStart = -1;
    queue.nextReadFrame += skip + count;
    auto gainPosition = position;
    const auto renderSpan = [&] (juce::int64 until)
    {
        const auto samples = static_cast<int> (until - gainPosition);
        if (samples <= 0) return;
        const auto& boundary = queue.activeBoundary;
        const auto target = boundary.normalizationGain != nullptr
            ? boundary.normalizationGain->load (std::memory_order_relaxed) : 1.0f;
        if (normalizationGeneration != queue.generation || normalizationToken != boundary.token)
        {
            if (normalizationToken != boundary.token && incomingGainOwner
                && *incomingGainOwner == boundary.normalizationGain)
                normalizationRamp = incomingNormalizationRamp;
            else
            {
                normalizationRamp.reset (deviceSampleRate, 0.02);
                normalizationRamp.setCurrentAndTargetValue (target);
            }
            normalizationGeneration = queue.generation;
            normalizationToken = boundary.token;
        }
        normalizationRamp.setTargetValue (target);
        const auto begin = static_cast<int> (gainPosition - position);
        const bool mono = dualMono.load (std::memory_order_relaxed);
        if (mono) panner.reset();
        const auto seconds = (boundary.startFrame + static_cast<double> (gainPosition - boundary.streamOffset))
                           / queue.sampleRate;
        // A smaller mix has already folded some channels. Keep the original planes
        // available to the field renderer before that information is lost.
        const bool planes = boundary.inputPlanes > 0 && boundary.sourceLayout != OutputLayout::stereo;
        const bool monitor = ! mono && info.buffer->getNumChannels() >= destinationLayout.size()
                          && (boundary.targetSpecific || planes || (destinationLayout.size() == 2 && boundary.hasHeadphoneBed()));
        if (monitor || inputTap)
        {
            for (int i = 0; i < samples;)
            {
                const auto slot = static_cast<size_t> ((offset + begin + i) % (bufferFrames + 1));
                const auto* page = queue.pages[slot].get();
                if (! page)
                {
                    // An unavailable compatibility mix cannot be inferred from the render.
                    if (inputTap && ! boundary.targetSpecific)
                        inputTap->pushInput (*info.buffer, info.startSample + begin + i, samples - i, boundary.sourceLayout);
                    if (monitor) panner.reset();
                    break;
                }
                const auto skipFrames = static_cast<int> (gainPosition + i - page->start);
                const auto n = std::min (samples - i, page->pcm.getNumSamples() - skipFrames);
                if (inputTap)
                {
                    if (boundary.targetSpecific)
                    {
                        if (page->baseDiscreteChannels > 0 && page->base.getNumChannels() > 0)
                            inputTap->pushDiscreteInput (page->base, skipFrames, n, page->baseDiscreteChannels);
                        else if (page->base.getNumChannels() > 0)
                            inputTap->pushInput (page->base, skipFrames, n, page->baseLayout);
                    }
                    else if (boundary.inputPlanes > 2 && boundary.sourceLayout == OutputLayout::stereo)
                        inputTap->pushDiscreteInput (page->pcm, skipFrames, n, boundary.inputPlanes);
                    else
                        inputTap->pushInput (page->pcm, skipFrames, n, page->layout);
                }
                if (monitor) panner.monitor (*info.buffer, info.startSample + begin + i, n, *page, skipFrames,
                                             queue.generation, seconds + i / queue.sampleRate);
                i += n;
            }
        }
        const bool canProcess = ! mono && ! boundary.targetSpecific && ! planes
            && (boundary.stereoSource || boundary.hasHeadphoneBed());
        const auto spatialise = [&]
        {
            if (! canProcess) return;
            panner.process (*info.buffer, info.startSample + begin, samples, seconds, boundary.sourceLayout);
        };
        if (!queue.hasMixed.load(std::memory_order_acquire))
        {
            incomingGainOwner.reset();
            const auto firstGain = normalizationRamp.getCurrentValue();
            const auto lastGain = normalizationRamp.skip(samples);
            info.buffer->applyGainRamp(info.startSample+static_cast<int>(gainPosition-position),samples,firstGain,lastGain);
            spatialise();
            gainPosition = until;
            return;
        }
        // Preserve the incoming track's own image across a layout change.
        bool separate = false;
        if (canProcess)
            for (int i = 0; i < samples && ! separate; ++i)
                separate = queue.mix[static_cast<size_t> ((offset + begin + i) % (bufferFrames + 1))].preserveLayout;
        if (separate) spatialise();
        const auto outChannels = std::min (info.buffer->getNumChannels(),queue.incoming.getNumChannels());
        for (int i = 0; i < samples; ++i)
        {
            const auto slot = (offset+begin+i)%(bufferFrames+1);
            const auto mix = queue.mix[static_cast<size_t>(slot)];
            const auto gain = normalizationRamp.getNextValue();
            const auto dest = info.startSample+begin+i;
            if (mix.incoming == 0.f)
            {
                incomingGainOwner.reset();
                for (int ch = 0; ch < info.buffer->getNumChannels(); ++ch)
                    info.buffer->getWritePointer(ch)[dest] *= gain;
                continue;
            }
            const auto inTarget = mix.gain ? mix.gain->load (std::memory_order_relaxed) : 1.f;
            if (!incomingGainOwner || *incomingGainOwner != mix.gain)
            {
                incomingGainOwner = mix.gain;
                incomingNormalizationRamp.reset (deviceSampleRate, 0.02);
                incomingNormalizationRamp.setCurrentAndTargetValue (inTarget);
            }
            incomingNormalizationRamp.setTargetValue (inTarget);
            const auto inGain = incomingNormalizationRamp.getNextValue();
            float peak = 0;
            for (int ch = 0; ch < outChannels; ++ch)
            {
                auto& out = info.buffer->getWritePointer(ch)[dest];
                out = out*(gain*mix.outgoing)+queue.incoming.getSample(ch,slot)*(inGain*mix.incoming);
                peak = std::max(peak,std::abs(out));
            }
            if (peak > 1.f)
                for (int ch = 0; ch < outChannels; ++ch) info.buffer->getWritePointer(ch)[dest] /= peak;
        }
        if (! separate) spatialise();
        gainPosition = until;
    };
    for (;;)
    {
        int start1, size1, start2, size2;
        queue.boundaryFifo.prepareToRead (1, start1, size1, start2, size2);
        if (size1 == 0) break;
        const auto& next = queue.boundaries[static_cast<size_t> (start1)];
        if (next.streamOffset >= end) break;
        renderSpan (juce::jmax (gainPosition, next.streamOffset));
        panner.reset();
        if (inputTap) inputTap->inputTrackChanged();
        lastBlockTrackStart = static_cast<int> (juce::jmax (juce::int64 {}, next.streamOffset - position));
        if (next.streamOffset <= position) firstBoundary = next;
        queue.activeBoundary = next;
        queue.boundaryFifo.finishedRead (1);
    }
    renderSpan (end);
    lastBlockStartPositionSeconds = juce::jlimit (0.0, firstBoundary.lengthSeconds,
        (firstBoundary.startFrame + static_cast<double> (position - firstBoundary.streamOffset)) / queue.sampleRate);
    consumedFrames.store (end, std::memory_order_release);
    queue.publish (queue.activeBoundary, end);
    // Publish the matching read clock before the producer may overwrite consumed PCM.
    queue.audioFifo.finishedRead (skip + count);
    bufferState.store (state + 4u, std::memory_order_release);
    return count;
}

void GaplessAudioSource::setNextReadPosition (juce::int64 newPosition)
{
    if (isLoaded())
        static_cast<void> (seekToSeconds (static_cast<double> (newPosition) / deviceSampleRate));
}

juce::int64 GaplessAudioSource::getNextReadPosition() const
{
    return consumedFrames.load (std::memory_order_acquire);
}

juce::int64 GaplessAudioSource::getTotalLength() const
{
    return isLoaded() ? playbackBuffer()->finalFrame.load (std::memory_order_acquire) : 0;
}
