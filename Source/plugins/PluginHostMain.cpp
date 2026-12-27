#include "PluginHostProtocol.h"
#include "audio/EffectGraph.h"
#if JUCE_MAC && MOONWAKE_DISTRIBUTION_APPSTORE
 #include "PluginScanAccess_mac.h"
#endif

#include <juce_audio_processors/juce_audio_processors.h>

#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <thread>
#include <unistd.h>

namespace moonwake::pluginhost
{
namespace
{
using Layout = juce::AudioProcessor::BusesLayout;
using ChannelSet = juce::AudioChannelSet;
using Processor = juce::AudioPluginInstance;
using ParameterHandle = juce::AudioProcessorParameter;

juce::var response (const juce::String& error = {})
{
    juce::var result (new juce::DynamicObject());
    result.getDynamicObject()->setProperty ("ok", error.isEmpty());
    if (error.isNotEmpty()) result.getDynamicObject()->setProperty ("error", error);
    return result;
}

ChannelSet decodeChannels (const juce::var& layout)
{
    ChannelSet result;
    if (const auto* types = layout.getArray())
        for (const auto& type : *types)
            result.addChannel (static_cast<ChannelSet::ChannelType> (static_cast<int> (type)));
    return result;
}

Layout insertLayout (const Processor& plugin, const ChannelSet& channels)
{
    auto layout = plugin.getBusesLayout();
    for (auto* buses : { &layout.inputBuses, &layout.outputBuses })
    {
        for (auto& bus : *buses) bus = ChannelSet::disabled();
        buses->getReference (0) = channels;
    }
    return layout;
}

class EditorWindow final : public juce::DocumentWindow
{
public:
    explicit EditorWindow (Processor& instance)
        : DocumentWindow (instance.getName(), juce::Colours::black, closeButton),
          plugin (instance), editor (instance.createEditorAndMakeActive())
    {
        if (! editor) editor = std::make_unique<juce::GenericAudioProcessorEditor> (instance);
        setUsingNativeTitleBar (true);
        setResizable (editor->isResizable(), false);
        setConstrainer (editor->getConstrainer());
        setContentNonOwned (editor.get(), true);
        centreWithSize (getWidth(), getHeight());
    }

    ~EditorWindow() override
    {
        setConstrainer (nullptr);
        clearContentComponent();
        plugin.editorBeingDeleted (editor.get());
    }

    void closeButtonPressed() override { setVisible (false); }

    void show()
    {
        setVisible (true);
        toFront (true);
    }

private:
    Processor& plugin;
    std::unique_ptr<juce::AudioProcessorEditor> editor;
};

class Renderer final : public juce::Thread, private juce::AudioPlayHead
{
public:
    Renderer (Processor& instance, Shared& mapping)
        : juce::Thread ("Moonwake plug-in audio"), plugin (instance), shared (mapping)
    {
        plugin.setPlayHead (this);
        midi.ensureSize (2048);
    }

    ~Renderer() override
    {
        signalThreadShouldExit();
        if (! waitForThreadToExit (1000)) _exit (1);
        plugin.setPlayHead (nullptr);
    }

    void resetQueue()
    {
        for (auto& slot : shared.slots) slot.status.store (Status::free, std::memory_order_release);
    }

private:
    juce::Optional<PositionInfo> getPosition() const override { return position; }

    void run() override
    {
        using namespace std::chrono_literals;
        const juce::ScopedNoDenormals noDenormals;
        auto lastBlock = std::chrono::steady_clock::now();
        while (! threadShouldExit())
        {
            const auto now = std::chrono::steady_clock::now();
            if (processNext())
                lastBlock = now;
            else
                std::this_thread::sleep_for (now - lastBlock > 1s ? 2ms : 100us);
        }
    }

