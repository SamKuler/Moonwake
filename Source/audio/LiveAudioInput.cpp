#include "LiveAudioInput.h"
#include "LiveAudioCapture.h"
#include "ChannelRouter.h"
#include "PlaybackInputTap.h"

#include <juce_events/juce_events.h>
#include <juce_dsp/juce_dsp.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <thread>
#include <utility>

namespace
{
constexpr int ringFrames = 65536;
constexpr int renderFrames = 256;
constexpr int scratchFrames = 16384;
constexpr double maximumCorrection = 0.005;
static_assert (std::atomic<uint64_t>::is_always_lock_free);
static_assert (std::atomic<int>::is_always_lock_free);
static_assert (std::atomic<moonwake::live::CaptureFailure>::is_always_lock_free);
static_assert (std::atomic_bool::is_always_lock_free);

juce::String failureMessage (moonwake::live::CaptureFailure failure)
{
    using Failure = moonwake::live::CaptureFailure;
    switch (failure)
    {
        case Failure::none:          return {};
        case Failure::deviceStopped: return "Audio input stopped. Check its connection and start the input again.";
        case Failure::deviceError:   return "Audio input failed. Check input permissions and device settings, then start it again.";
        case Failure::inputPermission: return juce::String::fromUTF8 ("Microphone access is off. Allow Moonwake in System Settings → Privacy & Security → Microphone to monitor this input.");
        case Failure::formatChanged: return "The input audio format changed. Start the input again to use the new format.";
        case Failure::unsupportedOutput: return juce::String::fromUTF8 ("This live input requires an output at 8–384 kHz with a smaller audio buffer. Choose a compatible output rate and buffer size, then start the input again.");
        case Failure::cleanupFailed: return "System audio could not stop completely. Quit Moonwake to release audio capture and restore source sound.";
        case Failure::invalidBuffer: return "The input supplied an unsupported audio buffer. Check its audio format and start it again.";
    }
    jassertfalse;
    return {};
}
} // namespace

class LiveAudioInput::Impl final : public moonwake::live::CaptureSink, private juce::Timer
{
public:
    ~Impl() override { stop(); }
    PlaybackInputTap* inputTap = nullptr;

    juce::String start (const juce::String& id, const juce::AudioChannelSet& layout)
    {
        stop();
        if (cleanupFailure.load())
            return lastError.isNotEmpty() ? lastError : failureMessage (moonwake::live::CaptureFailure::cleanupFailed);
        lastError.clear();
        failure.store (moonwake::live::CaptureFailure::none);
        underruns.store (0);
        overruns.store (0);
        inputName.clear();
        inputFormat = {};
        if (layout.size() <= 0 || layout.size() > moonwake::live::maximumInputChannels)
            return lastError = "Select an output layout with between 1 and 64 channels.";

        auto opened = moonwake::live::openCapture (id, *this, lastError);
        if (opened == nullptr)
        {
            if (cleanupFailure.load()) recordCleanupError (lastError);
            return lastError;
        }
        inputFormat = opened->format();
        if (inputFormat.channels <= 0 || inputFormat.channels > moonwake::live::maximumInputChannels
            || ! std::isfinite (inputFormat.sampleRate)
            || inputFormat.sampleRate < 8000.0 || inputFormat.sampleRate > 384000.0
            || inputFormat.blockSize <= 0 || inputFormat.blockSize >= ringFrames / 4)
        {
            lastError = juce::String::fromUTF8 ("Select an input at 8–384 kHz with a buffer smaller than 16384 frames.");
            recordCleanupError (opened->stop());
            return lastError;
        }

        outputLayout = layout;
        updateRouting();
        ring.setSize (inputFormat.channels, ringFrames);
        filteredRing.setSize (inputFormat.channels, ringFrames);
        inputScratch.setSize (inputFormat.channels, scratchFrames);
        resampled.setSize (inputFormat.channels, renderFrames);
        ring.clear();
        readCursor.store (0);
        writeCursor.store (0);
        if (outputPrepared && ! configureProcessing())
        {
            lastError = failureMessage (moonwake::live::CaptureFailure::unsupportedOutput);
            recordCleanupError (opened->stop());
            return lastError;
        }
        resetStream (0);
        seenOverruns = 0;
        inputName = opened->displayName();
        capture = std::move (opened);
        accepting.store (true);
        lastError = capture->start();
        if (lastError.isNotEmpty())
        {
            accepting.store (false);
            recordCleanupError (capture->stop());
            capture.reset();
            return lastError;
        }
        if (failure.load() != moonwake::live::CaptureFailure::none)
        {
            serviceFailure();
            return lastError;
        }
        active.store (true);
        renderEnabled.store (outputPrepared);
        startTimer (100);
        return {};
    }

