#pragma once

#include "HeadphoneFrame.h"
#include "ObjectScene.h"
#include "SpatialHeadphones.h"
#include <ooa/ooa.h>

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace ObjectAudio::detail
{
// Worker-side. OOA owns each signal plane and effective state until frame release.
class NativeHeadphoneFeed
{
public:
    NativeFallback configure (std::span<const ooa_slot> slots)
    {
        voices.clear();
        if (std::ranges::any_of (slots, [] (auto& s) { return s.kind == OOA_OAMD_ISF; }))
            fallback = NativeFallback::isf;
        else if (std::ranges::none_of (slots, [] (auto& s) { return s.kind == OOA_OAMD_DYNAMIC; }))
            fallback = NativeFallback::noDynamicObjects;
        else
        {
            voices.resize (slots.size());
            fallback = NativeFallback::none;
        }
        return fallback;
    }

    void render (const ooa_api_v1& api, const ooa_frame* frame, const ooa_frame_info& info,
                 std::span<const ooa_update_view> updates, std::span<const SceneTimeline::Interval> kept,
                 HeadphoneFrame& result)
    {
        result.fallback = fallback;
        if (fallback != NativeFallback::none) return;

        std::vector<ooa_signal_view> signals (info.signal_count);
        for (uint32_t i = 0; i < info.signal_count; ++i)
        {
            signals[i].struct_size = sizeof (ooa_signal_view);
            if (api.frame_signal (frame, i, &signals[i]) != OOA_OK)
                throw std::runtime_error ("Could not read a reconstructed JOC signal.");
        }
        std::vector<ooa_control_view> controls (info.control_count);
        for (uint32_t i = 0; i < info.control_count; ++i)
        {
            controls[i].struct_size = sizeof (ooa_control_view);
            if (api.frame_control (frame, i, &controls[i]) != OOA_OK)
                throw std::runtime_error ("Could not read OAMD room controls.");
        }

        const auto count = result.speakers.getNumSamples();
        result.native.setSize (static_cast<int> (voices.size()), count);
        result.positions.resize (voices.size());
        result.lfe.resize (voices.size());
        for (uint32_t i = 0; i < voices.size(); ++i)
        {
            ooa_element_view element {};
            element.struct_size = sizeof (element);
            if (api.frame_element (frame, i, &element) != OOA_OK || element.signal_count != 1)
                throw std::runtime_error ("Could not read a bound OAMD slot.");
            const auto signal = std::ranges::find (signals, element.signal_ids[0], &ooa_signal_view::signal_id);
            if (signal == signals.end() || signal->sample_count != info.sample_count)
                throw std::runtime_error ("OAMD element has no matching JOC signal.");

            const bool bed = element.kind == OOA_OAMD_BED;
            const auto speaker = bed ? bedSpeaker (element.bed_role) : juce::AudioChannelSet::unknown;
            const auto fixed = bed ? Spatial::speakerPosition (speaker) : Spatial::Position {};
            result.lfe[i] = element.lfe_bypass || speaker == juce::AudioChannelSet::LFE;
            auto& positions = result.positions[i];
            positions.reserve (static_cast<size_t> ((count + HeadphoneFrame::stride - 1) / HeadphoneFrame::stride));
            auto& voice = voices[i];
            auto update = updates.begin();
            const auto advance = [&] (int64_t sample)
            {
                while (update != updates.end() && update->begin_sample <= sample)
                {
                    if (update->element_id == element.element_id && update->activation != OOA_PREVIOUS)
                        voice.activate (*update, controls, result.lfe[i]);
                    ++update;
                }
            };
            int written = 0;
            for (auto [begin, end] : kept)
            {
                auto* output = result.native.getWritePointer (static_cast<int> (i));
                for (auto sample = begin; sample < end; ++sample, ++written)
                {
                    advance (sample);
                    const auto t = voice.phase (sample);
                    if (voice.to.indirect || (voice.from.indirect && t < 1))
                        result.fallback = NativeFallback::unsupportedControls;
                    if (written % HeadphoneFrame::stride == 0)
                        positions.push_back (bed ? fixed : voice.direction (t));
                    const auto offset = static_cast<size_t> (sample - info.start_sample) * signal->sample_stride;
                    output[written] = signal->samples[offset] * std::lerp (voice.from.gain, voice.to.gain, t);
                }
            }
            // A discarded interval can include a complete update or interrupt an earlier ramp.
            advance (info.start_sample + info.sample_count - 1);
        }
        if (result.fallback != NativeFallback::none)
        {
            result.native.setSize (0, 0);
            result.positions.clear();
            result.lfe.clear();
        }
    }

private:
    static juce::AudioChannelSet::ChannelType bedSpeaker (uint32_t label)
    {
        using Set = juce::AudioChannelSet;
        switch (label)
        {
            case OOA_BED_LEFT: return Set::left;
            case OOA_BED_RIGHT: return Set::right;
            case OOA_BED_CENTRE: return Set::centre;
            case OOA_BED_LFE:
            case OOA_BED_LFE2: return Set::LFE;
            case OOA_BED_LEFT_SURROUND: return Set::leftSurroundSide;
            case OOA_BED_RIGHT_SURROUND: return Set::rightSurroundSide;
            case OOA_BED_LEFT_BACK: return Set::leftSurroundRear;
            case OOA_BED_RIGHT_BACK: return Set::rightSurroundRear;
            case OOA_BED_TOP_FRONT_LEFT: return Set::topFrontLeft;
            case OOA_BED_TOP_FRONT_RIGHT: return Set::topFrontRight;
            case OOA_BED_TOP_SIDE_LEFT: return Set::topSideLeft;
            case OOA_BED_TOP_SIDE_RIGHT: return Set::topSideRight;
            case OOA_BED_TOP_BACK_LEFT: return Set::topRearLeft;
            case OOA_BED_TOP_BACK_RIGHT: return Set::topRearRight;
            case OOA_BED_LEFT_WIDE: return Set::wideLeft;
            case OOA_BED_RIGHT_WIDE: return Set::wideRight;
            default: throw std::runtime_error ("Unmapped OAMD bed speaker.");
        }
    }

    static bool needsRoom (const ooa_update_view& update, std::span<const ooa_control_view> controls)
    {
        const auto& s = *update.effective_state;
        if (update.slot.kind == OOA_OAMD_DYNAMIC
            && (s.screen_referenced || s.snap.value > 0 || s.divergence.value > 0 || s.distance_factor.present
                || s.size.x > 0 || s.size.y > 0 || s.size.z > 0 || s.horizontal_zone != OOA_ZONE_ALL || ! s.elevation_zone))
            return true;

        // Both 7.1.4 and 9.1.6 select S448 trim configuration 8, bypass 5.1 warp
        // and have 0 dB default trim. LFE and individually exempt slots bypass trim.
        for (const auto& c : controls)
            if (c.source_index == update.source_index && ! c.alternate_id && c.trim_present
                && c.trim_mode == OOA_TRIM_CUSTOM && ! (c.disable_count && c.disable_for_object[update.slot_index]))
            {
                const auto& trim = c.trim_configs[8];
                return trim.mode == OOA_TRIM_CUSTOM
                    && (std::abs (trim.surround_db.value) > 0 || std::abs (trim.height_db.value) > 0
                        || std::abs (trim.balance_listener.value) > 0 || std::abs (trim.balance_top_bottom.value) > 0);
            }
        return false;
    }

    struct Endpoint
    {
        float gain = 0;
        Position point {};
        bool indirect = false;
    };

    struct Voice
    {
        Endpoint from, to;
        int64_t start = 0;
        uint32_t duration = 0;
        bool active = false;

        float phase (int64_t sample) const
        {
            return duration == 0 || sample >= start + duration ? 1.0f
                : static_cast<float> (sample - start + 1) / static_cast<float> (duration + 1);
        }

        Position position (float t) const
        {
            return { std::lerp (from.point.x, to.point.x, t), std::lerp (from.point.y, to.point.y, t),
                     std::lerp (from.point.z, to.point.z, t) };
        }

        Spatial::Position direction (float t) const
        {
            const auto p = position (t);
            auto result = Spatial::fromCartesian ({ 2 * p.x - 1, p.z, 2 * p.y - 1 });
            result.distance = 1;
            return result;
        }

        void activate (const ooa_update_view& update, std::span<const ooa_control_view> controls, bool lfe)
        {
            // D+1 interpolation starts at the actual preceding sample, even on interruption.
            const auto t = phase (update.begin_sample - 1);
            from = { std::lerp (from.gain, to.gain, t), position (t), to.indirect || (from.indirect && t < 1) };
            start = update.begin_sample;
            duration = update.ramp_samples;
            const auto& s = *update.effective_state;
            to = { 0, from.point, false };
            if (s.active)
            {
                to.gain = static_cast<float> (std::pow (10.0, s.gain_db.value / 20.0));
                to.point = { static_cast<float> (s.position.x), static_cast<float> (s.position.y),
                             static_cast<float> (s.position.z) };
                to.indirect = ! lfe && needsRoom (update, controls);
                if (! active) from.point = to.point;
            }
            active = s.active != 0;
        }
    };

    std::vector<Voice> voices;
    NativeFallback fallback = NativeFallback::none;
};
}
