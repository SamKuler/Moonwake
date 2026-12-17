#include "AppleSpatialMixer.h"

#if JUCE_MAC
#include "SpatialChannels.h"

#include <AudioToolbox/AudioToolbox.h>
#include <juce_audio_basics/native/juce_CoreAudioLayouts_mac.h>

namespace
{
AudioComponent spatialMixer() noexcept
{
    const AudioComponentDescription description { kAudioUnitType_Mixer, kAudioUnitSubType_SpatialMixer,
                                                  kAudioUnitManufacturer_Apple, 0, 0 };
    return AudioComponentFindNext (nullptr, &description);
}

juce::Result failure (const juce::String& operation, OSStatus status)
{
    return juce::Result::fail ("Apple Spatial Mixer " + operation + " failed (OSStatus "
                               + juce::String (status) + ").");
}
}
#endif

struct AppleSpatialMixer::Impl
{
    int latency = 0;

   #if JUCE_MAC
    AudioUnit unit = nullptr;
    int inputs = 0;
    int lfe = -1;
    float lfeInputGain = 1.0f;
    std::array<int, maximumOutputChannels> source {};
    juce::AudioBuffer<float> scratch;
    const float* const* planes = nullptr;
    UInt32 offset = 0, frames = 0;
    double sampleTime = 0;

    ~Impl()
    {
        if (unit != nullptr)
        {
            AudioUnitUninitialize (unit);
            AudioComponentInstanceDispose (unit);
        }
    }

    static OSStatus feed (void* context, AudioUnitRenderActionFlags*, const AudioTimeStamp*,
                          UInt32 bus, UInt32 count, AudioBufferList* buffers) noexcept
    {
        auto& mixer = *static_cast<Impl*> (context);
        if (bus != 0 || count > mixer.frames - mixer.offset
            || buffers->mNumberBuffers != static_cast<UInt32> (mixer.scratch.getNumChannels()))
            return kAudio_ParamError;

        for (UInt32 i = 0; i < buffers->mNumberBuffers; ++i)
        {
            auto& buffer = buffers->mBuffers[i];
            if (buffer.mData == nullptr)
                buffer.mData = mixer.scratch.getWritePointer (static_cast<int> (i));

            buffer.mDataByteSize = count * sizeof (float);
            buffer.mNumberChannels = 1;
            const auto channel = mixer.source[i];
            if (channel < 0)
                std::memset (buffer.mData, 0, buffer.mDataByteSize);
            else if (channel == mixer.lfe)
                juce::FloatVectorOperations::copyWithMultiply (static_cast<float*> (buffer.mData),
                    mixer.planes[channel] + mixer.offset, mixer.lfeInputGain, static_cast<int> (count));
            else
                std::memcpy (buffer.mData, mixer.planes[channel] + mixer.offset, buffer.mDataByteSize);
        }
        mixer.offset += count;
        return noErr;
    }

