#include "CurrentArtwork.h"

#include <cmath>

namespace
{
juce::Image makeAmbience (const juce::Image& cover)
{
    if (cover.isNull()) return {};
    const auto scale = std::min (1.0, 192.0 / std::max (cover.getWidth(), cover.getHeight()));
    const auto source = cover.rescaled (std::max (1, juce::roundToInt (cover.getWidth() * scale)),
                                        std::max (1, juce::roundToInt (cover.getHeight() * scale)),
                                        juce::Graphics::highResamplingQuality).convertedToFormat (juce::Image::ARGB);
    // Keep album silhouettes while smoothing texture at a consistent fraction of the cover.
    const auto sigma = static_cast<float> (std::max (source.getWidth(), source.getHeight())) / 48.0f;
    const int radius = static_cast<int> (std::ceil (3.0f * sigma));
    const auto inner = source.getBounds().translated (radius, radius);
    juce::Image padded (juce::Image::ARGB, source.getWidth() + 2 * radius, source.getHeight() + 2 * radius,
                        true, juce::SoftwareImageType());
    {
        // Extend the edge colours so an opaque album remains opaque up to the window edges.
        juce::Image::BitmapData original (source, juce::Image::BitmapData::readOnly);
        juce::Image::BitmapData pixels (padded, juce::Image::BitmapData::writeOnly);
        for (int y = 0; y < pixels.height; ++y)
            for (int x = 0; x < pixels.width; ++x)
                pixels.setPixelColour (x, y, original.getPixelColour (std::clamp (x - radius, 0, original.width - 1),
                    std::clamp (y - radius, 0, original.height - 1)));
    }
    juce::Image blurred (juce::Image::ARGB, padded.getWidth(), padded.getHeight(), true, juce::SoftwareImageType());
    juce::ImageConvolutionKernel kernel (2 * radius + 1);
    kernel.createGaussianBlur (sigma);
    kernel.applyToImage (blurred, padded, inner);
    return blurred.getClippedImage (inner).createCopy();
}
}

CurrentArtwork::CurrentArtwork (FileLoader loader) : loadFile (std::move (loader)), worker ([this] { run(); }) {}
CurrentArtwork::~CurrentArtwork()
{
    {
        std::lock_guard lock (mutex);
        stopping = true;
        pending.reset();
    }
    wake.notify_one();
    worker.join();
    cancelPendingUpdate();
}
void CurrentArtwork::setFile (juce::String id, juce::String name, const juce::File& file)
{
    set ({ std::move (id), file, {} }, std::move (name));
}
void CurrentArtwork::setImage (juce::String id, juce::String name, juce::Image image)
{
    set ({ std::move (id), {}, std::move (image) }, std::move (name));
}
void CurrentArtwork::set (Input input, juce::String name)
{
    if (input == selected)
    {
        if (title != name)
        {
            title = std::move (name);
            if (displayedGeneration == generation) publish();
        }
        return;
    }
    selected = std::move (input);
    title = std::move (name);
    {
        std::lock_guard lock (mutex);
        ++generation;
        ready.reset();
        pending.reset();
        if (selected.file != juce::File() || selected.image.isValid())
            pending = Request { selected, generation };
    }
    wake.notify_one();
    if (selected.file == juce::File() && selected.image.isNull())
    {
        displayed = {};
        publish();
    }
}
void CurrentArtwork::publish()
{
    displayedGeneration = generation;
    if (onChange) onChange (selected.id, title, displayed);
}
void CurrentArtwork::run()
{
    std::unique_lock lock (mutex);
    while (! stopping)
    {
        wake.wait (lock, [this] { return stopping || pending.has_value(); });
        if (stopping) break;
        auto job = std::move (*pending);
        pending.reset();
        lock.unlock();
        bool invalid = false;
        const auto cover = job.input.file == juce::File() ? job.input.image : loadFile (job.input.file, invalid);
        Result result { { cover, makeAmbience (cover) }, invalid };
        lock.lock();
        if (stopping || job.generation != generation) continue;
        ready = std::move (result);
        triggerAsyncUpdate();
    }
}
void CurrentArtwork::handleAsyncUpdate()
{
    std::optional<Result> result;
    {
        std::lock_guard lock (mutex);
        result.swap (ready);
    }
    if (! result) return;
    const auto file = selected.file;
    displayed = std::move (result->images);
    publish();
    if (result->invalid && onReadFailure) onReadFailure (file);
}
