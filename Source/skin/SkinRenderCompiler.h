#pragma once

#include "PlayerComponentCatalog.h"
#include "SkinPackage.h"
#include "SkinRenderDefinition.h"
#include "SkinTokenStore.h"

#include <set>

class SkinRenderCompiler
{
public:
    struct Declarations
    {
        std::set<juce::String> contextPaths;
        bool declaresRotaryIndicator = false;
    };

    static std::optional<SkinRenderProgram> compileProgram (
        const SkinValidatedDocument&, const SkinTokenStore&, SkinValidationReport&);

    static std::map<juce::String, SkinRenderStyleEntry> compileIndex (
        const SkinValidatedDocument&, const SkinPackage&, const SkinTokenStore&,
        const PlayerComponentCatalog&, SkinValidationReport&, Declarations* = nullptr);

    static bool rebindProgramTokens (SkinRenderProgram&, const SkinTokenStore&,
                                     SkinValidationReport&);
};
