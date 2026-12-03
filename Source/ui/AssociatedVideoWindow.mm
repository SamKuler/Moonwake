#include "AssociatedVideoWindow.h"
#include <juce_gui_extra/juce_gui_extra.h>
#import <AVFoundation/AVFoundation.h>
#import <AppKit/AppKit.h>
#include <atomic>
#include <cmath>

struct AssociatedVideoWindow::Surface final : juce::NSViewComponent
{
    Surface()
    {
        NSView* host = [[NSView alloc] init];
        layer = [AVPlayerLayer playerLayerWithPlayer:nil];
        layer.videoGravity = AVLayerVideoGravityResizeAspect;
        host.layer = layer;
        host.wantsLayer = YES;
        setView ((__bridge void*) host);
        setTitle ("Associated video");
    }

    void releasePlayer()
    {
        [player pause];
        layer.player = nil;
        [player replaceCurrentItemWithPlayerItem:nil];
        player = nil;
        activeFile = juce::File();
        pendingSeek.reset();
        errorReported = false;
    }

    void open (const juce::File& file)
    {
        releasePlayer();
        activeFile = file;
        NSString* path = [NSString stringWithUTF8String:file.getFullPathName().toRawUTF8()];
        AVURLAsset* asset = [AVURLAsset URLAssetWithURL:[NSURL fileURLWithPath:path] options:nil];
        auto missing = std::make_shared<std::atomic_bool> (false);
        missingVideo = missing;
        if (@available (macOS 12.0, *))
            [asset loadTracksWithMediaType:AVMediaTypeVideo completionHandler:^(NSArray<AVAssetTrack*>* tracks, NSError* error) {
                missing->store (error == nil && tracks.count == 0);
            }];
        player = [[AVPlayer alloc] initWithPlayerItem:[AVPlayerItem playerItemWithAsset:asset]];
        player.muted = YES;
        player.volume = 0;
        player.actionAtItemEnd = AVPlayerActionAtItemEndPause;
        layer.player = player;
    }

    AVPlayerLayer* layer = nil;
    AVPlayer* player = nil;
    juce::File activeFile;
    std::shared_ptr<std::atomic_bool> pendingSeek, missingVideo;
    bool errorReported = false;
};

AssociatedVideoWindow::AssociatedVideoWindow()
    : DocumentWindow ("Associated video", juce::Colours::black, allButtons, false),
      surface (std::make_unique<Surface>())
{
    setUsingNativeTitleBar (true);
    setResizable (true, false);
    setContentNonOwned (surface.get(), false);
    centreWithSize (720, 405);
}

AssociatedVideoWindow::~AssociatedVideoWindow()
{
    surface->releasePlayer();
    clearContentComponent();
}

void AssociatedVideoWindow::update (const juce::String& trackKey, const std::optional<VideoAssociation>& association,
                                    double seconds, bool playing, double length, double playbackRate)
{
    if (key != trackKey) surface->releasePlayer();
    key = trackKey;
    linked = association;
    position = seconds;
    running = playing;
    duration = length;
    rate = std::isfinite (playbackRate) && playbackRate > 0 ? playbackRate : 1;
    refresh();
}

void AssociatedVideoWindow::refresh()
{
    if (! surface) return;
    if (! isShowing() || isMinimised() || ! linked || key.isEmpty())
    {
        if (surface->player != nil) surface->releasePlayer();
        if (! linked || key.isEmpty()) setName ("Associated video");
        return;
    }
    if (surface->activeFile != linked->file)
    {
        surface->open (linked->file);
        setName (linked->file.getFileNameWithoutExtension() + juce::String::fromUTF8 (" — Associated video"));
    }

    AVPlayer* player = surface->player;
    AVPlayerItem* item = player.currentItem;
    if (item.status == AVPlayerItemStatusFailed || player.status == AVPlayerStatusFailed
        || surface->missingVideo->load())
    {
        if (! surface->errorReported)
        {
            surface->errorReported = true;
            [player pause];
            auto message = "Could not play video " + linked->file.getFileName();
            NSError* error = item.error != nil ? item.error : player.error;
            if (error != nil) message += ": " + juce::String::fromUTF8 (error.localizedDescription.UTF8String);
            setName (message);
            if (onError) onError (message);
        }
        return;
    }
    if (item.status != AVPlayerItemStatusReadyToPlay) return;
    const auto target = videoSyncTarget (position, running, duration, linked->offsetSeconds,
                                         CMTimeGetSeconds (item.duration), CMTimeGetSeconds (player.currentTime));
    if (! target.playing && player.rate > 0) [player pause];
    if (surface->pendingSeek && surface->pendingSeek->load()) return;
    if (target.seek)
    {
        auto pending = std::make_shared<std::atomic_bool> (true);
        surface->pendingSeek = pending;
        [player seekToTime:CMTimeMakeWithSeconds (target.position, 60000)
           toleranceBefore:kCMTimeZero toleranceAfter:kCMTimeZero
           completionHandler:^(BOOL) { pending->store (false); }];
    }
    if (target.playing && ! juce::approximatelyEqual (player.rate, static_cast<float> (rate))) player.rate = static_cast<float> (rate);
}

void AssociatedVideoWindow::show()
{
    if (! isOnDesktop()) addToDesktop();
    setMinimised (false);
    setVisible (true);
    toFront (true);
    refresh();
}

void AssociatedVideoWindow::hide()
{
    setVisible (false);
    refresh();
}

void AssociatedVideoWindow::toggleFullScreen()
{
    show();
    setFullScreen (! isFullScreen());
}

bool AssociatedVideoWindow::keyPressed (const juce::KeyPress& keyPress)
{
    if (keyPress == juce::KeyPress::escapeKey && isFullScreen())
    {
        setFullScreen (false);
        return true;
    }
    return DocumentWindow::keyPressed (keyPress);
}
