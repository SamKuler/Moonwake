#include "MainComponent.h"
#include "i18n/TranslationManager.h"
#import <AppKit/AppKit.h>

void MainComponent::promptForBackupPassword (bool importing, const juce::File& file, SessionBackup::Scope scope)
{
    auto* peer = getPeer();
    NSWindow* window = peer ? [(__bridge NSView*) peer->getNativeHandle() window] : nil;
    if (window == nil) { backupBusy = false; return; }

    auto* alert = [NSAlert new];
    const auto ns = [] (const juce::String& text) -> NSString* _Nonnull
    {
        if (auto* value = [NSString stringWithUTF8String:text.toRawUTF8()]) return value;
        return @"";
    };
    const bool workspace = scope == SessionBackup::Scope::workspace;
    alert.messageText = workspace ? (importing ? ns (I18n::tr ("help.password.importWorkspace")) : ns (I18n::tr ("help.password.protectWorkspace")))
                                  : importing ? ns (I18n::tr ("help.password.restoreBackup")) : ns (I18n::tr ("help.password.protectBackup"));
    alert.informativeText = workspace
        ? (importing
            ? ns (I18n::tr ("help.password.importHint"))
            : ns (I18n::tr ("help.password.exportHint")))
        : importing
        ? ns (I18n::tr ("help.password.restoreHint"))
        : ns (I18n::tr ("help.password.backupHint"));
    [alert addButtonWithTitle:importing ? (workspace ? ns (I18n::tr ("help.password.import")) : ns (I18n::tr ("help.password.restore"))) : ns (I18n::tr ("help.password.export"))];
    [alert addButtonWithTitle:ns (I18n::tr ("help.password.cancel"))];

    auto* fields = [[NSView alloc] initWithFrame:NSMakeRect (0, 0, 310, importing ? 28 : 62)];
    auto* password = [[NSSecureTextField alloc] initWithFrame:NSMakeRect (0, importing ? 0 : 34, 310, 26)];
    const auto passwordLabel = workspace ? I18n::tr ("help.password.workspacePassword") : I18n::tr ("help.password.password");
    password.placeholderString = importing ? ns (passwordLabel) : ns (I18n::tr ("help.password.newPassword"));
    [password setAccessibilityLabel:ns (passwordLabel)];
    [fields addSubview:password];
    auto* confirmation = [[NSSecureTextField alloc] initWithFrame:NSMakeRect (0, 0, 310, 26)];
    if (! importing)
    {
        confirmation.placeholderString = ns (I18n::tr ("help.password.confirm"));
        [confirmation setAccessibilityLabel:ns (I18n::tr ("help.password.confirm"))];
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
            safe->showStatus (I18n::tr ("help.password.mismatch"), true);
            return;
        }
        safe->runSessionBackup (importing, chosenFile, secret, scope);
    }];
}
