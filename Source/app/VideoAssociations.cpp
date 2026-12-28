#include "i18n/TranslationManager.h"
#include "VideoAssociations.h"
#include <cmath>

bool VideoAssociations::read (const juce::File& source, Entries& result)
{
    const auto document = juce::JSON::parse (source);
    auto* rows = document.getProperty ("associations", {}).getArray();
    if (document.getProperty ("version", 0) != juce::var (1) || rows == nullptr)
        return false;
    Entries parsed;
    for (const auto& row : *rows)
    {
        const auto key = row.getProperty ("track", {}).toString();
        const auto path = row.getProperty ("file", {}).toString();
        const auto offset = row.getProperty ("offsetSeconds", {});
        if (key.isEmpty() || ! juce::File::isAbsolutePath (path)
            || ! (offset.isInt() || offset.isInt64() || offset.isDouble()) || ! std::isfinite ((double) offset)
            || ! parsed.emplace (key, VideoAssociation {juce::File (path), (double) offset}).second)
            return false;
    }
    result = std::move (parsed);
    return true;
}

juce::Result VideoAssociations::load()
{
    loaded = validPrimary = read (file, entries);
    if (! loaded)
    {
        loaded = read (backup(), entries);
        if (! loaded && (file.exists() || backup().exists()))
            return juce::Result::fail (I18n::tr ("status.couldNotReadVideoAssociationsOrTheirBackup"));
        if (! loaded) entries.clear();
        loaded = true;
    }
    return juce::Result::ok();
}

std::optional<VideoAssociation> VideoAssociations::find (const juce::String& key) const
{
    const auto it = entries.find (key);
    return it == entries.end() ? std::nullopt : std::optional { it->second };
}

std::optional<VideoAssociation> VideoAssociations::resolve (const juce::String& key, const juce::File& movie) const
{
    auto selected = find (key);
    if (movie == juce::File {}) return selected;
    if (! selected) selected = VideoAssociation { movie };
    selected->embedded = selected->file == movie;
    return selected;
}

juce::Result VideoAssociations::save (Entries next)
{
    juce::Array<juce::var> rows;
    for (const auto& [key, value] : next)
    {
        auto row = std::make_unique<juce::DynamicObject>();
        row->setProperty ("track", key);
        row->setProperty ("file", value.file.getFullPathName());
        row->setProperty ("offsetSeconds", value.offsetSeconds);
        rows.add (row.release());
    }
    auto root = std::make_unique<juce::DynamicObject>();
    root->setProperty ("version", 1);
    root->setProperty ("associations", rows);
    if (const auto status = file.getParentDirectory().createDirectory(); status.failed()) return status;
    juce::TemporaryFile temporary (file);
    if (! temporary.getFile().replaceWithText (juce::JSON::toString (juce::var (root.release()))))
        return juce::Result::fail (I18n::tr ("status.couldNotWriteVideoAssociations"));
    if (validPrimary)
    {
        juce::TemporaryFile copy (backup());
        if (! file.copyFileTo (copy.getFile()) || ! copy.overwriteTargetFileWithTemporary())
            return juce::Result::fail (I18n::tr ("status.couldNotPreserveTheVideoAssociationsBackup"));
    }
    if (! temporary.overwriteTargetFileWithTemporary())
        return juce::Result::fail (I18n::tr ("status.couldNotReplaceTheVideoAssociationsFile"));
    validPrimary = true;
    entries = std::move (next);
    return juce::Result::ok();
}

juce::Result VideoAssociations::set (const juce::String& key, const juce::File& video, double offset)
{
    if (! loaded)
        if (auto status = load(); status.failed()) return status;
    if (key.isEmpty() || ! video.existsAsFile() || ! std::isfinite (offset))
        return juce::Result::fail (I18n::tr ("status.selectALocalVideoForTheCurrentTrack"));
    auto next = entries;
    next[key] = { video, offset };
    return save (std::move (next));
}

juce::Result VideoAssociations::clear (const juce::String& key)
{
    if (! loaded)
        if (auto status = load(); status.failed()) return status;
    auto next = entries;
    if (next.erase (key) == 0) return juce::Result::ok();
    return save (std::move (next));
}

VideoSyncTarget videoSyncTarget (double song, bool playing, double duration, double offset,
                                 double videoDuration, double position)
{
    const bool valid = std::isfinite (song) && std::isfinite (offset) && std::isfinite (videoDuration)
                       && videoDuration > 0.0 && song >= 0.0;
    if (! valid) return {0.0, false, false};
    const auto t = (duration > 0 ? std::min (song, duration) : song) + offset;
    const auto target = juce::jlimit (0.0, videoDuration, t);
    const bool run = playing && t >= 0 && t < videoDuration && (duration <= 0 || song < duration);
    return {target, run, ! std::isfinite (position) || std::abs (position - target) > (run ? 0.15 : 0.025)};
}
