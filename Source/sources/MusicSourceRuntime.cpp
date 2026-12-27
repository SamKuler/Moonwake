#include "MusicSourceRuntime.h"
#include "SourceScriptResult.h"
#include "platform/StrictUtf8.h"
#include <juce_cryptography/juce_cryptography.h>
#include <juce_events/juce_events.h>

#if JUCE_MAC
 #include <array>
 #include <chrono>
 #include <condition_variable>
 #include <cstdio>
 #include <fcntl.h>
 #include <future>
 #include <libproc.h>
 #include <poll.h>
 #include <mutex>
 #include <spawn.h>
 #include <sys/resource.h>
 #include <sys/stat.h>
 #include <sys/wait.h>
 #include <unistd.h>
 #include <thread>
 #include <utility>
#endif

namespace
{
using JsonResult = MusicSourceJobResult<juce::var>;
using namespace sourceScriptLimits;
using sourceScriptResult::Job;

template <typename T>
MusicSourceJobResult<T> fail (juce::String error)
{
    MusicSourceJobResult<T> output;
    output.status = juce::Result::fail (std::move (error));
    return output;
}

template <typename T>
MusicSourceJobResult<T> transfer (const JsonResult& result)
{
    return { {}, result.status, result.updateLog, result.updateUrl, result.peakResidentBytes, result.peakPhysicalFootprintBytes,
             result.responseBytes, result.retryAfterSeconds };
}

bool webUrl (const juce::var& value)
{
    return value.isString() && value.toString().length() <= 16384
        && SourceHttp::isHttpUrl (juce::URL::createWithoutParsing (value.toString()));
}

template <typename T>
MusicSourceJobResult<T> publish (MusicSourceJobResult<T> result, const Job& job)
{
    if (auto status = job.check(); status.failed()) return fail<T> (status.getErrorMessage());
    return result;
}

#if JUCE_MAC
using FilePtr = std::unique_ptr<FILE, decltype (&std::fclose)>;
using TimePoint = std::chrono::steady_clock::time_point;

struct HelperSlot
{
    bool busy = false;
    std::atomic_bool* searchInterrupted = nullptr;
};

struct Helper
{
    // Both slots can serve search while idle. Playback can reclaim one, but
    // only after the previous helper has been reaped.
    juce::Result acquire (const Job& job)
    {
        std::unique_lock lock (mutex);
        if (auto status = job.check(); status.failed()) return status;
        const auto available = [] { return std::find_if (slots.begin(), slots.end(), [] (const auto& s) { return ! s.busy; }); };
        if (! job.searchInterrupted)
        {
            ++waiting;
            if (job.playback) ++waitingPlayback;
            if (job.playback && available() == slots.end())
                for (auto& busy : slots)
                    if (busy.searchInterrupted && ! busy.searchInterrupted->exchange (true)) break;
        }
        const juce::ScopeGuard leave ([&]
        {
            if (! job.searchInterrupted) --waiting;
            if (job.playback) --waitingPlayback;
        });
        for (;;)
        {
            if (job.playback || (job.searchInterrupted ? waiting == 0 : waitingPlayback == 0))
                if (auto free = available(); free != slots.end())
                {
                    slot = &*free;
                    slot->busy = true;
                    slot->searchInterrupted = job.searchInterrupted;
                    return juce::Result::ok();
                }
            changed.wait_for (lock, std::chrono::milliseconds (10));
            if (auto status = job.check(); status.failed()) return status;
        }
    }

