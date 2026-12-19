#include "MusicAccountQR.h"
#import <CoreImage/CoreImage.h>

juce::Image MusicAccountQR::render (const juce::String& url)
{
    @autoreleasepool
    {
        if (url.isEmpty()) return {};
        auto* message = [NSData dataWithBytes:url.toRawUTF8() length:url.getNumBytesAsUTF8()];
        auto* code = [CIFilter filterWithName:@"CIQRCodeGenerator"
            withInputParameters:@{ @"inputMessage": message, @"inputCorrectionLevel": @"M" }].outputImage;
        if (! code) return {};

        static CIContext* context = [CIContext contextWithOptions:@{ kCIContextCacheIntermediates: @NO }];
        auto image = [context createCGImage:code fromRect:code.extent];
        if (! image) return {};
        const juce::ScopeGuard releaseImage { [&] { CGImageRelease (image); } };

        constexpr int margin = 4;
        const auto modules = static_cast<int> (CGImageGetWidth (image));
        const auto side = modules + 2 * margin;
        juce::Image result (juce::Image::ARGB, side, side, false, juce::SoftwareImageType());
        result.clear (result.getBounds(), juce::Colours::white);
        juce::Image::BitmapData pixels (result, juce::Image::BitmapData::readWrite);
        auto space = CGColorSpaceCreateWithName (kCGColorSpaceSRGB);
        auto bitmap = CGBitmapContextCreate (pixels.data, static_cast<size_t> (side), static_cast<size_t> (side),
            8, static_cast<size_t> (pixels.lineStride), space, static_cast<CGBitmapInfo> (kCGBitmapByteOrder32Little)
                | static_cast<CGBitmapInfo> (kCGImageAlphaPremultipliedFirst));
        CGColorSpaceRelease (space);
        if (! bitmap) return {};
        CGContextSetInterpolationQuality (bitmap, kCGInterpolationNone);
        CGContextDrawImage (bitmap, CGRectMake (margin, margin, modules, modules), image);
        CGContextRelease (bitmap);
        return result;
    }
}
