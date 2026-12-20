#include "MainComponent.h"
#import <AppKit/AppKit.h>

void MainComponent::promptForBackupPassword (bool importing, const juce::File& file, SessionBackup::Scope scope)
{
    auto* peer = getPeer();
    NSWindow* window = peer ? [(__bridge NSView*) peer->getNativeHandle() window] : nil;
    if (window == nil) { backupBusy = false; return; }

    auto* alert = [NSAlert new];
    const bool workspace = scope == SessionBackup::Scope::workspace;
    alert.messageText = workspace ? (importing ? @"Import this workspace?" : @"Protect your workspace")
                                  : importing ? @"Restore from this backup?" : @"Protect your backup";
    alert.informativeText = workspace
        ? (importing
            ? @"Only import a workspace you trust. The next launch applies its mixer, plug-in state, appearance and shortcuts. Your library, queue and output device stay on this Mac."
            : @"Includes the mixer, plug-in state, appearance and shortcuts. Keep this password to import the workspace. Install required plug-ins and skins separately.")
        : importing
        ? @"Only restore a backup you trust. On the next launch, Moonwake will replace settings, presets, "
          @"the library and playlists, keeping the previous session on this Mac. Reconnect music sources "
          @"and reinstall plug-ins, skins and personal SOFA files separately."
        : @"Includes settings, presets, plug-in state, library paths, playlists and listening history. "
          @"Music files, source accounts and credentials stay on this Mac. "
          @"Keep this password safe. You need it to restore the backup.";
    [alert addButtonWithTitle:importing ? (workspace ? @"Import on Next Launch" : @"Restore on Next Launch") : @"Export"];
    [alert addButtonWithTitle:@"Cancel"];

    auto* fields = [[NSView alloc] initWithFrame:NSMakeRect (0, 0, 310, importing ? 28 : 62)];
    auto* password = [[NSSecureTextField alloc] initWithFrame:NSMakeRect (0, importing ? 0 : 34, 310, 26)];
    password.placeholderString = importing ? @"Backup password" : @"Password (at least 8 characters)";
    [password setAccessibilityLabel:@"Backup password"];
    [fields addSubview:password];
    auto* confirmation = [[NSSecureTextField alloc] initWithFrame:NSMakeRect (0, 0, 310, 26)];
    if (! importing)
    {
        confirmation.placeholderString = @"Confirm password";
        [confirmation setAccessibilityLabel:@"Confirm password"];
        [fields addSubview:confirmation];
        password.nextKeyView = confirmation;
    }
    alert.accessoryView = fields;
    alert.window.initialFirstResponder = password;
    const juce::Component::SafePointer<MainComponent> safe (this);
    const auto chosenFile = file;
    [alert beginSheetModalForWindow:window completionHandler:^(NSModalResponse response)
    {
        if (! safe) return;
        if (response != NSAlertFirstButtonReturn) { safe->backupBusy = false; return; }
        const auto secret = juce::String::fromUTF8 (password.stringValue.UTF8String);
        if (! importing && (secret.length() < 8 || ! [password.stringValue isEqualToString:confirmation.stringValue]))
        {
            safe->backupBusy = false;
            safe->showStatus ("Enter the same password of at least eight characters in both fields.", true);
            return;
        }
        safe->runSessionBackup (importing, chosenFile, secret, scope);
    }];
}
