#include "audio/ObjectAudioReader.h"

#if MOONWAKE_OBJECT_AUDIO
#include "audio/ObjectAudioInput.h"
#include "playlist/TrackFileIdentity.h"
#include <ooa/ooa.h>

#include <algorithm>
#include <array>
#include <limits>
#include <stdexcept>
#include <vector>

namespace
{
using Set = juce::AudioChannelSet;
using Frame = std::unique_ptr<ooa_frame, decltype (ooa_api_v1::frame_release)>;
using Decoder = std::unique_ptr<ooa_decoder, decltype (ooa_api_v1::decoder_destroy)>;
using Renderer = std::unique_ptr<ooa_renderer, decltype (ooa_api_v1::renderer_destroy)>;

template <class T> T sized()
{
    T result {};
    result.struct_size = sizeof (T);
    return result;
}
const ooa_api_v1& api()
{
    static const auto table = []
    {
        auto api = sized<ooa_api_v1>();
        if (ooa_get_api (1, 1, sizeof (api), &api) != OOA_OK || api.written_size < sizeof (api))
            throw std::runtime_error ("OpenObjectAudio ABI 1.1 is unavailable.");
        return api;
    }();
    return table;
}

uint32_t layoutId (const Set& layout)
{
    if (layout == Set::stereo()) return OOA_STEREO;
    if (layout == Set::create5point1()) return OOA_5_1;
    if (layout == Set::create5point1point2()) return OOA_5_1_2_TOP_SIDE;
    if (layout == Set::create7point1()) return OOA_7_1;
    if (layout == Set::create7point1point2()) return OOA_7_1_2_TOP_SIDE;
    if (layout == Set::create5point1point4()) return OOA_5_1_4;
    if (layout == Set::create7point1point4()) return OOA_7_1_4;
    throw std::runtime_error ("Unsupported object-audio speaker layout: " + layout.getDescription().toStdString());
}
Set::ChannelType channelType (uint32_t role)
{
    switch (role)
    {
        case OOA_FRONT_LEFT: return Set::left;
        case OOA_FRONT_RIGHT: return Set::right;
        case OOA_CENTRE: return Set::centre;
        case OOA_LFE: return Set::LFE;
        case OOA_SURROUND_LEFT: return Set::leftSurround;
        case OOA_SURROUND_RIGHT: return Set::rightSurround;
        case OOA_SIDE_LEFT: return Set::leftSurroundSide;
        case OOA_SIDE_RIGHT: return Set::rightSurroundSide;
        case OOA_REAR_LEFT: return Set::leftSurroundRear;
        case OOA_REAR_RIGHT: return Set::rightSurroundRear;
        case OOA_TOP_SIDE_LEFT: return Set::topSideLeft;
        case OOA_TOP_SIDE_RIGHT: return Set::topSideRight;
        case OOA_TOP_FRONT_LEFT: return Set::topFrontLeft;
        case OOA_TOP_FRONT_RIGHT: return Set::topFrontRight;
        case OOA_TOP_REAR_LEFT: return Set::topRearLeft;
        case OOA_TOP_REAR_RIGHT: return Set::topRearRight;
        case OOA_BACK_CENTRE: return Set::centreSurround;
        default: throw std::runtime_error ("Unmapped object-audio speaker role " + std::to_string (role));
    }
}

class Cursor
{
public:
    Cursor (ObjectAudio::Input& source, uint32_t playbackIntent, const Set& destination)
        : input (source), intent (playbackIntent), target (destination)
    {
        auto config = sized<ooa_decoder_config>();
        config.input_mode = input.mov() ? OOA_ACCESS_UNIT : OOA_BYTE_STREAM;
        config.intent = intent;
        config.epoch = epoch;
        ooa_decoder* result = nullptr;
        check (api().decoder_create (&config, &result), "decoder creation");
        decoder.reset (result);
    }

