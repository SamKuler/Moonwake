#pragma once

#include "sources/SourceHttp.h"
#include <juce_graphics/juce_graphics.h>

// Message-thread cache for visible catalogue artwork. A miss returns an empty
// image immediately. Repaint from onChange and clear when the account changes.
class CatalogueThumbnails final
{
public:
    using Transport = std::function<SourceHttpResponse (const SourceHttpRequest&, const std::atomic_bool&)>;

    CatalogueThumbnails();
    explicit CatalogueThumbnails (Transport);
    ~CatalogueThumbnails();

    enum class Size { row = 128, cover = 448 };
    [[nodiscard]] juce::Image get (const juce::String& url, Size = Size::row, const juce::File& previewFile = {});
    void prefetchPreview (const juce::String& url, const juce::File&);
    [[nodiscard]] juce::Image getLocal (const juce::File&, const juce::String& fallbackUrl = {}, Size = Size::row);
    // Read the best available thumbnail without starting a request.
    [[nodiscard]] juce::Image cached (const juce::String& pathOrUrl) const;
    void clear();
    std::function<void()> onChange;
    std::function<void (const juce::File&)> onLocalMiss;

private:
    juce::Image request (const juce::String&, Size, const juce::String& fallbackUrl = {}, const juce::File& previewFile = {});
    void startNext();
    struct Cache;
    std::unique_ptr<Cache> cache;
};
