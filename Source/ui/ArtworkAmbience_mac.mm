#include "ArtworkAmbience_mac.h"
#import <CoreImage/CoreImage.h>

juce::Image createNativeArtworkAmbience (const juce::Image& cover)
{
    @autoreleasepool
    {
        constexpr int side = 192;
        const auto scale = std::min (1.0, static_cast<double> (side) / std::max (cover.getWidth(), cover.getHeight()));
        const auto pixels = juce::SoftwareImageType().convert (cover.rescaled (
            std::max (1, juce::roundToInt (cover.getWidth() * scale)),
            std::max (1, juce::roundToInt (cover.getHeight() * scale)), juce::Graphics::highResamplingQuality)
                .convertedToFormat (juce::Image::ARGB));
        const juce::Image::BitmapData input (pixels, juce::Image::BitmapData::readOnly);
        auto* bytes = [NSData dataWithBytes:input.data length:static_cast<NSUInteger> (input.lineStride * input.height)];
        auto colourSpace = CGColorSpaceCreateWithName (kCGColorSpaceSRGB);
        const juce::ScopeGuard releaseSpace { [&] { CGColorSpaceRelease (colourSpace); } };
        auto* source = [CIImage imageWithBitmapData:bytes bytesPerRow:static_cast<size_t> (input.lineStride)
            size:CGSizeMake (input.width, input.height) format:kCIFormatBGRA8 colorSpace:colourSpace];
        const auto frame = CGRectMake (0, 0, side, side);
        const auto layer = [&] (double angle, double x, double y)
        {
            const auto factor = static_cast<double> (side) / std::min (input.width, input.height);
            auto transform = CGAffineTransformMakeTranslation (-input.width * 0.5, -input.height * 0.5);
            transform = CGAffineTransformConcat (transform, CGAffineTransformMakeScale (factor, factor));
            transform = CGAffineTransformConcat (transform, CGAffineTransformMakeRotation (angle));
            transform = CGAffineTransformConcat (transform, CGAffineTransformMakeTranslation (side * (0.5 + x), side * (0.5 + y)));
            // Tiling retains image colours when a rotated layer samples outside the original frame.
            return [[[source imageByApplyingFilter:@"CIAffineTile"] imageByApplyingTransform:transform] imageByCroppingToRect:frame];
        };
        const auto blend = [&] (CIImage* foreground, CIImage* background, double x, double y)
        {
            auto* mask = [CIFilter filterWithName:@"CIRadialGradient" withInputParameters:@{
                kCIInputCenterKey: [CIVector vectorWithX:x * side Y:y * side],
                @"inputRadius0": @(side * 0.12), @"inputRadius1": @(side * 0.48),
                @"inputColor0": CIColor.whiteColor, @"inputColor1": CIColor.blackColor }].outputImage;
            return [foreground imageByApplyingFilter:@"CIBlendWithMask" withInputParameters:@{
                kCIInputBackgroundImageKey: background, kCIInputMaskImageKey: mask }];
        };
        auto* image = blend (layer (1.65, -0.08, 0.12), layer (-0.35, 0.10, -0.06), 0.22, 0.70);
        image = blend (layer (-1.20, 0.18, -0.12), image, 0.85, 0.18);
        for (const auto& twist : { std::array { 0.30, 0.42, 1.40, 0.80 }, std::array { 0.76, 0.65, -1.00, 0.65 } })
            image = [[[image imageByClampingToExtent] imageByApplyingFilter:@"CITwirlDistortion" withInputParameters:@{
                kCIInputCenterKey: [CIVector vectorWithX:twist[0] * side Y:twist[1] * side],
                kCIInputAngleKey: @(twist[2]), kCIInputRadiusKey: @(twist[3] * side) }] imageByCroppingToRect:frame];
        image = [[[image imageByClampingToExtent] imageByApplyingGaussianBlurWithSigma:side * 0.055] imageByCroppingToRect:frame];

        // Core Image contexts can be shared by background workers; filters above remain local.
        static CIContext* context = [CIContext contextWithOptions:@{ kCIContextCacheIntermediates: @NO }];
        auto rendered = [context createCGImage:image fromRect:frame format:kCIFormatBGRA8 colorSpace:colourSpace];
        if (rendered == nullptr) return {};
        const juce::ScopeGuard releaseImage { [&] { CGImageRelease (rendered); } };
        juce::Image result (juce::Image::ARGB, side, side, true, juce::SoftwareImageType());
        juce::Image::BitmapData output (result, juce::Image::BitmapData::writeOnly);
        auto bitmap = CGBitmapContextCreate (output.data, side, side, 8, static_cast<size_t> (output.lineStride),
            colourSpace, static_cast<CGBitmapInfo> (kCGBitmapByteOrder32Little)
                | static_cast<CGBitmapInfo> (kCGImageAlphaPremultipliedFirst));
        if (bitmap == nullptr) return {};
        CGContextDrawImage (bitmap, frame, rendered);
        CGContextRelease (bitmap);
        return result;
    }
}
