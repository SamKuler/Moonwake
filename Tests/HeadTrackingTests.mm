#include "audio/HeadMotionReference.h"
#include "audio/HeadTrackerHID.h"
#include "audio/MonitorRenderer.h"
#include "audio/AppleSpatialMixer.h"
#include "audio/SpatialPanner.h"
#include "audio/SpatialHeadphones.h"
#include "audio/HeadphonePage.h"
#include "fixtures/LibraryAudioBackend.h"

#include <cmath>

namespace Spatial
{
class HeadTrackingTests final : public juce::UnitTest
{
public:
    HeadTrackingTests() : UnitTest ("Head tracking", "audio") {}

    void runTest() override
    {
        const simd_double3 x { 1, 0, 0 }, y { 0, 1, 0 }, z { 0, 0, 1 };
        constexpr auto radians = std::numbers::pi / 180;
        const auto initial = simd_mul (simd_quaternion (132 * radians, z), simd_quaternion (-24 * radians, x));
        HeadMotionReference reference;
        beginTest ("Relative attitude uses the first frame as forward across the yaw seam");
        const auto neutral = reference.measure (initial);
        expect (neutral.live() && neutral.yaw == 0 && neutral.pitch == 0 && neutral.roll == 0);
        const auto turn = simd_mul (initial, simd_quaternion (-90 * radians, z));
        const auto right = reference.measure (turn);
        expectWithinAbsoluteError (right.yawDegrees(), 90.f, .01f);
        expectWithinAbsoluteError (right.pitchDegrees(), 0.f, .01f);
        const auto tilted = simd_mul (turn, simd_quaternion (28 * radians, x));
        const auto banked = simd_mul (tilted, simd_quaternion (18 * radians, y));
        const auto head = reference.measure (banked);
        expectWithinAbsoluteError (head.yawDegrees(), 90.f, .01f);
        expectWithinAbsoluteError (head.pitchDegrees(), 28.f, .01f);
        expectWithinAbsoluteError (head.rollDegrees(), 18.f, .01f);
        const auto inFront = relativeToListener ({ 90, 28 }, head.yawDegrees(), head.pitchDegrees(), head.rollDegrees());
        expectWithinAbsoluteError (inFront.azimuth, 0.f, .001f);
        expectWithinAbsoluteError (inFront.elevation, 0.f, .001f);
        const auto up = relativeToListener ({ 90, 0 }, 0, 0, 18);
        expectWithinAbsoluteError (up.elevation, 18.f, .001f);
        reference.reset();
        const auto centre = reference.measure (banked);
        expect (centre.live() && centre.yaw == 0 && centre.pitch == 0 && centre.roll == 0);

        beginTest ("Listener axes match the inverse sensor rotation through compound turns and vertical pitch");
        for (const auto yaw : { -179., -75., 0., 60., 179. })
            for (const auto pitch : { -90., -52., 0., 43., 90. })
                for (const auto roll : { -37., 0., 28. })
                {
                    const auto rotation = simd_mul (simd_mul (simd_quaternion (-yaw * radians, z),
                                                              simd_quaternion (pitch * radians, x)),
                                                    simd_quaternion (roll * radians, y));
                    const auto measured = reference.measure (simd_mul (banked, rotation));
                    for (const auto& [axis, source] : std::array { std::pair { x, Position { 90, 0 } },
                                                                   std::pair { y, Position { 0, 0 } },
                                                                   std::pair { z, Position { 0, 90 } } })
                    {
                        const auto expected = simd_act (simd_inverse (rotation), axis);
                        const auto p = toCartesian (relativeToListener (source, measured.yawDegrees(),
                                                                         measured.pitchDegrees(), measured.rollDegrees()));
                        // Sensor axes are right, forward, up. The room uses right, up, back.
                        const simd_double3 actual { p.x, -p.z, p.y };
                        expectWithinAbsoluteError (simd_distance (actual, expected), 0., 1.e-5);
                    }
                }

        beginTest ("A late or disconnected sample cannot move the listener and reconnection establishes a new forward direction");
        std::atomic<HeadPose> pose { HeadPose { TrackingState::waiting } };
        MotionReceiver receiver (pose);
        receiver.receive (initial, 1, 1);
        receiver.receive (turn, 1.01, 1.02);
        expect (pose.load() == right);
        receiver.receive (initial, 1.005, 1.03);
        expect (pose.load() == right);
        receiver.check (1.7, TrackingState::waiting);
        expect (pose.load().state == TrackingState::waiting);
        receiver.receive (initial, 1.05, 1.71);
        expect (! pose.load().live());
        receiver.receive (tilted, 1.8, 1.8);
        expect (pose.load() == neutral);
        receiver.connection (false);
        receiver.receive (turn, 2., 2.);
        expect (pose.load().state == TrackingState::noSensor);
        receiver.connection (true);
        expect (pose.load().state == TrackingState::waiting);
        receiver.receive (turn, 2.05, 2.05);
        expect (pose.load() == neutral);
        receiver.recenter();
        receiver.receive (banked, 2.10, 2.10);
        expect (pose.load() == neutral);
        receiver.check (2.2, TrackingState::denied);
        expect (pose.load().state == TrackingState::denied);
        receiver.receive (tilted, 2.25, 2.25);
        expect (pose.load().state == TrackingState::denied);
        receiver.stop();
        receiver.receive (tilted, 2.3, 2.3);
        expect (pose.load().state == TrackingState::denied);

        beginTest ("Stationary sensor noise holds the binaural filters while slow movement accumulates");
        {
            std::atomic<HeadPose> output {};
            MotionReceiver sensor (output);
            sensor.receive (initial, 5., 5.);
            for (int n = 1; n <= 80; ++n)
            {
                const auto t = 5. + n * .01;
                const auto noise = simd_quaternion ((n % 2 ? .04 : -.04) * radians, z);
                sensor.receive (simd_mul (initial, noise), t, t);
            }
            expect (output.load() == neutral);
            sensor.check (5.81, TrackingState::waiting);
            expect (output.load().live());
            expect (sensor.statistics().samples == 81 && sensor.statistics().updates == 1);
            for (int n = 1; n <= 20; ++n)
                sensor.receive (simd_mul (initial, simd_quaternion (-n * .02 * radians, z)), 6. + n * .01, 6. + n * .01);
            expectWithinAbsoluteError (output.load().yawDegrees(), .4f, .1f);
            sensor.receive (simd_quaternion (0., 0., 0., 0.), 6.21, 6.21);
            expectWithinAbsoluteError (output.load().yawDegrees(), .4f, .1f);
            sensor.receive (turn, 6.22, 6.22);
            expect (output.load() == right);
            expect (sensor.statistics().invalid == 1 && sensor.statistics().timeouts == 0);
            sensor.check (7., TrackingState::waiting);
            sensor.check (7.2, TrackingState::waiting);
            expect (sensor.statistics().timeouts == 1);
        }

        for (auto mode : { MonitorMode::binaural, MonitorMode::apple })
            if (mode != MonitorMode::apple || AppleSpatialMixer::available())
            {
                checkMovingStereo (mode);
                checkLiveRoute (mode, right);
            }

        beginTest ("The Bluetooth output, sensor serial and v1 tracker identity must select the same headphones");
        const HID::Address address { 2, 0x11, 0x22, 0x33, 0x44, 0xab };
        expect (HID::bluetoothAddress ("02-11-22-33-44-AB:output") == address);
        expect (HID::bluetoothAddress ("02:11:22:33:44:ab") == address);
        expect (! HID::bluetoothAddress ("02-11-22-33-44-AB:input"));
        expect (! HID::bluetoothAddress ("BuiltInSpeakerDevice"));
        std::array<uint8_t, 40> info { 2 };
        constexpr std::string_view magic = "#AndroidHeadTracker#1.0";
        std::copy (magic.begin(), magic.end(), info.begin() + 1);
        info[32] = 'B';
        info[33] = 'T';
        std::copy (address.begin(), address.end(), info.begin() + 34);
        expect (HID::paired (info, address));
        info.back() ^= 1;
        expect (! HID::paired (info, address));
        info.back() ^= 1;
        info[21] = '2';
        expect (! HID::paired (info, address));

        beginTest ("Head tracker packets use one rotation vector and rebase on a sensor discontinuity");
        std::atomic<HeadPose> output {};
        MotionReceiver sensor (output);
        std::array<uint8_t, 14> packet { 1 };
        const auto submit = [&] (double time)
        {
            const auto sample = HID::decode (packet);
            expect (sample.has_value());
            if (sample) sensor.receive (sample->attitude, time, time, sample->frame);
            return output.load();
        };
        packet.back() = 127;
        expect (submit (1.) == neutral);
        packet[6] = 0xc0; // -16384 around Z, zero angular velocity.
        const auto hidRight = submit (1.04);
        expectWithinAbsoluteError (hidRight.yawDegrees(), 90.f, .01f);
        expectWithinAbsoluteError (hidRight.pitchDegrees(), 0.f, .01f);
        packet = { 1, 0x44, 0x31, 0x44, 0x31, 0xbc, 0xce, 0, 0, 0, 0, 0, 0, 127 };
        const auto combined = submit (1.08); // 120 degrees about (1, 1, -1).
        expectWithinAbsoluteError (combined.yawDegrees(), 90.f, .02f);
        expectWithinAbsoluteError (combined.rollDegrees(), 90.f, .02f);
        packet.back() = 0;
        expect (submit (1.06) == combined);
        expect (submit (1.12) == neutral);
        expect (HID::decode (std::span (packet).subspan (1)).has_value());
        expect (! HID::decode (std::span (packet).first (12)));
        packet[0] = 2;
        expect (! HID::decode (packet));
        packet = { 1, 0xff, 0x7f, 0xff, 0x7f };
        expect (! HID::decode (packet));

        beginTest ("Stereo, virtual surround and native objects respond without changing the saved controls");
        for (int kind = 0; kind < 3; ++kind)
            checkRenderer (kind, hidRight);
    }

private:
    void checkLiveRoute (MonitorMode mode, HeadPose turn)
    {
        beginTest (monitorModeDisplayName (mode) + " tracks the headphone output across library and live inputs");
        auto backend = std::make_unique<LibraryAudioBackend> (2);
        auto& device = *backend;
        AudioEngine engine (std::move (backend));
        expect (engine.initialise().isEmpty());
        expect (engine.setMonitorMode (mode).isEmpty());
        // Supply a calibrated sensor without opening a physical tracker or a capture device.
        auto& tracker = engine.headTracking();
        tracker.pose.store (turn);
        const auto attachments = device.callbackAttachments;
        expect (engine.selectLiveInput ("fixture-input").isEmpty());
        expect (engine.supportsHeadTracking() && tracker.read() == turn);
        expectEquals (device.callbackAttachments, attachments);
        expect (engine.setOutputLayout (OutputLayout::nineOneFour).isEmpty());
        expect (engine.getDeviceOutputLayout() == OutputLayout::stereo && tracker.read() == turn);
        expect (engine.selectLiveInput ({}).isEmpty());
        expect (tracker.read() == turn);
        expect (engine.setOutputLayout (OutputLayout::stereo).isEmpty());
        expect (engine.selectLiveInput ("fixture-input").isEmpty());
        expect (engine.setMonitorMode (MonitorMode::speakers).isEmpty());
        expect (! engine.supportsHeadTracking() && tracker.read().state == TrackingState::off);
    }

