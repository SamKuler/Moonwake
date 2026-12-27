#pragma once

#include <juce_core/juce_core.h>
#include <map>

// The JUCE macOS menu bridge passes titles and commands to AppKit but omits
// item images. Register symbols alongside the application's menu commands.
class MenuBarIcons
{
public:
    using Groups = std::map<int, juce::StringPairArray>;
    void set (int group, const juce::String& title, const juce::String& symbol);
    void attach();
    ~MenuBarIcons();

private:
    Groups groups;
    std::function<void()> detach;
};

#ifdef __OBJC__
@class NSMenu;
[[nodiscard]] std::function<void()> observeMenuBarIcons (NSMenu*, const MenuBarIcons::Groups&);
#endif
