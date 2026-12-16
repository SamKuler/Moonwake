#include "audio/ObjectAudioReader.h"
#include "audio/AudioFormatName.h"
#include <array>

#if MOONWAKE_OBJECT_AUDIO
#include "audio/NativeHeadphoneFeed.h"
#include "audio/ObjectAudioInput.h"
#include "audio/SpatialChannels.h"
#include "audio/TrueHDAudioReader.h"
#include "playlist/TrackFileIdentity.h"
#include <ooa/ooa.h>

#include <algorithm>
#include <deque>
#include <limits>
#include <stdexcept>
#include <vector>

namespace
{
using Set = juce::AudioChannelSet;
using Frame = std::unique_ptr<ooa_frame, decltype (ooa_api_v1::frame_release)>;
using Decoder = std::unique_ptr<ooa_decoder, decltype (ooa_api_v1::decoder_destroy)>;
using Renderer = std::unique_ptr<ooa_renderer, decltype (ooa_api_v1::renderer_destroy)>;
using Timeline = ObjectAudio::SceneTimeline;

struct MissingPredecessor : std::runtime_error { using std::runtime_error::runtime_error; };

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
#if MOONWAKE_OOA_HAS_716_914
    if (layout == Set::create7point1point6()) return OOA_7_1_6;
    if (layout == Set::create9point1point4()) return OOA_9_1_4;
#else
    if (layout == Set::create7point1point6() || layout == Set::create9point1point4())
        throw std::runtime_error ("This build needs native OpenObjectAudio 7.1.6 and 9.1.4 support for JOC playback.");
#endif
#if MOONWAKE_OOA_HAS_916
    if (layout == Set::create9point1point6()) return OOA_9_1_6;
#else
    if (layout == Set::create9point1point6())
        throw std::runtime_error ("9.1.6 requires a build with native OpenObjectAudio 9.1.6 support.");
#endif
    throw std::runtime_error ("Unsupported object-audio speaker layout (" + layout.getDescription().toStdString()
                              + "). Choose a different mix or select Channels in Source.");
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
        case OOA_WIDE_LEFT: return Set::wideLeft;
        case OOA_WIDE_RIGHT: return Set::wideRight;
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

void retainSamples (juce::AudioBuffer<float>& buffer, int64_t start, int64_t begin, int64_t end, int& written)
{
    const auto from = static_cast<int> (begin - start);
    const auto count = static_cast<int> (end - begin);
    if (from != written)
        for (int c = 0; c < buffer.getNumChannels(); ++c)
            std::memmove (buffer.getWritePointer (c, written), buffer.getReadPointer (c, from),
                          sizeof (float) * static_cast<size_t> (count));
    written += count;
}

class Cursor
{
    struct SpeakerOutput
    {
        Renderer renderer { nullptr, api().renderer_destroy };
        std::vector<int> permutation;
    };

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

    Frame next (Cursor* compatibility = nullptr)
    {
        for (;;)
        {
            input.checkCancellation();
            auto frame = receive();
            if (frame || finished) return frame;
            if (packetOffset == packet.bytes.size())
            {
                packet = input.next();
                packetOffset = 0;
                if (packet.bytes.empty())
                {
                    finish();
                    if (compatibility)
                    {
                        compatibility->finish();
                        compatibility->collectBase();
                    }
                    continue;
                }
            }
            auto in = sized<ooa_input>();
            in.bytes = packet.bytes.data() + packetOffset;
            in.byte_count = packet.bytes.size() - packetOffset;
            in.offset_known = 1;
            in.source_byte_offset = packet.offset + packetOffset;
            if (packet.anchor && *packet.anchor > packetOffset)
                in.byte_count = *packet.anchor - packetOffset;
            if (packet.anchor == packetOffset) { in.pts = packet.pts; in.dts = packet.dts; }
            const auto used = push (in);
            // OOA exposes reconstructed signals only on a bound frame. Feed the
            // same accepted bytes and time anchors to the compatibility decoder
            // while the demuxer still owns this packet.
            if (compatibility && used > 0)
            {
                in.byte_count = used;
                compatibility->feedBase (in);
            }
            packetOffset += used;
        }
    }