    juce::Result initialise (AudioComponent component, const juce::AudioChannelSet& layout,
                             double sampleRate, int maxBlock)
    {
        auto canonical = layout;
        if (const auto* bed = Spatial::speakerLayout (layout))
            canonical = bed->channels;
        else if (layout != juce::AudioChannelSet::mono() && layout != juce::AudioChannelSet::stereo())
            return juce::Result::fail ("Apple Spatial Mixer needs a named speaker layout.");

        // The JUCE tag table has no exact entry for 7.1.6 or 9.1.4. Both fit
        // the 9.1.6 bed with one silent pair and all speaker positions intact.
        auto tag = juce::CoreAudioLayouts::toCoreAudio (canonical);
        if ((tag & 0xffff0000u) == kAudioChannelLayoutTag_DiscreteInOrder)
            tag = kAudioChannelLayoutTag_Atmos_9_1_6;

        const auto speakers = juce::CoreAudioLayouts::getSpeakerLayoutForCoreAudioTag (tag);
        inputs = layout.size();
        source.fill (-1);
        for (int i = 0; i < inputs; ++i)
        {
            const auto index = speakers.indexOf (Spatial::speakerRole (layout, layout.getTypeOfChannel (i)));
            if (index < 0) return juce::Result::fail ("Apple Spatial Mixer cannot place this speaker.");
            source[static_cast<size_t> (index)] = i;
        }

        if (const auto status = AudioComponentInstanceNew (component, &unit); status != noErr)
            return failure ("creation", status);

        constexpr auto in = kAudioUnitScope_Input, out = kAudioUnitScope_Output, global = kAudioUnitScope_Global;
        OSStatus status = noErr;
        AudioUnitPropertyID property = 0;
        const auto set = [&] (AudioUnitPropertyID id, AudioUnitScope scope, const auto& value)
        {
            if (status != noErr) return;
            property = id;
            status = AudioUnitSetProperty (unit, id, scope, 0, &value, sizeof (value));
        };
        const auto format = [&] (AudioUnitScope scope, AudioChannelLayoutTag busTag)
        {
            const AudioStreamBasicDescription stream {
                sampleRate, kAudioFormatLinearPCM,
                static_cast<UInt32> (kAudioFormatFlagsNativeFloatPacked) | kAudioFormatFlagIsNonInterleaved,
                sizeof (float), 1, sizeof (float), AudioChannelLayoutTag_GetNumberOfChannels (busTag), 32, 0
            };
            AudioChannelLayout channels {};
            channels.mChannelLayoutTag = busTag;
            set (kAudioUnitProperty_StreamFormat, scope, stream);
            set (kAudioUnitProperty_AudioChannelLayout, scope, channels);
        };

        set (kAudioUnitProperty_ElementCount, in, 1u);
        set (kAudioUnitProperty_MaximumFramesPerSlice, global, static_cast<UInt32> (maxBlock));
        format (out, kAudioChannelLayoutTag_Stereo);
        format (in, tag);
        set (kAudioUnitProperty_SpatializationAlgorithm, in, kSpatializationAlgorithm_UseOutputType);
        set (kAudioUnitProperty_SpatialMixerOutputType, global, kSpatialMixerOutputType_Headphones);
        set (kAudioUnitProperty_SpatialMixerSourceMode, in, kSpatialMixerSourceMode_AmbienceBed);
        // Moonwake supplies one calibrated listener pose for every renderer.
        if (__builtin_available (macOS 12.3, *))
            set (kAudioUnitProperty_SpatialMixerEnableHeadTracking, global, 0u);
        if (__builtin_available (macOS 13.0, *))
            set (kAudioUnitProperty_SpatialMixerPersonalizedHRTFMode, global, kSpatialMixerPersonalizedHRTFMode_Off);
        set (kAudioUnitProperty_UsesInternalReverb, global, 0u);
        set (kAudioUnitProperty_SetRenderCallback, in, AURenderCallbackStruct { feed, this });
        if (status != noErr) return failure ("property " + juce::String (property), status);

        scratch.setSize (speakers.size(), maxBlock);
        if ((status = AudioUnitInitialize (unit)) != noErr)
            return failure ("initialisation", status);

        Float64 seconds = 0;
        UInt32 bytes = sizeof (seconds);
        status = AudioUnitGetProperty (unit, kAudioUnitProperty_Latency, global, 0, &seconds, &bytes);
        if (status != noErr) return failure ("latency query", status);
        latency = juce::roundToInt (seconds * sampleRate);

        // AudioDSP initialises each speaker on its first non-silent slice. Prime
        // all active planes and the first reset here, before the audio callback.
        juce::AudioBuffer<float> impulse (inputs, maxBlock), ears (2, maxBlock);
        impulse.clear();
        for (int i = 0; i < inputs; ++i)
            impulse.setSample (i, 0, 0.01f);
        status = render (impulse, ears, static_cast<UInt32> (maxBlock), 0, 0, 0);
        if (status != noErr) return failure ("first render", status);
        status = AudioUnitReset (unit, global, 0);
        sampleTime = 0;
        return status == noErr ? juce::Result::ok() : failure ("reset", status);
    }

