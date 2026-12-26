#include "i18n/TranslationManager.h"
#include "SystemNowPlayingService.h"
#include "PlayerAppleEvents.h"
#import "media/MediaChangeObserver.h"

#if MOONWAKE_ENABLE_MEDIAREMOTE_ADAPTER
#include "PrivateSystemPlayer.h"
#endif

namespace
{
using Descriptor = NSAppleEventDescriptor;
using Command = SystemMediaCommand;
using Status = SystemPlayerStatus;
constexpr auto music = "com.apple.Music";
constexpr auto spotify = "com.spotify.client";

Status statusForError (OSStatus error)
{
    switch (error)
    {
        case procNotFound: return Status::notRunning;
        case errAEEventWouldRequireUserConsent: return Status::permissionRequired;
        case errAEEventNotPermitted: return Status::denied;
        case errAETimeout: return Status::timedOut;
        case errAEEventNotHandled: return Status::unavailable;
        case noErr:
        case errAENoSuchObject: return Status::noMedia;
        default: return Status::failed;
    }
}

juce::String readError (Status status, const juce::String& player)
{
    switch (status)
    {
        case Status::notRunning: return I18n::tr ("status.open") + player + I18n::tr ("status.toSeeSongDetails");
        case Status::permissionRequired: return I18n::tr ("status.choose") + player + I18n::tr ("status.inPlaybackSystemPlayerToAllowAccess");
        case Status::denied: return I18n::tr ("status.allowMoonwakeToControl") + player + I18n::tr ("status.inPrivacySecurityAutomation");
        case Status::timedOut: return player + I18n::tr ("status.tookTooLongToRespond");
        case Status::unavailable: return I18n::tr ("status.songDetailsAreUnavailableFrom") + player + ".";
        case Status::failed: return I18n::tr ("status.couldNotReadSongDetailsFrom") + player + ".";
        case Status::skipped:
        case Status::noSession:
        case Status::noMedia:
        case Status::changed:
        case Status::paused:
        case Status::playing: return {};
    }
    return {};
}

SystemPlayerUpdate emptyUpdate (Status status)
{
    SystemPlayerUpdate update;
    update.diagnostics.publicPlayer = status;
    return update;
}

class Player
{
public:
    explicit Player (const juce::String& id) : isSpotify (id == spotify)
    {
        if (id != music && ! isSpotify) return;
        auto* apps = [NSRunningApplication runningApplicationsWithBundleIdentifier:
                      isSpotify ? @"com.spotify.client" : @"com.apple.Music"];
        if (apps.count == 1 && apps.firstObject.processIdentifier > 0)
        {
            process = apps.firstObject;
            target = [Descriptor descriptorWithProcessIdentifier:process.processIdentifier];
        }
    }

    OSStatus access (bool request) const
    {
        if (! target || process.terminated) return procNotFound;
        return AEDeterminePermissionToAutomateTarget (target.aeDesc, kAECoreSuite, kAEGetData, request);
    }

    SystemPlayerUpdate read (const juce::String& id, const juce::String& oldTrack)
    {
        const auto permission = access (false);
        if (permission != noErr) return emptyUpdate (statusForError (permission));
        SystemPlayerUpdate result;
        const auto state = enumeration (get ('pPlS'));
        if (last != noErr) return emptyUpdate (statusForError (last));
        if (state == 'kPSS') return emptyUpdate (Status::noMedia);
        if (state != 'kPSP' && state != 'kPSp' && state != 'kPSF' && state != 'kPSR')
            return emptyUpdate (Status::unavailable);
        auto& fields = result.fields;
        const auto key = trackId();
        if (timedOut) return emptyUpdate (Status::timedOut);
        const auto title = string (get ('pnam', true));
        if (title.trim().isEmpty()) return emptyUpdate (statusForError (last));
        fields.set ("title", title);
        fields.set ("bundleIdentifier", id);
        fields.set ("playing", state != 'kPSp');
        result.diagnostics.publicPlayer = state == 'kPSp' ? Status::paused : Status::playing;
        fields.set ("uniqueIdentifier", key);
        fields.set ("artist", string (get ('pArt', true)));
        fields.set ("album", string (get ('pAlb', true)));
        const auto duration = get ('pDur', true).doubleValue / (isSpotify ? 1000.0 : 1.0);
        fields.set ("durationMicros", duration * 1.0e6);
        auto* position = [get ('pPos') coerceToDescriptorType:typeIEEE64BitFloatingPoint];
        fields.set ("prohibitsSeek", position == nil || key.isEmpty());
        if (position)
        {
            fields.set ("elapsedTimeMicros", position.doubleValue * 1.0e6);
            fields.set ("timestampEpochMicros", NSDate.date.timeIntervalSince1970 * 1.0e6);
        }
        if (auto* shuffle = [get (isSpotify ? 'pShu' : 'pShE') coerceToDescriptorType:typeBoolean])
            fields.set ("shuffleMode", shuffle.booleanValue ? 2 : 1);
        if (isSpotify)
        {
            if (auto* repeat = [get ('pRep') coerceToDescriptorType:typeBoolean])
                fields.set ("repeatMode", repeat.booleanValue ? 3 : 1);
        }
        else
        {
            const auto repeat = enumeration (get ('pRpt'));
            if (repeat == 'kRp1' || repeat == 'kAll' || repeat == 'kRpO')
                fields.set ("repeatMode", repeat == 'kRp1' ? 2 : repeat == 'kAll' ? 3 : 1);
        }
        if (timedOut) return emptyUpdate (Status::timedOut);
        const auto observed = key.isNotEmpty() ? trackId() : string (get ('pnam', true));
        if (last != noErr) return emptyUpdate (statusForError (last));
        if (observed != (key.isNotEmpty() ? key : title)) return emptyUpdate (Status::changed);
        if (! isSpotify && (key.isEmpty() || oldTrack != id + "|" + key))
        {
            readArtwork (fields);
            if (fields.contains ("artworkData")
                && (key.isNotEmpty() ? key != trackId() : title != string (get ('pnam', true))))
                return emptyUpdate (timedOut ? Status::timedOut : Status::changed);
        }
        return result;
    }