    bool processNext()
    {
        // The callback lock is local to this process. A control operation can
        // suspend this renderer without making Moonwake wait for the plug-in.
        const juce::ScopedTryLock lock (plugin.getCallbackLock());
        if (! lock.isLocked() || plugin.isSuspended()) return false;
        Slot* next = nullptr;
        for (auto& slot : shared.slots)
            if (slot.status.load (std::memory_order_acquire) == Status::ready
                && (! next || slot.sequence < next->sequence))
                next = &slot;
        if (! next) return false;

        if (next->frames <= 0 || next->frames > maxFrames || next->channels <= 0 || next->channels > maxChannels
            || plugin.getTotalNumInputChannels() != next->channels || plugin.getTotalNumOutputChannels() != next->channels)
            _exit (1);

        position.setTimeInSeconds (next->seconds);
        position.setTimeInSamples (static_cast<juce::int64> (std::llround (next->seconds * plugin.getSampleRate())));
        position.setIsPlaying (next->playing);
        float* channels[maxChannels];
        for (int i = 0; i < next->channels; ++i) channels[i] = next->samples[i];
        juce::AudioBuffer<float> audio (channels, next->channels, next->frames);
        midi.clear();
        plugin.processBlock (audio, midi);
        next->status.store (Status::done, std::memory_order_release);
        return true;
    }