    void checkMovingStereo (MonitorMode mode)
    {
        beginTest (monitorModeDisplayName (mode) + " keeps stereo audio continuous during live head turns");
        constexpr int rate = 48000, size = 128;
        MonitorRenderer renderer;
        const auto setup = renderer.prepare (mode, juce::AudioChannelSet::stereo(), rate, size);
        if (! setup.wasOk()) { expect (false, setup.getErrorMessage()); return; }
        std::atomic<HeadPose> pose {};
        MotionReceiver sensor (pose);
        Settings settings;
        juce::AudioBuffer<float> input (2, size), out (2, size);
        input.clear();
        double next = 0;
        int silent = 0;
        bool valid = true;
        float peak = 0;
        for (int b = 0; b < 750; ++b)
        {
            const auto seconds = static_cast<double> (b * size) / rate;
            if (seconds >= next)
            {
                sensor.receive (simd_quaternion (std::sin (next * 5), simd_double3 { 0, 0, 1 }), 1 + next, 1 + seconds);
                next += .01;
            }
            for (int i = 0; i < size; ++i)
                input.setSample (0, i, .2f * static_cast<float> (std::sin ((b * size + i) * .13)));
            {
                juce::UnitTestAllocationChecker check (*this);
                valid &= renderer.process (input, out, size, settings, pose.load());
            }
            const float level = out.getMagnitude (0, size);
            valid &= std::isfinite (level);
            peak = std::max (level, peak);
            if (b * size > renderer.latencySamples() + 2048 && level < 1.e-5f) ++silent;
        }
        expect (sensor.statistics().updates > 160);
        expect (valid && peak > .001f && peak < 1.f);
        expectEquals (silent, 0);
    }