    void recordCleanupError (const juce::String& error)
    {
        if (error.isEmpty()) return;
        // A failed detach requires the user to quit, even after returning to the library.
        cleanupFailure.store (true);
        pendingCleanupError = lastError = error;
    }

    juce::String takeCleanupError() { return std::exchange (pendingCleanupError, {}); }

    void stop()
    {
        stopTimer();
        accepting.store (false);
        disableRender();
        if (capture != nullptr)
        {
            recordCleanupError (capture->stop());
            capture.reset();
        }
        active.store (false);
    }

    void setOutputLayout (const juce::AudioChannelSet& layout)
    {
        const auto resume = renderEnabled.load();
        disableRender();
        if (layout.size() <= 0 || layout.size() > moonwake::live::maximumInputChannels)
        {
            failed (moonwake::live::CaptureFailure::formatChanged);
            return;
        }
        outputLayout = layout;
        updateRouting();
        renderEnabled.store (resume && isActive());
    }

    bool isActive() const noexcept
    {
        return active.load() && failure.load() == moonwake::live::CaptureFailure::none;
    }

    LiveInputStatus status()
    {
        serviceFailure();
        return { isActive(), inputName, lastError, inputFormat.sampleRate,
                 inputFormat.channels, underruns.load(), overruns.load(),
                 capture && capture->waiting(), pendingCleanupError.isNotEmpty() };
    }

    void prepare (int blockSize, double rate)
    {
        disableRender();
        outputPrepared = true;
        outputRate = rate;
        outputBlockSize = blockSize;
        if (inputFormat.channels > 0 && capture != nullptr)
        {
            if (! configureProcessing())
                failed (moonwake::live::CaptureFailure::unsupportedOutput);
            resetStream (readCursor.load (std::memory_order_relaxed));
        }
        renderEnabled.store (isActive() && validOutputRate() && outputBlockSize > 0);
    }

    void release()
    {
        disableRender();
        outputPrepared = false;
        outputRate = 0.0;
        outputBlockSize = 0;
        // Keep the producer configuration until stop() or the next prepare().
        // The bounded ring drops excess input while the output is detached.
    }

    void render (const juce::AudioSourceChannelInfo& info) noexcept
    {
        info.clearActiveBufferRegion();
        if (info.buffer == nullptr || info.numSamples <= 0 || ! renderEnabled.load())
            return;
        rendering.fetch_add (1);
        if (renderEnabled.load() && isActive())
            renderAvailable (info);
        rendering.fetch_sub (1);
    }

    void push (const float* const* channels, const int* strides,
               int channelCount, int frames) noexcept override
    {
        if (! accepting.load (std::memory_order_relaxed)
            || failure.load (std::memory_order_relaxed) != moonwake::live::CaptureFailure::none
            || frames <= 0)
            return;
        if (channelCount != inputFormat.channels || channels == nullptr || strides == nullptr)
        {
            failed (moonwake::live::CaptureFailure::invalidBuffer);
            return;
        }
        const auto written = writeCursor.load (std::memory_order_relaxed);
        const auto read = readCursor.load (std::memory_order_acquire);
        if (static_cast<uint64_t> (frames) > ringFrames - (written - read))
        {
            overruns.fetch_add (1, std::memory_order_relaxed);
            return;
        }
        for (int channel = 0; channel < channelCount; ++channel)
        {
            auto* destination = ring.getWritePointer (channel);
            const auto* source = channels[channel];
            const auto stride = strides[channel];
            for (int frame = 0; frame < frames; ++frame)
                destination[(written + static_cast<uint64_t> (frame)) & (ringFrames - 1)]
                    = source != nullptr ? source[frame * stride] : 0.0f;
        }
        writeCursor.store (written + static_cast<uint64_t> (frames), std::memory_order_release);
    }

