#include "audio/PluginReconfigurationTransition.h"

#include <array>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <stdexcept>
#include <string>
#include <thread>
#if JUCE_MAC || JUCE_LINUX
 #include <sys/resource.h>
 #include <sys/mman.h>
#endif

namespace probe
{
thread_local bool audio = false, failArray = false, failNextScalar = false, stagingReplacement = false;
thread_local size_t historyBytes = 0;
std::atomic<int> realtimeAllocations { 0 }, realtimeFrees { 0 };
struct Allocation { void* pointer; size_t bytes; };
std::array<Allocation, 3> rings {};
int historyAttempts = 0;
size_t live = 0, peak = 0;
int allocations = 0, releases = 0;
bool recording = false;

void* allocate (size_t bytes, bool array)
{
    if (audio) ++realtimeAllocations;
    if (! array && std::exchange (failNextScalar, false)) throw std::bad_alloc();
    if (array && bytes == historyBytes && historyBytes != 0)
    {
        if (recording) ++historyAttempts;
        if (failArray) throw std::bad_alloc();
    }
    auto* ptr = std::malloc (bytes != 0 ? bytes : 1);
    if (ptr == nullptr) throw std::bad_alloc();
    if (array && bytes == historyBytes && recording)
    {
        const auto used = std::count_if (rings.begin(), rings.end(), [] (auto& ring) { return ring.pointer != nullptr; });
        if (used >= (stagingReplacement ? 3 : 2))
        {
            std::fputs ("history slot ownership exceeded\n", stderr);
            std::abort();
        }
        for (auto& ring : rings)
            if (ring.pointer == nullptr)
            {
                ring = { ptr, bytes };
                live += bytes;
                peak = std::max (peak, live);
                ++allocations;
                return ptr;
            }
        std::abort();
    }
    return ptr;
}

void release (void* ptr, bool array) noexcept
{
    if (ptr == nullptr) return;
    if (audio) ++realtimeFrees;
    if (array && recording)
        for (auto& ring : rings)
            if (ring.pointer == ptr)
            {
                live -= ring.bytes;
                ++releases;
                ring = {};
                break;
            }
    std::free (ptr);
}

struct AudioScope
{
    AudioScope() { audio = true; }
    ~AudioScope() { audio = false; }
};

struct RecordArrays
{
    explicit RecordArrays (size_t expectedBytes) { historyBytes = expectedBytes; }
    ~RecordArrays() { historyBytes = 0; }
};
}

void* operator new (size_t n) { return probe::allocate (n, false); }
void* operator new[] (size_t n) { return probe::allocate (n, true); }
void operator delete (void* p) noexcept { probe::release (p, false); }
void operator delete[] (void* p) noexcept { probe::release (p, true); }
void operator delete (void* p, size_t) noexcept { probe::release (p, false); }
void operator delete[] (void* p, size_t) noexcept { probe::release (p, true); }

namespace
{
using Mode = PluginReconfigurationMode;
constexpr uint64_t revision = 7, epoch = 13;
void check (bool condition, const char* message)
{
    if (! condition) throw std::runtime_error (message);
}

void near (float actual, double expected, double epsilon = 0.000002)
{
    if (std::abs (actual - expected) <= epsilon) return;
    char detail[160];
    std::snprintf (detail, sizeof detail, "actual %.9g, expected %.12g (tolerance %.4g)",
                   actual, expected, epsilon);
    throw std::runtime_error (detail);
}

void ok (const juce::Result& result)
{
    if (result.failed()) throw std::runtime_error (result.getErrorMessage().toStdString());
}

struct Stream
{
    const int channels, blockSize, duration;
    PluginReconfigurationTransition transition;
    juce::AudioBuffer<float> raw, aligned, audible;
    int cursor = 0, first = 0, reads = 0;
    bool numbered = false, matched = false, monitoring = false;
    float programme = 0.25f;
    bool permitted = false, engaged = false;
    uint64_t required = 0;
    size_t requestedBytes = 0;

    Stream (int rate, int ch, int block, int delay)
        : channels (ch), blockSize (block), duration (static_cast<int> (std::ceil (rate * 0.020))),
          raw (ch, block), aligned (ch, block), audible (ch, block)
    {
        probe::RecordArrays capture (sizeof (float) * static_cast<size_t> (ch) * static_cast<size_t> (delay));
        ok (transition.prepare (rate, ch, delay, revision, epoch));
        transition.renderingStarted();
    }

    float source (int ch, int frame) const { return numbered ? static_cast<float> (1 + ch * 2048 + frame) : 1.0f; }

    void block (int n, bool process = true, uint64_t rev = revision, uint64_t generation = epoch)
    {
        check (n >= 0 && n <= blockSize, "invalid harness block size");
        probe::AudioScope callback;
        permitted = transition.beginBlock();
        required = transition.requiredRevision();
        engaged = transition.isTransitioning();
        first = cursor;
        if (n != 0) ++reads;
        juce::AudioBuffer<float> sourceBlock (raw.getArrayOfWritePointers(), channels, n);
        juce::AudioBuffer<float> mixBlock (audible.getArrayOfWritePointers(), channels, n);
        for (int ch = 0; ch < channels; ++ch)
            for (int i = 0; i < n; ++i)
                raw.setSample (ch, i, source (ch, cursor + i));
        cursor += n;
        transition.pushDry (sourceBlock, aligned);
        const bool processed = permitted && process && (! monitoring || rev >= required);
        for (int ch = 0; ch < channels; ++ch)
            for (int i = 0; i < n; ++i)
            {
                auto value = matched ? aligned.getSample (ch, i) : programme;
                if (monitoring)
                {
                    const auto d = 0.25f * aligned.getSample (ch, i);
                    aligned.setSample (ch, i, d);
                    value = processed ? 0.3f * 2.0f * programme + 0.7f * d : d;
                }
                mixBlock.setSample (ch, i, value);
            }
        transition.mix (mixBlock, aligned);
        transition.endBlock (n, processed, rev, generation, false);
    }

    void advance (int frames, bool process = true, uint64_t rev = revision, uint64_t generation = epoch)
    {
        while (frames > 0)
        {
            const auto n = std::min (frames, blockSize);
            block (n, process, rev, generation);
            frames -= n;
        }
    }

    uint64_t hold (Mode mode)
    {
        const auto id = transition.request (mode);
        advance (duration);
        check (transition.isQuiescent (id), "missing quiescence after complete envelope");
        return id;
    }

    juce::Result complete (uint64_t id, int latency, bool success = true)
    {
        requestedBytes = sizeof (float) * static_cast<size_t> (channels) * static_cast<size_t> (latency);
        probe::RecordArrays capture (requestedBytes);
        return transition.complete (id, latency, revision, epoch, success);
    }

    juce::Result configure (int latency, uint64_t rev, uint64_t generation, bool clear = false)
    {
        requestedBytes = sizeof (float) * static_cast<size_t> (channels) * static_cast<size_t> (latency);
        probe::RecordArrays capture (requestedBytes);
        return transition.configureGraph (latency, rev, generation, clear);
    }