    ooa_frame_info info (const ooa_frame* f)
    {
        auto i = sized<ooa_frame_info>();
        check (api().frame_info (f, &i), "frame metadata");
        return i;
    }

    void publish (Timeline& timeline, const ooa_frame* frame, const ooa_frame_info& description,
                  int64_t readerStart, int sampleCount, std::span<const Timeline::Interval> kept, Cursor& compatibility)
    {
        // Only a new epoch needs historical endpoints. Reapplying the initial
        // snapshot on every frame would restart a ramp interrupted by an update.
        const bool first = sceneEpoch != description.epoch;
        sceneEpoch = description.epoch;
        std::vector<Timeline::Update> updates;
        std::vector<ooa_update_view> bound;
        if (captureSignals) bound.reserve (description.update_count);
        for (uint32_t i = 0; i < description.update_count; ++i)
        {
            auto change = sized<ooa_update_view>();
            check (api().frame_update (frame, i, &change), "scene update");
            if (change.kind != OOA_OAMD_NATIVE || ! change.absolute_time_known || ! change.slot_known
                || (! first && change.activation != OOA_UPDATE))
                continue;
            if (captureSignals) bound.push_back (change);
            if (change.slot.kind != OOA_OAMD_DYNAMIC) continue;

            // Each OAMD update contains all slots. An empty set ends previously active positions.
            if (updates.empty() || updates.back().sample != change.begin_sample)
                updates.push_back ({ change.begin_sample, change.ramp_samples, {} });
            const auto* state = change.effective_state;
            if (! state || ! state->active || ! state->position_known) continue;
            const auto& p = state->position;
            updates.back().active.push_back ({ change.element_id, change.slot.dynamic_ordinal,
                { static_cast<float> (p.x), static_cast<float> (p.y), static_cast<float> (p.z) } });
        }
        timeline.append (readerStart, description.epoch, updates, kept);
        auto headphones = std::make_shared<ObjectAudio::HeadphoneFrame>();
        headphones->start = readerStart;
        headphones->layout = referenceLayout;
        auto& speakers = headphones->speakers;
        if (captureReference)
        {
            try
            {
                if (! virtualSpeakers.renderer)
                    createRenderer (virtualSpeakers, description.profile, toAudioChannelSet (referenceLayout));
                const auto start = render (virtualSpeakers, frame, description, speakers).start_sample;
                int written = 0;
                for (auto [begin, end] : kept)
                    retainSamples (speakers, start, begin, end, written);
            }
            catch (const std::runtime_error& e)
            {
                juce::Logger::writeToLog (juce::String ("Virtual speaker reference unavailable: ") + e.what());
                captureReference = false;
                virtualSpeakers.renderer.reset();
            }
        }
        speakers.setSize (captureReference ? speakers.getNumChannels() : 0, sampleCount, true, false, true);
        if (captureSignals)
        {
            try
            {
                nativeFeed.render (api(), frame, description, bound, kept, *headphones);
            }
            catch (const std::runtime_error& e)
            {
                juce::Logger::writeToLog (juce::String ("Independent object signals unavailable: ") + e.what());
                captureSignals = false;
                headphones->clearVoices();
            }
        }
        if (sampleCount > 0)
        {
            compatibility.attachBase (*headphones, kept);
            timeline.appendHeadphones (std::move (headphones));
        }
    }

    ooa_render_result process (const ooa_frame* f, const ooa_frame_info& info, juce::AudioBuffer<float>& audio)
    {
        if (info.sample_count > INT_MAX) throw std::runtime_error ("Audio frame is too large.");
        return render (primary, f, info, audio);
    }

    unsigned rate = 0;
    int sourceChannels = 0;
    Set baseLayout;