    void failed (moonwake::live::CaptureFailure value) noexcept override
    {
        if (value == moonwake::live::CaptureFailure::cleanupFailed)
            cleanupFailure.store (true);
        auto expected = moonwake::live::CaptureFailure::none;
        failure.compare_exchange_strong (expected, value);
    }

private:
    void disableRender()
    {
        renderEnabled.store (false);
        while (rendering.load() != 0)
            std::this_thread::yield();
    }

    bool validOutputRate() const noexcept
    {
        return std::isfinite (outputRate) && outputRate >= 8000.0 && outputRate <= 384000.0;
    }

    bool configureProcessing()
    {
        if (! validOutputRate() || outputBlockSize <= 0)
            return false;
        const auto maximumRatio = inputFormat.sampleRate / outputRate * (1.0 + maximumCorrection);
        const auto callbackDemand = std::ceil (maximumRatio * static_cast<double> (outputBlockSize)) + 2.0;
        const auto reserve = juce::jmax (inputFormat.sampleRate * 0.04,
            static_cast<double> (inputFormat.blockSize * 2), callbackDemand);
        const auto target = callbackDemand + std::ceil (reserve);
        const auto limit = target + std::ceil (reserve) + inputFormat.blockSize * 2;
        if (limit > ringFrames)
            return false;
        targetFrames = static_cast<int> (target);
        normalFillLimit = static_cast<int> (limit);
        controllerResponse = juce::jmax (4.0, 8.0 * static_cast<double> (outputBlockSize) / outputRate);
        antiAlias = maximumRatio > 1.0;
        if (antiAlias)
        {
            // Design at the worst allowed clock ratio. Keep the transition band
            // below the lowest effective output Nyquist throughout correction.
            const auto stopFrequency = juce::jmin (inputFormat.sampleRate * 0.499,
                                                   outputRate * 0.5 / (1.0 + maximumCorrection));
            const auto passFrequency = stopFrequency * 0.9;
            const auto coefficients = juce::dsp::FilterDesign<double>::designIIRLowpassHighOrderEllipticMethod (
                (passFrequency + stopFrequency) * 0.5, inputFormat.sampleRate,
                (stopFrequency - passFrequency) / inputFormat.sampleRate, -0.1, -90.0);
            const juce::dsp::ProcessSpec spec { inputFormat.sampleRate,
                static_cast<juce::uint32> (scratchFrames), 1 };
            for (int channel = 0; channel < inputFormat.channels; ++channel)
            {
                auto& filters = inputFilters[static_cast<size_t> (channel)];
                filters.resize (static_cast<size_t> (coefficients.size()));
                for (int stage = 0; stage < coefficients.size(); ++stage)
                {
                    auto& filter = filters[static_cast<size_t> (stage)];
                    filter.coefficients = coefficients[stage];
                    filter.prepare (spec);
                }
            }
        }
        return true;
    }

    void resetStream (uint64_t read) noexcept
    {
        resetInterpolation();
        filteredCursor = read;
        if (antiAlias)
            for (int channel = 0; channel < inputFormat.channels; ++channel)
                for (auto& filter : inputFilters[static_cast<size_t> (channel)])
                    filter.reset(); // Coefficient orders were prepared outside callbacks.
        primed = false;
        filteredFill = static_cast<double> (targetFrames);
        integralCorrection = correction = 0.0;
    }

    void updateClock (int available, int outputFrames) noexcept
    {
        const auto elapsed = static_cast<double> (outputFrames) / outputRate;
        filteredFill += (static_cast<double> (available) - filteredFill)
                        * (1.0 - std::exp (-elapsed / 2.0));
        const auto errorSeconds = (filteredFill - static_cast<double> (targetFrames)) / inputFormat.sampleRate;
        const auto proportional = 2.0 / controllerResponse * errorSeconds;
        const auto candidateIntegral = juce::jlimit (-maximumCorrection, maximumCorrection,
            integralCorrection + errorSeconds * elapsed / (controllerResponse * controllerResponse));
        const auto candidate = proportional + candidateIntegral;
        // Stop winding up while the occupancy error drives further into saturation.
        if (! ((candidate > maximumCorrection && errorSeconds > 0.0)
               || (candidate < -maximumCorrection && errorSeconds < 0.0)))
            integralCorrection = candidateIntegral;
        const auto desired = juce::jlimit (-maximumCorrection, maximumCorrection,
                                           proportional + integralCorrection);
        correction += (desired - correction) * (1.0 - std::exp (-elapsed / 0.5));
    }