    Frame next()
    {
        for (;;)
        {
            input.checkCancellation();
            ooa_frame* result = nullptr;
            const auto status = api().decoder_receive (decoder.get(), &result);
            if (status == OOA_OK) return Frame (result, api().frame_release);
            if (status == OOA_CONFIG_CHANGED) { configure(); continue; }
            if (status == OOA_END)
            {
                drain();
                return Frame (nullptr, api().frame_release);
            }
            if (status != OOA_NEED_INPUT) check (status, "decode");
            if (packetOffset == packet.bytes.size())
            {
                if (finished) throw std::runtime_error ("Decoder requested input after EOF.");
                packet = input.next();
                packetOffset = 0;
                if (packet.bytes.empty())
                {
                    finished = true;
                    check (api().decoder_finish (decoder.get()), "end of stream");
                    continue;
                }
            }
            auto in = sized<ooa_input>();
            in.epoch = epoch;
            in.bytes = packet.bytes.data() + packetOffset;
            in.byte_count = packet.bytes.size() - packetOffset;
            in.offset_known = 1;
            in.source_byte_offset = packet.offset + packetOffset;
            if (packet.anchor && *packet.anchor > packetOffset)
                in.byte_count = *packet.anchor - packetOffset;
            if (packet.anchor == packetOffset) { in.pts = packet.pts; in.dts = packet.dts; }
            uint64_t used = 0;
            const auto pushed = api().decoder_push (decoder.get(), &in, &used);
            if (pushed != OOA_NEED_INPUT && pushed != OOA_NEED_OUTPUT) check (pushed, "push");
            if (used > in.byte_count || (used == 0 && pushed != OOA_NEED_OUTPUT))
                throw std::runtime_error ("Decoder reported an invalid input extent.");
            packetOffset += used;
        }
    }

    ooa_frame_info info (const ooa_frame* f)
    {
        auto i = sized<ooa_frame_info>();
        check (api().frame_info (f, &i), "frame metadata");
        return i;
    }

    ooa_render_result process (const ooa_frame* f, const ooa_frame_info& info, juce::AudioBuffer<float>& audio)
    {
        if (info.sample_count > INT_MAX) throw std::runtime_error ("Audio frame is too large.");
        audio.setSize (target.size(), static_cast<int> (info.sample_count), false, false, true);
        std::vector<float*> planes;
        for (const auto index : permutation) planes.push_back (audio.getWritePointer (index));
        auto buffer = sized<ooa_audio_buffer>();
        buffer.channel_count = static_cast<uint32_t> (planes.size());
        buffer.planes = planes.data();
        buffer.frame_capacity = info.sample_count;
        auto out = sized<ooa_render_result>();
        check (api().renderer_process (renderer.get(), f, &buffer, &out), "render", true);
        if (out.output_frames > info.sample_count)
            throw std::runtime_error ("Renderer returned an invalid frame extent.");
        return out;
    }