    void decodeBase (const ooa_frame* frame, const ooa_frame_info& description, juce::AudioBuffer<float>& output)
    {
        const auto count = description.sample_count;
        if (description.signal_count != baseOrder.size() || count > INT_MAX)
            throw std::runtime_error ("Invalid decoded base-channel layout.");
        output.setSize (sourceChannels, static_cast<int> (count), false, false, true);
        for (uint32_t i = 0; i < description.signal_count; ++i)
        {
            auto view = sized<ooa_signal_view>();
            if (api().frame_signal (frame, i, &view) != OOA_OK || view.sample_count != count)
                throw std::runtime_error ("Could not read the decoded base channel.");
            auto* dst = output.getWritePointer (baseOrder[i]);
            for (uint32_t j = 0; j < count; ++j) dst[j] = view.samples[static_cast<size_t> (j) * view.sample_stride];
        }
    }

    void discardBaseBefore (int64_t sample)
    {
        while (! baseFrames.empty() && baseFrames.front().end() <= sample)
            baseFrames.pop_front();
    }

private:
    Frame receive()
    {
        for (;;)
        {
            ooa_frame* result = nullptr;
            const auto status = api().decoder_receive (decoder.get(), &result);
            if (status == OOA_OK) return Frame (result, api().frame_release);
            if (status == OOA_CONFIG_CHANGED) { configure(); continue; }
            if (status == OOA_END) drain();
            else if (status != OOA_NEED_INPUT) check (status, "decode");
            else if (finished) throw std::runtime_error ("Decoder requested input after EOF.");
            return Frame (nullptr, api().frame_release);
        }
    }

    uint64_t push (ooa_input in)
    {
        in.epoch = epoch;
        uint64_t used = 0;
        const auto status = api().decoder_push (decoder.get(), &in, &used);
        if (status != OOA_NEED_INPUT && status != OOA_NEED_OUTPUT) check (status, "push");
        if (used > in.byte_count || (used == 0 && status != OOA_NEED_OUTPUT))
            throw std::runtime_error ("Decoder reported an invalid input extent.");
        return used;
    }

    void finish()
    {
        finished = true;
        check (api().decoder_finish (decoder.get()), "end of stream");
    }

    void feedBase (ooa_input in)
    {
        while (in.byte_count > 0)
        {
            const auto accepted = push (in);
            collectBase();
            if (accepted == 0) continue;
            in.byte_count -= accepted;
            in.bytes += accepted;
            in.source_byte_offset += accepted;
            in.pts = in.dts = {};
        }
    }

    void collectBase()
    {
        while (auto frame = receive())
        {
            const auto description = info (frame.get());
            auto& block = baseFrames.emplace_back();
            block.start = description.start_sample;
            decodeBase (frame.get(), description, block.audio);
        }
    }

    void attachBase (ObjectAudio::HeadphoneFrame& out, std::span<const Timeline::Interval> kept)
    {
        if (const auto* speakers = Spatial::speakerLayout (baseLayout))
            out.baseLayout = speakers->layout;
        else
            out.baseDiscreteChannels = sourceChannels;

        // JOC start_sample includes the QMF delay. One retained scene interval
        // can span two base frames, and the filter tail can consume the last one.
        out.base.setSize (sourceChannels, out.speakers.getNumSamples());
        int written = 0;
        for (auto [begin, end] : kept)
            while (begin < end)
            {
                discardBaseBefore (begin);
                if (baseFrames.empty() || baseFrames.front().start > begin)
                    throw std::runtime_error ("Missing compatibility audio for the rendered scene.");
                const auto& block = baseFrames.front();
                const auto count = static_cast<int> (std::min (end, block.end()) - begin);
                for (int c = 0; c < sourceChannels; ++c)
                    out.base.copyFrom (c, written, block.audio, c, static_cast<int> (begin - block.start), count);
                begin += count;
                written += count;
            }
    }

    ooa_render_result render (SpeakerOutput& output, const ooa_frame* f, const ooa_frame_info& info,
                              juce::AudioBuffer<float>& audio)
    {
        audio.setSize (static_cast<int> (output.permutation.size()), static_cast<int> (info.sample_count), false, false, true);
        std::array<float*, maximumOutputChannels> planes;
        for (size_t i = 0; i < output.permutation.size(); ++i)
            planes[i] = audio.getWritePointer (output.permutation[i]);
        auto buffer = sized<ooa_audio_buffer>();
        buffer.channel_count = static_cast<uint32_t> (output.permutation.size());
        buffer.planes = planes.data();
        buffer.frame_capacity = info.sample_count;
        auto out = sized<ooa_render_result>();
        check (api().renderer_process (output.renderer.get(), f, &buffer, &out), "render", output.renderer.get());
        if (out.output_frames > info.sample_count)
            throw std::runtime_error ("Renderer returned an invalid frame extent.");
        return out;
    }

