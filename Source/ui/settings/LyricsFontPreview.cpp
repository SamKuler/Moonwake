#include "LyricsFontPreview.h"

#if JUCE_MAC
 #include <CoreFoundation/CoreFoundation.h>
#endif

namespace
{
juce::String languageKey (juce::String language)
{
    language = language.replaceCharacter ('_', '-').toLowerCase();
    const auto base = language.upToFirstOccurrenceOf ("-", false, false);
    if (base == "zh")
    {
        if (language.contains ("-hans")) return "zh-hans";
        return language.contains ("-hant") || language.endsWith ("-tw")
            || language.endsWith ("-hk") || language.endsWith ("-mo") ? "zh-hant" : "zh-hans";
    }
    return base;
}

juce::String nativeLanguageName (const juce::String& identifier)
{
#if JUCE_MAC
    const auto name = identifier.toCFString();
    const auto locale = CFLocaleCreate (kCFAllocatorDefault, name);
    const auto displayName = CFLocaleCopyDisplayNameForPropertyValue (locale, kCFLocaleIdentifier, name);
    const auto result = displayName != nullptr ? juce::String::fromCFString (displayName) : identifier;
    if (displayName != nullptr) CFRelease (displayName);
    CFRelease (locale);
    CFRelease (name);
    return result;
#else
    return identifier;
#endif
}

const char* sampleFor (const juce::String& language)
{
    static constexpr std::pair<const char*, const char*> samples[] {
        { "en", "Moonlight by the window\nEvery note feels like home" },
        { "zh-hans", "月光落在窗边\n每个音符，都像归途" },
        { "zh-hant", "月光落在窗邊\n每個音符，都像歸途" },
        { "ja", "窓辺に差し込む月の光\n音に包まれるひととき" },
        { "ko", "창가에 내려앉은 달빛\n음악과 함께 머무는 순간" },
        { "fr", "Le clair de lune à la fenêtre\nChaque note nous ramène chez nous" },
        { "de", "Mondlicht am Fenster\nJeder Ton klingt nach Zuhause" },
        { "es", "La luz de la luna en la ventana\nCada nota nos lleva a casa" },
        { "pt", "O luar junto à janela\nCada nota nos leva para casa" },
        { "it", "La luce della luna alla finestra\nOgni nota ci riporta a casa" },
        { "nl", "Maanlicht bij het raam\nElke noot voelt als thuiskomen" },
        { "sv", "Månsken vid fönstret\nVarje ton känns som hemma" },
        { "da", "Måneskin ved vinduet\nHver tone føles som hjemme" },
        { "fi", "Kuunvalo ikkunalla\nJokainen sävel tuntuu kodilta" },
        { "pl", "Blask księżyca przy oknie\nKażda nuta brzmi jak dom" },
        { "cs", "Měsíční světlo u okna\nKaždý tón zní jako domov" },
        { "tr", "Penceredeki ay ışığı\nHer nota evimiz gibi" },
        { "ru", "Лунный свет у окна\nВ каждой ноте — тепло дома" },
        { "uk", "Місячне світло біля вікна\nУ кожній ноті — тепло дому" },
        { "el", "Το φως του φεγγαριού στο παράθυρο\nΚάθε νότα μάς γυρίζει σπίτι" },
        { "ar", "ضوء القمر عند النافذة\nكل نغمة تعيدنا إلى البيت" },
        { "he", "אור הירח ליד החלון\nכל צליל מחזיר אותנו הביתה" },
        { "fa", "نور ماه کنار پنجره\nهر نغمه ما را به خانه می‌برد" },
        { "hi", "खिड़की पर चाँदनी\nहर सुर में घर का एहसास" },
        { "bn", "জানালায় চাঁদের আলো\nপ্রতিটি সুরে ঘরের অনুভূতি" },
        { "ta", "சாளரத்தில் நிலவொளி\nஒவ்வொரு இசையிலும் வீட்டின் உணர்வு" },
        { "te", "కిటికీ వద్ద వెన్నెల\nప్రతి స్వరంలో ఇంటి అనుభూతి" },
        { "th", "แสงจันทร์ริมหน้าต่าง\nทุกเสียงเพลงให้ความรู้สึกเหมือนบ้าน" },
        { "vi", "Ánh trăng bên khung cửa\nMỗi nốt nhạc như đưa ta về nhà" },
        { "id", "Cahaya bulan di jendela\nSetiap nada terasa seperti rumah" },
        { "ms", "Cahaya bulan di jendela\nSetiap nada terasa seperti di rumah" }
    };
    for (const auto& [key, sample] : samples)
        if (language == key) return sample;
    return nullptr;
}
}

juce::StringArray preferredFontPreviewLanguages()
{
    juce::StringArray languages;
#if JUCE_MAC
    const auto preferred = CFLocaleCopyPreferredLanguages();
    if (preferred != nullptr)
    {
        for (CFIndex index = 0; index < CFArrayGetCount (preferred); ++index)
            languages.add (juce::String::fromCFString (static_cast<CFStringRef> (CFArrayGetValueAtIndex (preferred, index))));
        CFRelease (preferred);
    }
#endif
    if (languages.isEmpty()) languages.add (juce::SystemStats::getDisplayLanguage());
    return languages;
}

std::shared_ptr<const LyricsDocument> makeLyricsFontPreview (const juce::StringArray& languages)
{
    auto document = std::make_shared<LyricsDocument>();
    juce::StringArray seen;
    juce::StringArray rows;
    for (const auto& identifier : languages)
    {
        const auto key = languageKey (identifier);
        if (key.isEmpty() || seen.contains (key)) continue;
        seen.add (key);
        const auto name = nativeLanguageName (key);
        const auto* sample = sampleFor (key);
        rows.add (name + " · 0123456789");
        if (sample != nullptr) rows.addArray (juce::StringArray::fromLines (juce::String::fromUTF8 (sample)));
    }
    if (rows.isEmpty()) rows.add ("0123456789");
    document->plainText = rows.joinIntoString ("\n");
    return document;
}

std::shared_ptr<const LyricsDocument> makeDesktopLyricsFontPreview (const juce::StringArray& languages)
{
    const auto firstLine = [] (const char* sample)
    {
        return juce::String::fromUTF8 (sample).upToFirstOccurrenceOf ("\n", false, false);
    };
    auto document = std::make_shared<LyricsDocument>();
    document->lines.push_back ({ 0.0, firstLine (sampleFor ("zh-hans")),
                                juce::String::fromUTF8 ("Yuèguāng luò zài chuāngbiān"),
                                firstLine (sampleFor ("en")) });

    auto cues = languages;
    cues.addArray ({ "ja", "en" });
    juce::StringArray seen { "zh-hans" };
    for (const auto& language : cues)
    {
        const auto key = languageKey (language);
        if (const auto* sample = sampleFor (key); sample != nullptr && ! seen.contains (key))
        {
            seen.add (key);
            document->lines.push_back ({ static_cast<double> (document->lines.size()), firstLine (sample) });
            if (document->lines.size() == 3) break;
        }
    }
    return document;
}