    void service()
    {
        probe::RecordArrays capture (requestedBytes);
        ok (transition.service());
    }
};

template <class Expected>
void samples (Stream& s, int frames, Expected expected)
{
    int elapsed = 0;
    while (elapsed < frames)
    {
        const auto n = std::min (s.blockSize, frames - elapsed);
        s.block (n);
        for (int ch = 0; ch < s.channels; ++ch)
            for (int i = 0; i < n; ++i)
                near (s.audible.getSample (ch, i), expected (ch, elapsed + i), 0.000004);
        elapsed += n;
    }
}

void envelope()
{
    for (const int rate : { 48000, 96000, 192000 })
        for (const int ch : { 2, 6, 8, 10 })
            for (const int size : { 64, 256, 1024 })
                for (const auto mode : { Mode::fadeToSilence, Mode::temporaryDry })
                {
                    Stream s (rate, ch, size, 0);
                    const auto id = s.transition.request (mode);
                    const auto fallback = mode == Mode::temporaryDry ? 1.0 : 0.0;
                    const auto value = [&] (double t) { return s.programme * (1.0 - t) + t * fallback; };
                    samples (s, s.duration - 1, [&] (int, int i) { return value ((i + 1.0) / s.duration); });
                    check (! s.transition.isQuiescent (id), "early envelope ack");
                    s.block (1);
                    near (s.audible.getSample (ch - 1, 0), fallback);
                    check (s.transition.isQuiescent (id), "missing envelope endpoint ack");
                    ok (s.complete (id, 0));
                    // A zero-frame call, a denied callback, old revision and old epoch cannot start recovery.
                    s.block (0);
                    s.block (size, false);
                    s.block (size, true, revision - 1);
                    s.block (size, true, revision, epoch - 1);
                    s.block (1);
                    check (s.permitted && s.required == revision && s.engaged, "zero-latency hidden wet block");
                    near (s.audible.getSample (ch - 1, 0), fallback);
                    samples (s, s.duration, [&] (int, int i) { return value (1.0 - (i + 1.0) / s.duration); });
                    check (s.transition.isFinished (id), "restore endpoint");
                    s.block (1);
                    check (! s.engaged && s.required == 0 && s.permitted, "normal render revision");
                }

    Stream correlated (48000, 10, 256, 0);
    correlated.matched = true;
    const auto dry = correlated.transition.request (Mode::temporaryDry);
    samples (correlated, 1001, [] (int, int) { return 1.0; });
    ok (correlated.complete (dry, 0));
    samples (correlated, 2000, [] (int, int) { return 1.0; });
    check (correlated.transition.isFinished (dry), "unity batch completion");
    const auto mute = correlated.hold (Mode::fadeToSilence);
    ok (correlated.complete (mute, 0));
    correlated.block (1);
    correlated.advance (480); // Halfway from silence back to unity.
    const auto next = correlated.transition.request (Mode::temporaryDry);
    // Mode changes during recovery interpolate both existing audible contributions.
    samples (correlated, 960, [] (int, int i) { return 0.5 + 0.5 * (i + 1.0) / 960; });
    check (correlated.transition.isQuiescent (next), "restart during restore");
    check (! correlated.transition.isFinished (mute), "old serial cannot finish newer batch");

    Stream parameters (48000, 6, 256, 0);
    (void) parameters.transition.request (Mode::temporaryDry);
    (void) parameters.transition.beginBlock();
    juce::SmoothedValue<double> gain { 0.2 };
    gain.reset (256);
    gain.setTargetValue (0.8);
    for (int i = 0; i < 256; ++i)
    {
        const auto g = gain.getNextValue();
        for (int ch = 0; ch < 6; ++ch)
        {
            const auto d = static_cast<float> (g * (ch + 1));
            parameters.aligned.setSample (ch, i, d);
            parameters.audible.setSample (ch, i, 0.75f * d + 0.25f);
        }
    }
    parameters.transition.mix (parameters.audible, parameters.aligned);
    parameters.transition.endBlock (256, true, 0, 0, false);
    for (int ch = 0; ch < 6; ++ch)
        for (int i = 0; i < 256; ++i)
        {
            const auto t = (i + 1.0) / 960;
            const auto dryGain = (0.2 + (i + 1.0) * 0.6 / 256) * (ch + 1);
            near (parameters.audible.getSample (ch, i), (1.0 - t) * (0.75 * dryGain + 0.25) + t * dryGain);
        }

    Stream fractional (44117, 2, 256, 0);
    const auto fractionId = fractional.transition.request (Mode::fadeToSilence);
    fractional.advance (882);
    check (! fractional.transition.isQuiescent (fractionId), "fractional duration rounded down to 882");
    fractional.block (1);
    check (fractional.transition.isQuiescent (fractionId), "fractional duration exceeded 883");
    for (auto mode : { Mode::fadeToSilence, Mode::temporaryDry })
    {
        Stream hidden (48000, 2, 32, 0);
        const auto id = hidden.hold (mode);
        ok (hidden.complete (id, 0));
        hidden.programme = std::numeric_limits<float>::quiet_NaN();
        hidden.block (32);
        check (hidden.permitted && hidden.required == revision, "hidden graph warmup");
        for (int ch = 0; ch < 2; ++ch)
            for (int i = 0; i < 32; ++i)
                near (hidden.audible.getSample (ch, i), mode == Mode::temporaryDry ? 1.0 : 0.0);
    }
    std::puts ("72 rate/layout/block/mode combinations, fractional duration, unity and interrupted restoration");
}

void history()
{
    // The caller fetches one numbered multichannel source, then passes that block to history and monitoring.
    for (const int ch : { 2, 6, 8, 10 })
    {
        Stream s (48000, ch, 256, 17);
        s.numbered = true;
        s.block (0);
        s.block (17);
        for (int c = 0; c < ch; ++c)
            for (int i = 0; i < 17; ++i) near (s.aligned.getSample (c, i), 0.0);
        s.block (1);
        for (int c = 0; c < ch; ++c)
            near (s.aligned.getSample (c, 0), s.source (c, 0) / 960.0, 0.00001);
        s.advance (959);
        s.block (127);
        check (s.reads == 7 && s.cursor == 1104, "numbered source read count or cursor");
        for (int c = 0; c < ch; ++c)
            for (int i = 0; i < 127; ++i)
                near (s.aligned.getSample (c, i), s.source (c, s.first + i - 17));
        int old = 17;
        for (const int delay : { 17, 113, 31, 72, 0 })
        {
            const auto id = s.hold (Mode::temporaryDry);
            ok (s.complete (id, delay));
            s.block (103, false);
            s.block (65, true, revision - 1);
            s.block (193, true, revision, epoch + 1);
            for (int c = 0; c < ch; ++c)
                near (s.audible.getSample (c, 192), s.source (c, s.first + 192 - old));
            s.advance (std::max (1, delay));
            if (old != delay)
            {
                int elapsed = 0;
                while (elapsed < s.duration)
                {
                    const auto n = std::min (s.blockSize, s.duration - elapsed);
                    s.block (n);
                    for (int c = 0; c < ch; ++c)
                        for (int i = 0; i < n; ++i)
                        {
                            const auto t = (elapsed + i + 1.0) / s.duration;
                            near (s.audible.getSample (c, i), s.source (c, s.first + i - old) + t * (old - delay),
                                  0.0021);
                        }
                    elapsed += n;
                }
            }
            s.advance (s.duration);
            check (s.transition.isFinished (id), "delay migration finish");
            s.service();
            old = delay;
        }
    }

    Stream zero (48000, 6, 256, 0);
    zero.numbered = true;
    const auto id = zero.hold (Mode::temporaryDry);
    ok (zero.complete (id, 300));
    zero.advance (299);
    zero.block (1);
    near (zero.aligned.getSample (2, 0), zero.source (2, zero.first));
    zero.block (1);
    near (zero.aligned.getSample (2, 0), zero.source (2, zero.first) - 300.0 / 960, 0.0005);
    // An already isolated programme can acknowledge while audio frames and history stay unchanged.
    Stream route (48000, 2, 64, 0);
    const auto hold = route.transition.request (Mode::temporaryDry);
    (void) route.transition.beginBlock();
    route.transition.endBlock (0, false, 0, 0, false);
    check (! route.transition.isQuiescent (hold), "empty non-isolated block manufactured quiescence");
    (void) route.transition.beginBlock();
    route.transition.endBlock (0, false, 0, 0, true);
    check (route.transition.isQuiescent (hold), "isolated route missing ack");
    check (route.reads == 0 && route.cursor == 0, "early-return source consumption");
    Stream retained (48000, 2, 32, 16);
    retained.numbered = true;
    retained.advance (1024);
    const auto retainedId = retained.hold (Mode::temporaryDry);
    for (bool outOfMemory : { false, true })
    {
        retained.transition.renderingStoppedAfterJoin();
        const int latency = outOfMemory ? 64 : std::numeric_limits<int>::max();
        probe::RecordArrays target (sizeof (float) * 2 * static_cast<size_t> (latency));
        probe::failArray = outOfMemory;
        const auto result = retained.transition.prepare (48000, 2, latency, revision, epoch);
        probe::failArray = false;
        check (result.failed(), "failed same-format prepare must report an error");
        retained.transition.renderingStarted();
        retained.block (32);
        check (! retained.permitted && ! retained.transition.isFinished (retainedId), "failed prepare released hold");
        for (int ch = 0; ch < 2; ++ch)
            for (int i = 0; i < 32; ++i)
                near (retained.audible.getSample (ch, i), retained.source (ch, retained.first + i - 16));
    }
    std::puts ("numbered PCM startup, equal/decreased/increased/reused taps, hidden wet epoch and 0->300");
}

size_t peakRss()
{
   #if JUCE_MAC || JUCE_LINUX
    rusage info {};
    if (getrusage (RUSAGE_SELF, &info) == 0)
       #if JUCE_MAC
        return static_cast<size_t> (info.ru_maxrss);
       #else
        return static_cast<size_t> (info.ru_maxrss) * 1024u;
       #endif
   #endif
    return 0;
}

void memoryMatrix()
{
    std::ofstream metrics ("history-storage.csv");
    metrics << "rate,channels,old_frames,new_frames,peak_pcm_bytes,process_peak_rss_bytes\n";
    for (const int rate : { 48000, 96000, 192000 })
        for (const int channels : { 2, 6, 8, 10 })
        {
            probe::peak = 0;
            const auto before = probe::releases;
            {
                Stream s (rate, channels, 1024, rate);
                s.advance (rate + s.duration);
                const auto id = s.hold (Mode::temporaryDry);
                ok (s.complete (id, rate + 1));
                s.advance (rate + 1);
                s.advance (s.duration);
                const auto expectedBytes = sizeof (float) * static_cast<size_t> (channels * (rate * 2 + 1));
                check (probe::peak == expectedBytes && probe::live == expectedBytes, "actual two-ring PCM bytes");
                check (probe::releases == before, "audio freed former ring before control retirement service");
                metrics << rate << ',' << channels << ',' << rate << ',' << (rate + 1) << ','
                        << probe::peak << ',' << peakRss() << '\n';
                s.service();
                check (probe::releases == before + 1, "control did not collect retired ring");
                s.advance (s.duration);
                check (s.transition.isFinished (id), "memory matrix did not restore");
            }
            check (probe::live == 0 && probe::releases == before + 2, "destruction did not release active ring");
        }
    check (metrics.good(), "writing measured memory artifact");
}

void interruptions()
{
    Stream s (48000, 8, 256, 9);
    s.numbered = true;
    s.advance (1200);
    const auto first = s.hold (Mode::temporaryDry);
    ok (s.complete (first, 2000));
    s.advance (64); // Replacement collecting its first samples.
    const auto livePair = probe::live;
    const auto second = s.transition.request (Mode::temporaryDry);
    ok (s.complete (second, 100)); // Both physical slots are still owned.
    check (probe::live == livePair, "third ring allocated before cancellation boundary");
    s.block (1);
    near (s.audible.getSample (7, 0), s.source (7, s.first - 9));
    check (s.transition.isQuiescent (second) && probe::live == livePair, "warming retirement ownership");
    s.service();
    check (probe::live == sizeof (float) * 8 * (9 + 100), "control retirement/replacement");
    s.advance (100);
    s.advance (400); // First 400/960 samples of a tap blend.
    const auto third = s.transition.request (Mode::temporaryDry);
    ok (s.complete (third, 300)); // Kept for the control pump after the blend.
    std::ofstream measured ("interrupted-tap.csv");
    measured << "blend_sample,source_frame,channel,old_reference,new_reference,audible\n";
    for (int i = 401; i <= 960; ++i)
    {
        s.block (1);
        near (s.audible.getSample (7, 0), s.source (7, s.first - 9) - 91 * i / 960.0, 0.002);
        if (i == 401 || i == 480 || i == 720 || i >= 959)
            measured << i << ',' << s.first << ",7," << s.source (7, s.first - 9) << ','
                     << s.source (7, s.first - 100) << ',' << s.audible.getSample (7, 0) << '\n';
        check (s.transition.isQuiescent (third) == (i == 960), "tap continuation ack deadline");
    }
    check (measured.good(), "writing interrupted-tap PCM artifact");
    s.service();
    check (probe::live == sizeof (float) * 8 * (100 + 300), "completed blend retires previous active ring");
    s.advance (300);
    s.advance (s.duration); // Finish the tap at the boundary of this block.
    s.advance (s.duration); // Restore the listening mix on the following blocks.
    check (s.transition.isFinished (third), "deferred completion did not automatically deliver");
    s.service();

    const auto failed = s.hold (Mode::temporaryDry);
    auto result = s.complete (failed, std::numeric_limits<int>::max());
    check (result.failed(), "capacity multiplication or 128 MiB budget not enforced");
    s.block (1);
    check (! s.permitted, "overbudget configuration entered graph");
    near (s.audible.getSample (0, 0), s.source (0, s.first - 300));
    probe::failArray = true;
    result = s.complete (failed, 400);
    probe::failArray = false;
    check (result.failed(), "allocator rejection not reported");
    s.block (1);
    check (! s.permitted, "allocation failure released fallback");
    ok (s.complete (failed, 0, false));
    s.block (1);
    check (! s.permitted, "backend failure released fallback");
    ok (s.complete (failed, 300)); // Successful rebuild after removing the failed node.
    s.advance (300);
    s.advance (s.duration);
    check (s.transition.isFinished (failed), "failed batch recovery");

    const auto interrupted = s.transition.request (Mode::fadeToSilence);
    s.block (11);
    s.transition.renderingStoppedAfterJoin();
    check (s.transition.isQuiescent (interrupted), "joined device stop");
    ok (s.complete (interrupted, 300));
    s.transition.renderingStarted();
    s.block (1);
    near (s.audible.getSample (0, 0), 0);
    check (s.required == revision, "device restart used pre-reset graph");
    s.transition.renderingStoppedAfterJoin();
    s.transition.cancelAfterDetach();
    ok (s.transition.prepare (48000, 8, 0, revision, epoch));
    s.transition.renderingStarted();
    const auto fresh = s.hold (Mode::fadeToSilence);
    ok (s.complete (interrupted, 0));
    s.block (1);
    check (! s.permitted && ! s.transition.isFinished (fresh), "stale serial resumed replacement graph");
    ok (s.complete (fresh, 0));
    s.block (1);
    s.advance (s.duration);
    check (s.transition.isFinished (fresh), "new graph recovery");
}

void prepareDuringRestore()
{
    for (int channels : { 2, 6, 8, 10, 16 })
    {
        Stream s (48000, channels, 256, 0);
        const auto id = s.hold (Mode::fadeToSilence);
        ok (s.complete (id, 0));
        s.block (256);
        s.block (256);
        check (s.audible.getSample (0, 255) > 0.f, "initial restore did not start");
        s.transition.renderingStoppedAfterJoin();
        ok (s.transition.prepare (48000, channels, 0, revision + 1, epoch + 1));
        s.transition.renderingStarted();
        s.advance (2 * s.duration, true, revision + 1, epoch);
        s.advance (2 * s.duration, true, revision, epoch + 1);
        near (s.audible.getSample (0, 0), 0.f);
        check (! s.transition.isFinished (id), "old graph released the pending fade");
        s.advance (2 * s.duration, true, revision + 1, epoch + 1);
        check (s.transition.isFinished (id), "new graph could not restore audio");
        near (s.audible.getSample (channels - 1, 0), s.programme);
    }
}

void prepareDuringTapBlend()
{
    for (const auto [oldDelay, newDelay] : { std::pair { 16, 240 }, std::pair { 240, 16 } })
        for (bool overBudget : { false, true })
        {
            Stream s (48000, 2, 32, oldDelay);
            s.numbered = true;
            s.advance (1024);
            const auto id = s.hold (Mode::temporaryDry);
            ok (s.complete (id, newDelay));
            s.advance (newDelay);
            s.advance (480);
            s.transition.renderingStoppedAfterJoin();
            const int wanted = overBudget ? std::numeric_limits<int>::max() : 512;
            const size_t wantedBytes = sizeof (float) * 2 * static_cast<size_t> (wanted);
            const auto bytesBefore = probe::live;
            bool resourceError = false;
            {
                probe::RecordArrays capture (wantedBytes);
                probe::failArray = ! overBudget;
                resourceError = s.transition.prepare (48000, 2, wanted, revision, epoch).failed();
                probe::failArray = false;
            }
            const bool holdsTwoRings = oldDelay < newDelay;
            check (resourceError == (overBudget || ! holdsTwoRings), "prepare reservation result");
            check (probe::live == bytesBefore, "failed reservation released an audible tap");
            s.transition.renderingStarted();
            for (int offset = 480; offset < 960; offset += 32)
            {
                s.block (32);
                check (! s.permitted && ! s.transition.isFinished (id), "unprepared graph entered during tap blend");
                for (int ch = 0; ch < 2; ++ch)
                    for (int i = 0; i < 32; ++i)
                    {
                        const auto t = (offset + i + 1.0) / 960;
                        near (s.audible.getSample (ch, i), s.source (ch, s.first + i - oldDelay)
                                + t * (oldDelay - newDelay), 0.0005);
                    }
                probe::RecordArrays capture (wantedBytes);
                probe::failArray = ! overBudget;
                const auto service = s.transition.service();
                probe::failArray = false;
                if (service.failed())
                {
                    check (! resourceError && offset + 32 == 960, "deferred allocation failed before tap retirement");
                    resourceError = true;
                }
            }
            check (resourceError, "missing allocation error from control pump");
            s.block (32);
            check (! s.permitted && ! s.transition.isFinished (id), "resource error released listening fallback");
            near (s.audible.getSample (1, 31), s.source (1, s.first + 31 - newDelay));
            ok (s.complete (id, newDelay));
            s.advance (newDelay);
            s.advance (s.duration);
            check (s.transition.isFinished (id), "rebuild after failed prepare");
        }
}

void prepareAfterRetirement()
{
    Stream s (48000, 2, 32, 16);
    s.numbered = true;
    s.advance (1024);
    const auto id = s.hold (Mode::temporaryDry);
    ok (s.complete (id, 240));
    s.advance (240);
    s.advance (480);
    s.transition.renderingStoppedAfterJoin();
    s.requestedBytes = 512 * 2 * sizeof (float);
    ok (s.transition.prepare (48000, 2, 512, revision, epoch));
    s.transition.renderingStarted();
    s.advance (480);
    s.service();
    s.advance (512);
    s.advance (s.duration);
    s.advance (s.duration);
    check (s.transition.isFinished (id), "available storage after tap retirement did not restore graph");
    near (s.aligned.getSample (0, 31), s.source (0, s.first + 31 - 512));
}

void retainedUpdates()
{
    for (const int oldFrames : { 0, 32, 432 })
    {
        Stream s (48000, 2, 32, 0);
        s.numbered = true;
        const auto id = s.hold (Mode::temporaryDry);
        ok (s.complete (id, 240));
        const bool duringBlend = oldFrames > 240;
        s.advance (std::min (240, oldFrames));
        if (duringBlend) s.advance (oldFrames - 240);
        s.transition.renderingStoppedAfterJoin();
        s.requestedBytes = 320 * 2 * sizeof (float);
        ok (s.transition.complete (id, 320, revision + 1, epoch + 1, true));
        s.transition.renderingStarted();
        bool nextWet = false;
        for (int n = 0; n < 600 && ! s.transition.isFinished (id); ++n)
        {
            s.service();
            s.block (32, true, revision + 1, epoch + 1);
            nextWet |= s.permitted && s.required == revision + 1 && s.transition.wetEpoch() == epoch + 1;
            if (duringBlend && n < 24)
                for (int i = 0; i < 32; ++i)
                    near (s.audible.getSample (0, i),
                          s.source (0, s.first + i) - 240 * (192 + n * 32 + i + 1.0) / 960, 0.0004);
        }
        check (nextWet && s.transition.isFinished (id), "same-serial replacement stalled at previous wet epoch");
    }
    for (auto mode : { Mode::fadeToSilence, Mode::temporaryDry })
    {
        Stream s (48000, 2, 32, 0);
        const auto id = s.hold (mode);
        ok (s.complete (id, 0));
        s.block (32);
        s.advance (480);
        s.transition.renderingStoppedAfterJoin();
        ok (s.transition.complete (id, 0, revision + 1, epoch + 1, false));
        s.transition.renderingStarted();
        for (int n = 0; n < 32; ++n)
        {
            s.block (32, true, revision + 1, epoch + 1);
            check (! s.permitted && ! s.transition.isFinished (id), "failed restoration resumed graph");
            for (int i = 0; i < 32; ++i)
                near (s.audible.getSample (0, i), mode == Mode::temporaryDry ? 1.0 : 0.0);
        }
        ok (s.transition.complete (id, 0, revision + 2, epoch + 2, true));
        for (int n = 0; n < 40; ++n) s.block (32, true, revision + 2, epoch + 2);
        check (s.transition.isFinished (id), "successful completion after failed restoration");
    }
}

#if JUCE_MAC || JUCE_LINUX
long minorFaults()
{
    rusage usage {};
    check (getrusage (RUSAGE_SELF, &usage) == 0, "reading process fault counters");
    return usage.ru_minflt;
}

void checkResident (size_t bytes, size_t pageSize)
{
    const auto ring = std::find_if (probe::rings.begin(), probe::rings.end(),
                                    [bytes] (auto& entry) { return entry.bytes == bytes; });
    check (ring != probe::rings.end(), "missing tracked history before audio acquisition");
    const auto address = reinterpret_cast<uintptr_t> (ring->pointer);
    const auto firstPage = address - address % pageSize;
    const auto length = address - firstPage + bytes;
   #if JUCE_MAC
    using PageState = char;
   #else
    using PageState = unsigned char;
   #endif
    std::vector<PageState> pages ((length + pageSize - 1) / pageSize);
    check (mincore (reinterpret_cast<void*> (firstPage), length, pages.data()) == 0, "reading history residency");
    check (std::all_of (pages.begin(), pages.end(), [] (PageState page) { return (page & 1) != 0; }),
           "history contains nonresident pages before first callback write");
}

void firstWrites()
{
    // Compare allocation and both complete write passes in this process. The absolute
    // fault count includes unrelated runtime pages and depends on the platform's allocator.
    const auto pageSize = static_cast<size_t> (juce::SystemStats::getPageSize());
    std::ofstream log ("history-page-faults.csv");
    log << "allocation,page_bytes,ring_bytes,control_faults,first_callback_pass,second_callback_pass\n";
    for (bool growth : { false, true })
    {
        const int frames = growth ? 1536 * 1024 : 1024 * 1024;
        const auto bytes = sizeof (float) * 8 * static_cast<size_t> (frames);
        auto start = minorFaults();
        Stream s (48000, 8, 1024, growth ? 1 : frames);
        if (growth)
        {
            const auto id = s.hold (Mode::temporaryDry);
            start = minorFaults();
            ok (s.complete (id, frames));
        }
        const auto allocated = minorFaults();
        checkResident (bytes, pageSize);
        const auto enterAudio = minorFaults();
        s.advance (frames);
        const auto first = minorFaults();
        s.advance (frames);
        const auto second = minorFaults();
        log << (growth ? "growth" : "initial") << ',' << pageSize << ',' << bytes
            << ',' << allocated - start << ',' << first - enterAudio << ',' << second - first << '\n';
    }
    check (log.good(), "recording first-write fault observations");
}
#endif

void threadedOwnership()
{
    // The callback and the publication/retirement pump run independently of one another.
    Stream s (48000, 6, 64, 8);
    std::atomic<bool> done { false };
    std::atomic<int> blocks { 0 };
    std::thread audio ([&]
    {
        while (! done.load())
        {
            s.block (64);
            blocks.fetch_add (1, std::memory_order_release);
            std::this_thread::yield();
        }
    });
    auto join = juce::ScopeGuard ([&] { done.store (true); audio.join(); });
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds (15);
    const auto until = [&] (auto predicate)
    {
        while (! predicate())
        {
            s.service();
            check (std::chrono::steady_clock::now() < deadline, "threaded transition pump timeout");
            std::this_thread::yield();
        }
    };

    for (int batch = 1; batch <= 75; ++batch)
    {
        const auto id = s.transition.request (batch % 2 == 0 ? Mode::fadeToSilence : Mode::temporaryDry);
        until ([&] { return s.transition.isQuiescent (id); });
        ok (s.complete (id, 12 * batch));
        if (batch % 3 == 0)
            until ([&] { return s.transition.isFinished (id); });
        else
        {
            const auto boundary = blocks.load() + 2;
            until ([&] { return blocks.load() >= boundary; });
        }
    }
    std::printf ("75 concurrent control/audio batches, %d blocks\n", blocks.load());
}

void sameTapConfiguration()
{
    Stream s (48000, 6, 32, 16);
    s.numbered = true;
    s.advance (1024);
    for (const auto [rev, gen] : { std::pair { 21u, 31u }, { 21u, 32u }, { 22u, 32u } })
    {
        ok (s.configure (16, rev, gen));
        s.block (32, false, rev, gen);
        check (s.engaged && s.required == rev && s.transition.wetEpoch() == gen, "ordinary revision fence");
        s.block (32, true, rev - 1, gen);
        s.block (32, true, rev, gen - 1);
        s.block (15, true, rev, gen);
        s.block (1, true, rev, gen);
        check (s.engaged && s.permitted, "same-latency handoff skipped actual warmup");
        for (int ch = 0; ch < 6; ++ch) near (s.aligned.getSample (ch, 0), s.source (ch, s.first - 16));
        s.block (1, true, rev, gen);
        check (! s.engaged && s.required == 0, "ordinary same-tap warmup did not finish");
        ok (s.configure (16, rev, gen));
        s.block (1, true, rev, gen);
        check (! s.engaged && s.required == 0, "identical configuration restarted alignment");
    }

    s.numbered = false;
    s.advance (32);
    s.monitoring = true;
    s.programme = 4.0f;
    ok (s.configure (16, 23, 33));
    s.block (1, true, 22, 33);
    near (s.audible.getSample (0, 0), 0.25); // M=D after matching when the old sequence is rejected.
    s.block (1, true, 23, 33);
    near (s.audible.getSample (0, 0), 2.575); // 0.3 * 2 * 4 + 0.7 * 0.25.
    check (s.engaged, "comparison opened before the new wet history filled");
}

void expectClearedTap (Stream& s, int delay, uint64_t rev, uint64_t gen, int length)
{
    for (int offset = 0; offset < length;)
    {
        const int n = std::min (s.blockSize, length - offset);
        s.service();
        s.block (n, true, rev, gen);
        for (int ch = 0; ch < s.channels; ++ch)
            for (int i = 0; i < n; ++i)
            {
                const auto afterDelay = offset + i - delay;
                const auto gain = delay == 0 ? 1.0 : std::clamp ((afterDelay + 1.0) / s.duration, 0.0, 1.0);
                const auto expected = afterDelay < 0 ? 0.0 : gain * s.source (ch, s.first + i - delay);
                near (s.aligned.getSample (ch, i), expected, 0.002);
            }
        offset += n;
    }
}

void clearConfiguration()
{
    for (int delay : { 0, 16 })
    {
        Stream s (48000, 6, 32, delay);
        s.numbered = true;
        s.advance (1024);
        ok (s.configure (delay, 21, 31, true));
        ok (s.configure (delay, 22, 32)); // Reorder before the audio callback consumes clear.
        expectClearedTap (s, delay, 22, 32, delay + 1000);
        s.block (1, true, 22, 32);
        check (! s.engaged, "clear handoff did not finish");
        ok (s.configure (delay, 22, 32, true)); // Explicit same-configuration reset.
        expectClearedTap (s, delay, 22, 32, 35);
        const auto id = s.hold (Mode::temporaryDry);
        ok (s.transition.complete (id, delay, 23, 33, true, true));
        ok (s.transition.complete (id, delay, 24, 34, true));
        expectClearedTap (s, delay, 24, 34, delay + 2000);
        check (s.transition.isFinished (id), "batch clear did not restore");
        ok (s.configure (delay, 25, 35));
        check (s.transition.isFinished (id), "normal configuration changed completed batch token");
        ok (s.transition.complete (id, delay, 23, 33, false)); // Obsolete batch completion after a normal edit.
        s.block (1, true, 25, 35);
        check (s.required == 25 && s.permitted && s.transition.isFinished (id), "late batch displaced normal edit");
    }

    // Clear an older replacement before ownership transfer, during double write, and in an audible blend.
    for (int elapsed : { 0, 32, 256 })
    {
        Stream s (48000, 2, 32, 16);
        s.numbered = true;
        s.advance (1024);
        ok (s.configure (192, 41, 51));
        s.advance (elapsed, true, 41, 51);
        ok (s.configure (192, 42, 52, true));
        ok (s.configure (192, 43, 53));
        expectClearedTap (s, 192, 43, 53, 192 + s.duration + 64);
        check (! s.engaged, "old warming/blending history survived or configuration stalled");
    }
}

void normalSupersession()
{
    for (int spent : { 0, 32, 256 })
    {
        Stream s (48000, 2, 32, 16);
        s.numbered = true;
        s.advance (1024);
        ok (s.configure (192, 41, 51));
        s.advance (spent, true, 41, 51);
        ok (s.configure (300, 42, 52));
        for (int block = 0; block < 100; ++block)
        {
            s.service();
            s.block (32, true, 42, 52);
            if (block == 0)
                check (s.required == 42 && s.transition.wetEpoch() == 52 && s.permitted, "new fence waited for storage");
            if (spent == 256 && block < 28)
                for (int i = 0; i < 32; ++i)
                    near (s.aligned.getSample (1, i), s.source (1, s.first + i - 16)
                        - 176 * (64 + block * 32 + i + 1.0) / 960, 0.0005);
        }
        check (! s.engaged && s.required == 0, "ordinary update deadlocked on superseded wet generation");
        near (s.aligned.getSample (1, 31), s.source (1, s.first + 31 - 300));
    }
}

void normalToBatch()
{
    Stream s (48000, 2, 32, 16);
    s.numbered = true;
    s.advance (1024);
    ok (s.configure (90, 21, 31, true));
    const auto id = s.transition.request (Mode::temporaryDry);
    expectClearedTap (s, 90, 21, 31, 960); // Batch admission inherits an unconsumed clear.
    check (s.transition.isQuiescent (id), "normal handoff to restart");
    ok (s.transition.complete (id, 90, 22, 32, false));
    ok (s.configure (100, 21, 31)); // Late normal publication cannot supersede a failed batch.
    s.service();
    s.block (32, true, 21, 31);
    check (! s.permitted && ! s.transition.isFinished (id), "normal update overrode failed backend");
    ok (s.transition.complete (id, 16, 23, 33, true, true)); // Successful removal/rebuild.
    for (int i = 0; i < 72; ++i) { s.service(); s.block (32, true, 23, 33); }
    check (s.transition.isFinished (id) && ! s.engaged, "removal did not recover latest graph");
    near (s.aligned.getSample (1, 31), s.source (1, s.first + 31 - 16));
}

void normalResourceError()
{
    Stream s (48000, 2, 32, 16);
    s.numbered = s.monitoring = true;
    s.advance (1024);
    for (bool overflow : { false, true })
    {
        const uint64_t rev = overflow ? 83 : 81, gen = rev + 10;
        const int requested = overflow ? std::numeric_limits<int>::max() : 512;
        probe::failArray = ! overflow;
        const auto result = s.configure (requested, rev, gen);
        probe::failArray = false;
        check (result.failed(), "ordinary resource error not reported");
        s.block (32, true, rev - 1, gen - 1);
        check (s.required == rev && s.transition.wetEpoch() == gen && s.engaged && ! s.permitted,
               "resource error lost committed graph fence or comparison hold");
        near (s.audible.getSample (0, 0), 0.25 * s.source (0, s.first - 16));
        ok (s.configure (16, rev + 1, gen + 1));
        s.block (16, true, rev + 1, gen + 1);
        s.block (1, true, rev + 1, gen + 1);
        check (! s.engaged && s.permitted && s.required == 0, "ordinary resource recovery");
    }

    ok (s.configure (240, 85, 95));
    s.block (32, true, 85, 95);
    ok (s.configure (std::numeric_limits<int>::max(), 86, 96)); // Storage slot still belongs to audio.
    s.block (32, true, 86, 96);
    check (s.required == 86 && s.transition.wetEpoch() == 96, "deferred resource fence");
    check (s.transition.service().failed(), "control pump did not report deferred allocation failure");
    ok (s.transition.service()); // Each failed publication reports its error once.
    s.block (32, true, 86, 96);
    check (! s.permitted && s.engaged, "deferred failure reopened wet graph");
    const auto id = s.transition.request (Mode::fadeToSilence);
    s.block (1, true, 86, 96);
    check (! s.permitted, "restart left failed ordinary fallback through unavailable wet programme");
    near (s.audible.getSample (0, 0), 0.25 * s.source (0, s.first - 16) * (959.0 / 960), 0.0002);
    s.advance (959);
    check (s.transition.isQuiescent (id), "failed ordinary fallback could not quiesce");
}

void rejectStaleConfiguration()
{
    Stream s (48000, 2, 32, 0);
    const auto id = s.hold (Mode::fadeToSilence);
    ok (s.transition.complete (id, 0, 21, 31, true));
    s.block (32, true, 21, 31);
    ok (s.transition.complete (id, 0, 22, 32, false));
    s.block (32, true, 22, 32);
    for (const auto [rev, epoch] : { std::pair { 21, 31 }, { 22, 31 }, { 21, 32 } })
    {
        ok (s.transition.complete (id, 0, rev, epoch, true, true));
        s.advance (s.duration, true, rev, epoch);
        check (! s.permitted && ! s.transition.isFinished (id) && s.transition.wetEpoch() == 32,
               "stale batch success overrode later graph failure");
        near (s.audible.getSample (0, 31), 0.0);
    }
    ok (s.transition.complete (id, 0, 23, 33, true));
    s.advance (s.duration + 32, true, 23, 33);
    check (s.transition.isFinished (id), "new graph did not recover failed batch");

    ok (s.configure (0, 24, 34));
    s.advance (64, true, 24, 34);
    ok (s.configure (32, 23, 33, true));
    s.block (1, true, 24, 34);
    check (! s.engaged && s.transition.wetEpoch() == 34, "late ordinary edit reopened stale graph");
}

void delayedClearPrefix()
{
    struct Case { int original, warming, delay, wait; };
    for (const auto [original, warming, delay, waitFrames] :
         { Case { 64, 192, 320, 32 }, Case { 64, 192, 320, 80 }, Case { 64, 192, 320, 208 },
           Case { 63, 64, 66, 64 } })
    {
        Stream s (48000, 6, 32, original);
        s.numbered = true;
        s.advance (1200);
        ok (s.configure (warming, 21, 31));
        s.block (32, true, 21, 31);
        ok (s.configure (delay, 22, 32, true));
        const int boundary = s.cursor;
        s.advance (waitFrames, true, 22, 32);
        s.service();
        const int retained = std::min (waitFrames, warming);
        const int firstAvailable = delay + waitFrames - retained;
        for (int elapsed = waitFrames; elapsed < firstAvailable + s.duration + 2; ++elapsed)
        {
            s.block (1, true, 22, 32);
            s.service();
            if (elapsed == waitFrames)
                check (probe::live == sizeof (float) * 6 * (warming + delay),
                       "late ring retired its retained prefix on acquisition");
            if (elapsed == waitFrames + retained - 1)
                check (probe::live == sizeof (float) * 6 * delay, "old history stayed owned after bounded transfer");
            for (int ch = 0; ch < s.channels; ++ch)
            {
                const auto gain = std::clamp ((elapsed - firstAvailable + 1.0) / s.duration, 0.0, 1.0);
                near (s.aligned.getSample (ch, 0), gain * s.source (ch, boundary + elapsed - delay), 0.001);
            }
        }
        check (! s.engaged, "late clear prefix never aligned");
    }
}

void comparisonAtConsumption()
{
    Stream s (48000, 2, 32, 16);
    s.advance (1200);
    ok (s.configure (16, 21, 31));
    s.advance (64, true, 21, 31);
    int accepted = 0;
    const auto consume = [&]
    {
        if (! s.transition.isTransitioning()) accepted += 32;
    };
    check (s.transition.beginBlock(), "steady comparison graph admission");
    consume();
    s.transition.endBlock (32, true, 21, 31, false);
    check (s.transition.beginBlock(), "comparison test block admission");
    s.transition.pushDry (s.raw, s.aligned);
    ok (s.configure (32, 22, 32)); // Graph can adopt the edit after the old D has already been generated.
    consume();
    s.transition.endBlock (32, true, 22, 32, false);
    check (accepted == 32, "comparison received samples with a superseded dry snapshot");
    s.advance (32 + s.duration + 32, true, 22, 32);
    check (s.transition.beginBlock(), "new aligned comparison graph admission");
    consume();
    s.transition.endBlock (32, true, 22, 32, false);
    check (accepted == 64, "new aligned comparison failed to resume");
}

void threadedConfiguration()
{
    Stream s (48000, 6, 64, 8);
    std::atomic<bool> stop { false }, mismatch { false };
    std::atomic<int> blocks { 0 };
    std::atomic<uint64_t> graph { 0 }, settled { 0 };
    std::thread audio ([&]
    {
        while (! stop.load())
        {
            const auto revisionNow = graph.load();
            s.block (64, true, revisionNow, 100 + revisionNow);
            if (s.required != 0 && s.transition.wetEpoch() != 100 + s.required) mismatch.store (true);
            if (! s.engaged && s.transition.wetEpoch() == 100 + revisionNow) settled.store (revisionNow);
            ++blocks;
            std::this_thread::yield();
        }
    });
    auto join = juce::ScopeGuard ([&] { stop.store (true); audio.join(); });
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds (10);
    const auto until = [&] (auto ready)
    {
        while (! ready())
        {
            s.service();
            check (std::chrono::steady_clock::now() < deadline, "ordinary concurrent handoff timeout");
            std::this_thread::yield();
        }
    };
    for (uint64_t i = 1; i <= 100; ++i)
    {
        ok (s.configure (static_cast<int> (i * 6), i, 100 + i, i % 5 == 0));
        graph.store (i);
        const auto next = blocks.load() + 2;
        until ([&] { return blocks.load() >= next; });
    }
    until ([&] { return settled.load() == 100; });
    check (! mismatch.load(), "ordinary graph revision and epoch came from different publications");
}

void graphConfiguration()
{
    probe::recording = true;
    sameTapConfiguration();
    clearConfiguration();
    normalSupersession();
    normalToBatch();
    normalResourceError();
    rejectStaleConfiguration();
    delayedClearPrefix();
    comparisonAtConsumption();
    check (probe::live == 0 && probe::allocations == probe::releases, "ordinary ring ownership");
    probe::recording = false;
    threadedConfiguration();
    std::printf ("ordinary graph edits: 6 behavior groups, 100 concurrent updates, %d paired history allocations\n",
                 probe::allocations);
}

juce::Result stageReplacement (Stream& s, PluginReconfigurationTransition& fresh, int channels, int latency,
                               bool failAllocation = false)
{
    probe::RecordArrays capture (sizeof (float) * static_cast<size_t> (channels) * static_cast<size_t> (latency));
    const juce::ScopedValueSetter<bool> staging (probe::stagingReplacement, true);
    const juce::ScopedValueSetter<bool> inject (probe::failArray, failAllocation);
    return s.transition.prepareReplacementAfterJoin (fresh, 48000, channels, latency);
}

enum class OldHistory { pending, warming, blending, prefix };
enum class StageOutcome { original, budgetError, allocationError, reverseSwap };

struct Continuation
{
    std::vector<float> dry, audible;
    std::vector<uint64_t> revisions;
    std::vector<bool> admission, aligning, finished;
    bool operator== (const Continuation&) const = default;
};

int initialLatency (OldHistory history)
{
    if (history == OldHistory::pending) return 0;
    return history == OldHistory::prefix ? 64 : 16;
}

struct OldConfiguration { uint64_t serial = 0, rev = revision, gen = epoch; };

OldConfiguration buildOldHistory (Stream& s, OldHistory history)
{
    s.numbered = true;
    s.advance (1024);
    OldConfiguration config;
    if (history == OldHistory::prefix)
    {
        ok (s.configure (192, 21, 31));
        s.block (32, true, 21, 31);
        config.rev = 22; config.gen = 32;
        ok (s.configure (320, config.rev, config.gen, true));
        s.block (32, true, config.rev, config.gen);
        s.service();
        s.block (1, true, config.rev, config.gen); // A live portion of the cleared source still belongs to the prefix slot.
    }
    else if (history == OldHistory::pending)
    {
        config.rev = 21; config.gen = 31;
        ok (s.configure (64, config.rev, config.gen)); // No block has consumed the queued ring.
    }
    else
    {
        config.serial = s.hold (Mode::temporaryDry);
        ok (s.complete (config.serial, 240));
        if (history == OldHistory::warming) s.advance (32);
        else { s.advance (240); s.advance (480); } // A real 16/240 tap mix at 480/960.
    }

    return config;
}

Continuation resumeOldHistory (OldHistory history, StageOutcome outcome)
{
    Stream s (48000, 2, 32, initialLatency (history));
    const auto [oldSerial, rev, gen] = buildOldHistory (s, history);
    s.transition.renderingStoppedAfterJoin();
    const size_t oldBytes = probe::live;
    if (outcome != StageOutcome::original)
    {
        PluginReconfigurationTransition fresh;
        const int latency = outcome == StageOutcome::budgetError ? std::numeric_limits<int>::max() : 511;
        const int attempts = probe::historyAttempts;
        const auto result = stageReplacement (s, fresh, 6, latency, outcome == StageOutcome::allocationError);
        if (outcome == StageOutcome::reverseSwap)
        {
            ok (result);
            check (probe::live == oldBytes + 511 * 6 * sizeof (float), "candidate did not own synchronous history");
            s.transition.swapAfterJoin (fresh);
            s.transition.swapAfterJoin (fresh); // A subsequent output preparation failed before reattaching.
        }
        else
        {
            check (result.failed(), "failed stage reported a prepared candidate");
            check (probe::historyAttempts == attempts + (outcome == StageOutcome::allocationError ? 1 : 0),
                   "budget rejection and allocator rejection did not occur at their respective boundaries");
        }
    }
    check (probe::live == oldBytes, "old allocations lost after failed replacement or rollback");
    s.transition.renderingStarted();
    Continuation trace;
    for (int block = 0; block < 110; ++block)
    {
        s.service();
        s.block (32, true, rev, gen);
        trace.revisions.push_back (s.required);
        trace.admission.push_back (s.permitted);
        trace.aligning.push_back (s.engaged);
        trace.finished.push_back (s.transition.isFinished (oldSerial));
        for (int ch = 0; ch < 2; ++ch)
        {
            trace.dry.insert (trace.dry.end(), s.aligned.getReadPointer (ch), s.aligned.getReadPointer (ch) + 32);
            trace.audible.insert (trace.audible.end(), s.audible.getReadPointer (ch), s.audible.getReadPointer (ch) + 32);
        }
    }
    check (! trace.aligning.back() && trace.admission.back(), "original graph never completed its pending state");
    return trace;
}

void committedReplacement (OldHistory history)
{
    Stream s (48000, 2, 32, initialLatency (history));
    const auto old = buildOldHistory (s, history);
    const auto retained = probe::live;
    s.matched = true;
    s.transition.renderingStoppedAfterJoin();
    {
        PluginReconfigurationTransition fresh;
        ok (stageReplacement (s, fresh, 2, 191));
        check (probe::live == retained + 191 * 2 * sizeof (float), "committed candidate footprint");
        if (history == OldHistory::pending) check (probe::live == 2040, "0/64 -> 191 transactional footprint");
        s.transition.swapAfterJoin (fresh);
    }
    check (probe::live == 191 * 2 * sizeof (float), "commit retained the old graph history");
    s.transition.renderingStarted();
    const int origin = s.cursor;
    for (int block = 0; block < 70; ++block)
    {
        s.service();
        s.block (32);
        for (int ch = 0; ch < 2; ++ch)
            for (int i = 0; i < 32; ++i)
            {
                const int offset = s.first + i - origin;
                const double value = offset < 191 ? 0.0 : s.source (ch, s.first + i - 191)
                        * std::min (1.0, (offset - 190.0) / s.duration);
                near (s.audible.getSample (ch, i), value, 0.0005);
            }
    }
    ok (s.configure (191, 1, 2));
    s.block (1, true, 1, 2);
    check (s.required == 1 && s.transition.wetEpoch() == 2, "replacement inherited old graph version fences");
    if (old.serial != 0)
    {
        const auto current = s.hold (Mode::fadeToSilence);
        check (current > old.serial, "commit reused old serial");
        ok (s.transition.complete (old.serial, 191, 31, 41, true));
        s.block (32, true, 31, 41);
        check (! s.permitted && ! s.transition.isFinished (current), "stale predecessor resumed committed graph");
        ok (s.transition.complete (current, 191, 2, 3, true));
        s.block (32, true, 2, 3);
        check (s.required == 2 && s.permitted, "committed graph could not warm its own low revision");
    }
}

void replacementIdentity()
{
    Stream s (48000, 2, 32, 0);
    const auto old = s.hold (Mode::temporaryDry);
    ok (s.transition.complete (old, 0, 31, 41, false));
    s.block (1);
    s.transition.renderingStoppedAfterJoin();
    uint64_t transient = 0;
    {
        PluginReconfigurationTransition fresh;
        const int before = probe::allocations;
        ok (stageReplacement (s, fresh, 2, 0));
        check (probe::allocations == before, "zero-latency candidate allocated PCM");
        s.transition.swapAfterJoin (fresh);
        transient = s.transition.request (Mode::fadeToSilence);
        check (transient > old, "candidate reused predecessor serial");
        // Exercise the high-water mark across a reverse exchange while both are still joined.
        s.transition.swapAfterJoin (fresh);
    }
    s.transition.renderingStarted();
    ok (s.transition.complete (transient, 0, 1, 2, true));
    s.block (32, true, 1, 2);
    check (! s.permitted && ! s.transition.isFinished (old), "rolled-back graph accepted candidate completion");
    ok (s.transition.complete (old, 0, 32, 42, true));
    s.advance (32 + s.duration, true, 32, 42);
    check (s.transition.isFinished (old), "restored old batch could not complete");
    check (s.transition.request (Mode::fadeToSilence) > transient, "reverse swap lost serial high watermark");
}

void replacementBudget()
{
    constexpr int framesPerMiB = 1024 * 1024 / (2 * sizeof (float));
    Stream s (48000, 2, 32, 32 * framesPerMiB);
    ok (s.configure (44 * framesPerMiB, 1, 1)); // Both physical allocations belong to the old graph.
    s.transition.renderingStoppedAfterJoin();
    const auto retainedBytes = probe::live;
    check (retainedBytes == 76u * 1024u * 1024u, "old staging history bytes");
    {
        PluginReconfigurationTransition rejected;
        const int before = probe::historyAttempts;
        check (stageReplacement (s, rejected, 2, 52 * framesPerMiB + 1).failed(),
               "aggregate history exceeded cap by one frame");
        check (probe::historyAttempts == before && probe::live == retainedBytes, "rejected candidate touched storage");
    }
    {
        PluginReconfigurationTransition fresh;
        ok (stageReplacement (s, fresh, 2, 52 * framesPerMiB));
        check (probe::live == 128u * 1024u * 1024u, "exact 128 MiB peak not observed");
       #if JUCE_MAC || JUCE_LINUX
        checkResident (52u * 1024u * 1024u, static_cast<size_t> (juce::SystemStats::getPageSize()));
       #endif
    }
    check (probe::live == retainedBytes, "discarding staged candidate changed retained old history");

    bool constructionFailed = false;
    probe::failNextScalar = true;
    try { PluginReconfigurationTransition noCandidate; }
    catch (const std::bad_alloc&) { constructionFailed = true; }
    check (constructionFailed && probe::live == retainedBytes, "fresh construction failure touched old PCM");
}

void graphReplacement()
{
    probe::recording = true;
    for (auto history : { OldHistory::pending, OldHistory::warming, OldHistory::blending, OldHistory::prefix })
    {
        const auto original = resumeOldHistory (history, StageOutcome::original);
        for (auto outcome : { StageOutcome::budgetError, StageOutcome::allocationError, StageOutcome::reverseSwap })
            check (resumeOldHistory (history, outcome) == original, "replacement changed old PCM or pending progression");
        committedReplacement (history);
    }
    replacementIdentity();
    replacementBudget();
    check (probe::live == 0 && probe::allocations == probe::releases, "replacement storage release imbalance");
    probe::recording = false;
    std::printf ("4 old states x 3 abort paths; 4 verified 191-frame commits; 128 MiB peak; %d paired PCM allocations\n",
                 probe::allocations);
}

void ownership()
{
    probe::recording = true;
    memoryMatrix();
    interruptions();
    prepareDuringRestore();
    prepareDuringTapBlend();
    prepareAfterRetirement();
    retainedUpdates();
   #if JUCE_MAC || JUCE_LINUX
    firstWrites();
   #endif
    {
        constexpr int frames = 8 * 1024 * 1024;
        Stream large (48000, 2, 64, frames);
        const auto id = large.hold (Mode::temporaryDry);
        check (large.complete (id, frames + 1).failed(), "two individually affordable rings exceeded aggregate cap");
        check (probe::live == 64u * 1024u * 1024u, "budget error discarded active storage");
        large.block (1);
        near (large.aligned.getSample (0, 0), 0.0);
    }
    check (probe::live == 0, "retained PCM after control teardown");
    probe::recording = false;
    threadedOwnership();
    check (probe::allocations == probe::releases, "unmatched PCM ownership");
    std::printf ("%d history allocations, %d control releases\n", probe::allocations, probe::releases);
}
}

int main (int argc, char** argv)
{
    if (argc != 2) return 2;
    try
    {
        const std::string test = argv[1];
        if (test == "TransitionEnvelope") envelope();
        else if (test == "TransitionHistory") history();
        else if (test == "TransitionOwnership") ownership();
        else if (test == "TransitionGraphConfiguration") graphConfiguration();
        else if (test == "TransitionGraphReplacement") graphReplacement();
        else return 2;
        check (probe::realtimeAllocations.load() == 0 && probe::realtimeFrees.load() == 0,
               "C++ heap allocation or release inside an audio block");
        std::printf ("%s passed; zero C++ allocations/releases in callback scopes\n", argv[1]);
        return 0;
    }
    catch (const std::exception& failure)
    {
        std::fprintf (stderr, "%s failed: %s\n", argv[1], failure.what());
        return 1;
    }
}