    void check (ooa_status status, const char* operation, const ooa_renderer* renderer = nullptr)
    {
        if (status == OOA_OK) return;
        auto d = sized<ooa_diagnostic>();
        const auto has = renderer ? api().renderer_diagnostic (renderer, &d)
                        : decoder ? api().decoder_diagnostic (decoder.get(), &d) : OOA_INVALID_STATE;
        auto message = std::string ("Object audio ") + operation + " failed (" + std::to_string (status) + ")";
        if (has == OOA_OK)
        {
            message += " stage " + std::to_string (d.stage) + ", detail " + std::to_string (d.detail);
            if (d.au_known) message += ", AU " + std::to_string (d.access_unit);
            if (d.sample_known) message += ", sample " + std::to_string (d.sample);
            if (d.message) message += ": " + std::string (d.message);
            if (renderer && d.origin_known && d.property_origin == OOA_MISSING_PREDECESSOR)
                throw MissingPredecessor (message);
        }
        throw std::runtime_error (message);
    }
    void drain()
    {
        // OOA room renderers have no output tail. The decoder delivers the QMF tail as frames.
        virtualSpeakers.renderer.reset();
        auto& renderer = primary.renderer;
        if (! renderer) return;
        auto out = sized<ooa_render_result>();
        const auto result = api().renderer_drain (renderer.get(), &out);
        if (result != OOA_END) check (result, "renderer drain", renderer.get());
        renderer.reset();
    }
    void createRenderer (SpeakerOutput& output, uint32_t profile, const Set& layout)
    {
        auto rc = sized<ooa_render_config>();
        rc.profile = profile;
        rc.epoch = epoch;
        rc.sample_rate = rate;
        rc.layout = layoutId (layout);
        rc.native_profile_known = 1;
        rc.native_profile = OOA_NATIVE_RENDER_OOA_ROOM_V1;
        ooa_renderer* r = nullptr;
        check (api().renderer_create (&rc, &r), "renderer creation");
        output.renderer.reset (r);
        auto& permutation = output.permutation;
        permutation.clear();
        for (int i = 0; i < layout.size(); ++i)
        {
            auto view = sized<ooa_speaker_view>();
            check (api().renderer_speaker (r, static_cast<uint32_t> (i), &view), "target speaker", r);
            const auto index = layout.getChannelIndexForType (channelType (view.speaker.role));
            if (index < 0 || std::find (permutation.begin(), permutation.end(), index) != permutation.end())
                throw std::runtime_error ("Renderer does not match the requested physical speaker identities.");
            permutation.push_back (index);
        }
    }
    void configure()
    {
        auto c = sized<ooa_stream_config>();
        check (api().decoder_pending_config (decoder.get(), &c), "pending configuration");
        if (rate && c.sample_rate != rate) throw std::runtime_error ("Object audio changes sample rate within the track.");
        rate = c.sample_rate;
        if (intent != OOA_COMPLETE_SCENE)
        {
            std::vector<Set::ChannelType> roles;
            for (uint32_t i = 0; i < c.speakers.count; ++i)
            {
                const auto* addr = static_cast<const uint8_t*> (c.speakers.data) + static_cast<size_t> (i) * c.speakers.stride;
                roles.push_back (channelType (reinterpret_cast<const ooa_speaker*> (addr)->role));
            }
            // OOA retains the E-AC-3 surround names alongside a separate rear
            // pair. JUCE calls the first pair side surrounds in those layouts.
            const bool hasRears = std::ranges::find (roles, Set::leftSurroundRear) != roles.end();
            Set layout;
            for (auto& type : roles)
            {
                if (hasRears && type == Set::leftSurround) type = Set::leftSurroundSide;
                if (hasRears && type == Set::rightSurround) type = Set::rightSurroundSide;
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
            createRenderer (primary, c.profile, target);
            captureSignals = true;
            captureReference = target.size() == 2;
            const auto fallback = nativeFeed.configure ({ c.slots, c.slot_count }, target);
            if (const auto* physical = Spatial::speakerLayout (target))
                referenceLayout = physical->layout;
#if MOONWAKE_OOA_HAS_916
            else
                // 7.1.4 is the largest named target with an ISF matrix.
                referenceLayout = fallback == ObjectAudio::NativeFallback::isf
                                ? OutputLayout::sevenOneFour : OutputLayout::nineOneSix;
#else
            juce::ignoreUnused (fallback);
#endif
        }
        check (api().decoder_accept_config (decoder.get(), c.config_id, epoch), "accept configuration");
    }
    ObjectAudio::Input& input;
    struct BaseFrame
    {
        int64_t start;
        juce::AudioBuffer<float> audio;
        int64_t end() const { return start + audio.getNumSamples(); }
    };
    std::vector<int> baseOrder;
    std::deque<BaseFrame> baseFrames;
    uint32_t intent;
    Set target;
    Decoder decoder { nullptr, api().decoder_destroy };
    SpeakerOutput primary, virtualSpeakers;
    ObjectAudio::detail::NativeHeadphoneFeed nativeFeed;
    OutputLayout referenceLayout = OutputLayout::sevenOneFour;
    bool captureSignals = false, captureReference = false;
    uint64_t epoch = 1, sceneEpoch = 0;
    bool configured = false, finished = false;
    ObjectAudio::Packet packet;
    size_t packetOffset = 0;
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

Description inspect (ObjectAudio::Input& input, bool probeMovie)
{
    Description result;
    Cursor cursor (input, OOA_INSPECT, {});
    int inspected = 0;
    while (auto frame = cursor.next())
    {
        auto info = cursor.info (frame.get());
        if (! info.source_known || info.written_size < offsetof (ooa_frame_info, eac3_extension_type_a) + sizeof (info.eac3_extension_type_a))
            throw std::runtime_error ("OpenObjectAudio did not report the source E-AC-3 extension marker.");
        result.scene |= info.eac3_extension_type_a != 0 || info.carrier_status != OOA_CARRIER_MISSING_BOTH || info.inspect_joc_source.known
                        || info.inspect_oamd_source.known;
        input.record (info);
        if (probeMovie && ++inspected == 4 && result.scene)
        {
            result.samples = input.finishMovie (cursor.rate, api());
            if (result.samples > 0) break;
            // Complex trim or a variable clock needs a complete presentation index.
            input.rewind();
            return inspect (input, false);
        }
    }
    if (result.samples == 0) result.samples = input.finishIndex (cursor.rate);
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
            Description d, Set target, std::function<void (juce::String)> report, const std::shared_ptr<Timeline>& scene)
        : AudioFormatReader (owner.release(), d.name), inputFile (std::move (media)),
          desc (std::move (d)), layout (desc.scene ? std::move (target) : desc.baseLayout),
          reportError (std::move (report)), timeline (scene)
    {
        sampleRate = desc.rate;
        lengthInSamples = desc.samples;
        numChannels = static_cast<unsigned> (layout.size());
        usesFloatingPointData = true;
        restart (0);
    }
    Set getChannelLayout() override { return layout; }
    bool readSamples (int* const* dest, int channels, int offset, juce::int64 start, int count) override
    {
        try
        {
            clearSamplesBeyondAvailableLength (dest, channels, offset, start, count, lengthInSamples);
            if (count == 0) return true;
            if (! cursor || start < position || (inputFile->canSeek() && start - position > desc.rate / 2))
                restart (std::max<int64_t> (0, start - desc.rate / 4));
            while (count > 0)
            {
                try
                {
                    if (consumed == available && ! fill()) throw std::runtime_error ("Unexpected end of decoded audio.");
                }
                catch (const MissingPredecessor&)
                {
                    // An inherited OAMD property needs an earlier authored update.
                    // Double the preroll until the renderer can recover that state.
                    if (origin == 0) throw;
                    restart (std::max<int64_t> (0, origin - (start - origin)));
                    continue;
                }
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
                start += copy;
                consumed += copy;
            }
            if (position == lengthInSamples && (consumed != available || fill()))
                throw std::runtime_error ("Rendered duration differs from the indexed programme.");
            return true;
        }
        catch (const std::exception& e)
        {
            cursor.reset();
            if (reportError) reportError (e.what());
            return false;
        }
    }
private:
    void restart (int64_t target)
    {
        cursor.reset();
        compatibility.reset();
        // Rebuild the codec filter history, JOC matrices and OAMD ramps before
        // the requested sample. The normal read loop consumes the preroll.
        origin = position = inputFile->seek (target);
        cursor = std::make_unique<Cursor> (*inputFile, desc.scene ? OOA_COMPLETE_SCENE : OOA_BASE_AUDIO, layout);
        if (! timeline.expired())
            compatibility = std::make_unique<Cursor> (*inputFile, OOA_BASE_AUDIO, desc.baseLayout);
        available = consumed = 0;
        ended = false;
    }
    bool fill()
    {
        available = consumed = 0;
        const auto scene = timeline.lock();
        if (! scene) compatibility.reset();
        while (! ended)
        {
            auto frame = cursor->next (compatibility.get());
            if (! frame) { ended = true; break; }
            if (cursor->rate != desc.rate) throw std::runtime_error ("Object audio changed sample rate.");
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
                if (cursor->baseLayout != layout)
                    throw std::runtime_error ("Invalid decoded base-channel layout.");
                cursor->decodeBase (frame.get(), info, output);
            }
            const auto first = valid.begin_known ? valid.begin : 0;
            const auto last = valid.end_known ? valid.end : count;
            if (first > last || last > count) throw std::runtime_error ("Invalid decoded sample range.");
            std::vector<Timeline::Interval> kept;
            inputFile->visit (start + first, start + last, [&] (int64_t a, int64_t b)
            {
                if (scene) kept.push_back ({ a, b });
                retainSamples (output, start, a, b, available);
            });
            // Rendered time already includes the codec delay. Apply the identical
            // retained intervals to metadata before releasing the borrowed frame.
            if (scene)
            {
                cursor->publish (*scene, frame.get(), info, position, available, kept, *compatibility);
                // Even fully trimmed scene frames advance the compatibility clock.
                compatibility->discardBaseBefore (start + last);
            }
            if (available != 0) return true;
        }
        return false;
    }
    std::unique_ptr<ObjectAudio::Input> inputFile;
    std::unique_ptr<Cursor> cursor, compatibility;
    Description desc;
    Set layout;
    std::function<void (juce::String)> reportError;
    std::weak_ptr<Timeline> timeline;
    juce::AudioBuffer<float> output;
    int64_t origin = 0, position = 0;
    int consumed = 0, available = 0;
    bool ended = false;
};
}
#endif