    ~Helper()
    {
        if (! slot) return;
        if (pid > 0)
        {
            kill (pid, SIGKILL);
            while (waitpid (pid, nullptr, 0) < 0 && errno == EINTR) {}
        }
        const std::lock_guard lock (mutex);
        slot->busy = false;
        slot->searchInterrupted = nullptr;
        changed.notify_all();
    }
    pid_t pid = -1;
private:
    HelperSlot* slot = nullptr;
    inline static std::array<HelperSlot, helperJobs> slots {};
    inline static std::mutex mutex;
    inline static std::condition_variable changed;
    inline static int waiting = 0, waitingPlayback = 0;
};

JsonResult parseEnvelope (JsonResult result, const juce::var& envelope, const Job& job)
{
    if (! envelope.isObject()) return fail<juce::var> ("Invalid source result envelope.");
    const auto& delay = envelope["retryAfterSeconds"];
    if (delay.isInt() || delay.isInt64() || delay.isDouble())
        result.retryAfterSeconds = static_cast<int> (juce::jlimit (0.0, 86400.0, static_cast<double> (delay)));
    if (envelope["error"].isString())
        result.status = juce::Result::fail (envelope["error"].toString().substring (0, 1024));
    else if (envelope.hasProperty ("value")) result.value = envelope["value"];
    else return fail<juce::var> ("Source result is missing its value.");
    result.updateLog = envelope["updateLog"].toString().substring (0, 1024);
    if (webUrl (envelope["updateUrl"]) && envelope["updateUrl"].toString().length() <= 1024)
        result.updateUrl = envelope["updateUrl"].toString();
    return publish (std::move (result), job);
}

JsonResult monitor (std::unique_ptr<Helper> child, FilePtr output, Job job, const std::atomic<TimePoint>* deadline = nullptr)
{
    using namespace std::chrono;
    auto& pid = child->pid;
    JsonResult result;
    int status = 0;
    for (;;)
    {
        if (deadline) job.deadline = deadline->load();
        if (auto active = job.check(); active.failed()) { result.status = active; return result; }
        struct rusage finalUsage {};
        const auto ended = wait4 (pid, &status, WNOHANG, &finalUsage);
        if (ended == pid)
        {
            pid = -1;
            result.peakResidentBytes = std::max (result.peakResidentBytes, static_cast<juce::int64> (finalUsage.ru_maxrss));
            if (result.peakResidentBytes > static_cast<juce::int64> (resident))
            {
                result.status = juce::Result::fail ("Source helper exceeded the 256 MiB memory limit.");
                return result;
            }
            break;
        }
        if (ended < 0)
        {
            if (errno == EINTR) continue;
            if (errno == ECHILD) pid = -1;
            return fail<juce::var> ("Could not supervise the source helper.");
        }
        rusage_info_v4 usage {};
        if (proc_pid_rusage (pid, RUSAGE_INFO_V4, reinterpret_cast<rusage_info_t*> (&usage)) == 0)
        {
            result.peakResidentBytes = std::max (result.peakResidentBytes, static_cast<juce::int64> (usage.ri_resident_size));
            // The footprint ledger keeps compressed/swapped private pages charged to
            // this process. Its lifetime peak also covers spikes between samples.
            result.peakPhysicalFootprintBytes = std::max (result.peakPhysicalFootprintBytes,
                static_cast<juce::int64> (std::max (usage.ri_phys_footprint, usage.ri_lifetime_max_phys_footprint)));
            if (usage.ri_resident_size > resident || result.peakPhysicalFootprintBytes > static_cast<juce::int64> (resident))
            {
                result.status = juce::Result::fail ("Source helper exceeded the 256 MiB memory limit.");
                return result;
            }
        }
        else if (errno != ESRCH) return fail<juce::var> ("Could not supervise source helper memory.");
        std::this_thread::sleep_for (milliseconds (5));
    }
    if (! WIFEXITED (status) || WEXITSTATUS (status) != 0)
        return fail<juce::var> ("Source helper exited before completing the job.");
    struct stat info {};
    if (fstat (fileno (output.get()), &info) || info.st_size <= 0 || info.st_size > static_cast<off_t> (json)
        || std::fseek (output.get(), 0, SEEK_SET)) return fail<juce::var> ("Invalid source result size.");
    juce::var envelope;
    result.status = sourceScriptResult::read (output.get(), static_cast<size_t> (info.st_size), job, envelope);
    if (result.status.failed()) return result;
    result.responseBytes = static_cast<size_t> (info.st_size);
    return parseEnvelope (std::move (result), envelope, job);
}

// The optional pipe carries one length-prefixed JSON envelope followed by raw
// bytes. stdout remains the authoritative result, including late script errors.
class AudioPipe final : public ScriptAudioStream
{
public:
    explicit AudioPipe (TimePoint end) : deadline (end) {}
    ~AudioPipe() override
    {
        retired = true;
        if (completion.valid()) completion.wait();
        for (const auto fd : ends) if (fd >= 0) ::close (fd);
    }