    Processor& plugin;
    Shared& shared;
    PositionInfo position;
    juce::MidiBuffer midi;
};

class Session final : private juce::AudioProcessorListener,
                      private juce::VST3PluginFormatHeadless::RestartHandler,
                      private juce::Timer
{
public:
    Session (std::unique_ptr<Processor> instance, Shared& mapping, bool isVst3)
        : plugin (std::move (instance)), shared (mapping), vst3 (isVst3)
    {
        plugin->addListener (this);
        juce::VST3PluginFormatHeadless::setRestartHandler (*plugin, this);
    }

    ~Session() override
    {
        stopTimer();
        renderer.reset();
        if (! juce::VST3PluginFormatHeadless::retireRestartHandler (*plugin)) _exit (1);
        plugin->removeListener (this);
        editor.reset();
        if (prepared) plugin->releaseResources();
    }

    juce::var describe()
    {
        if (! plugin->getBusCount (true) || ! plugin->getBusCount (false))
            return response ("This plug-in requires an audio input and output bus.");
        channels = plugin->getBusesLayout().getMainInputChannelSet();
        if (channels.isDisabled() || channels.size() > maxChannels) channels = ChannelSet::stereo();
        juce::Array<juce::var> types;
        for (auto type : channels.getChannelTypes()) types.add (static_cast<int> (type));

        auto result = response();
        auto* fields = result.getDynamicObject();
        fields->setProperty ("layout", types);
        fields->setProperty ("parameters", describeParameters());
        fields->setProperty ("numPrograms", plugin->getNumPrograms());
        fields->setProperty ("tailLength", plugin->getTailLengthSeconds());
        publish();
        startTimerHz (60);
        return result;
    }

    juce::Array<juce::var> describeParameters()
    {
        juce::Array<juce::var> descriptors;
        const auto addParameter = [&] (ParameterHandle* parameter, bool bypass)
        {
            parameters.push_back (parameter);
            juce::var descriptor (new juce::DynamicObject());
            auto* fields = descriptor.getDynamicObject();
            fields->setProperty ("name", parameter->getName (100));
            fields->setProperty ("label", parameter->getLabel());
            fields->setProperty ("defaultValue", parameter->getDefaultValue());
            fields->setProperty ("discrete", parameter->isDiscrete());
            fields->setProperty ("steps", parameter->getNumSteps());
            fields->setProperty ("bypass", bypass);
            // JUCE's generic editor uses switches and menus below 1000 steps.
            // Keep its labels and their native normalized values together.
            const auto steps = parameter->getNumSteps();
            if (steps == 2 || (parameter->isDiscrete() && steps > 2 && steps < 1000))
            {
                const auto labels = parameter->getAllValueStrings();
                juce::Array<juce::var> values;
                juce::StringArray choices;
                for (int i = 0; i < steps; ++i)
                {
                    const auto value = labels.size() == steps ? parameter->getValueForText (labels[i])
                        : static_cast<float> (i) / static_cast<float> (steps - 1);
                    const auto label = (labels.size() == steps ? labels[i] : parameter->getText (value, 64))
                        .substring (0, steps == 2 ? 16 : 64);
                    if (label.isEmpty() || choices.contains (label)) break;
                    choices.add (label);
                    values.add (value);
                }
                if (choices.size() == steps)
                {
                    fields->setProperty ("choices", choices);
                    fields->setProperty ("values", values);
                }
            }
            descriptors.add (descriptor);
        };
        auto* bypass = plugin->getBypassParameter();
        for (auto* parameter : plugin->getParameters())
        {
            if (parameter == bypass || ! parameter->isAutomatable() || (parameter->getCategory() >> 16) == 2)
                continue;
            addParameter (parameter, false);
            if (descriptors.size() == maxParameters - 1) break;
        }
        if (bypass) addParameter (bypass, true);
        return descriptors;
    }

    juce::var handle (const juce::var& request)
    {
        const auto action = request["action"].toString();
        const juce::ScopedValueSetter<bool> scope (handling, true);
        auto reply = response();
        const juce::ScopedLock lock (plugin->getCallbackLock());
        if (action == "layout" || action == "supports")
        {
            const auto requested = decodeChannels (request["layout"]);
            if (requested.isDisabled() || requested.size() > maxChannels)
                return response ("Invalid plug-in channel layout.");
            const auto layout = insertLayout (*plugin, requested);
            if (action == "supports")
                return plugin->checkBusesLayoutSupported (layout) ? reply : response ("Unsupported plug-in channel layout.");
            if (! plugin->setBusesLayout (layout) || plugin->getBusesLayout() != layout)
                return response ("The plug-in rejected the channel layout.");
            channels = requested;
        }
        else if (action == "prepare")
        {
            release();
            const auto layout = insertLayout (*plugin, channels);
            if (plugin->getBusesLayout() != layout
                && (! plugin->checkBusesLayoutSupported (layout) || ! plugin->setBusesLayout (layout)))
                return response ("The plug-in rejected the input or output bus.");
            const double rate = request["sampleRate"];
            const int block = request["blockSize"];
            plugin->setRateAndBufferSizeDetails (rate, block);
            applyEdits();
            plugin->prepareToPlay (rate, block);
            prepared = true;
            // Some Audio Units expose their parameter tree only after AudioUnitInitialize.
            if (! vst3 && parameters.empty() && ! plugin->getParameters().isEmpty())
                reply.getDynamicObject()->setProperty ("parameters", describeParameters());
            if (plugin->getBusesLayout() != layout)
                return response ("The plug-in changed its channel layout during preparation.");
            renderer.emplace (*plugin, shared);
            if (! renderer->startThread (juce::Thread::Priority::highest))
                return response ("Could not start the plug-in render thread.");
        }
        else if (action == "release")
        {
            release();
        }
        else if (action == "reset")
        {
            if (renderer) renderer->resetQueue();
            plugin->reset();
        }
        else if (action == "state")
        {
            applyEdits();
            // VST3 routes controller changes to the component on its next
            // process call. Flush them without advancing playback when paused.
            if (vst3 && prepared)
            {
                juce::AudioBuffer<float> empty (channels.size(), 0);
                juce::MidiBuffer midi;
                plugin->processBlock (empty, midi);
            }
            // Flush pending console edits before identifying the snapshot.
            // Notifications during serialization belong to the next revision.
            publish();
            reply.getDynamicObject()->setProperty ("stateRevision", static_cast<juce::int64> (shared.stateRevision.load()));
            juce::MemoryBlock state;
            const auto suppress = changes.suppressSynchronousNotifications();
            plugin->getStateInformation (state);
            reply.getDynamicObject()->setProperty ("state", state.toBase64Encoding());
        }
        else if (action == "restore" || action == "program")
        {
            for (auto& parameter : shared.parameters) parameter.pending.store (-1.0f);
            if (action == "program")
                plugin->setCurrentProgram (request["program"]);
            else
            {
                juce::MemoryBlock state;
                if (! state.fromBase64Encoding (request["state"].toString()))
                    return response ("Invalid plug-in state.");
                plugin->setStateInformation (state.getData(), static_cast<int> (state.getSize()));
            }
        }
        else
        {
            return response ("Unknown plug-in host command.");
        }
        publish();
        if (action == "restore")
            reply.getDynamicObject()->setProperty ("stateRevision", static_cast<juce::int64> (shared.stateRevision.load()));
        return reply;
    }

private:
    void release()
    {
        if (renderer) renderer->resetQueue();
        renderer.reset();
        if (std::exchange (prepared, false)) plugin->releaseResources();
    }

    void applyEdits()
    {
        for (size_t i = 0; i < parameters.size(); ++i)
        {
            auto& mirror = shared.parameters[i];
            auto pending = mirror.pending.load();
            if (pending < 0.0f) continue;
            auto* parameter = parameters[i];
            // AU bypass is a property outside the processor's parameter tree.
            const bool attached = parameter->getParameterIndex() >= 0;
            if (attached) parameter->beginChangeGesture();
            parameter->setValueNotifyingHost (pending);
            if (attached) parameter->endChangeGesture();
            mirror.value.store (parameter->getValue());
            mirror.pending.compare_exchange_strong (pending, -1.0f);
            changes.notify();
        }
    }

    void publish()
    {
        retryFormatting = false;
        const auto revision = changes.revision.load();
        shared.latencySamples.store (plugin->getLatencySamples());
        shared.currentProgram.store (plugin->getCurrentProgram());
        for (size_t i = 0; i < parameters.size(); ++i)
        {
            auto& mirror = shared.parameters[i];
            const auto value = parameters[i]->getValue();
            const auto text = parameters[i]->getText (value, 32);
            if (! mirror.formatting.test_and_set (std::memory_order_acquire))
            {
                mirror.formattedValue = value;
                text.copyToUTF8 (mirror.formattedText, sizeof (mirror.formattedText));
                mirror.formatting.clear (std::memory_order_release);
            }
            else
                retryFormatting = true;
            mirror.value.store (value);
        }
        shared.stateRevision.store (revision);
    }

    void timerCallback() override
    {
        if (handling) return;
        const juce::ScopedValueSetter<bool> scope (handling, true);
        if (shared.openEditor.exchange (false))
        {
            try
            {
                if (! editor) editor = std::make_unique<EditorWindow> (*plugin);
                editor->show();
            }
            catch (...)
            {
                juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon,
                    plugin->getName(), "Could not open the plug-in editor.");
            }
        }
        if (editor && ! editor->isVisible()) editor.reset();
        applyEdits();
        if (retryFormatting || changes.revision.load() != shared.stateRevision.load()) publish();
    }

