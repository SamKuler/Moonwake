#include "sources/MusicAccountQR.h"
#import <CoreImage/CoreImage.h>

namespace
{
class MusicAccountQRTests final : public juce::UnitTest
{
public:
    MusicAccountQRTests() : UnitTest ("Music account QR", "sources") {}

    void runTest() override
    {
        @autoreleasepool
        {
            beginTest ("The account QR survives display scaling and decodes to the exact verification URL");
            const juce::String url = "https://music.example/verify?user_code=ABCD-EFGH&return=%2Fme%3Fx%3D1";
            const auto qr = MusicAccountQR::render (url);
            expect (qr.isValid() && qr.getWidth() == qr.getHeight());
            if (qr.isNull()) return;

            const int size = qr.getWidth() * 6;
            auto displayed = qr.rescaled (size, size, juce::Graphics::lowResamplingQuality);
            juce::MemoryOutputStream encoded;
            expect (juce::PNGImageFormat().writeImageToStream (displayed, encoded));
            auto* data = [NSData dataWithBytes:encoded.getData() length:encoded.getDataSize()];
            auto* detector = [CIDetector detectorOfType:CIDetectorTypeQRCode context:nil
                options:@{ CIDetectorAccuracy: CIDetectorAccuracyHigh }];
            auto* rendered = [CIImage imageWithData:data];
            if (! rendered) { expect (false, "Unable to read the rendered QR image."); return; }
            auto* codes = [detector featuresInImage:rendered];
            expectEquals (static_cast<int> (codes.count), 1);
            if (codes.count == 1)
            {
                auto* code = (CIQRCodeFeature*) codes.firstObject;
                expectEquals (juce::String::fromUTF8 (code.messageString.UTF8String), url);
            }

            beginTest ("Modules are opaque black or white with a clear margin and upright finder marks");
            const juce::Image::BitmapData pixels (qr, juce::Image::BitmapData::readOnly);
            const int side = qr.getWidth();
            int border = side;
            bool monochrome = true;
            for (int y = 0; y < side; ++y)
                for (int x = 0; x < side; ++x)
                {
                    const auto colour = pixels.getPixelColour (x, y);
                    if (colour == juce::Colours::black)
                        border = std::min ({ border, x, y, side - 1 - x, side - 1 - y });
                    else if (colour != juce::Colours::white)
                        monochrome = false;
                }
            expect (monochrome && border >= 4 && side - 2 * border >= 21);
            if (side - 2 * border < 21) return;
            const auto finder = [&] (int left, int top)
            {
                for (int y = 0; y < 7; ++y)
                    for (int x = 0; x < 7; ++x)
                    {
                        const auto ring = std::min ({ x, y, 6 - x, 6 - y });
                        if (pixels.getPixelColour (left + x, top + y)
                            != (ring == 1 ? juce::Colours::white : juce::Colours::black)) return false;
                    }
                return true;
            };
            const int far = side - border - 7;
            expect (finder (border, border) && finder (far, border) && finder (border, far));
        }
    }
};

MusicAccountQRTests accountQRTests;
}
