#include "MusicSourceRuntime.h"
#include "SourceScriptLimits.h"
#include "platform/StrictUtf8.h"
#include <juce_cryptography/juce_cryptography.h>
#include <juce_events/juce_events.h>
#include <array>

#if JUCE_MAC
 #include <chrono>
 #include <cstdio>
 #include <fcntl.h>
 #include <libproc.h>
 #include <semaphore>
 #include <spawn.h>
 #include <sys/resource.h>
 #include <sys/stat.h>
 #include <sys/wait.h>
 #include <unistd.h>
 #include <thread>
#endif

namespace
{
using JsonResult = MusicSourceJobResult<juce::var>;
using namespace sourceScriptLimits;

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
    return { {}, result.status, result.updateLog, result.updateUrl, result.peakResidentBytes, result.peakPhysicalFootprintBytes };
}

bool webUrl (const juce::var& value)
{
    return value.isString() && value.toString().length() <= 16384
        && SourceHttp::isHttpUrl (juce::URL::createWithoutParsing (value.toString()));
}

#if JUCE_MAC
bool boundedNesting (std::string_view text)
{
    int depth = 0;
    std::array<size_t, jsonDepth> members {};
    size_t separators = 0;
    bool quoted = false, escaped = false;
    for (size_t index = 0; index < text.size(); ++index)
    {
        const auto ch = text[index];
        if (quoted)
        {
            if (escaped)
            {
                if (ch == 'u' && text.substr (index, 5) == "u0000") return false;
                escaped = false;
            }
            else if (ch == '\\') escaped = true;
            else if (ch == '"') quoted = false;
        }
        else if (ch == '\'') return false;
        else if (ch == '"') quoted = true;
        else if (ch == '[' || ch == '{')
        {
            if (depth >= jsonDepth) return false;
            members[static_cast<size_t> (depth++)] = 0;
        }
        // JUCE stores object properties in a linear NamedValueSet. Bound both the
        // per-object lookup cost and the number of values allocated in the player.
        else if (ch == ':' && (depth == 0 || ++members[static_cast<size_t> (depth - 1)] > 512)) return false;
        else if (ch == ',' && ++separators > 65536) return false;
        else if (ch == ']' || ch == '}') { if (--depth < 0) return false; }
    }
    return depth == 0 && ! quoted;
}

