#include "DesktopIntegration.h"
#include <charconv>
#include <utility>

namespace
{
template<typename T>
bool readNumber (const juce::XmlElement& xml, const juce::String& name, T& value)
{
    const auto text = xml.getStringAttribute (name).toStdString();
    const auto end = text.data() + text.size();
    const auto parsed = std::from_chars (text.data(), end, value);
    return parsed.ec == std::errc{} && parsed.ptr == end;
}

std::optional<DesktopPreferences> readPreferences (const juce::File& source)
{
    auto xml = juce::XmlDocument::parse (source);
    if (! xml || ! xml->hasTagName ("DesktopPreferences")) return {};
    DesktopPreferences prefs;
    int weekly{}, menuBar{}, caption{};
    if (! readNumber (*xml, "weekly", weekly) || (weekly != 0 && weekly != 1)
        || ! readNumber (*xml, "menuBar", menuBar) || (menuBar != 0 && menuBar != 1)
        || ! readNumber (*xml, "lastCheck", prefs.lastCheck) || prefs.lastCheck < 0
        || ! readNumber (*xml, "caption", caption) || caption < 0 || caption > 2) return {};
    if (xml->hasAttribute ("captionWidth")
        && (! readNumber (*xml, "captionWidth", prefs.captionWidth) || prefs.captionWidth < 80 || prefs.captionWidth > 360))
        return {};
    prefs.weekly = weekly != 0;
    prefs.menuBar = menuBar != 0;
    prefs.caption = static_cast<DesktopPreferences::Caption> (caption);
    for (int i = 0; i < 5; ++i)
    {
        auto& key = prefs.shortcuts[static_cast<size_t> (i)];
        if (! readNumber (*xml, "key" + juce::String (i), key.key)
            || ! readNumber (*xml, "mods" + juce::String (i), key.mods)) return {};
        if (key.key == -1 && key.mods == 0) continue;
        if (key.key < 0 || key.key > 127 || !(key.mods & 7) || (key.mods & ~15)) return {};
    }
    return prefs;
}
juce::File backupOf (const juce::File& file)
{
    return file.getSiblingFile (file.getFileName() + ".bak");
}
bool writeCopy (const juce::File& source, const juce::File& destination)
{
    juce::TemporaryFile copy (destination);
    return source.copyFileTo (copy.getFile()) && copy.overwriteTargetFileWithTemporary();
}
}


