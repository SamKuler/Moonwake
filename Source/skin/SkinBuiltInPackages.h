#pragma once

#include "SkinPackage.h"

#include <span>

class SkinBuiltInPackages
{
public:
    enum class Package { foundation, defaultSkin, classic };

    struct Descriptor
    {
        Package package;
        const char* id;
        const char* directory;
    };

    static std::span<const Descriptor> descriptors();

    static std::optional<SkinPackage> create (Package, SkinValidationReport&);
};
