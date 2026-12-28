#include "AssociatedVideoWindow.h"
#include "skin/SkinTokenStore.h"
#include "i18n/TranslationManager.h"
#if MOONWAKE_OBJECT_AUDIO
 #include "app/MoviePresentation.h"
#endif
#include <juce_gui_extra/juce_gui_extra.h>
#import <AVFoundation/AVFoundation.h>
#import <AppKit/AppKit.h>
#include <algorithm>
#include <atomic>
#include <cmath>

struct AssociatedVideoWindow::Surface final : juce::NSViewComponent
{
    Surface()
    {
        layer = [AVPlayerLayer playerLayerWithPlayer:nil];
        layer.videoGravity = AVLayerVideoGravityResizeAspect;
        host.wantsLayer = YES;
        attach (layer);
        setView ((__bridge void*) host);
        I18n::bind (*this, [this] { setTitle (I18n::tr ("help.video.title")); });
    }

    void attach (CALayer* picture)
    {
        picture.frame = host.bounds;
        picture.autoresizingMask = kCALayerWidthSizable | kCALayerHeightSizable;
        host.layer.sublayers = @[ picture ];
    }

    void releasePlayer()
    {
       #if MOONWAKE_OBJECT_AUDIO
        if (movie)
        {
            attach (layer);
            movie.reset();
        }
       #endif
        [player pause];
        layer.player = nil;
        [player replaceCurrentItemWithPlayerItem:nil];
        player = nil;
        activeFile = juce::File();
        pendingSeek.reset();
        failure = Failure::none;
        failureDetail.clear();
    }

    void open (const VideoAssociation& association, [[maybe_unused]] int streamIndex)
    {
        releasePlayer();
        const auto& file = association.file;
        activeFile = file;
       #if MOONWAKE_OBJECT_AUDIO
        if (association.embedded)
        {
            movie = std::make_unique<MoviePresentation> (file.getFullPathName().toStdString(), streamIndex);
            attach (movie->layer());
            return;
        }
       #endif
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

    NSView* host = [[NSView alloc] init];
   #if MOONWAKE_OBJECT_AUDIO
    std::unique_ptr<MoviePresentation> movie;
   #endif
    AVPlayerLayer* layer = nil;
    AVPlayer* player = nil;
    juce::File activeFile;
    std::shared_ptr<std::atomic_bool> pendingSeek, missingVideo;
    enum class Failure { none, movie, player };
    Failure failure = Failure::none;
    juce::String failureDetail;
};

AssociatedVideoWindow::AssociatedVideoWindow()
    : DocumentWindow (I18n::tr ("help.video.title"), juce::Colours::black, allButtons, false),
      surface (std::make_unique<Surface>())
{
    I18n::bind (*this, [this] { refreshTitle(); });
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

void AssociatedVideoWindow::applySkin (const SkinTokenStore* tokens, bool dark)
{
    auto colour = juce::Colours::black;
    int inset = 0;
    if (tokens)
    {
        const auto* background = tokens->find<juce::Colour> (dark ? "colors.video.dark.background"
                                                                   : "colors.video.light.background");
        if (! background) background = tokens->find<juce::Colour> ("colors.video.background");
        if (background) colour = background->withAlpha (1.0f);
        if (const auto* value = tokens->find<double> ("metrics.video.inset"))
            inset = juce::roundToInt (std::clamp (*value, 0.0, 64.0));
    }
    setBackgroundColour (colour);
    surface->host.layer.backgroundColor = [NSColor colorWithSRGBRed:colour.getFloatRed() green:colour.getFloatGreen()
                                                                   blue:colour.getFloatBlue() alpha:1.0].CGColor;
    if (std::exchange (contentInset, inset) != inset) DocumentWindow::resized();
}

juce::BorderSize<int> AssociatedVideoWindow::getContentComponentBorder() const
{
    const auto border = DocumentWindow::getContentComponentBorder();
    const auto area = border.subtractedFrom (getLocalBounds());
    const auto inset = std::min (contentInset, std::max (0, std::min (area.getWidth(), area.getHeight()) / 4));
    return juce::BorderSize<int> (inset).addedTo (border);
}

void AssociatedVideoWindow::update (const juce::String& trackKey, const std::optional<VideoAssociation>& association,
                                    double seconds, bool playing, double length, double playbackRate, int selectedAudioStream)
{
    if (key != trackKey || audioStream != selectedAudioStream) surface->releasePlayer();
    key = trackKey;
    audioStream = selectedAudioStream;
    linked = association;
    position = seconds;
    running = playing;
    duration = length;
    rate = std::isfinite (playbackRate) && playbackRate > 0 ? playbackRate : 1;
    refresh();
}

void AssociatedVideoWindow::refreshTitle()
{
    if (! linked || key.isEmpty()) return setName (I18n::tr ("help.video.title"));
    switch (surface->failure)
    {
        case Surface::Failure::movie:
            return setName (I18n::mediaError (surface->failureDetail));
        case Surface::Failure::player:
        {
            auto message = I18n::format ("help.video.playFailed", {{"file", linked->file.getFileName()}});
            if (surface->failureDetail.isNotEmpty()) message += ": " + surface->failureDetail;
            return setName (message);
        }
        case Surface::Failure::none:
            return setName (I18n::format ("help.video.caption", {{"name", linked->file.getFileNameWithoutExtension()}}));
    }
}

void AssociatedVideoWindow::refresh()
{
    if (! surface) return;
    if (! isShowing() || isMinimised() || ! linked || key.isEmpty())
    {
        if (surface->activeFile != juce::File {}) surface->releasePlayer();
        if (! linked || key.isEmpty()) setName (I18n::tr ("help.video.title"));
        return;
    }
    if (surface->activeFile != linked->file)
    {
        try { surface->open (*linked, audioStream); }
        catch (const std::exception& e)
        {
            surface->failure = Surface::Failure::movie;
            surface->failureDetail = juce::String::fromUTF8 (e.what());
            refreshTitle();
            if (onError) onError (getName());
            return;
        }
        refreshTitle();
    }

    if (surface->failure != Surface::Failure::none) return;
   #if MOONWAKE_OBJECT_AUDIO
    if (surface->movie)
    {
        const auto error = surface->movie->update (position + linked->offsetSeconds, running ? rate : 0.0);
        if (! error.empty())
        {
            surface->failure = Surface::Failure::movie;
            surface->failureDetail = juce::String::fromUTF8 (error.c_str());
            refreshTitle();
            if (onError) onError (getName());
        }
        return;
    }
   #endif
    AVPlayer* player = surface->player;
    AVPlayerItem* item = player.currentItem;
    if (item.status == AVPlayerItemStatusFailed || player.status == AVPlayerStatusFailed
        || surface->missingVideo->load())
    {
        surface->failure = Surface::Failure::player;
        [player pause];
        NSError* error = item.error != nil ? item.error : player.error;
        if (error != nil) surface->failureDetail = juce::String::fromUTF8 (error.localizedDescription.UTF8String);
        refreshTitle();
        if (onError) onError (getName());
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

void AssociatedVideoWindow::show (bool takeFocus)
{
    if (! isOnDesktop()) addToDesktop();
    setMinimised (false);
    setVisible (true);
    toFront (takeFocus);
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