DesktopIntegration::DesktopIntegration (juce::File f, juce::String v, std::function<void(DesktopAction)> cb, Factory factory)
    : file (std::move (f)), updates (std::move (v)), dispatch (std::move (cb))
{
    load();
    backend = factory ? factory (*this) : makeDesktopBackend (*this);
    apply ({});
    backend->refresh();
    startTimer (5000);
}
DesktopIntegration::~DesktopIntegration()
{
    stopTimer();
    backend->endCapture();
    for (size_t i = 0; i < active.size(); ++i)
        if (active[i]) backend->remove (static_cast<int> (i));
}
void DesktopIntegration::load()
{
    if (auto primary = readPreferences (file)) { prefs = *primary; return; }
    const auto backup = backupOf (file);
    if (! file.exists() && ! backup.exists()) return;
    recoveryPending = true;
    if (auto recovered = readPreferences (backup))
    {
        prefs = *recovered;
        storageError = "Desktop preferences recovered from backup. Change a setting to save.";
        return;
    }
    prefs.weekly = false;
    prefs.shortcuts.fill (DesktopShortcut{});
    storageError = "Could not read desktop preferences. Automatic checks and shortcuts are off.";
}
void DesktopIntegration::save()
{
    juce::XmlElement xml ("DesktopPreferences");
    xml.setAttribute ("captionWidth", prefs.captionWidth);
    xml.setAttribute ("weekly", prefs.weekly);
    xml.setAttribute ("menuBar", prefs.menuBar);
    xml.setAttribute ("lastCheck", juce::String (prefs.lastCheck));
    xml.setAttribute ("caption", static_cast<int> (prefs.caption));
    for (int i = 0; i < 5; ++i)
    {
        auto key = prefs.shortcuts[static_cast<size_t> (i)];
        xml.setAttribute ("key" + juce::String (i), key.key);
        xml.setAttribute ("mods" + juce::String (i), key.mods);
    }
    juce::TemporaryFile temporary (file);
    storageError = "Could not save " + file.getFullPathName();
    if (file.getParentDirectory().createDirectory().failed() || ! xml.writeTo (temporary.getFile())) return;
    if (recoveryPending && file.exists())
    {
        const auto archive = file.getParentDirectory().getNonexistentChildFile (file.getFileName(), ".corrupt");
        if (! writeCopy (file, archive))
        {
            storageError = "Could not archive damaged desktop preferences.";
            return;
        }
    }
    if (! temporary.overwriteTargetFileWithTemporary()) return;
    recoveryPending = false;
    if (! writeCopy (file, backupOf (file)))
    {
        storageError = "Desktop preferences saved. Could not refresh the backup.";
        return;
    }
    storageError.clear();
}
void DesktopIntegration::apply (const std::array<DesktopShortcut,5>& old)
{
    for (size_t i = 0; i < active.size(); ++i)
        if (active[i] && old[i] != prefs.shortcuts[i])
        {
            backend->remove (static_cast<int> (i));
            active[i] = false;
        }
    for (size_t i = 0; i < active.size(); ++i)
    {
        auto key = prefs.shortcuts[i];
        if (active[i] || key.key < 0) continue;
        bool inUse = false;
        for (size_t j = 0; j < active.size(); ++j)
            inUse |= active[j] && prefs.shortcuts[j] == key;
        if (! inUse) active[i] = backend->install (static_cast<int> (i), key);
    }
}
void DesktopIntegration::change (DesktopPreferences next)
{
    auto old = prefs.shortcuts;
    prefs = next;
    apply (old);
    save();
    backend->refresh();
}
void DesktopIntegration::update (DesktopSnapshot s, std::optional<double> lyricProgress)
{
    const auto previousProgress = std::exchange (captionProgress, lyricProgress);
    const bool lyric = prefs.caption == DesktopPreferences::Caption::lyric && s.lyric.isNotEmpty();
    if (s != state || (lyric && previousProgress.has_value() != captionProgress.has_value()))
    {
        state = std::move (s);
        if (prefs.menuBar) backend->refresh();
        return;
    }
    if (! prefs.menuBar || prefs.caption == DesktopPreferences::Caption::icon) return;
    const auto progress = lyric ? captionProgress : std::nullopt;
    if (progress ? progress != previousProgress : state.playing)
        backend->advanceCaption (progress);
}
void DesktopIntegration::perform (DesktopAction a)
{
    if ((a == DesktopAction::playPause && ! state.canPlayPause)
        || (a == DesktopAction::previous && ! state.canPrevious)
        || (a == DesktopAction::next && ! state.canNext)
        || (a == DesktopAction::unlockLyrics && ! state.lyricsLocked)) return;
    if (dispatch) dispatch (a);
}
void DesktopIntegration::showSettings() { perform (DesktopAction::settings); }

void DesktopIntegration::startShortcutRecording (int index)
{
    cancelShortcutRecording();
    if (! juce::isPositiveAndBelow (index, static_cast<int> (active.size()))) return;
    recording = index;
    const bool started = backend->beginCapture ([this] (std::optional<DesktopShortcut> key)
    {
        if (! key) { cancelShortcutRecording(); return; }
        if (key->key < 0 || key->key > 127 || !(key->mods & 7) || (key->mods & ~15))
        {
            captureError = "Include Command, Option or Control.";
            return;
        }
        auto next = prefs;
        next.shortcuts[static_cast<size_t> (recording)] = *key;
        cancelShortcutRecording();
        change (next);
    });
    if (! started)
    {
        recording = -1;
        captureError = "Shortcut recording is unavailable.";
    }
}

void DesktopIntegration::cancelShortcutRecording()
{
    if (recording >= 0) backend->endCapture();
    recording = -1;
    captureError.clear();
}

juce::String DesktopIntegration::shortcutDescription (int index) const
{
    if (! juce::isPositiveAndBelow (index, static_cast<int> (active.size()))) return {};
    const auto shortcut = prefs.shortcuts[static_cast<size_t> (index)];
    return shortcut.key >= 0 ? backend->describe (shortcut) : juce::String();
}
void DesktopIntegration::checkForUpdates()
{
    updates.check ([this] (UpdateService::Result r) {
        result = std::move (r);
        if (result.status == UpdateService::Status::checking)
        {
            prefs.lastCheck = juce::Time::currentTimeMillis();
            if (! recoveryPending) save();
        }
        backend->refresh();
    });
}
void DesktopIntegration::timerCallback()
{
    startTimer (3600000);
    if (prefs.weekly && juce::Time::currentTimeMillis() - prefs.lastCheck >= 7LL * 86400000)
        checkForUpdates();
}