    bool prepare (posix_spawn_file_actions_t& files)
    {
        return ::pipe (ends) == 0 && fcntl (ends[0], F_SETFD, FD_CLOEXEC) == 0
            && fcntl (ends[1], F_SETFD, FD_CLOEXEC) == 0
            && posix_spawn_file_actions_adddup2 (&files, ends[1], audioDescriptor) == 0;
    }

    JsonResult start (std::unique_ptr<Helper> child, FilePtr output, const Job& job)
    {
        ::close (std::exchange (ends[1], -1));
        completion = std::async (std::launch::async, [this, helper = std::move (child), file = std::move (output)] () mutable
        {
            return monitor (std::move (helper), std::move (file), Job { retired }, &deadline);
        });
        uint32_t length = 0;
        const auto n = read (job.cancelled, &length, sizeof length);
        if (n == 0) return completion.get(); // Ordinary URL or a failure before the first chunk.
        if (n != sizeof length || length == 0 || length > json)
            return fail<juce::var> ("Invalid audio stream header.");
        std::string bytes (length, '\0');
        size_t offset = 0;
        while (offset < bytes.size())
        {
            const auto got = read (job.cancelled, bytes.data() + offset, bytes.size() - offset);
            if (got <= 0) return fail<juce::var> ("Incomplete audio stream header.");
            offset += static_cast<size_t> (got);
        }
        juce::var envelope;
        JsonResult result;
        result.status = sourceScriptResult::decode (bytes, job, envelope);
        if (result.status.failed()) return result;
        result.responseBytes = length;
        streaming = true;
        return parseEnvelope (std::move (result), envelope, job);
    }

    juce::String transfer (const std::atomic_bool& cancelled, const Write& write) override
    {
        if (started.test_and_set()) return "The audio stream has already been consumed.";
        std::array<char, 65536> bytes;
        for (;;)
        {
            const auto count = read (cancelled, bytes.data(), bytes.size());
            if (count == 0) return completion.get().status.getErrorMessage();
            if (count < 0) return cancelled ? "Remote playback cancelled." : "Could not read the audio stream.";
            deadline = std::chrono::steady_clock::now() + std::chrono::seconds (sourceScriptLimits::seconds);
            if (auto error = write (bytes.data(), static_cast<size_t> (count)); error.isNotEmpty()) return error;
        }
    }

    bool streaming = false;

private:
    ssize_t read (const std::atomic_bool& cancelled, void* data, size_t count)
    {
        pollfd p { ends[0], POLLIN, 0 };
        while (! cancelled)
        {
            const auto ready = ::poll (&p, 1, 10);
            if (ready == 0 || (ready < 0 && errno == EINTR)) continue;
            if (ready < 0) break;
            const auto n = ::read (p.fd, data, count);
            if (n >= 0 || errno != EINTR) return n;
        }
        return -1;
    }

