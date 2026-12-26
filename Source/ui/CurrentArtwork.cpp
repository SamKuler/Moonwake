#include "CurrentArtwork.h"

#include <cmath>

#if JUCE_MAC
 #include "ArtworkAmbience_mac.h"
#endif

namespace
{
float peakBrightness (const juce::Image& image)
{
    if (image.isNull()) return 1.0f;
    const juce::Image::BitmapData pixels (image, juce::Image::BitmapData::readOnly);
    double peak = 0.0;
    for (int y = 0; y < pixels.height; ++y)
        for (int x = 0; x < pixels.width; ++x)
        {
            const auto pixel = pixels.getPixelColour (x, y);
            const auto luminance = 0.2126 * std::pow (pixel.getFloatRed(), 2.2)
                + 0.7152 * std::pow (pixel.getFloatGreen(), 2.2) + 0.0722 * std::pow (pixel.getFloatBlue(), 2.2);
            peak = std::max (peak, std::pow (luminance, 1.0 / 2.2) * pixel.getFloatAlpha());
        }
    return static_cast<float> (peak);
}

juce::Image makeAmbience (const juce::Image& cover)
{
    if (cover.isNull()) return {};
   #if JUCE_MAC
    if (auto native = createNativeArtworkAmbience (cover); native.isValid()) return native;
   #endif
    const auto scale = std::min (1.0, 192.0 / std::max (cover.getWidth(), cover.getHeight()));
    const auto source = cover.rescaled (std::max (1, juce::roundToInt (cover.getWidth() * scale)),
                                        std::max (1, juce::roundToInt (cover.getHeight() * scale)),
                                        juce::Graphics::highResamplingQuality).convertedToFormat (juce::Image::ARGB);
    // Preserve the album's broad colour distribution while softening enlarged contours.
    const auto sigma = static_cast<float> (std::max (source.getWidth(), source.getHeight())) / 16.0f;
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
void CurrentArtwork::setFile (juce::String id, juce::String name, const juce::File& file, juce::Image preview)
{
    if (file == juce::File()) setImage (std::move (id), std::move (name), std::move (preview));
    else set ({ file, {} }, std::move (id), std::move (name), std::move (preview));
}
void CurrentArtwork::setImage (juce::String id, juce::String name, juce::Image image)
{
    set ({ {}, image }, std::move (id), std::move (name), image);
}
void CurrentArtwork::preload (std::vector<juce::File> files)
{
    const std::lock_guard lock (mutex);
    if (files == upcoming) return;
    upcoming = std::move (files);
    std::erase_if (warm, [this] (const auto& item)
    {
        return std::find (upcoming.begin(), upcoming.end(), item.first) == upcoming.end();
    });
    if (! preparing && displayed.cover.isValid() && selected.file != juce::File()
        && std::find (upcoming.begin(), upcoming.end(), selected.file) != upcoming.end())
        warm[selected.file] = displayed;
    wake.notify_one();
}
PreparedArtwork CurrentArtwork::prepared (const juce::File& file) const
{
    const std::lock_guard lock (mutex);
    const auto found = warm.find (file);
    return found == warm.end() ? PreparedArtwork {} : found->second;
}
void CurrentArtwork::set (Input input, juce::String id, juce::String name, juce::Image preview)
{
    const bool metadataChanged = identity != id || title != name;
    identity = std::move (id);
    title = std::move (name);
    // Queue occurrences can refer to the same cover, including an in-flight decode.
    if (input == selected)
    {
        if (metadataChanged) publish();
        return;
    }
    selected = std::move (input);
    preparing = selected.file != juce::File() || selected.image.isValid();
    {
        std::lock_guard lock (mutex);
        ++generation;
        ready.reset();
        pending.reset();
        if (const auto found = warm.find (selected.file); found != warm.end() && found->second.cover.isValid())
        {
            displayed = found->second;
            preparing = false;
        }
        else if (preparing) pending = Request { selected, generation };
    }
    wake.notify_one();
    if (! preparing && selected.file != juce::File()) return publish();
    const auto keepPreview = preview.isValid() && preview == displayed.cover;
    if (! keepPreview) displayed = { std::move (preview), {} };
    if (! keepPreview || metadataChanged) publish();
}
void CurrentArtwork::publish()
{
    const auto& callback = preparing ? onPreview : onChange;
    if (callback) callback (identity, title, displayed);
}
void CurrentArtwork::run()
{
    std::unique_lock lock (mutex);
    while (! stopping)
    {
        const auto missing = [&]
        {
            return std::find_if (upcoming.begin(), upcoming.end(), [this] (const auto& file) { return ! warm.contains (file); });
        };
        wake.wait (lock, [&] { return stopping || pending.has_value() || missing() != upcoming.end(); });
        if (stopping) break;
        auto job = pending ? std::move (*pending) : Request { { *missing(), {} }, 0 };
        pending.reset();
        lock.unlock();
        bool invalid = false;
        const auto cover = job.input.file == juce::File() ? job.input.image : loadFile (job.input.file, invalid);
        lock.lock();
        const auto retain = [&] { return std::find (upcoming.begin(), upcoming.end(), job.input.file) != upcoming.end(); };
        const auto selectedJob = [&]
        {
            if (pending && pending->input == job.input)
            {
                job.generation = pending->generation;
                pending.reset();
            }
            return job.generation != 0 && job.generation == generation;
        };
        if (stopping) break;
        const bool active = selectedJob();
        if (! active && ! retain()) continue;
        if (active && job.input.file != juce::File() && cover.isValid())
        {
            // A cold Core Image context can take longer than the file decode.
            ready = Result { { cover, {} }, false, true };
            triggerAsyncUpdate();
        }
        lock.unlock();
        const auto ambience = makeAmbience (cover);
        Result result { { cover, ambience, peakBrightness (ambience) }, invalid };
        lock.lock();
        if (stopping) break;
        if (retain()) warm[job.input.file] = result.images;
        if (! selectedJob()) continue;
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
    preparing = result->preview;
    displayed = std::move (result->images);
    publish();
    if (result->invalid && onReadFailure) onReadFailure (file);
}