    void filterAvailable (uint64_t end) noexcept
    {
        if (! antiAlias || end <= filteredCursor)
            return;
        for (int channel = 0; channel < inputFormat.channels; ++channel)
        {
            const auto* source = ring.getReadPointer (channel);
            auto* destination = filteredRing.getWritePointer (channel);
            auto& filters = inputFilters[static_cast<size_t> (channel)];
            for (auto position = filteredCursor; position < end; ++position)
            {
                const auto index = position & (ringFrames - 1);
                auto value = static_cast<double> (source[index]);
                for (auto& filter : filters)
                    value = filter.processSample (value);
                destination[index] = static_cast<float> (value);
            }
            for (auto& filter : filters)
                filter.snapToZero();
        }
        filteredCursor = end;
    }

    void updateRouting()
    {
        for (auto& destination : routingGains)
            destination.fill (0.0f);
        if (inputFormat.channels <= 0)
            return;
        // Build the linear routing matrix outside callbacks. JUCE's discrete
        // layout inspection used by ChannelRouter can allocate temporary arrays.
        juce::AudioBuffer<float> impulses (inputFormat.channels, inputFormat.channels);
        juce::AudioBuffer<float> routed (outputLayout.size(), inputFormat.channels);
        impulses.clear();
        for (int channel = 0; channel < inputFormat.channels; ++channel)
            impulses.setSample (channel, channel, 1.0f);
        ChannelRouter::route (impulses, inputFormat.layout, routed, outputLayout, 0, inputFormat.channels);
        for (int destination = 0; destination < outputLayout.size(); ++destination)
            for (int source = 0; source < inputFormat.channels; ++source)
                routingGains[static_cast<size_t> (destination)][static_cast<size_t> (source)]
                    = routed.getSample (destination, source);
    }

    void resetInterpolation() noexcept
    {
        for (auto& interpolator : interpolators)
            interpolator.reset();
    }

    void timerCallback() override { serviceFailure(); }

    void serviceFailure()
    {
        if (capture != nullptr)
            capture->poll();
        const auto value = failure.load();
        if (value == moonwake::live::CaptureFailure::none)
            return;
        if (capture != nullptr)
        {
            lastError = failureMessage (value);
            stop(); // Core Audio tap destruction also restores the original sources' sound.
        }
        else if (lastError.isEmpty())
            lastError = failureMessage (value);
    }

    void renderAvailable (const juce::AudioSourceChannelInfo& info) noexcept
    {
        if (info.numSamples > outputBlockSize)
        {
            failed (moonwake::live::CaptureFailure::unsupportedOutput);
            return;
        }
        auto read = readCursor.load (std::memory_order_relaxed);
        const auto written = writeCursor.load (std::memory_order_acquire);
        auto available = static_cast<int> (written - read);
        const auto currentOverruns = overruns.load (std::memory_order_relaxed);
        if (available > normalFillLimit || currentOverruns != seenOverruns)
        {
            // Budget and recovery refer to a whole output callback, so normal
            // samples for later slices of this callback remain in the queue.
            const auto discard = juce::jmax (0, available - targetFrames);
            read += static_cast<uint64_t> (discard);
            readCursor.store (read, std::memory_order_release);
            available -= discard;
            resetStream (read);
            seenOverruns = currentOverruns;
        }
        if (! primed)
        {
            if (available < targetFrames)
                return;
            primed = true;
        }
        updateClock (available, info.numSamples);
        const auto ratio = inputFormat.sampleRate / outputRate * (1.0 + correction);
        int offset = 0;
        while (offset < info.numSamples)
        {
            if (failure.load (std::memory_order_relaxed) != moonwake::live::CaptureFailure::none)
                break;
            const auto frames = juce::jmin (renderFrames, info.numSamples - offset);
            read = readCursor.load (std::memory_order_relaxed);
            available = static_cast<int> (writeCursor.load (std::memory_order_acquire) - read);
            // JUCE may consume one extra input at a fractional phase boundary.
            const auto needed = static_cast<int> (std::ceil (ratio * frames)) + 2;
            if (available < needed)
            {
                underruns.fetch_add (1, std::memory_order_relaxed);
                resetStream (read);
                break;
            }
            jassert (needed <= scratchFrames);
            filterAvailable (read + static_cast<uint64_t> (needed));
            int consumed = 0;
            for (int channel = 0; channel < inputFormat.channels; ++channel)
            {
                auto* scratch = inputScratch.getWritePointer (channel);
                const auto* source = antiAlias ? filteredRing.getReadPointer (channel) : ring.getReadPointer (channel);
                const auto first = juce::jmin (needed, ringFrames - static_cast<int> (read & (ringFrames - 1)));
                juce::FloatVectorOperations::copy (scratch, source + (read & (ringFrames - 1)), first);
                juce::FloatVectorOperations::copy (scratch + first, source, needed - first);
                consumed = interpolators[static_cast<size_t> (channel)].process (
                    ratio, scratch, resampled.getWritePointer (channel), frames);
            }
            readCursor.store (read + static_cast<uint64_t> (consumed), std::memory_order_release);
            if (inputTap != nullptr)
            {
                if (inputFormat.channels > 2)
                    inputTap->pushDiscreteInput (resampled, 0, frames, inputFormat.channels);
                else
                    inputTap->pushInput (resampled, 0, frames, inputFormat.channels == 1 ? OutputLayout::mono : OutputLayout::stereo);
            }
            for (int destination = 0; destination < juce::jmin (outputLayout.size(), info.buffer->getNumChannels()); ++destination)
                for (int source = 0; source < inputFormat.channels; ++source)
                {
                    const auto gain = routingGains[static_cast<size_t> (destination)][static_cast<size_t> (source)];
                    if (gain != 0.0f)
                        info.buffer->addFrom (destination, info.startSample + offset,
                                              resampled, source, 0, frames, gain);
                }
            offset += frames;
        }
    }

