#include "HelpTopics.h"
#include "i18n/TranslationManager.h"
#include "app/ProductIdentity.h"

#include <algorithm>
#include <map>

namespace HelpTopics
{
static std::vector<Topic> makeGuides()
{
   #if JUCE_MAC
    constexpr auto quickSearchKey = "Command+K";
   #else
    constexpr auto quickSearchKey = "Ctrl+K";
   #endif
    return
    {
        { Id::gettingStarted, I18n::tr ("help.guide.gettingStarted.title"), I18n::tr ("help.group.start"),
          I18n::tr ("help.guide.gettingStarted.body"),
          I18n::tr ("help.guide.gettingStarted.keywords") },

        { Id::playing, I18n::tr ("help.guide.playing.title"), I18n::tr ("help.group.start"),
          I18n::format ("help.guide.playing.body", {{ "key", quickSearchKey }}),
          I18n::tr ("help.guide.playing.keywords") },

       #if JUCE_MAC
        { Id::musicSources, I18n::tr ("help.guide.musicSources.title"), I18n::tr ("help.group.start"),
          I18n::tr ("help.guide.musicSources.webdav")
         #if ! MOONWAKE_DISTRIBUTION_APPSTORE
          + I18n::tr ("help.guide.musicSources.extensions")
         #endif
         , I18n::tr ("help.guide.musicSources.keywords") },
       #endif

        { Id::audioSetup, I18n::tr ("help.guide.audioSetup.title"), I18n::tr ("help.group.audio"),
          I18n::tr ("help.guide.audioSetup.library")
         #if JUCE_MAC
          + I18n::tr ("help.guide.audioSetup.system")
         #else
          + "\n\n"
         #endif
          + I18n::tr ("help.guide.audioSetup.input")
         #if JUCE_MAC
          + I18n::tr ("help.guide.audioSetup.capture")
         #endif
         , I18n::tr ("help.guide.audioSetup.keywords") },

        { Id::mixerFlow, I18n::tr ("help.guide.mixerFlow.title"), I18n::tr ("help.group.audio"),
          I18n::tr ("help.guide.mixerFlow.body"),
          I18n::tr ("help.guide.mixerFlow.keywords") },

        { Id::metering, I18n::tr ("help.guide.metering.title"), I18n::tr ("help.group.audio"),
          I18n::tr ("help.guide.metering.body"),
          I18n::tr ("help.guide.metering.keywords") },

        { Id::vuCalibration, I18n::tr ("help.guide.vuCalibration.title"), I18n::tr ("help.group.audio"),
          I18n::tr ("help.guide.vuCalibration.body"),
          I18n::tr ("help.guide.vuCalibration.keywords") },

        { Id::sendsAndBuses, I18n::tr ("help.guide.sendsAndBuses.title"), I18n::tr ("help.group.audio"),
          I18n::tr ("help.guide.sendsAndBuses.body"),
          I18n::tr ("help.guide.sendsAndBuses.keywords") },

        { Id::masterMonitoring, I18n::tr ("help.guide.masterMonitoring.title"), I18n::tr ("help.group.audio"),
          I18n::tr ("help.guide.masterMonitoring.body"),
          I18n::tr ("help.guide.masterMonitoring.keywords") },

        { Id::spatialAudio, I18n::tr ("help.guide.spatialAudio.title"), I18n::tr ("help.group.audio"),
          I18n::tr ("help.guide.spatialAudio.output")
         #if JUCE_MAC
          + I18n::tr ("help.guide.spatialAudio.apple")
         #endif
          + I18n::tr ("help.guide.spatialAudio.scene")
         #if JUCE_MAC
          + I18n::tr ("help.guide.spatialAudio.head")
         #endif
         , I18n::tr ("help.guide.spatialAudio.keywords") },

        { Id::plugins, I18n::tr ("help.guide.plugins.title"), I18n::tr ("help.group.audio"),
          I18n::tr ("help.guide.plugins.enable")
         #if JUCE_MAC
          + I18n::tr ("help.guide.plugins.au")
         #endif
          + I18n::tr ("help.guide.plugins.scan")
         #if JUCE_MAC
          + I18n::tr ("help.guide.plugins.mac")
         #endif
          + I18n::tr ("help.guide.plugins.troubleshoot"),
          I18n::tr ("help.guide.plugins.keywords") },

        { Id::noSound, I18n::tr ("help.guide.noSound.title"), I18n::tr ("help.group.issues"),
         #if JUCE_MAC
          I18n::tr ("help.guide.noSound.mac")
         #else
          I18n::tr ("help.guide.noSound.windows")
         #endif
          + I18n::tr ("help.guide.noSound.steps"),
          I18n::tr ("help.guide.noSound.keywords") },

        { Id::permissions, I18n::tr ("help.guide.permissions.title"), I18n::tr ("help.group.issues"),
         #if JUCE_MAC
          I18n::tr ("help.guide.permissions.mac")
         #if MOONWAKE_ENABLE_MEDIAREMOTE_ADAPTER
          + I18n::tr ("help.guide.permissions.session")
         #else
          + I18n::tr ("help.guide.permissions.players")
         #endif
          + I18n::tr ("help.guide.permissions.lyrics")
         #if ! MOONWAKE_DISTRIBUTION_APPSTORE
          + I18n::tr ("help.guide.permissions.extensions")
         #endif
          + I18n::tr ("help.guide.permissions.fallback")
         #else
          I18n::tr ("help.guide.permissions.windows")
         #endif
         , I18n::tr ("help.guide.permissions.keywords") },

        { Id::support, I18n::tr ("help.guide.support.title"), I18n::tr ("help.group.issues"),
          I18n::tr ("help.guide.support.export")
         #if JUCE_MAC
          + I18n::tr ("help.guide.support.mac")
         #endif
          + I18n::tr ("help.guide.support.report"),
          I18n::tr ("help.guide.support.keywords") },

        { Id::shortcuts, I18n::tr ("help.guide.shortcuts.title"), I18n::tr ("help.group.reference"),
          I18n::tr ("help.guide.shortcuts.main")
         #if JUCE_MAC
          + I18n::tr ("help.guide.shortcuts.mac")
         #else
          + I18n::tr ("help.guide.shortcuts.windows")
         #endif
          + I18n::tr ("help.guide.shortcuts.views")
         #if JUCE_MAC
          + I18n::tr ("help.guide.shortcuts.global")
         #endif
         , I18n::tr ("help.guide.shortcuts.keywords") },

       #if JUCE_MAC
        { Id::workspace, I18n::tr ("help.guide.workspace.title"), I18n::tr ("help.group.reference"),
          I18n::tr ("help.guide.workspace.body"),
          I18n::tr ("help.guide.workspace.keywords") },

        { Id::backup, I18n::tr ("help.guide.backup.title"), I18n::tr ("help.group.reference"),
          I18n::tr ("help.guide.backup.body"),
          I18n::tr ("help.guide.backup.keywords") },
       #endif

       #if JUCE_MAC && ! MOONWAKE_DISTRIBUTION_APPSTORE
        { Id::extensions, I18n::tr ("help.guide.extensions.title"), I18n::tr ("help.group.developer"),
          juce::String::fromUTF8 ("Moonwake " MOONWAKE_VERSION
           #if ! MOONWAKE_RELEASE_BUILD
              "-dev"
           #endif
              "  ·  Source API " MOONWAKE_SOURCE_API_VERSION "\n\n")
          + I18n::tr ("help.guide.extensions.body"),
          I18n::tr ("help.guide.extensions.keywords") },
       #endif
    };
}

static Topic makePrivacyPolicy()
{
    return { Id::privacy, I18n::tr ("help.guide.privacy.title"), "Moonwake",
          I18n::tr ("help.guide.privacy.local")
         #if JUCE_MAC
          + I18n::tr ("help.guide.privacy.sources")
         #if ! MOONWAKE_DISTRIBUTION_APPSTORE
          + I18n::tr ("help.guide.privacy.extensions")
         #endif
          + I18n::tr ("help.guide.privacy.cache")
         #endif
          + I18n::tr ("help.guide.privacy.lyrics")
         #if JUCE_MAC && ! MOONWAKE_DISTRIBUTION_APPSTORE
          + I18n::tr ("help.guide.privacy.systemLyrics")
         #endif
          + I18n::tr ("help.guide.privacy.manualLyrics")
         #if JUCE_MAC
          + I18n::tr ("help.guide.privacy.player")
         #endif
          + I18n::tr ("help.guide.privacy.updates")
         #if MOONWAKE_DISTRIBUTION_APPSTORE
          + I18n::tr ("help.guide.privacy.appStore")
         #elif defined(MOONWAKE_USE_SPARKLE)
          + I18n::tr ("help.guide.privacy.sparkle")
         #else
          + I18n::tr ("help.guide.privacy.github")
         #endif
          + I18n::tr ("help.guide.privacy.diagnostics")
         #if JUCE_MAC
          + I18n::tr ("help.guide.privacy.crash")
         #endif
          + I18n::tr ("help.guide.privacy.public"),
          {} };
}

// Search results borrow topics. Keep a stable catalogue for each language
// visited by the reader, including when two help windows are open.
struct Catalogue
{
    std::vector<Topic> guides = makeGuides();
    Topic privacy = makePrivacyPolicy();
};

static const Catalogue& currentCatalogue()
{
    static std::map<I18n::Language, Catalogue> catalogues;
    return catalogues.try_emplace (I18n::currentLanguage()).first->second;
}

std::span<const Topic> guides() { return currentCatalogue().guides; }
const Topic& privacyPolicy() { return currentCatalogue().privacy; }

std::vector<const Topic*> search (const juce::String& query, std::span<const Topic> catalogue)
{
    auto terms = juce::StringArray::fromTokens (query, false);
    terms.removeEmptyStrings();
    std::vector<const Topic*> results;
    for (const auto& topic : catalogue)
        if (std::all_of (terms.begin(), terms.end(), [&] (const juce::String& term)
            {
                return topic.title.containsIgnoreCase (term) || topic.group.containsIgnoreCase (term)
                    || topic.keywords.containsIgnoreCase (term) || topic.body.containsIgnoreCase (term);
            }))
            results.push_back (&topic);

    if (! terms.isEmpty())
        std::stable_partition (results.begin(), results.end(), [&] (const Topic* topic)
        {
            return std::all_of (terms.begin(), terms.end(), [&] (const juce::String& term)
            {
                return topic->title.containsIgnoreCase (term);
            });
        });
    return results;
}

juce::File licenceDirectory()
{
   #if JUCE_MAC
    return juce::File::getSpecialLocation (juce::File::currentApplicationFile).getChildFile ("Contents/Resources/licenses");
   #else
    return juce::File::getSpecialLocation (juce::File::currentExecutableFile).getSiblingFile ("licenses");
   #endif
}

std::vector<Topic> licenceCatalogue (const juce::File& directory)
{
    std::vector<Topic> catalogue;
    const auto add = [&] (const char* name, const juce::String& purpose, std::initializer_list<juce::String> paths)
    {
        Topic entry { Id::licences, name, I18n::tr ("help.licence.title"), purpose, {} };
        for (const auto& path : paths)
        {
            auto file = directory.getChildFile (path);
            if (! file.existsAsFile()) continue;
            entry.documents.push_back (file);
            if (path.containsChar ('/')) entry.keywords << " " << file.getParentDirectory().getFileName();
        }
        if (! entry.documents.empty()) catalogue.push_back (std::move (entry));
    };

    add ("CSV Parser", I18n::tr ("help.licence.import"), { "ashaduri-csv-parser/LICENSE" });
    add ("libebur128", I18n::tr ("help.licence.loudness"), { "libebur128/COPYING", "libebur128/queue-COPYING" });
    add ("libmysofa", I18n::tr ("help.licence.headphones"), { "libmysofa.txt" });
    add ("MIT KEMAR", I18n::tr ("help.licence.kemar"), { "MIT-KEMAR.txt" });
    add ("Signalsmith Stretch", I18n::tr ("help.licence.stretch"), { "signalsmith-stretch/LICENSE.txt" });
    add ("Signalsmith Linear", I18n::tr ("help.licence.linear"), { "signalsmith-linear/LICENSE.txt" });
    add ("Sparkle", I18n::tr ("help.licence.sparkle"), { "Sparkle/LICENSE" });

    const juce::String modules = "juce-dependencies/modules/";
    const auto codecs = modules + "juce_audio_formats/codecs/";
    const auto graphics = modules + "juce_graphics/";
    const auto formats = modules + "juce_audio_processors_headless/format_types/";
    const auto vst = formats + "VST3_SDK/";
    add ("JUCE", I18n::tr ("help.licence.juce"), { "juce/LICENSE.md", "THIRD_PARTY_NOTICES.md" });
    add ("VST3 SDK", I18n::tr ("help.licence.vst3"), { vst + "LICENSE.txt", vst + "base/LICENSE.txt",
          vst + "pluginterfaces/LICENSE.txt", vst + "public.sdk/LICENSE.txt" });
    add ("PreSonus Extensions", I18n::tr ("help.licence.embedding"), { formats + "pslextensions/ipslviewembedding.h" });
    add ("FLAC", I18n::tr ("help.licence.flac"), { codecs + "flac/Flac Licence.txt", "object-audio/iamf/flac/COPYING.Xiph" });
    add ("Ogg", I18n::tr ("help.licence.ogg"), { codecs + "ogg/COPYING" });
    add ("Vorbis", I18n::tr ("help.licence.coding"), { codecs + "vorbis/COPYING" });
    add ("Opus", I18n::tr ("help.licence.coding"), { codecs + "opus/opus/COPYING", codecs + "opus/opus/LICENSE_PLEASE_READ.txt",
          "object-audio/iamf/opus/COPYING" });
    add ("opusfile", I18n::tr ("help.licence.opus"), { codecs + "opus/opusfile/COPYING" });
    add ("libopusenc", I18n::tr ("help.licence.opusEncoding"), { codecs + "opus/libopusenc/COPYING" });
    add ("HarfBuzz", I18n::tr ("help.licence.text"), { graphics + "fonts/harfbuzz/COPYING" });
    add ("SheenBidi", I18n::tr ("help.licence.bidirectional"), { graphics + "unicode/sheenbidi/Headers/SheenBidi/SheenBidi.h",
          graphics + "unicode/sheenbidi/LICENSE" });
    add ("LunaSVG", I18n::tr ("help.licence.svg"), { graphics + "drawables/lunasvg/LICENSE" });
    add ("PlutoVG", I18n::tr ("help.licence.vector"), { graphics + "drawables/lunasvg/plutovg/LICENSE" });
    add ("libwebp", I18n::tr ("help.licence.webp"), { graphics + "image_formats/libwebp/COPYING", graphics + "image_formats/libwebp/PATENTS" });
    add ("Independent JPEG Group", I18n::tr ("help.licence.jpeg"), { graphics + "image_formats/jpglib/README" });
    add ("libpng", I18n::tr ("help.licence.png"), { graphics + "image_formats/pnglib/LICENSE" });
    add ("zlib", I18n::tr ("help.licence.compression"), { modules + "juce_core/zip/zlib/LICENSE" });

    const juce::String audio = "object-audio/";
    const auto adm = audio + "adm/", ear = audio + "libear/", oar = audio + "oar/", iamf = audio + "iamf/libiamf/";
    add ("OpenObjectAudio", I18n::tr ("help.licence.objects"), { audio + "NOTICE.md", audio + "OpenObjectAudio/LICENSE" });
    add ("libwebm", I18n::tr ("help.licence.matroska"), { audio + "libwebm/LICENSE.TXT", audio + "libwebm/PATENTS.TXT" });
    add ("ETSI", I18n::tr ("help.licence.tables"), { audio + "etsi/NOTICE.md" });
    add ("Abseil", I18n::tr ("help.licence.rendering"), { oar + "abseil/LICENSE" });
    add ("Boost", I18n::tr ("help.licence.metadata"), { adm + "boost/LICENSE_1_0.txt", ear + "boost/LICENSE_1_0.txt" });
    add ("Eigen", I18n::tr ("help.licence.matrix"),
         { ear + "eigen/COPYING.README", oar + "eigen/COPYING.README", ear + "eigen/COPYING.MPL2",
           oar + "eigen/COPYING.MPL2", ear + "eigen/COPYING.APACHE", ear + "eigen/COPYING.BSD",
           ear + "eigen/COPYING.GPL", ear + "eigen/COPYING.LGPL", ear + "eigen/COPYING.MINPACK" });
    add ("Expat", I18n::tr ("help.licence.xml"), { adm + "expat/COPYING" });
    add ("RapidXML", I18n::tr ("help.licence.xml"), { adm + "rapidxml/license.txt" });
    add ("libadm", I18n::tr ("help.licence.adm"), { adm + "libadm/LICENSE" });
    add ("libbw64", I18n::tr ("help.licence.bw64"), { audio + "libbw64/LICENSE" });
    add ("libear", I18n::tr ("help.licence.spatial"), { ear + "libear/NOTICE", ear + "libear/LICENSE" });
    add ("libiamf", I18n::tr ("help.licence.immersive"), { iamf + "LICENSE", iamf + "PATENTS",
          iamf + "dep_wavwriter.license", iamf + "speex-resampler.license" });
    add ("KISS FFT", I18n::tr ("help.licence.transform"),
         { ear + "kissfft/COPYING", ear + "kissfft/LICENSES/BSD-3-Clause", ear + "kissfft/LICENSES/Unlicense",
           audio + "qmf-kissfft/COPYING", audio + "qmf-kissfft/BSD-3-Clause" });
    add ("OAR", I18n::tr ("help.licence.objectRendering"), { oar + "oar/LICENSE", oar + "oar/PATENTS" });
    add ("PFFFT", I18n::tr ("help.licence.audioTransform"), { oar + "pffft/LICENSE-header.h" });
    add ("xsimd", I18n::tr ("help.licence.math"), { ear + "xsimd/LICENSE" });

    std::sort (catalogue.begin(), catalogue.end(), [] (const Topic& a, const Topic& b)
    {
        return a.title.compareNatural (b.title) < 0;
    });
    return catalogue;
}

static juce::String notice (const juce::File& file)
{
    auto text = file.loadFileAsString().replace ("\r\n", "\n");
    if (file.hasFileExtension ("h"))
    {
        // The bundled headers carry the notice in their first comment block.
        auto lines = juce::StringArray::fromLines (text.upToFirstOccurrenceOf ("*/", false, false));
        for (auto& line : lines)
        {
            line = line.trim();
            if (line.startsWith ("/*") || line.startsWith ("//")) line = line.substring (2);
            line = line.trimCharactersAtStart ("*").trim();
        }
        return lines.joinIntoString ("\n").trim();
    }
    if (text.startsWith ("Valid-License-Identifier:"))
    {
        // SPDX templates include usage instructions. The component's COPYING supplies the attribution.
        auto terms = text.fromFirstOccurrenceOf ("\nLicense-Text:\n", false, false).trim();
        if (terms.startsWith ("Copyright (c) <year> <owner>"))
            terms = terms.fromFirstOccurrenceOf ("\n", false, false).trimStart();
        return terms.isEmpty() ? juce::String {} : file.getFileName() + "\n\n" + terms;
    }
    if (file.getFileName() == "COPYING.README")
    {
        // Eigen describes the scope of its licences before the build instructions.
        return text.upToFirstOccurrenceOf ("\n\nIf you want to guarantee", false, false).trim();
    }
    if (file.getFileName() == "README")
    {
        const auto terms = text.fromFirstOccurrenceOf ("\nLEGAL ISSUES\n", false, false)
                               .fromFirstOccurrenceOf ("\n", false, false).upToFirstOccurrenceOf ("\nREFERENCES\n", false, false).trim();
        if (terms.isEmpty()) return {};
        return "This software is based in part on the work of the Independent JPEG Group.\n\n" + terms;
    }
    if (file.getFileName() == "THIRD_PARTY_NOTICES.md")
    {
        const auto section = text.fromFirstOccurrenceOf ("\n## 1. The JUCE Framework", false, false);
        return section.fromFirstOccurrenceOf ("\n\n", false, false).upToFirstOccurrenceOf ("\n\n", false, false)
                      .replace ("**", "").replace ("[", "").replace ("](", " (");
    }
    return text;
}

juce::String licenceText (const Topic& topic)
{
    juce::StringArray notices;
    for (const auto& file : topic.documents)
    {
        auto text = notice (file);
        if (text.isEmpty()) text = I18n::format ("help.licence.readFailed", {{"file", file.getFileName()}});
        notices.addIfNotAlreadyThere (text);
    }
    return notices.joinIntoString ("\n\n");
}
}