    void checkRenderer (int kind, HeadPose pose)
    {
        Panner engine;
        engine.prepare (juce::AudioChannelSet::stereo(), 48000);
        engine.setMonitorMode (MonitorMode::before);
        Settings settings;
        settings.bypassed = kind != 0;
        settings.mode = Mode::point;
        settings.yaw = -35;
        settings.centre.azimuth = 90;
        engine.setSettings (settings);
        constexpr int n = 512;
        juce::AudioBuffer<float> out (2, n);
        HeadphonePage page;
        page.start = 0;
        page.layout = OutputLayout::sevenOne;
        page.pcm.setSize (maximumOutputChannels + 1, n);
        page.pcm.clear();
        const auto side = toAudioChannelSet (page.layout).getChannelIndexForType (juce::AudioChannelSet::rightSurroundSide);
        page.pcm.setSample (side, 0, .5f);
        page.pcm.setSample (maximumOutputChannels, 0, .5f);
        if (kind == 2)
        {
            auto frame = std::make_shared<ObjectAudio::HeadphoneFrame>();
            frame->native.setSize (1, n);
            frame->positions = { { { 90, 0, 1 } } };
            frame->lfe = { false };
            page.controls.resize (n / HeadphonePage::stride, { frame, 0 });
        }
        const auto render = [&] (HeadPose current)
        {
            engine.tracking.pose.store (current);
            engine.reset();
            out.clear();
            out.setSample (0, 0, .5f);
            out.setSample (1, 0, .5f);
            juce::UnitTestAllocationChecker check (*this);
            if (kind == 0) engine.process (out, 0, n, 0.);
            else engine.monitor (out, 0, n, page, 0);
        };
        render ({});
        const juce::AudioBuffer<float> manual (out);
        expect (manual.getRMSLevel (1, 0, n) > manual.getRMSLevel (0, 0, n));
        engine.tracking.pose.store (pose);
        out.clear();
        if (kind == 0) engine.process (out, 0, n, 1.);
        else engine.monitor (out, 0, n, page, 0);
        out.clear();
        out.setSample (0, 0, .5f);
        out.setSample (1, 0, .5f);
        if (kind == 0) engine.process (out, 0, n, 2.);
        else engine.monitor (out, 0, n, page, 0);
        expect (out.getMagnitude (0, n) > .01f);
        out.addFrom (0, 0, out, 1, 0, n, -1.f);
        expect (out.getMagnitude (0, 0, n) < .00001f);
        render ({ TrackingState::waiting });
        for (int c = 0; c < 2; ++c)
        {
            out.addFrom (c, 0, manual, c, 0, n, -1.f);
            expectEquals (out.getMagnitude (c, 0, n), 0.f);
        }
        expect (engine.getSettings() == settings);
    }
};

static HeadTrackingTests headTrackingTests;
}