    void audioProcessorParameterChanged (juce::AudioProcessor*, int, float) override { changes.notify(); }
    void audioProcessorChanged (juce::AudioProcessor*, const ChangeDetails&) override { changes.notify(); }

    // Native VST3 restart callbacks can reconfigure buses outside a control request.
    Decision beforeRestart (Processor& processor, juce::int32) noexcept override
    {
        processor.getCallbackLock().enter();
        return Decision::proceed;
    }

    void afterRestart (Processor& processor, juce::int32,
                       const juce::VST3PluginFormatHeadless::RestartResult& result) noexcept override
    {
        if (! result.completed || result.layoutMismatch) _exit (1);
        changes.notify();
        processor.getCallbackLock().exit();
    }

    std::unique_ptr<Processor> plugin;
    Shared& shared;
    const bool vst3;
    ChannelSet channels;
    std::vector<ParameterHandle*> parameters;
    std::optional<Renderer> renderer;
    std::unique_ptr<EditorWindow> editor;
    bool prepared = false;
    bool handling = false, retryFormatting = false;
    EffectGraph::StateChanges changes;
};

class Application final : public juce::JUCEApplication, private juce::Thread
{
public:
    Application() : juce::Thread ("Moonwake plug-in control") {}

    const juce::String getApplicationName() override { return "MoonwakePluginHost"; }
    const juce::String getApplicationVersion() override
    {
        return juce::File::getSpecialLocation (juce::File::currentApplicationFile).getVersion();
    }
    bool moreThanOneInstanceAllowed() override { return true; }

    void initialise (const juce::String&) override
    {
        if (! connect (getCommandLineParameterArray()) || ! startThread())
        {
            setApplicationReturnValue (1);
            quit();
        }
    }

