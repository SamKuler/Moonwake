#include "IsolatedPluginInstance.h"

#if JUCE_MAC
#include "PluginHostProtocol.h"
#if MOONWAKE_DISTRIBUTION_APPSTORE
 #include "PluginScanAccess_mac.h"
#endif

#include <chrono>
#include <crt_externs.h>
#include <spawn.h>
#include <stdexcept>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

namespace
{
using namespace moonwake::pluginhost;
using Clock = std::chrono::steady_clock;

juce::File hostExecutable()
{
   #if defined (MOONWAKE_PLUGIN_HOST_PATH)
    return juce::File (MOONWAKE_PLUGIN_HOST_PATH);
   #else
    return juce::File::getSpecialLocation (juce::File::currentExecutableFile)
        .getParentDirectory().getParentDirectory()
        .getChildFile ("Helpers/MoonwakePluginHost.app/Contents/MacOS/MoonwakePluginHost");
   #endif
}

juce::var command (const char* action)
{
    juce::var message (new juce::DynamicObject());
    message.getDynamicObject()->setProperty ("action", action);
    return message;
}

juce::var layoutCommand (const char* action, const juce::AudioChannelSet& channels)
{
    auto message = command (action);
    juce::Array<juce::var> layout;
    for (auto type : channels.getChannelTypes()) layout.add (static_cast<int> (type));
    message.getDynamicObject()->setProperty ("layout", layout);
    return message;
}
}

struct IsolatedPluginInstance::Session final : private juce::Thread::Listener
{
    int fd = -1;
    pid_t pid = -1;
    Shared* shared = nullptr;
    juce::CriticalSection mutex;
    juce::String failure;
    std::atomic<bool> failed { false };

    ~Session() override
    {
        if (fd >= 0)
        {
            if (pid > 0 && ! failed.load()) request (command ("quit"), 250);
            close (fd);
        }
        if (pid > 0)
        {
            const auto deadline = Clock::now() + std::chrono::milliseconds (250);
            while (running() && Clock::now() < deadline) juce::Thread::sleep (2);
            if (pid > 0)
            {
                kill (pid, SIGKILL);
                while (waitpid (pid, nullptr, 0) < 0 && errno == EINTR) {}
            }
        }
        if (shared) munmap (shared, sizeof (Shared));
    }

    bool running()
    {
        if (pid <= 0) return false;
        const auto result = waitpid (pid, nullptr, WNOHANG);
        if (result == 0 || (result < 0 && errno == EINTR)) return true;
        pid = -1;
        return false;
    }

    bool start()
    {
        auto path = juce::File::getSpecialLocation (juce::File::tempDirectory)
                        .getChildFile ("MoonwakePlugin-XXXXXX").getFullPathName().toStdString();
        const auto audio = mkstemp (path.data());
        if (audio < 0) return false;
        const juce::ScopeGuard closeAudio { [audio] { close (audio); } };
        if (unlink (path.c_str()) || ftruncate (audio, sizeof (Shared))) return false;
        auto* memory = mmap (nullptr, sizeof (Shared), PROT_READ | PROT_WRITE, MAP_SHARED, audio, 0);
        if (memory == MAP_FAILED) return false;
        shared = new (memory) Shared {};

        int sockets[2];
        if (socketpair (AF_UNIX, SOCK_STREAM, 0, sockets)) return false;
        const juce::ScopeGuard closePeer { [&] { close (sockets[1]); } };
        fd = sockets[0];
        const int enabled = 1;
        if (setsockopt (fd, SOL_SOCKET, SO_NOSIGPIPE, &enabled, sizeof (enabled))) return false;

        posix_spawnattr_t attributes;
        if (posix_spawnattr_init (&attributes)) return false;
        const juce::ScopeGuard freeAttributes { [&] { posix_spawnattr_destroy (&attributes); } };
        posix_spawn_file_actions_t files;
        if (posix_spawn_file_actions_init (&files)) return false;
        const juce::ScopeGuard freeFiles { [&] { posix_spawn_file_actions_destroy (&files); } };
        if (posix_spawnattr_setflags (&attributes, POSIX_SPAWN_CLOEXEC_DEFAULT)
            || posix_spawn_file_actions_addinherit_np (&files, sockets[1])
            || posix_spawn_file_actions_addinherit_np (&files, audio)) return false;

        auto host = hostExecutable().getFullPathName().toStdString();
        auto controlFd = std::to_string (sockets[1]);
        auto audioFd = std::to_string (audio);
        char controlArg[] = "--control-fd", sharedArg[] = "--shared-fd";
        char* argv[] { host.data(), controlArg, controlFd.data(), sharedArg, audioFd.data(), nullptr };
        pid_t child;
        if (posix_spawn (&child, host.c_str(), &files, &attributes, argv, *_NSGetEnviron())) return false;
        pid = child;
        return true;
    }