JsonResult supervise (const juce::File& runner, const juce::MemoryBlock& code, const juce::var& request,
                      const std::atomic_bool& cancelled, std::chrono::steady_clock::time_point deadline)
{
    using namespace std::chrono;
    const auto arguments = juce::JSON::toString (request, true);
    const auto count = arguments.getNumBytesAsUTF8();
    if (count > json) return fail<juce::var> ("Source request exceeds 8 MiB.");
    using FilePtr = std::unique_ptr<FILE, decltype (&std::fclose)>;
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
    pid_t pid = -1;
    if (posix_spawn (&pid, path.c_str(), &files, &attributes, argv, environment) != 0)
        return fail<juce::var> ("Could not start the bundled source helper.");
    const juce::ScopeGuard reap ([&]
    {
        if (pid <= 0) return;
        kill (pid, SIGKILL);
        while (waitpid (pid, nullptr, 0) < 0 && errno == EINTR) {}
    });
    JsonResult result;
    int status = 0;
    for (;;)
    {
        if (cancelled.load()) { result.status = juce::Result::fail ("Source job cancelled."); return result; }
        if (steady_clock::now() >= deadline)
        {
            result.status = juce::Result::fail ("Source helper exceeded the 20 second deadline.");
            return result;
        }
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
    std::string text (static_cast<size_t> (info.st_size), '\0');
    if (std::fread (text.data(), 1, text.size(), output.get()) != text.size()
        || ! moonwake::isStrictUtf8 (text) || ! boundedNesting (text))
        return fail<juce::var> ("Invalid source result encoding, nesting or field count.");
    juce::var envelope;
    if (juce::JSON::parse (juce::String::fromUTF8 (text.data(), static_cast<int> (text.size())), envelope).failed()
        || ! envelope.isObject()) return fail<juce::var> ("Invalid source result JSON.");
    if (envelope["error"].isString())
        result.status = juce::Result::fail (envelope["error"].toString().substring (0, 1024));
    else if (envelope.hasProperty ("value")) result.value = envelope["value"];
    else return fail<juce::var> ("Source result is missing its value.");
    result.updateLog = envelope["updateLog"].toString().substring (0, 1024);
    if (webUrl (envelope["updateUrl"]) && envelope["updateUrl"].toString().length() <= 1024)
        result.updateUrl = envelope["updateUrl"].toString();
    return result;
}
#endif

JsonResult run (const juce::File& executable, const juce::File& file, juce::String& digest,
                const juce::var& request, const std::atomic_bool& cancelled)
{
#if JUCE_MAC
    auto* manager = juce::MessageManager::getInstanceWithoutCreating();
    if (manager != nullptr && manager->isThisTheMessageThread())
        return fail<juce::var> ("Run music source requests on a background worker.");
    if (cancelled.load()) return fail<juce::var> ("Source job cancelled.");
    using namespace std::chrono;
    const auto deadline = steady_clock::now() + std::chrono::seconds (sourceScriptLimits::seconds);
    static std::counting_semaphore<helperJobs> slots { helperJobs };
    do
    {
        if (cancelled.load()) return fail<juce::var> ("Source job cancelled.");
        if (steady_clock::now() >= deadline) return fail<juce::var> ("Source job timed out in the queue.");
    } while (! slots.try_acquire_for (milliseconds (10)));
    const juce::ScopeGuard release ([&] { slots.release(); });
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
        if (cancelled.load()) return fail<juce::var> ("Source job cancelled.");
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
    return supervise (executable, bytes, request, cancelled, deadline);
#else
    juce::ignoreUnused (executable, file, digest, request, cancelled);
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
    juce::String digest;
    const auto result = run (executable, file, digest, juce::var (new juce::DynamicObject), cancelled);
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
    source.digest = digest;
    source.scriptFile = file;
    auto* providers = manifest["providers"].getArray();
    if (source.name.trim().isEmpty() || source.name.length() > 256 || ! providers || providers->isEmpty() || providers->size() > 64)
        return fail<ImportedMusicSource> ("Invalid source name or provider list.");
    const juce::StringArray knownActions { "resolve", "lyrics", "artwork", "search", "playlist", "details" };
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
        for (const auto& action : descriptor.actions)
            if (! knownActions.contains (action)) return fail<ImportedMusicSource> ("Unsupported source action.");
    }
    return output;
}

MusicSourceJobResult<juce::var> MusicSourceRuntime::invoke (const ImportedMusicSource& source, const juce::String& provider,
    const juce::String& action, const juce::var& params, const std::atomic_bool& cancelled) const
{
    const auto it = source.providers.find (provider);
    if (! source.enabled || source.digest.isEmpty()) return fail<juce::var> ("Enable an inspected music source first.");
    if (it == source.providers.end() || ! it->second.actions.contains (action))
        return fail<juce::var> ("Source does not declare the requested provider and action.");
    if (! params.isObject()) return fail<juce::var> ("Expected source request parameters.");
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
    auto digest = source.digest;
    return run (executable, source.scriptFile, digest, request, cancelled);
}

MusicSourceJobResult<ResolvedMusicResource> MusicSourceRuntime::resolve (const ImportedMusicSource& source, const TrackSource& track,
    const juce::String& quality, const juce::var& publicMusicInfo, const std::atomic_bool& cancelled) const
{
    if (track.kind != TrackSource::Kind::catalog || track.identity().isEmpty())
        return fail<ResolvedMusicResource> ("Choose a catalogue track with a stable identity.");
    juce::var params (new juce::DynamicObject);
    auto* fields = params.getDynamicObject();
    fields->setProperty ("id", track.itemId);
    if (quality.isNotEmpty()) fields->setProperty ("quality", quality);
    if (! publicMusicInfo.isVoid()) fields->setProperty ("publicMusicInfo", publicMusicInfo);
    const auto result = invoke (source, track.provider, "resolve", params, cancelled);
    auto output = transfer<ResolvedMusicResource> (result);
    if (result.status.failed()) return output;
    const auto& value = result.value;
    if (! webUrl (value["url"])) return fail<ResolvedMusicResource> ("Source returned an invalid HTTP playback URL.");
    auto& resource = output.value;
    resource.url = juce::URL::createWithoutParsing (value["url"].toString());
    resource.identity = track.identity();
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
    return output;
}
