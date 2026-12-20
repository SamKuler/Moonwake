#include <juce_core/juce_core.h>

namespace
{
class SkinVisualIsolationTests final : public juce::UnitTest
{
public:
    SkinVisualIsolationTests() : UnitTest ("SkinVisualIsolation", "skin") {}

    void runTest() override
    {
        const juce::File root (MOONWAKE_SOURCE_DIR);

        beginTest ("legacy appearance and workspace layout types are absent");
        const juce::String oldAppearanceType = "Player" "LookAndFeel";
        const juce::String oldLayoutType = "Workspace" "Layout";
        expect (! root.getChildFile ("Source/ui/" + oldAppearanceType + ".h").exists());
        expect (! root.getChildFile ("Source/ui/" + oldAppearanceType + ".cpp").exists());
        expect (! root.getChildFile ("Source/ui/" + oldLayoutType + ".h").exists());
        expect (! root.getChildFile ("Source/ui/" + oldLayoutType + ".cpp").exists());
        expect (! root.getChildFile ("Tests/" + oldLayoutType + "Tests.cpp").exists());

        juce::Array<juce::File> sourceFiles;
        root.getChildFile ("Source").findChildFiles (
            sourceFiles, juce::File::findFiles, true, "*.cpp");
        root.getChildFile ("Source").findChildFiles (
            sourceFiles, juce::File::findFiles, true, "*.h");
        sourceFiles.add (root.getChildFile ("CMakeLists.txt"));
        for (const auto& file : sourceFiles)
        {
            const auto text = file.loadFileAsString();
            expect (! text.containsWholeWord (oldAppearanceType),
                    file.getRelativePathFrom (root));
            expect (! text.containsWholeWord (oldLayoutType),
                    file.getRelativePathFrom (root));
        }
    }
};

SkinVisualIsolationTests skinVisualIsolationTests;
} // namespace