    bool control (const SystemNowPlayingSnapshot& snapshot, Command action, double seconds)
    {
        if (access (false) != noErr) return false;
        const AEEventClass code = isSpotify ? 'spfy' : 'hook';
        switch (action)
        {
            case Command::next: return command (code, 'Next');
            case Command::previous: return command (code, 'Prev');
            case Command::togglePlayback: return command (code, 'PlPs');
            case Command::seek:
            {
                const auto key = trackId();
                if (key.isEmpty() || ! snapshot.identity.startsWith (snapshot.source + "|" + key + "|")) return false;
                return set ('pPos', [Descriptor descriptorWithDouble:seconds]);
            }
            case Command::toggleShuffle:
                return set (isSpotify ? 'pShu' : 'pShE', [Descriptor descriptorWithBoolean:snapshot.shuffleMode == 1]);
            case Command::cycleRepeat:
                if (isSpotify) return set ('pRep', [Descriptor descriptorWithBoolean:snapshot.repeatMode == 1]);
                return set ('pRpt', [Descriptor descriptorWithEnumCode:snapshot.repeatMode == 1 ? 'kAll'
                                                                      : snapshot.repeatMode == 3 ? 'kRp1' : 'kRpO']);
        }
        return false;
    }

private:
    static OSType enumeration (Descriptor* value)
    {
        return value.descriptorType == typeType ? value.typeCodeValue : value.enumCodeValue;
    }

    static juce::String string (Descriptor* value)
    {
        if (! value || value.descriptorType == typeType || value.descriptorType == typeNull) return {};
        auto* text = value.stringValue;
        return text && text.length <= 4096 ? juce::String::fromUTF8 (text.UTF8String) : juce::String {};
    }

    juce::String trackId() { return string (get (isSpotify ? 'ID  ' : 'pPIS', true)); }
    Descriptor* object (OSType key, bool onTrack = false)
    {
        auto* root = [Descriptor nullDescriptor];
        return PlayerAppleEvents::property (onTrack ? PlayerAppleEvents::property (root, 'pTrk') : root, key);
    }

    Descriptor* issue (AEEventClass suite, AEEventID action, Descriptor* subject = nil, Descriptor* value = nil)
    {
        if (timedOut || ! target || process.terminated) { last = procNotFound; return nil; }
        auto* event = [Descriptor appleEventWithEventClass:suite eventID:action targetDescriptor:target
                             returnID:kAutoGenerateReturnID transactionID:kAnyTransactionID];
        if (subject) [event setParamDescriptor:subject forKeyword:keyDirectObject];
        if (value) [event setParamDescriptor:value forKeyword:keyAEData];
        auto* response = PlayerAppleEvents::send (event, 180, last);
        timedOut = last == errAETimeout;
        return response;
    }