namespace ObjectAudio
{
static Opened openInput (juce::AudioFormatManager& formats, std::unique_ptr<juce::InputStream> stream,
             const juce::File* file, const juce::AudioChannelSet& target, std::function<bool()> cancelled,
             std::function<void (juce::String)> reportError, bool requireScene, Selection selection)
{
    Opened result;
    result.presentation.selection = selection;
    requireScene = requireScene || selection.mode == DecodeMode::objects;
#if MOONWAKE_OBJECT_AUDIO
    if (file) stream = file->createInputStream();
    if (! stream) { result.error = "Could not open audio input."; return result; }
#endif
    // A recognised DSD container stays with its decoder, including unsupported
    // compressed DFF. Searching the payload for unrelated frame syncs is unsafe.
    if (stream)
    {
        const auto position = stream->getPosition();
        std::array<uint8_t, 32> header {};
        const int count = stream->read (header.data(), static_cast<int> (header.size()));
        if (! stream->setPosition (position))
        { result.error = "Could not rewind the audio source after probing."; return result; }
        const auto name = identifyAudioFormatFromBytes (header.data(), static_cast<size_t> (juce::jmax (0, count)));
        if (name == "DSF" || name == "DFF")
        {
            if (requireScene || selection.stream != -1)
            { result.error = "The requested presentation is unavailable in a DSD stream."; return result; }
            if (auto* format = formats.findFormatForFileExtension (name))
                result.reader.reset (format->createReaderFor (stream.release(), true));
            if (result.reader) result.sourceChannels = static_cast<int> (result.reader->numChannels);
            else result.error = "Unsupported or damaged DSD stream. Uncompressed DSF and DFF are supported.";
            return result;
        }
    }
#if MOONWAKE_OBJECT_AUDIO
    try
    {
        auto media = std::make_unique<Input> (*stream, std::move (cancelled), file, selection.stream);
        result.hasVideo = file && media->hasVideo();
        if (media->supportedCodec())
        {
            auto& presentation = result.presentation;
            presentation.tracks = media->tracks();
            presentation.selectedStream = media->selectedTrack();
            if (media->trueHD())
            {
                if (requireScene)
                { result.error = "TrueHD playback provides channels only. Object audio is unavailable."; return result; }
                result.programme = media->programme();
                result.reader = openTrueHD (std::move (stream), std::move (media), std::move (reportError));
                result.sourceChannels = static_cast<int> (result.reader->numChannels);
            }
            else
            {
                auto desc = inspect (*media, media->canProbeMovie());
                presentation.hasObjects = desc.scene;
                if (requireScene && ! desc.scene)
                { result.error = "The declared object-audio presentation is unavailable in this source."; return result; }
                desc.scene = presentation.hasObjects && selection.mode != DecodeMode::channels;
                result.programme = media->programme();
                result.sourceChannels = desc.sourceChannels;
                result.objectScene = desc.scene;
                if (desc.scene) result.timeline = std::make_shared<SceneTimeline> (desc.rate);
                result.reader = std::make_unique<Reader> (std::move (stream), std::move (media), std::move (desc), target,
                                                           std::move (reportError), result.timeline);
            }
            for (auto& track : presentation.tracks)
                if (track.index == presentation.selectedStream)
                    track.channels = result.sourceChannels;
            return result;
        }
    }
    catch (const std::exception& e) { result.error = e.what(); return result; }
    if (! file && ! stream->setPosition (0)) { result.error = "Could not rewind the audio source after probing."; return result; }
#else
    juce::ignoreUnused (target, cancelled, reportError);
    if (selection.stream != -1)
    { result.error = "The selected audio stream is unavailable in this build."; return result; }
#endif
    if (requireScene)
    { result.error = "The declared object-audio presentation is unavailable in this source or build."; return result; }
    result.reader.reset (file ? formats.createReaderFor (*file) : formats.createReaderFor (std::move (stream)));
    if (result.reader) result.sourceChannels = static_cast<int> (result.reader->numChannels);
    return result;
}

Opened open (juce::AudioFormatManager& formats, std::unique_ptr<juce::InputStream> stream,
             const juce::AudioChannelSet& target, std::function<bool()> cancelled,
             std::function<void (juce::String)> reportError, bool requireScene, Selection selection)
{
    return openInput (formats, std::move (stream), nullptr, target, std::move (cancelled), std::move (reportError), requireScene, selection);
}
Opened open (juce::AudioFormatManager& formats, const juce::File& file,
             const juce::AudioChannelSet& target, std::function<bool()> cancelled,
             std::function<void (juce::String)> reportError, bool requireScene, Selection selection)
{
#if MOONWAKE_OBJECT_AUDIO
    // JUCE's File overload opens its own handle after the content probe. A replacement
    // at that point needs a new probe before its ordinary track can be published.
    for (int attempt = 0; attempt < 2; ++attempt)
    {
        const auto version = trackFileStamp (file);
        auto result = openInput (formats, {}, &file, target, cancelled, reportError, requireScene, selection);
        if ((result.programme.isNotEmpty() && ! result.hasVideo) || (cancelled && cancelled()) || version == trackFileStamp (file))
            return result;
    }
    Opened result;
    result.error = "The local file changed during format inspection.";
    return result;
#else
    return openInput (formats, {}, &file, target, std::move (cancelled), std::move (reportError), requireScene, selection);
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
    if (format == "E-AC-3" || format == "AC-3" || format == "TrueHD") return true;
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