    void fail (juce::String reason)
    {
        failure = std::move (reason);
        failed.store (true);
    }

    void exitSignalSent() override { shutdown (fd, SHUT_RDWR); }

    juce::var load (const juce::var& message)
    {
        // Closing Moonwake cancels a pending factory call even if the plug-in
        // blocks in its constructor. The session still owns and reaps the child.
        auto* job = juce::ThreadPoolJob::getCurrentThreadPoolJob();
        if (job) job->addListener (this);
        const juce::ScopeGuard detach { [&] { if (job) job->removeListener (this); } };
        if (job && job->shouldExit()) return {};
        return request (message, 15000);
    }

    juce::var request (const juce::var& message, int timeout = 3000)
    {
        const juce::ScopedLock lock (mutex);
        if (failed.load()) return {};
        auto data = juce::JSON::toString (message, true).toStdString();
        if (data.size() > maxMessageBytes) return {};
        auto size = static_cast<uint32_t> (data.size());
        const auto deadline = Clock::now() + std::chrono::milliseconds (timeout);
        if (transfer (fd, &size, sizeof (size), true, deadline)
            && transfer (fd, data.data(), size, true, deadline)
            && transfer (fd, &size, sizeof (size), false, deadline)
            && size > 0 && size <= maxMessageBytes)
        {
            data.resize (size);
            if (transfer (fd, data.data(), size, false, deadline))
            {
                const auto response = juce::JSON::parse (juce::String::fromUTF8 (data.data(), static_cast<int> (size)));
                if (response.hasProperty ("ok")) return response;
            }
        }
        fail ("The isolated plug-in host exited or stopped responding.");
        return {};
    }

    juce::var require (const juce::var& message)
    {
        const auto response = request (message);
        if (! static_cast<bool> (response["ok"]))
            throw std::runtime_error (response.getProperty ("error", "The isolated plug-in command failed.").toString().toStdString());
        return response;
    }
};

// Accumulate partial device callbacks into whole blocks. In block n we send n
// and consume n-2, leaving a full block for the helper even when a callback
// straddles two blocks. A late result can never replace a more recent block.
struct IsolatedPluginInstance::Pipeline
{
    int frames = 0, cursor = 0, dryCursor = 0;
    double rate = 0.0;
    uint64_t sequence = 0;
    Slot* input = nullptr;
    Slot* output = nullptr;
    juce::AudioBuffer<float> dry;
    std::atomic<int> missedFrames { 0 };

    void reset()
    {
        cursor = dryCursor = 0;
        sequence = 0;
        input = output = nullptr;
        missedFrames.store (0);
        dry.clear();
    }

    void beginBlock (Shared& shared, const juce::Optional<juce::AudioPlayHead::PositionInfo>& position, int offset)
    {
        auto& sendSlot = shared.slots[sequence % slotCount];
        auto& receiveSlot = shared.slots[(sequence + slotCount - 2) % slotCount];
        input = sendSlot.status.load (std::memory_order_acquire) == Status::ready ? nullptr : &sendSlot;
        if (input)
        {
            input->sequence = sequence;
            input->seconds = position ? position->getTimeInSeconds().orFallback (0.0) : 0.0;
            input->playing = position && position->getIsPlaying();
            if (input->playing) input->seconds += static_cast<double> (offset) / rate;
            input->channels = dry.getNumChannels();
            input->frames = frames;
        }
        output = nullptr;
        if (receiveSlot.status.load (std::memory_order_acquire) == Status::done)
        {
            if (sequence >= 2 && receiveSlot.sequence == sequence - 2)
                output = &receiveSlot;
            else
                receiveSlot.status.store (Status::free, std::memory_order_release);
        }
        if (output) missedFrames.store (0, std::memory_order_relaxed);
        else if (sequence >= 2) missedFrames.fetch_add (frames, std::memory_order_relaxed);
    }