    Descriptor* get (OSType key, bool onTrack = false)
    {
        auto* subject = object (key, onTrack);
        return subject ? issue (kAECoreSuite, kAEGetData, subject) : nil;
    }
    bool set (OSType key, Descriptor* value)
    {
        auto* subject = object (key);
        if (! subject || ! value) return false;
        issue (kAECoreSuite, kAESetData, subject, value);
        return last == noErr;
    }
    bool command (AEEventClass suite, AEEventID action)
    {
        issue (suite, action);
        return last == noErr;
    }
    void readArtwork (juce::NamedValueSet& fields)
    {
        auto* current = object ('pTrk');
        if (! current) return;
        auto* index = [Descriptor descriptorWithInt32:1];
        AEDesc owner = *current.aeDesc, first = *index.aeDesc, spec {};
        if (CreateObjSpecifier ('cArt', &owner, formAbsolutePosition, &first, false, &spec) != noErr) return;
        auto* artwork = [[Descriptor alloc] initWithAEDescNoCopy:&spec];
        auto* raw = PlayerAppleEvents::property (artwork, 'pRaw');
        auto* data = raw ? issue (kAECoreSuite, kAEGetData, raw).data : nil;
        if (data.length > 0 && data.length <= 8 * 1024 * 1024)
            fields.set ("artworkData", juce::var (data.bytes, data.length));
    }
    NSRunningApplication* process = nil;
    Descriptor* target = nil;
    OSStatus last = noErr;
    bool isSpotify, timedOut = false;
};

class MacSystemPlayer final : public SystemPlayerAdapter
{
public:
    void setChangeHandler (std::function<void()> handler) override
    {
        changed = ^{ handler(); };
    }

    void reset() override
    {
        lastTrack.clear();
        observer = nil;
    }

    SystemPlayerUpdate read (const juce::String& preferred) override
    {
        @autoreleasepool
        {
            SystemPlayerUpdate result;
            if (changed && (! observer || observing != preferred))
            {
                NSMutableArray* names = [NSMutableArray array];
                if (preferred.isEmpty() || preferred == music) [names addObject:@"com.apple.Music.playerInfo"];
                if (preferred.isEmpty() || preferred == spotify) [names addObject:@"com.spotify.client.PlaybackStateChanged"];
                observer = [[MWMediaChangeObserver alloc] initWithCenter:NSDistributedNotificationCenter.defaultCenter
                    names:names changed:changed];
                observing = preferred;
            }
            for (const auto& player : SystemPlayers::targets())
            {
                if (preferred.isNotEmpty() && player.id != preferred) continue;
                auto update = Player (player.id).read (player.id, lastTrack);
                const auto status = update.diagnostics.publicPlayer;
                if (! SystemPlayers::prefer (status, result.diagnostics.publicPlayer)) continue;
                if (preferred.isNotEmpty()) update.error = readError (status, player.name);
                result = std::move (update);
                if (status == Status::playing) break;
            }
            if (result.diagnostics.publicPlayer == Status::skipped)
            {
                result.diagnostics.publicPlayer = Status::unavailable;
                result.error = I18n::tr ("status.chooseAnAvailablePlayerInPlaybackSystemPlayer");
            }
            lastTrack = result.fields["bundleIdentifier"].toString() + "|" + result.fields["uniqueIdentifier"].toString();
            return result;
        }
    }

    bool send (const SystemNowPlayingSnapshot& state, SystemMediaCommand command, double position) override
    {
        @autoreleasepool
        {
            return Player (state.source).control (state, command, position);
        }
    }
private:
    juce::String lastTrack, observing;
    void (^changed)() = nil;
    MWMediaChangeObserver* observer = nil;
};
}

std::unique_ptr<SystemPlayerAdapter> SystemPlayers::create()
{
   #if MOONWAKE_ENABLE_MEDIAREMOTE_ADAPTER
    return createPrivateSystemPlayer (nil, std::make_unique<MacSystemPlayer>());
   #else
    return std::make_unique<MacSystemPlayer>();
   #endif
}

std::vector<SystemPlayerTarget> SystemPlayers::targets() { return { { music, "Music" }, { spotify, "Spotify" } }; }
void SystemPlayers::requestAccess (juce::String id, std::function<void (juce::Result)> done)
{
    dispatch_async (dispatch_get_global_queue (QOS_CLASS_USER_INITIATED, 0), ^{
        @autoreleasepool
        {
            const auto status = Player (id).access (true);
            dispatch_async (dispatch_get_main_queue(), ^{
                const auto name = id == music ? "Music" : "Spotify";
                const auto detail = readError (statusForError (status), name);
                done (status == noErr ? juce::Result::ok() : juce::Result::fail (status == procNotFound
                    ? I18n::tr ("status.openThePlayerThenSelectItAgain") : detail.isNotEmpty() ? detail : I18n::tr ("status.couldNotAuthoriseThePlayer")));
            });
        }
    });
}
