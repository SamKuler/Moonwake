#include "skin/SkinFontResolver.h"

class SkinFontResolverTests final : public juce::UnitTest
{
public:
    SkinFontResolverTests() : UnitTest ("SkinFontResolver", "skin") {}

    void runTest() override
    {
        beginTest ("malformed font data preserves the empty typeface failure result");
        {
            const juce::String invalidFont ("not-a-font");
            expect (juce::Typeface::createSystemTypefaceFor (
                invalidFont.toRawUTF8(), invalidFont.getNumBytesAsUTF8()) == nullptr);
        }

        beginTest ("generic CSS families map to JUCE platform families");
        expectEquals (SkinFontResolver::resolveGenericFamily ("system-ui"),
                      juce::Font::getSystemUIFontName());
        expectEquals (SkinFontResolver::resolveGenericFamily ("sans-serif"),
                      juce::Font::getDefaultSansSerifFontName());
        expectEquals (SkinFontResolver::resolveGenericFamily ("serif"),
                      juce::Font::getDefaultSerifFontName());
        expectEquals (SkinFontResolver::resolveGenericFamily ("monospace"),
                      juce::Font::getDefaultMonospacedFontName());
        expectEquals (SkinFontResolver::resolveGenericFamily ("Avenir Next"),
                      juce::String ("Avenir Next"));

        beginTest ("generic-only font stacks retain their requested platform family category");
        for (const auto* generic : { "system-ui", "sans-serif", "serif", "monospace" })
        {
            SkinFontValue value;
            value.families = { generic };
            const auto face = SkinFontResolver::resolve (value, {}, value.families);
            expectEquals (face.family, SkinFontResolver::resolveGenericFamily (generic));
            const auto font = SkinFontResolver::makeFont (face, 17.0f);
            expect (font.getTypefacePtr() != nullptr);
            if (juce::String (generic) == "monospace")
                expectWithinAbsoluteError (juce::GlyphArrangement::getStringWidth (font, "iiii"),
                                           juce::GlyphArrangement::getStringWidth (font, "WWWW"), 0.01f);
        }

        beginTest ("missing first family falls through to an available monospaced family");
        {
            const auto mono = juce::Font::findAllTypefaceStyles ("Menlo").isEmpty()
                ? juce::Font::getDefaultMonospacedFontName() : juce::String ("Menlo");
            SkinFontValue value;
            value.families = { "Moonwake nonexistent font regression", mono, "monospace" };
            value.weight = 500;
            const auto resolved = SkinFontResolver::resolve (value, {}, value.families);
            expectEquals (resolved.family, mono);
            for (const auto& font : { SkinFontResolver::makeFont (resolved, 17.0f),
                                     SkinFontResolver::makeFallbackFont (value, 17.0f) })
            {
                expectWithinAbsoluteError (juce::GlyphArrangement::getStringWidth (font, "iiii"),
                                           juce::GlyphArrangement::getStringWidth (font, "WWWW"), 0.01f);
                expectWithinAbsoluteError (font.getHeight(), 17.0f, 0.001f);
            }
        }

        beginTest ("real regular medium and demi-bold styles retain requested numeric weights");
        {
            const auto styles = juce::Font::findAllTypefaceStyles ("Avenir Next");
            if (! styles.isEmpty())
                for (const auto& [weight, style] : { std::pair { 400, "Regular" }, { 500, "Medium" }, { 600, "Demi Bold" } })
                {
                    SkinFontValue value;
                    value.families = { "Avenir Next", "sans-serif" };
                    value.weight = weight;
                    const auto resolved = SkinFontResolver::resolve (value, {}, value.families);
                    expectEquals (resolved.style, juce::String (style));
                    expectEquals (SkinFontResolver::makeFont (resolved, 17.0f).getTypefacePtr()->getStyle(), juce::String (style));
                }
        }

        beginTest ("em fonts retain tracking in em units and keep cache entries separate");
        {
            SkinFontValue legacy;
            legacy.families = { "Avenir Next", "sans-serif" };
            legacy.tracking = -0.032f;
            auto em = legacy;
            em.sizeUnit = SkinFontValue::SizeUnit::em;
            const auto face = SkinFontResolver::resolve (em, {}, em.families);
            expect (! face.matches (legacy));
            const auto font = SkinFontResolver::makeFont (face, 34.0f);
            expectWithinAbsoluteError (font.getHeightInPoints(), 34.0f, 0.001f);
            expectWithinAbsoluteError (font.getExtraKerningFactor() * font.getHeight(),
                                       -0.032f * 34.0f, 0.001f);
            expectWithinAbsoluteError (SkinFontResolver::makeFallbackFont (legacy, 34.0f).getHeight(),
                                       34.0f, 0.001f);
        }

        beginTest ("line height changes baseline spacing without scaling glyphs");
        for (const auto unit : { SkinFontValue::SizeUnit::height, SkinFontValue::SizeUnit::em })
        for (const auto tracking : { -0.032f, 0.0f, 0.12f })
        {
            SkinFontValue natural;
            natural.families = { "Avenir Next", "sans-serif" };
            natural.sizeUnit = unit;
            natural.tracking = tracking;
            const auto original = SkinFontResolver::makeFallbackFont (natural, 34.0f);
            for (const auto leading : { 1.0f, 1.12f, 1.45f, 3.0f })
            {
                auto spaced = natural;
                spaced.lineHeight = leading;
                const auto face = SkinFontResolver::resolve (spaced, {}, spaced.families);
                expect (! face.matches (natural));
                const auto font = SkinFontResolver::makeFont (face, 34.0f);
                expectWithinAbsoluteError (font.getHeight(), original.getHeightInPoints() * leading, 0.001f);
                expectWithinAbsoluteError (font.getHeightInPoints(), original.getHeightInPoints(), 0.001f);
                expectWithinAbsoluteError (juce::GlyphArrangement::getStringWidth (font, "Night Tide"),
                                           juce::GlyphArrangement::getStringWidth (original, "Night Tide"), 0.01f);
            }
        }

       #if JUCE_MAC
        beginTest ("system UI fonts retain native glyphs and requested weight and italic geometry");
        {
            const auto native = juce::Typeface::findSystemTypeface();
            expect (native != nullptr);
            if (native == nullptr) return;
            const auto glyphPath = [] (const juce::Font& font)
            {
                juce::GlyphArrangement glyphs;
                glyphs.addLineOfText (font, "Night Tide", 0.0f, 0.0f);
                juce::Path path;
                glyphs.createPath (path);
                return path;
            };
            if (const auto range = native->getRangeForVariable ("wght"))
            {
                const juce::FontVariableSetting settings[] { { "wght", range->clipValue (700.0f) } };
                const auto weighted = native->cloneWithVariableSettings (settings);
                const auto defaults = native->cloneWithVariableSettings ({});
                expect (weighted != nullptr && defaults != nullptr);
                if (weighted != nullptr && defaults != nullptr)
                {
                    const auto reset = weighted->cloneWithVariableSettings ({});
                    expect (reset != nullptr);
                    if (reset != nullptr)
                        expect (glyphPath (juce::Font (juce::FontOptions (reset).withHeight (13.0f)))
                                    == glyphPath (juce::Font (juce::FontOptions (defaults).withHeight (13.0f))),
                                "Empty variable settings must restore the default glyph outlines.");
                }
            }
            juce::Path previousUpright;
            for (const auto weight : { 400, 500, 700 })
            {
                juce::Path upright;
                for (const auto italic : { false, true })
                {
                    SkinFontValue value;
                    value.families = { "system-ui", "Helvetica Neue", "sans-serif" };
                    value.weight = weight;
                    value.italic = italic;
                    const auto face = SkinFontResolver::resolve (value, {}, value.families);
                    expectEquals (face.family, juce::Font::getSystemUIFontName());
                    const auto font = SkinFontResolver::makeFont (face, 13.0f);
                    const auto typeface = font.getTypefacePtr();
                    expect (typeface != nullptr);
                    if (typeface == nullptr) continue;
                    expectEquals (typeface->getName(), native->getName());
                    expectWithinAbsoluteError (font.getHeight(), 13.0f, 0.001f);
                    const auto path = glyphPath (font);
                    expect (! path.isEmpty());
                    if (italic)
                        expect (path != upright, "Italic must change the glyph outlines at the same weight.");
                    else
                    {
                        upright = path;
                        if (weight == 400)
                            expect (path == glyphPath (juce::Font (juce::FontOptions (native).withHeight (13.0f))));
                        if (! previousUpright.isEmpty())
                            expect (path != previousUpright, "Weight must change the glyph outlines.");
                        previousUpright = path;
                    }
                }
            }
        }

       #endif

        beginTest ("numeric weights select the closest real style");
        const juce::StringArray styles {
            "Regular", "Italic", "Medium", "Medium Italic",
            "Demi Bold", "Demi Bold Italic", "Bold", "Heavy"
        };
        expectEquals (SkinFontResolver::chooseClosestStyle (styles, 400, false),
                      juce::String ("Regular"));
        expectEquals (SkinFontResolver::chooseClosestStyle (styles, 500, false),
                      juce::String ("Medium"));
        expectEquals (SkinFontResolver::chooseClosestStyle (styles, 600, false),
                      juce::String ("Demi Bold"));
        expectEquals (SkinFontResolver::chooseClosestStyle (styles, 700, false),
                      juce::String ("Bold"));
        expectEquals (SkinFontResolver::chooseClosestStyle (styles, 500, true),
                      juce::String ("Medium Italic"));
    }
};

static SkinFontResolverTests skinFontResolverTests;