    void systemRequestedQuit() override
    {
        // Keep the message loop alive until any outstanding native call returns.
        if (socket >= 0) ::shutdown (socket, SHUT_RDWR);
    }

    void shutdown() override
    {
        if (socket >= 0) ::shutdown (socket, SHUT_RDWR);
        if (! waitForThreadToExit (1000)) _exit (1);
        session.reset();
        if (socket >= 0) close (socket);
        if (shared) munmap (shared, sizeof (Shared));
    }

private:
    bool connect (const juce::StringArray& args)
    {
        if (args.size() != 4 || args[0] != "--control-fd" || args[2] != "--shared-fd") return false;
        const int fd = args[1].getIntValue(), audio = args[3].getIntValue(), enabled = 1;
        struct stat info {};
        if (fstat (audio, &info) || info.st_size != sizeof (Shared)
            || setsockopt (fd, SOL_SOCKET, SO_NOSIGPIPE, &enabled, sizeof (enabled))
            || fcntl (fd, F_SETFD, FD_CLOEXEC) < 0)
            return false;
        auto* address = mmap (nullptr, sizeof (Shared), PROT_READ | PROT_WRITE, MAP_SHARED, audio, 0);
        close (audio);
        if (address == MAP_FAILED) return false;
        socket = fd;
        shared = static_cast<Shared*> (address);
        formats.addFormat (std::make_unique<juce::VST3PluginFormat>());
        formats.addFormat (std::make_unique<juce::AudioUnitPluginFormat>());
        return true;
    }

    juce::var load (const juce::var& request)
    {
        juce::PluginDescription description;
        const auto xml = juce::XmlDocument::parse (request["description"].toString());
        if (! xml || ! description.loadFromXml (*xml)) return response ("Invalid plug-in description.");
       #if MOONWAKE_DISTRIBUTION_APPSTORE
        if (description.pluginFormatName == "VST3"
            && ! PluginScanAccess::openCandidate (description.fileOrIdentifier, request["bookmark"].toString()))
            return response ("VST3 access expired. Select the plug-in folder again in Settings.");
       #endif

        // JUCE posts creation to its message loop. The control thread may
        // wait for the asynchronous completion required by some Audio Units.
        juce::String error;
        auto instance = formats.createPluginInstance (description, request["sampleRate"], request["blockSize"], error);
        if (! instance) return response (error.isEmpty() ? "Could not load the plug-in." : error);
        return juce::MessageManager::callSync ([&]
        {
            session = std::make_unique<Session> (std::move (instance), *shared, description.pluginFormatName == "VST3");
            return session->describe();
        }).value_or (response ("The plug-in host is closing."));
    }

    juce::var handle (const juce::var& request)
    {
        if (request["action"] == "load") return load (request);
        return juce::MessageManager::callSync ([&]
        {
            if (! session) return response ("Load a plug-in first.");
            try { return session->handle (request); }
            catch (...) { return response ("A native plug-in operation failed."); }
        }).value_or (response ("The plug-in host is closing."));
    }

    void run() override
    {
        std::uint32_t size = 0;
        while (transfer (socket, &size, sizeof (size), false) && size > 0 && size <= maxMessageBytes)
        {
            std::string json (size, '\0');
            if (! transfer (socket, json.data(), size, false)) break;
            const auto request = juce::JSON::parse (juce::String::fromUTF8 (json.data(), static_cast<int> (size)));
            const bool done = request["action"] == "quit";
            json = juce::JSON::toString (done ? response() : handle (request), true).toStdString();
            if (json.size() > maxMessageBytes)
                json = juce::JSON::toString (response ("The plug-in state exceeds the host message limit."), true).toStdString();
            size = static_cast<std::uint32_t> (json.size());
            if (! transfer (socket, &size, sizeof (size), true) || ! transfer (socket, json.data(), size, true) || done)
                break;
        }
        quit();
    }

    int socket = -1;
    Shared* shared = nullptr;
    juce::AudioPluginFormatManager formats;
    std::unique_ptr<Session> session;
};
}
}

START_JUCE_APPLICATION (moonwake::pluginhost::Application)