    void process (Shared* shared, juce::AudioBuffer<float>& buffer, juce::AudioPlayHead* playHead)
    {
        // The graph still compensates the other paths until it removes this
        // node. Drop partial transfers and keep the local dry delay running.
        if (! shared) input = output = nullptr;
        const auto position = shared && playHead ? playHead->getPosition() : juce::Optional<juce::AudioPlayHead::PositionInfo> {};
        for (int offset = 0; offset < buffer.getNumSamples();)
        {
            if (shared && cursor == 0) beginBlock (*shared, position, offset);
            const int count = juce::jmin (buffer.getNumSamples() - offset, frames - cursor, dry.getNumSamples() - dryCursor);
            for (int ch = 0; ch < buffer.getNumChannels(); ++ch)
            {
                auto* samples = buffer.getWritePointer (ch, offset);
                auto* history = dry.getWritePointer (ch, dryCursor);
                if (input) std::copy_n (samples, count, input->samples[ch] + cursor);
                if (output)
                {
                    std::copy_n (samples, count, history);
                    std::copy_n (output->samples[ch] + cursor, count, samples);
                }
                else
                {
                    std::swap_ranges (samples, samples + count, history);
                }
            }
            dryCursor += count;
            if (dryCursor == dry.getNumSamples()) dryCursor = 0;
            offset += count;
            cursor += count;
            if (cursor == frames)
            {
                if (output) output->status.store (Status::free, std::memory_order_release);
                if (input) input->status.store (Status::ready, std::memory_order_release);
                cursor = 0;
                ++sequence;
            }
        }
    }
};

class IsolatedPluginInstance::MirroredParameter final : public juce::AudioProcessorParameterWithID
{
public:
    MirroredParameter (Session& host, int slot, const juce::var& info)
        : AudioProcessorParameterWithID (juce::ParameterID (juce::String (slot), 1), info["name"].toString(),
                                         juce::AudioProcessorParameterWithIDAttributes().withLabel (info["label"].toString())),
          parameter (host.shared->parameters[slot]),
          defaultValue (info["defaultValue"]), steps (info["steps"]), discrete (info["discrete"]),
          publishedValue (getValue())
    {
        if (const auto* labels = info["choices"].getArray())
            if (const auto* values = info["values"].getArray(); values && values->size() == labels->size())
                for (int i = 0; i < labels->size(); ++i)
                {
                    choices.add (labels->getReference (i).toString());
                    choiceValues.push_back (static_cast<float> (values->getReference (i)));
                }
    }

    void adoptRestoredValue() { publishedValue = getValue(); }

    void notifyIfChanged()
    {
        const auto value = parameter.value.load();
        if (! juce::approximatelyEqual (publishedValue, value))
        {
            publishedValue = value;
            sendValueChangedMessageToListeners (value);
        }
    }

    float getValue() const override
    {
        const auto pending = parameter.pending.load();
        return pending >= 0.0f ? pending : parameter.value.load();
    }
    void setValue (float value) override { parameter.pending.store (value); }
    float getDefaultValue() const override { return defaultValue; }
    int getNumSteps() const override { return steps; }
    bool isDiscrete() const override { return discrete; }
    juce::StringArray getAllValueStrings() const override { return choices; }

    juce::String getText (float value, int length) const override
    {
        if (! choices.isEmpty())
        {
            const auto nearest = std::min_element (choiceValues.begin(), choiceValues.end(), [value] (float a, float b)
                { return std::abs (value - a) < std::abs (value - b); });
            const auto& label = choices[static_cast<int> (nearest - choiceValues.begin())];
            return length > 0 ? label.substring (0, length) : label;
        }
        if (steps == 2) return value > 0.5f ? "On" : "Off";
        char text[sizeof (parameter.formattedText)] {};
        if (! parameter.formatting.test_and_set (std::memory_order_acquire))
        {
            if (juce::approximatelyEqual (value, parameter.formattedValue) || parameter.pending.load() >= 0.0f)
                std::memcpy (text, parameter.formattedText, sizeof (text));
            parameter.formatting.clear (std::memory_order_release);
        }
        auto display = text[0] ? juce::String::fromUTF8 (text) : juce::String::charToString (0x2026);
        return length > 0 ? display.substring (0, length) : display;
    }

    float getValueForText (const juce::String& text) const override
    {
        const auto index = choices.indexOf (text);
        return index >= 0 ? choiceValues[static_cast<size_t> (index)] : getValue();
    }

private:
    moonwake::pluginhost::Parameter& parameter;
    juce::StringArray choices;
    std::vector<float> choiceValues;
    const float defaultValue;
    const int steps;
    const bool discrete;
    float publishedValue;
};