    OSStatus render (const juce::AudioBuffer<float>& input, juce::AudioBuffer<float>& stereo,
                     UInt32 count, float yaw, float pitch, float roll) noexcept
    {
        const auto pose = [this] (AudioUnitParameterID id, float angle)
        {
            return AudioUnitSetParameter (unit, id, kAudioUnitScope_Global, 0, angle, 0);
        };
        if (const auto s = pose (kSpatialMixerParam_HeadYaw, yaw); s != noErr) return s;
        if (const auto s = pose (kSpatialMixerParam_HeadPitch, pitch); s != noErr) return s;
        if (const auto s = pose (kSpatialMixerParam_HeadRoll, roll); s != noErr) return s;

        const UInt32 bytes = count * sizeof (float);
        struct { UInt32 size; AudioBuffer channels[2]; } output {
            2, { { 1, bytes, stereo.getWritePointer (0) }, { 1, bytes, stereo.getWritePointer (1) } }
        };
        AudioTimeStamp time {};
        time.mFlags = kAudioTimeStampSampleTimeValid;
        time.mSampleTime = sampleTime;
        AudioUnitRenderActionFlags flags = 0;
        planes = input.getArrayOfReadPointers();
        frames = count;
        offset = 0;
        const auto status = AudioUnitRender (unit, &flags, &time, 0, count,
                                             reinterpret_cast<AudioBufferList*> (&output));
        planes = nullptr;
        sampleTime += count;
        return status;
    }
   #endif
};

AppleSpatialMixer::AppleSpatialMixer() = default;
AppleSpatialMixer::~AppleSpatialMixer() = default;

bool AppleSpatialMixer::available() noexcept
{
   #if JUCE_MAC
    return spatialMixer() != nullptr;
   #else
    return false;
   #endif
}

juce::Result AppleSpatialMixer::prepare (const juce::AudioChannelSet& layout, double sampleRate, int maxBlock,
                                         float lfeInputGain)
{
   #if JUCE_MAC
    if (const auto component = spatialMixer())
    {
        if (! std::isfinite (sampleRate) || sampleRate <= 0 || maxBlock <= 0)
            return juce::Result::fail ("Invalid Apple Spatial Mixer sample rate or block size.");

        auto next = std::make_unique<Impl>();
        next->lfe = layout.getChannelIndexForType (juce::AudioChannelSet::LFE);
        next->lfeInputGain = lfeInputGain;
        auto result = next->initialise (component, layout, sampleRate, maxBlock);
        if (result.wasOk()) impl = std::move (next);
        return result;
    }
   #else
    juce::ignoreUnused (layout, sampleRate, maxBlock, lfeInputGain);
   #endif
    return juce::Result::fail ("Apple Spatial Mixer is unavailable on this system.");
}

void AppleSpatialMixer::reset() noexcept
{
   #if JUCE_MAC
    if (impl != nullptr)
    {
        AudioUnitReset (impl->unit, kAudioUnitScope_Global, 0);
        impl->sampleTime = 0;
    }
   #endif
}

bool AppleSpatialMixer::process (const juce::AudioBuffer<float>& input, juce::AudioBuffer<float>& stereo,
                                 int count, float yaw, float pitch, float roll) noexcept
{
   #if JUCE_MAC
    if (impl == nullptr || input.getNumChannels() < impl->inputs || stereo.getNumChannels() < 2
        || count <= 0 || count > impl->scratch.getNumSamples()
        || count > input.getNumSamples() || count > stereo.getNumSamples())
        return false;

    return impl->render (input, stereo, static_cast<UInt32> (count), yaw, pitch, roll) == noErr;
   #else
    juce::ignoreUnused (input, stereo, count, yaw, pitch, roll);
    return false;
   #endif
}

int AppleSpatialMixer::latencySamples() const noexcept
{
    return impl == nullptr ? 0 : impl->latency;
}