    unsigned rate = 0;
    int sourceChannels = 0;
    Set baseLayout;
    std::vector<int> baseOrder;
private:
    void check (ooa_status status, const char* operation, bool fromRenderer = false)
    {
        if (status == OOA_OK) return;
        auto d = sized<ooa_diagnostic>();
        const auto has = fromRenderer && renderer ? api().renderer_diagnostic (renderer.get(), &d)
                        : decoder ? api().decoder_diagnostic (decoder.get(), &d) : OOA_INVALID_STATE;
        auto message = std::string ("Object audio ") + operation + " failed (" + std::to_string (status) + ")";
        if (has == OOA_OK)
        {
            message += " stage " + std::to_string (d.stage) + ", detail " + std::to_string (d.detail);
            if (d.au_known) message += ", AU " + std::to_string (d.access_unit);
            if (d.sample_known) message += ", sample " + std::to_string (d.sample);
            if (d.message) message += ": " + std::string (d.message);
        }
        throw std::runtime_error (message);
    }
    void drain()
    {
        if (! renderer) return;
        auto out = sized<ooa_render_result>();
        const auto result = api().renderer_drain (renderer.get(), &out);
        if (result != OOA_END) check (result, "renderer drain", true);
        renderer.reset();
    }
    void configure()
    {
        auto c = sized<ooa_stream_config>();
        check (api().decoder_pending_config (decoder.get(), &c), "pending configuration");
        if (rate && c.sample_rate != rate) throw std::runtime_error ("Object audio changes sample rate within the track.");
        rate = c.sample_rate;
        if (intent != OOA_COMPLETE_SCENE)
        {
            Set layout;
            std::vector<Set::ChannelType> roles;
            for (uint32_t i = 0; i < c.speakers.count; ++i)
            {
                const auto* addr = static_cast<const uint8_t*> (c.speakers.data) + static_cast<size_t> (i) * c.speakers.stride;
                auto type = channelType (reinterpret_cast<const ooa_speaker*> (addr)->role);
                roles.push_back (type);
                layout.addChannel (type);
            }
            if (layout.size() != static_cast<int> (roles.size()) || (! baseLayout.isDisabled() && baseLayout != layout))
                throw std::runtime_error ("The source speaker layout changed during the track.");
            baseLayout = layout;
            sourceChannels = layout.size();
            baseOrder.clear();
            for (auto role : roles) baseOrder.push_back (layout.getChannelIndexForType (role));
        }
        if (configured) ++epoch;
        configured = true;
        if (intent == OOA_COMPLETE_SCENE)
        {
            drain();
            auto rc = sized<ooa_render_config>();
            rc.profile = c.profile;
            rc.epoch = epoch;
            rc.sample_rate = rate;
            rc.layout = layoutId (target);
            rc.native_profile_known = 1;
            rc.native_profile = OOA_NATIVE_RENDER_OOA_ROOM_V1;
            ooa_renderer* r = nullptr;
            check (api().renderer_create (&rc, &r), "renderer creation");
            renderer.reset (r);
            permutation.clear();
            for (int i = 0; i < target.size(); ++i)
            {
                auto view = sized<ooa_speaker_view>();
                check (api().renderer_speaker (r, static_cast<uint32_t> (i), &view), "target speaker", true);
                const auto index = target.getChannelIndexForType (channelType (view.speaker.role));
                if (index < 0 || std::find (permutation.begin(), permutation.end(), index) != permutation.end())
                    throw std::runtime_error ("Renderer does not match the requested physical speaker identities.");
                permutation.push_back (index);
            }
        }
        check (api().decoder_accept_config (decoder.get(), c.config_id, epoch), "accept configuration");
    }
    ObjectAudio::Input& input;
    uint32_t intent;
    Set target;
    Decoder decoder { nullptr, api().decoder_destroy };
    Renderer renderer { nullptr, api().renderer_destroy };
    uint64_t epoch = 1;
    bool configured = false, finished = false;
    ObjectAudio::Packet packet;
    size_t packetOffset = 0;
    std::vector<int> permutation;
};

struct Description
{
    bool scene = false;
    unsigned rate = 0;
    int sourceChannels = 0;
    Set baseLayout;
    int64_t samples = 0;
    juce::String name;
};

Description inspect (ObjectAudio::Input& input)
{
    Description result;
    Cursor cursor (input, OOA_INSPECT, {});
    while (auto frame = cursor.next())
    {
        auto info = cursor.info (frame.get());
        if (! info.source_known || info.written_size < offsetof (ooa_frame_info, eac3_extension_type_a) + sizeof (info.eac3_extension_type_a))
            throw std::runtime_error ("OpenObjectAudio did not report the source E-AC-3 extension marker.");
        result.scene |= info.eac3_extension_type_a != 0 || info.carrier_status != OOA_CARRIER_MISSING_BOTH || info.inspect_joc_source.known
                        || info.inspect_oamd_source.known;
        input.record (info);
    }
    result.samples = input.finishIndex (cursor.rate);
    result.rate = cursor.rate;
    result.sourceChannels = cursor.sourceChannels;
    result.baseLayout = cursor.baseLayout;
    if (result.samples <= 0 || result.rate == 0 || result.sourceChannels <= 0)
        throw std::runtime_error ("The audio programme contains no playable samples.");
    result.name = result.scene ? "E-AC-3 JOC" : input.codecName();
    return result;
}

class Reader final : public juce::AudioFormatReader
{
public:
    Reader (std::unique_ptr<juce::InputStream> owner, std::unique_ptr<ObjectAudio::Input> media,
            Description d, Set target, std::function<void (juce::String)> report)
        : AudioFormatReader (owner.release(), d.name), inputFile (std::move (media)),
          desc (std::move (d)), layout (desc.scene ? std::move (target) : desc.baseLayout),
          reportError (std::move (report))
    {
        sampleRate = desc.rate;
        lengthInSamples = desc.samples;
        numChannels = static_cast<unsigned> (layout.size());
        usesFloatingPointData = true;
        restart();
    }
    Set getChannelLayout() override { return layout; }
    bool readSamples (int* const* dest, int channels, int offset, juce::int64 start, int count) override
    {
        try
        {
            clearSamplesBeyondAvailableLength (dest, channels, offset, start, count, lengthInSamples);
            if (count == 0) return true;
            if (start < position) restart();
            while (count > 0)
            {
                if (consumed == available && ! fill()) throw std::runtime_error ("Unexpected end of decoded audio.");
                if (position < start)
                {
                    const auto skip = static_cast<int> (std::min<int64_t> (start - position, available - consumed));
                    position += skip;
                    consumed += skip;
                    continue;
                }
                const auto copy = std::min (count, available - consumed);
                for (int c = 0; c < channels; ++c)
                    if (dest[c])
                    {
                        auto* ptr = reinterpret_cast<float*> (dest[c]) + offset;
                        if (c < layout.size()) juce::FloatVectorOperations::copy (ptr, output.getReadPointer (c, consumed), copy);
                        else juce::FloatVectorOperations::clear (ptr, copy);
                    }
                count -= copy;
                offset += copy;
                position += copy;
                consumed += copy;
            }
            if (position == lengthInSamples && (consumed != available || fill()))
                throw std::runtime_error ("Rendered duration differs from the indexed programme.");
            return true;
        }
        catch (const std::exception& e)
        {
            if (reportError) reportError (e.what());
            return false;
        }
    }
private:
    void restart()
    {
        cursor.reset();
        inputFile->rewind();
        cursor = std::make_unique<Cursor> (*inputFile, desc.scene ? OOA_COMPLETE_SCENE : OOA_BASE_AUDIO, layout);
        position = 0;
        available = consumed = 0;
        ended = false;
    }
    bool fill()
    {
        available = consumed = 0;
        while (! ended)
        {
            auto frame = cursor->next();
            if (! frame) { ended = true; break; }
            const auto info = cursor->info (frame.get());
            int64_t start = info.start_sample;
            auto count = info.sample_count;
            auto valid = info.codec_valid;
            if (desc.scene)
            {
                auto rr = cursor->process (frame.get(), info, output);
                start = rr.start_sample;
                count = rr.output_frames;
                valid = rr.codec_valid;
            }
            else
            {
                if (cursor->baseLayout != layout || info.signal_count != cursor->baseOrder.size() || count > INT_MAX)
                    throw std::runtime_error ("Invalid decoded base-channel layout.");
                output.setSize (layout.size(), static_cast<int> (count), false, false, true);
                for (uint32_t i = 0; i < info.signal_count; ++i)
                {
                    auto view = sized<ooa_signal_view>();
                    if (api().frame_signal (frame.get(), i, &view) != OOA_OK || view.sample_count != count)
                        throw std::runtime_error ("Could not read the decoded base channel.");
                    auto* dst = output.getWritePointer (cursor->baseOrder[i]);
                    for (uint32_t j = 0; j < count; ++j) dst[j] = view.samples[static_cast<size_t> (j) * view.sample_stride];
                }
            }
            const auto first = valid.begin_known ? valid.begin : 0;
            const auto last = valid.end_known ? valid.end : count;
            if (first > last || last > count) throw std::runtime_error ("Invalid decoded sample range.");
            inputFile->visit (start + first, start + last, [&] (int64_t a, int64_t b)
            {
                const auto n = static_cast<int> (b - a);
                for (int c = 0; c < layout.size(); ++c)
                    std::memmove (output.getWritePointer (c, available), output.getReadPointer (c, static_cast<int> (a - start)),
                                  sizeof (float) * static_cast<size_t> (n));
                available += n;
            });
            if (available != 0) return true;
        }
        return false;
    }
    std::unique_ptr<ObjectAudio::Input> inputFile;
    std::unique_ptr<Cursor> cursor;
    Description desc;
    Set layout;
    std::function<void (juce::String)> reportError;
    juce::AudioBuffer<float> output;
    int64_t position = 0;
    int consumed = 0, available = 0;
    bool ended = false;
};
}
#endif