std::unique_ptr<IsolatedPluginInstance> IsolatedPluginInstance::create (const juce::PluginDescription& plugin,
                                                                      double sampleRate, int blockSize,
                                                                      juce::String& error)
{
    error.clear();
    auto host = std::make_unique<Session>();
    if (! host->start())
    {
        error = "Could not launch the isolated plug-in host for " + plugin.name + ".";
        return {};
    }
    auto message = command ("load");
    auto* content = message.getDynamicObject();
    content->setProperty ("description", plugin.createXml()->toString());
    content->setProperty ("sampleRate", sampleRate);
    content->setProperty ("blockSize", blockSize);
   #if MOONWAKE_DISTRIBUTION_APPSTORE
    if (plugin.pluginFormatName == "VST3")
        content->setProperty ("bookmark", PluginScanAccess::createBookmark (plugin.fileOrIdentifier));
   #endif
    const auto info = host->load (message);
    if (! static_cast<bool> (info["ok"]))
    {
        error = plugin.name + ": " + info.getProperty ("error", host->failure).toString();
        return {};
    }
    juce::AudioChannelSet initial;
    if (const auto* channels = info["layout"].getArray())
        for (const auto& type : *channels)
            initial.addChannel (static_cast<juce::AudioChannelSet::ChannelType> (static_cast<int> (type)));
    if (initial.isDisabled() || initial.size() > maxChannels)
    {
        error = plugin.name + " reported an unsupported main bus.";
        return {};
    }
    return std::unique_ptr<IsolatedPluginInstance> (new IsolatedPluginInstance (plugin, initial, std::move (host), info));
}

IsolatedPluginInstance::IsolatedPluginInstance (const juce::PluginDescription& plugin,
                                                const juce::AudioChannelSet& initial,
                                                std::unique_ptr<Session> host,
                                                const juce::var& info)
    : AudioPluginInstance (BusesProperties().withInput ("Input", initial, true).withOutput ("Output", initial, true)),
      description (plugin), session (std::move (host)), pipeline (std::make_unique<Pipeline>()),
      tailLength (info["tailLength"]), numPrograms (info["numPrograms"])
{
    addParameterMirrors (info);
    lastStateRevision = session->shared->stateRevision.load();
    startTimerHz (30);
}

void IsolatedPluginInstance::addParameterMirrors (const juce::var& info)
{
    if (const auto* parameters = info["parameters"].getArray())
        for (int index = 0; index < juce::jmin (parameters->size(), maxParameters); ++index)
        {
            const auto& entry = parameters->getReference (index);
            auto parameter = std::make_unique<MirroredParameter> (*session, index, entry);
            if (static_cast<bool> (entry["bypass"])) bypass = parameter.get();
            addHostedParameter (std::move (parameter));
        }
}

IsolatedPluginInstance::~IsolatedPluginInstance()
{
    stopTimer();
}

int IsolatedPluginInstance::getProcessId() const noexcept { return session->pid; }

juce::String IsolatedPluginInstance::getFailure() const
{
    const juce::ScopedLock lock (session->mutex);
    return session->failure;
}

bool IsolatedPluginInstance::isBusesLayoutSupported (const BusesLayout& layout) const
{
    const auto channels = layout.getMainInputChannelSet();
    return ! channels.isDisabled() && channels.size() <= maxChannels && channels == layout.getMainOutputChannelSet()
        && static_cast<bool> (session->request (layoutCommand ("supports", channels))["ok"]);
}

bool IsolatedPluginInstance::applyBusLayouts (const BusesLayout& layout)
{
    return static_cast<bool> (session->request (layoutCommand ("layout", layout.getMainInputChannelSet()))["ok"])
        && AudioProcessor::applyBusLayouts (layout);
}

void IsolatedPluginInstance::syncLatency()
{
    const auto latency = session->shared->latencySamples.load();
    const int channels = getTotalNumInputChannels();
    if (latency < 0 || latency > (128 * 1024 * 1024 / static_cast<int> (sizeof (float))) / channels - 2 * pipeline->frames)
        throw std::runtime_error ("Isolated plug-in latency exceeds the dry history budget.");
    const int total = latency + 2 * pipeline->frames;
    if (total != pipeline->dry.getNumSamples() || channels != pipeline->dry.getNumChannels())
    {
        juce::AudioBuffer<float> history (channels, total);
        history.clear();
        pipeline->dry = std::move (history);
        pipeline->dryCursor = 0;
        setLatencySamples (total);
    }
}

