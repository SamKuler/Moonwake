#pragma once
#include "sources/MusicSourceStore.h"
#import <WebKit/WebKit.h>

namespace PlaylistWebsite
{
enum class Mode { signIn, refresh, browse };
struct Page
{
    WebsitePlaylists::Items entries;
    bool avatar = false;
    bool inLibrary = false;
    bool incomplete = false;
};

void open (NSWindow*, const MusicSourceAccount&, std::function<void (WebsitePlaylists::Items)>, Mode = Mode::signIn);
void readPage (WKWebView*, const MusicSourceAccount&, std::function<void (WebsitePlaylists::Items)>);
void inspect (WKWebView*, const MusicSourceAccount&, const juce::String& expectedPath, std::function<void (Page)>);
}