    std::unique_ptr<moonwake::live::LiveAudioCapture> capture;
    moonwake::live::CaptureFormat inputFormat;
    juce::AudioChannelSet outputLayout;
    juce::String inputName, lastError, pendingCleanupError;
    juce::AudioBuffer<float> ring, filteredRing, inputScratch, resampled;
    std::array<std::vector<juce::dsp::IIR::Filter<double>>, moonwake::live::maximumInputChannels> inputFilters;
    std::array<std::array<float, moonwake::live::maximumInputChannels>, moonwake::live::maximumInputChannels> routingGains {};
    std::array<juce::LagrangeInterpolator, moonwake::live::maximumInputChannels> interpolators;
    std::atomic<uint64_t> readCursor { 0 }, writeCursor { 0 }, underruns { 0 }, overruns { 0 };
    std::atomic<moonwake::live::CaptureFailure> failure { moonwake::live::CaptureFailure::none };
    std::atomic_bool active { false }, accepting { false }, renderEnabled { false }, cleanupFailure { false };
    std::atomic<int> rendering { 0 };
    double outputRate = 0.0, filteredFill = 0.0, correction = 0.0, integralCorrection = 0.0;
    double controllerResponse = 4.0;
    int targetFrames = 1, normalFillLimit = 1, outputBlockSize = 0;
    bool primed = false, antiAlias = false, outputPrepared = false;
    uint64_t seenOverruns = 0, filteredCursor = 0;
};

LiveAudioInput::LiveAudioInput() : impl (std::make_unique<Impl>()) {}
LiveAudioInput::~LiveAudioInput() = default;
std::vector<LiveInputDevice> LiveAudioInput::availableDevices() { return moonwake::live::inputDevices(); }
juce::String LiveAudioInput::start (const juce::String& id, const juce::AudioChannelSet& layout)
{
    return impl->start (id, layout);
}
void LiveAudioInput::stop() { impl->stop(); }
juce::String LiveAudioInput::takeCleanupError() { return impl->takeCleanupError(); }
void LiveAudioInput::setInputTap (PlaybackInputTap* tap) noexcept { impl->inputTap = tap; }
void LiveAudioInput::setOutputLayout (const juce::AudioChannelSet& layout) { impl->setOutputLayout (layout); }
bool LiveAudioInput::isActive() const noexcept { return impl->isActive(); }
LiveInputStatus LiveAudioInput::status() const { return impl->status(); }
void LiveAudioInput::prepareToPlay (int blockSize, double rate) { impl->prepare (blockSize, rate); }
void LiveAudioInput::releaseResources() { impl->release(); }
void LiveAudioInput::getNextAudioBlock (const juce::AudioSourceChannelInfo& info) { impl->render (info); }