void IsolatedPluginInstance::prepareToPlay (double sampleRate, int blockSize)
{
    const juce::ScopedLock lock (getCallbackLock());
    const juce::ScopedLock control (session->mutex);
    if (blockSize <= 0 || blockSize > maxFrames)
        throw std::runtime_error ("Unsupported audio block size for isolated plug-in processing.");
    auto message = command ("prepare");
    auto* content = message.getDynamicObject();
    content->setProperty ("sampleRate", sampleRate);
    content->setProperty ("blockSize", blockSize);
    addParameterMirrors (session->require (message));
    pipeline->rate = sampleRate;
    pipeline->frames = blockSize;
    syncLatency();
    pipeline->reset();
}

void IsolatedPluginInstance::releaseResources()
{
    const juce::ScopedLock lock (getCallbackLock());
    const juce::ScopedLock control (session->mutex);
    if (pipeline->frames > 0)
    {
        pipeline->frames = 0;
        session->request (command ("release"));
    }
}

void IsolatedPluginInstance::reset()
{
    const juce::ScopedLock lock (getCallbackLock());
    session->require (command ("reset"));
    pipeline->reset();
}

void IsolatedPluginInstance::discardBufferedAudio() noexcept
{
    // Keep outstanding blocks owned by the helper. Their sequence numbers can
    // never match the first output expected after an insert is re-enabled.
    const auto next = pipeline->sequence + slotCount;
    pipeline->reset();
    pipeline->sequence = next;
}

void IsolatedPluginInstance::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer&)
{
    if (pipeline->frames > 0 && buffer.getNumChannels() == pipeline->dry.getNumChannels())
        pipeline->process (session->failed.load() ? nullptr : session->shared, buffer, getPlayHead());
}

void IsolatedPluginInstance::getStateInformation (juce::MemoryBlock& data)
{
    const auto response = session->require (command ("state"));
    if (! data.fromBase64Encoding (response["state"].toString()))
        throw std::runtime_error ("Could not retrieve the isolated plug-in state.");
    lastStateRevision = static_cast<uint64_t> (static_cast<juce::int64> (response["stateRevision"]));
}

void IsolatedPluginInstance::setStateInformation (const void* data, int size)
{
    auto message = command ("restore");
    message.getDynamicObject()->setProperty ("state", juce::MemoryBlock (data, static_cast<size_t> (size)).toBase64Encoding());
    const auto response = session->require (message);
    for (auto* parameter : getParameters())
        static_cast<MirroredParameter*> (parameter)->adoptRestoredValue();
    lastStateRevision = static_cast<uint64_t> (static_cast<juce::int64> (response["stateRevision"]));
}

int IsolatedPluginInstance::getCurrentProgram() { return session->shared->currentProgram.load(); }

void IsolatedPluginInstance::setCurrentProgram (int index)
{
    auto message = command ("program");
    message.getDynamicObject()->setProperty ("program", index);
    session->require (message);
}

juce::Result IsolatedPluginInstance::showEditor()
{
    if (session->failed.load()) return juce::Result::fail (getFailure());
    session->shared->openEditor.store (true);
    return juce::Result::ok();
}

void IsolatedPluginInstance::timerCallback()
{
    bool failed = false;
    {
        const juce::ScopedTryLock lock (session->mutex);
        if (! lock.isLocked()) return;
        if (! session->failed.load())
        {
            if (! session->running())
                session->fail ("The isolated plug-in host exited.");
            else if (pipeline->missedFrames.load() > pipeline->rate)
                session->fail ("The isolated plug-in host stopped processing audio.");
            else if (pipeline->frames > 0 && session->shared->latencySamples.load()
                                          != pipeline->dry.getNumSamples() - 2 * pipeline->frames)
            {
                const juce::ScopedTryLock callbackLock (getCallbackLock());
                if (! callbackLock.isLocked()) return;
                try { syncLatency(); }
                catch (const std::exception& e) { session->fail (e.what()); }
            }
        }
        failed = session->failed.load();
    }
    if (failed) stopTimer();
    const auto revision = session->shared->stateRevision.load();
    if (failed || revision != lastStateRevision)
    {
        lastStateRevision = revision;
        if (! failed)
            for (auto* parameter : getParameters())
                static_cast<MirroredParameter*> (parameter)->notifyIfChanged();
        updateHostDisplay (ChangeDetails().withNonParameterStateChanged (true));
    }
}
#endif