namespace ObjectAudio
{
static Opened openInput (juce::AudioFormatManager& formats, std::unique_ptr<juce::InputStream> stream,
             const juce::File* file, const juce::AudioChannelSet& target, std::function<bool()> cancelled,
             std::function<void (juce::String)> reportError, bool requireScene)
{
    Opened result;
#if MOONWAKE_OBJECT_AUDIO
    if (file) stream = file->createInputStream();
    if (! stream) { result.error = "Could not open audio input."; return result; }
    try
    {
        auto media = std::make_unique<Input> (*stream, std::move (cancelled));
        if (media->supportedCodec())
        {
            auto desc = inspect (*media);
            if (requireScene && ! desc.scene)
            { result.error = "The declared object-audio presentation is unavailable in this source."; return result; }
            result.programme = media->programme();
            result.sourceChannels = desc.sourceChannels;
            result.objectScene = desc.scene;
            result.reader = std::make_unique<Reader> (std::move (stream), std::move (media), std::move (desc), target,
                                                       std::move (reportError));
            return result;
        }
    }
    catch (const std::exception& e) { result.error = e.what(); return result; }
    if (! file && ! stream->setPosition (0)) { result.error = "Could not rewind the audio source after probing."; return result; }
#else
    juce::ignoreUnused (target, cancelled, reportError);
#endif
    if (requireScene)
    { result.error = "The declared object-audio presentation is unavailable in this source or build."; return result; }
    result.reader.reset (file ? formats.createReaderFor (*file) : formats.createReaderFor (std::move (stream)));
    if (result.reader) result.sourceChannels = static_cast<int> (result.reader->numChannels);
    return result;
}

Opened open (juce::AudioFormatManager& formats, std::unique_ptr<juce::InputStream> stream,
             const juce::AudioChannelSet& target, std::function<bool()> cancelled,
             std::function<void (juce::String)> reportError, bool requireScene)
{
    return openInput (formats, std::move (stream), nullptr, target, std::move (cancelled), std::move (reportError), requireScene);
}
Opened open (juce::AudioFormatManager& formats, const juce::File& file,
             const juce::AudioChannelSet& target, std::function<bool()> cancelled,
             std::function<void (juce::String)> reportError, bool requireScene)
{
#if MOONWAKE_OBJECT_AUDIO
    // JUCE's File overload opens its own handle after the content probe. A replacement
    // at that point needs a new probe before its ordinary track can be published.
    for (int attempt = 0; attempt < 2; ++attempt)
    {
        const auto version = trackFileStamp (file);
        auto result = openInput (formats, {}, &file, target, cancelled, reportError, requireScene);
        if (result.programme.isNotEmpty() || (cancelled && cancelled()) || version == trackFileStamp (file)) return result;
    }
    Opened result;
    result.error = "The local file changed during format inspection.";
    return result;
#else
    return openInput (formats, {}, &file, target, std::move (cancelled), std::move (reportError), requireScene);
#endif
}

bool requiresProbe (const juce::File& file)
{
#if MOONWAKE_OBJECT_AUDIO
    return file.hasFileExtension ("ac3;eac3;ec3;mp4;m4a;mov;mka;mkv;wav");
#else
    juce::ignoreUnused (file);
    return false;
#endif
}
bool needsPreparation (const juce::File& file, const juce::String& format, bool inspectedPresentation)
{
    if (format == "E-AC-3 JOC") return true;
#if MOONWAKE_OBJECT_AUDIO
    if (format == "E-AC-3" || format == "AC-3") return true;
#endif
    return ! inspectedPresentation && requiresProbe (file);
}

juce::String unpreparedSourceError (const juce::File& file)
{
#if MOONWAKE_OBJECT_AUDIO
    if (requiresProbe (file))
        if (auto in = file.createInputStream())
        {
            try
            {
                Input probe (*in, {});
                if (probe.supportedCodec()) return "The compressed audio programme requires a prepared playback cursor.";
            }
            catch (const std::exception& e) { return e.what(); }
        }
#else
    juce::ignoreUnused (file);
#endif
    return {};
}
}