    int ends[2] { -1, -1 };
    std::atomic_flag started {};
    std::atomic<TimePoint> deadline;
    std::future<JsonResult> completion;
};

JsonResult supervise (const juce::File& runner, const juce::MemoryBlock& code, const juce::var& request,
                      const Job& job, std::unique_ptr<Helper> child, std::shared_ptr<ScriptAudioStream>* stream)
{
    const auto arguments = juce::JSON::toString (request, true);
    const auto count = arguments.getNumBytesAsUTF8();
    if (count > json) return fail<juce::var> ("Source request exceeds 8 MiB.");
    FilePtr input (std::tmpfile(), std::fclose), output (std::tmpfile(), std::fclose);
    const auto length = static_cast<uint32_t> (code.getSize());
    if (! input || ! output || std::fwrite (&length, sizeof length, 1, input.get()) != 1
        || std::fwrite (code.getData(), 1, length, input.get()) != length
        || std::fwrite (arguments.toRawUTF8(), 1, count, input.get()) != count
        || std::fflush (input.get()) || std::fseek (input.get(), 0, SEEK_SET))
        return fail<juce::var> ("Could not prepare private source job files.");
    posix_spawn_file_actions_t files;
    posix_spawnattr_t attributes;
    if (posix_spawn_file_actions_init (&files)) return fail<juce::var> ("Could not prepare source helper.");
    const juce::ScopeGuard freeFiles ([&] { posix_spawn_file_actions_destroy (&files); });
    if (posix_spawnattr_init (&attributes)) return fail<juce::var> ("Could not prepare source helper attributes.");
    const juce::ScopeGuard freeAttributes ([&] { posix_spawnattr_destroy (&attributes); });
    if (posix_spawnattr_setflags (&attributes, POSIX_SPAWN_CLOEXEC_DEFAULT)
        || posix_spawn_file_actions_adddup2 (&files, fileno (input.get()), STDIN_FILENO)
        || posix_spawn_file_actions_adddup2 (&files, fileno (output.get()), STDOUT_FILENO)
        || posix_spawn_file_actions_addopen (&files, STDERR_FILENO, "/dev/null", O_WRONLY, 0))
        return fail<juce::var> ("Could not isolate source helper descriptors.");
    const auto path = runner.getFullPathName().toStdString();
    char* argv[] { const_cast<char*> (path.c_str()), nullptr };
    char* environment[] { nullptr };
    auto audio = stream ? std::make_shared<AudioPipe> (job.deadline) : nullptr;
    if (audio && ! audio->prepare (files)) return fail<juce::var> ("Could not prepare the audio stream.");
    if (posix_spawn (&child->pid, path.c_str(), &files, &attributes, argv, environment) != 0)
        return fail<juce::var> ("Could not start the bundled source helper.");
    if (! audio) return monitor (std::move (child), std::move (output), job);
    auto result = audio->start (std::move (child), std::move (output), job);
    if (audio->streaming && result.status.wasOk()) *stream = std::move (audio);
    return result;
}
#endif

JsonResult run (const juce::File& executable, const juce::File& file, juce::String& digest,
                const juce::var& request, const Job& job, std::shared_ptr<ScriptAudioStream>* stream = nullptr)
{
#if JUCE_MAC
    auto* manager = juce::MessageManager::getInstanceWithoutCreating();
    if (manager != nullptr && manager->isThisTheMessageThread())
        return fail<juce::var> ("Run music source requests on a background worker.");
    auto child = std::make_unique<Helper>();
    if (auto active = child->acquire (job); active.failed()) return fail<juce::var> (active.getErrorMessage());
    const int descriptor = ::open (file.getFullPathName().toRawUTF8(), O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    if (descriptor < 0) return fail<juce::var> ("Could not open the source script.");
    const juce::ScopeGuard closeFile { [&] { ::close (descriptor); } };
    struct stat fileInfo {};
    if (fstat (descriptor, &fileInfo) || ! S_ISREG (fileInfo.st_mode) || fileInfo.st_size <= 0
        || fileInfo.st_size > static_cast<off_t> (script)) return fail<juce::var> ("Choose a UTF-8 source file up to 2 MiB.");
    juce::MemoryBlock bytes (static_cast<size_t> (fileInfo.st_size));
    auto* data = static_cast<char*> (bytes.getData());
    for (size_t offset = 0; offset < bytes.getSize();)
    {
        if (auto active = job.check(); active.failed()) return fail<juce::var> (active.getErrorMessage());
        const auto got = ::read (descriptor, data + offset, bytes.getSize() - offset);
        if (got < 0 && errno == EINTR) continue;
        if (got <= 0) return fail<juce::var> ("Source script changed while reading.");
        offset += static_cast<size_t> (got);
    }
    char extra;
    if (::read (descriptor, &extra, 1) != 0 || ! moonwake::isStrictUtf8 ({ data, bytes.getSize() }))
        return fail<juce::var> ("Invalid UTF-8 source script or file size.");
    const auto actual = juce::SHA256 (bytes.getData(), bytes.getSize()).toHexString();
    if (digest.isNotEmpty() && digest != actual) return fail<juce::var> ("Source script changed. Import the updated file.");
    digest = actual;
    return supervise (executable, bytes, request, job, std::move (child), stream);
#else
    juce::ignoreUnused (executable, file, digest, request, job, stream);
    return fail<juce::var> ("Music source scripts require macOS.");
#endif
}

bool stringList (const juce::var& value, juce::StringArray& output)
{
    auto* array = value.getArray();
    if (! array || array->size() > 32) return false;
    for (const auto& item : *array)
    {
        if (! item.isString() || item.toString().length() > 128 || ! TrackSource::isValidIdentifier (item.toString())
            || output.contains (item.toString())) return false;
        output.add (item.toString());
    }
    return true;
}
}

MusicSourceRuntime::MusicSourceRuntime()
    : MusicSourceRuntime (juce::File::getSpecialLocation (juce::File::currentExecutableFile)
        .getParentDirectory().getParentDirectory().getChildFile ("Helpers/MoonwakeSourceRunner.app/Contents/MacOS/MoonwakeSourceRunner")) {}
MusicSourceRuntime::MusicSourceRuntime (juce::File runner) : executable (std::move (runner)) {}

MusicSourceJobResult<ImportedMusicSource> MusicSourceRuntime::inspect (const juce::File& file, const std::atomic_bool& cancelled) const
{
    const Job job { cancelled };
    juce::String digest;
    const auto result = run (executable, file, digest, juce::var (new juce::DynamicObject), job);
    auto output = transfer<ImportedMusicSource> (result);
    if (result.status.failed()) return output;
    auto& source = output.value;
    const auto& manifest = result.value;
    const auto kind = manifest["protocol"].toString();
    if (kind != "lxDesktop" && kind != "moonwake1") return fail<ImportedMusicSource> ("Unsupported source protocol.");
    source.protocol = kind == "lxDesktop" ? MusicSourceProtocol::lxDesktop : MusicSourceProtocol::moonwake1;
    source.name = manifest["name"].toString();
    source.description = manifest["description"].toString();
    source.author = manifest["author"].toString();
    source.version = manifest["version"].toString();
    if (webUrl (manifest["homepage"])) source.homepage = manifest["homepage"].toString();
    source.updateLog = result.updateLog;
    source.updateUrl = result.updateUrl;
    source.digest = digest;
    source.scriptFile = file;
    auto* providers = manifest["providers"].getArray();
    if (source.name.trim().isEmpty() || source.name.length() > 256 || ! providers || providers->isEmpty() || providers->size() > 64)
        return fail<ImportedMusicSource> ("Invalid source name or provider list.");
    const juce::StringArray knownActions { "resolve", "lyrics", "artwork", "search", "playlist", "details", "collections", "artist", "album" };
    for (const auto& item : *providers)
    {
        const auto id = item["id"].toString();
        auto [it, added] = source.providers.try_emplace (id);
        auto& descriptor = it->second;
        descriptor.name = item["name"].toString();
        if (! added || id.length() > 128 || ! TrackSource::isValidIdentifier (id)
            || descriptor.name.trim().isEmpty() || descriptor.name.length() > 256
            || ! stringList (item["actions"], descriptor.actions) || descriptor.actions.isEmpty()
            || ! stringList (item["qualities"], descriptor.qualities))
            return fail<ImportedMusicSource> ("Invalid source provider descriptor.");
        if (descriptor.actions.contains ("collections") && ! descriptor.actions.contains ("playlist"))
            return fail<ImportedMusicSource> ("Collection browsing requires the playlist action.");
        if (item.hasProperty ("account"))
        {
            const auto& account = item["account"];
            const auto* object = account.getDynamicObject();
            const bool website = account.hasProperty ("website");
            const bool declared = account.hasProperty ("capabilities");
            if (! object || object->getProperties().size() != 4 + int (website) + int (declared)
                || ! account["adapted"].isBool() || ! account["serviceUrl"].isString()
                || ! account["clientId"].isString() || ! account["scope"].isString())
                return fail<ImportedMusicSource> ("Invalid provider account declaration.");
            auto url = account["serviceUrl"].toString();
            if (url.endsWithChar ('/')) url = url.dropLastCharacters (1);
            descriptor.account = { url, account["clientId"].toString(), account["scope"].toString(), bool (account["adapted"]) };
            if (declared && (! stringList (account["capabilities"], descriptor.account.capabilities)
                             || descriptor.account.capabilities.isEmpty()))
                return fail<ImportedMusicSource> ("Invalid account capabilities.");
            if (website)
            {
                const auto& value = account["website"];
                const auto* fields = value.getDynamicObject();
                auto& web = descriptor.account.website;
                const auto readString = [&] (const juce::Identifier& key, juce::String& target)
                {
                    if (! value[key].isString()) return false;
                    target = value[key].toString();
                    return true;
                };
                const auto readRoutes = [] (const juce::var& list, juce::StringArray& routes)
                {
                    const auto* entries = list.getArray();
                    if (! entries || entries->size() > 8) return false;
                    for (const auto& entry : *entries)
                    {
                        if (! entry.isString()) return false;
                        routes.add (entry.toString());
                    }
                    return true;
                };
                if (! fields || fields->getProperties().size() != 16
                    || ! readString ("page", web.page) || ! readString ("idPrefix", web.idPrefix)
                    || ! readString ("listClass", web.listClass) || ! readString ("loginClass", web.loginClass)
                    || ! readString ("libraryPage", web.libraryPage) || ! readString ("dailyPage", web.dailyPage)
                    || ! readString ("likedPage", web.likedPage) || ! readString ("savedPage", web.savedPage)
                    || ! readString ("idFormat", web.idFormat)
                    || ! readString ("loginButtonClass", web.loginButtonClass)
                    || ! readString ("scanButtonClass", web.scanButtonClass)
                    || ! readString ("loginPanelClass", web.loginPanelClass)
                    || ! readString ("libraryLinkClass", web.libraryLinkClass)
                    || ! readString ("paginationClass", web.paginationClass)
                    || ! readRoutes (value["routes"], web.routes) || ! readRoutes (value["trackRoutes"], web.trackRoutes))
                    return fail<ImportedMusicSource> ("Invalid playlist website.");
                if (! web.trackRoutes.isEmpty() && ! descriptor.actions.contains ("details"))
                    return fail<ImportedMusicSource> ("Website track links require the details action.");
            }
            if (! descriptor.hasValidAccount (source.protocol))
                return fail<ImportedMusicSource> ("Check the HTTPS account settings and declare collections and playlist.");
        }
        for (const auto& action : descriptor.actions)
            if (! knownActions.contains (action)) return fail<ImportedMusicSource> ("Unsupported source action.");
    }
    return publish (std::move (output), job);
}

namespace
{
JsonResult invokeSource (const juce::File& executable, const ImportedMusicSource& source, const juce::String& provider,
    const juce::String& action, const juce::var& params, const Job& job, std::shared_ptr<ScriptAudioStream>* stream = nullptr)
{
    const auto it = source.providers.find (provider);
    if (! source.enabled || source.digest.isEmpty()) return fail<juce::var> ("Enable an inspected music source first.");
    if (it == source.providers.end() || (action == "$account"
        ? ! it->second.account.adapted || ! it->second.hasValidAccount (source.protocol)
        : ! it->second.actions.contains (action)))
        return fail<juce::var> ("Source does not declare the requested provider and action.");
    if (! params.isObject()) return fail<juce::var> ("Expected source request parameters.");
    if (action == "$account" && params["step"] != "authorization")
    {
        const auto& capabilities = it->second.account.capabilities;
        const auto operation = params["action"].toString();
        const bool allowed = operation == "playlist" || (capabilities.isEmpty() ? operation == "collections"
            : operation != "login" && operation != "logout" && capabilities.contains (operation));
        if (! allowed || ! params["action"].isString() || (params["step"] != "request" && params["step"] != "map"))
            return fail<juce::var> ("Undeclared account action.");
    }
    if (action == "resolve" && params["quality"].toString().isNotEmpty()
        && ! it->second.qualities.contains (params["quality"].toString()))
        return fail<juce::var> ("Source does not support the requested quality.");
    if (source.protocol == MusicSourceProtocol::lxDesktop && ! params["publicMusicInfo"].isObject())
        return fail<juce::var> ("The LX source requires publicMusicInfo from catalogue details.");
    juce::var request (new juce::DynamicObject);
    auto* fields = request.getDynamicObject();
    fields->setProperty ("protocol", source.protocol == MusicSourceProtocol::lxDesktop ? "lxDesktop" : "moonwake1");
    fields->setProperty ("provider", provider);
    fields->setProperty ("action", action);
    fields->setProperty ("params", params);
    fields->setProperty ("allowInsecureHttp", source.allowInsecureHttp);
    if (stream) fields->setProperty ("audioOutput", true);
    auto digest = source.digest;
    return run (executable, source.scriptFile, digest, request, job, stream);
}
}

MusicSourceJobResult<juce::var> MusicSourceRuntime::invoke (const ImportedMusicSource& source, const juce::String& provider,
    const juce::String& action, const juce::var& params, const std::atomic_bool& cancelled) const
{
    return invoke (source, provider, action, params, Job { cancelled });
}

MusicSourceJobResult<juce::var> MusicSourceRuntime::invoke (const ImportedMusicSource& source, const juce::String& provider,
    const juce::String& action, const juce::var& params, const sourceScriptResult::Job& job) const
{
    if (action == "$account") return fail<juce::var> ("Choose a public music source action.");
    return publish (invokeSource (executable, source, provider, action, params, job), job);
}

#if JUCE_MAC && ! MOONWAKE_DISTRIBUTION_APPSTORE
MusicSourceJobResult<juce::var> MusicSourceRuntime::accountAdapter (const ImportedMusicSource& source, const juce::String& provider,
    const juce::var& params, const std::atomic_bool& cancelled) const
{
    const Job job { cancelled };
    auto result = invokeSource (executable, source, provider, "$account", params, job);
    // Provider errors and update notices may contain personal catalogue data.
    if (result.status.failed()) return fail<juce::var> ("Account adapter failed. Check the installed extension.");
    result.updateLog.clear();
    result.updateUrl.clear();
    return publish (std::move (result), job);
}
#endif
MusicSourceJobResult<ResolvedMusicResource> MusicSourceRuntime::resolve (const ImportedMusicSource& source, const TrackSource& track,
    const juce::String& quality, const juce::var& publicMusicInfo, const std::atomic_bool& cancelled) const
{
    Job job { cancelled };
    job.playback = true;
    if (track.kind != TrackSource::Kind::catalog || track.identity().isEmpty())
        return fail<ResolvedMusicResource> ("Choose a catalogue track with a stable identity.");
    juce::var params (new juce::DynamicObject);
    auto* fields = params.getDynamicObject();
    fields->setProperty ("id", track.itemId);
    if (quality.isNotEmpty()) fields->setProperty ("quality", quality);
    if (! publicMusicInfo.isVoid()) fields->setProperty ("publicMusicInfo", publicMusicInfo);
    std::shared_ptr<ScriptAudioStream> stream;
    const auto result = invokeSource (executable, source, track.provider, "resolve", params, job, &stream);
    auto output = transfer<ResolvedMusicResource> (result);
    if (result.status.failed()) return output;
    const auto& value = result.value;
    auto& resource = output.value;
    if (stream)
        resource.stream = std::move (stream);
    else
    {
        if (! webUrl (value["url"])) return fail<ResolvedMusicResource> ("Source returned an invalid HTTP playback URL.");
        resource.url = juce::URL::createWithoutParsing (value["url"].toString());
    }
    resource.identity = track.identity();
    resource.allowInsecureHttp = source.allowInsecureHttp;
    for (auto key : { "version", "mimeType" })
        if (value.hasProperty (key) && (! value[key].isString() || value[key].toString().length() > 1024))
            return fail<ResolvedMusicResource> ("Invalid playback resource metadata.");
    resource.version = value["version"].toString();
    resource.mimeType = value["mimeType"].toString();
    if (value.hasProperty ("sizeBytes"))
    {
        const auto length = value["sizeBytes"];
        if ((! length.isInt() && ! length.isInt64()) || static_cast<juce::int64> (length) < 0)
            return fail<ResolvedMusicResource> ("Invalid playback resource length.");
        resource.sizeBytes = static_cast<juce::int64> (length);
    }
    if (value.hasProperty ("headers"))
    {
        auto* headers = value["headers"].getDynamicObject();
        if (! headers || headers->getProperties().size() > 64) return fail<ResolvedMusicResource> ("Invalid playback headers.");
        for (const auto& field : headers->getProperties())
        {
            auto key = field.name.toString();
            if (key.length() > 128 || ! key.containsOnly ("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789!#$%&'*+-.^_`|~")
                || ! field.value.isString() || field.value.toString().length() > 8192 || field.value.toString().containsAnyOf ("\r\n"))
                return fail<ResolvedMusicResource> ("Invalid playback header value.");
            resource.headers.set (key, field.value.toString());
        }
    }
    return publish (std::move (output), job);
}
