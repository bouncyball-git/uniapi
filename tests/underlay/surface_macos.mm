// Copyright (C) 2026 bouncyball
// Licensed under the Apache License, Version 2.0; see the LICENSE file at the project's root.
// SPDX-License-Identifier: Apache-2.0

// The underlay test on macOS: a CALayer of one colour; the window read back with
// CGWindowListCreateImage (the program's own window: no screen recording permission needed).

#include "surface.hpp"

#import <Cocoa/Cocoa.h>
#import <QuartzCore/QuartzCore.h>

#include <dlfcn.h>

#include <algorithm>

namespace {

class LayerSurface final : public Surface {
public:
    explicit LayerSurface(Rgb colour) {
        layer_ = [CALayer layer];
        CGColorRef color = CGColorCreateSRGB(colour.r / 255.0, colour.g / 255.0, colour.b / 255.0, 1.0);
        layer_.backgroundColor = color;
        CGColorRelease(color);
        other_ = [NSObject new];
    }
    void* native() override { return (__bridge void*)layer_; }
    void* notALayer() override { return (__bridge void*)other_; }  // an Objective-C object, not a layer
    void resize(int, int) override {}  // uniapi sizes the layer to the page area

private:
    CALayer* layer_ = nil;
    NSObject* other_ = nil;
};

}  // namespace

std::unique_ptr<Surface> MakeSurface(Rgb colour, std::string&) { return std::make_unique<LayerSurface>(colour); }

bool CanReadPixels() { return true; }

Rgb ReadPixel(const std::string& title, double x, double y) {
    NSString* wanted = @(title.c_str());
    NSWindow* window = nil;
    for (NSWindow* w in NSApp.windows) {
        if ([w.title isEqualToString:wanted]) window = w;
    }
    if (!window) return {-1, -1, -1};
    const NSRect content = [window contentRectForFrameRect:window.frame];
    const CGFloat scale = window.backingScaleFactor;
    // CGWindowListCreateImage is obsoleted in the macOS 15 SDK (an error to call, not a warning) but
    // still in CoreGraphics: looked up at run time (ScreenCaptureKit is asynchronous).
    using CreateImage = CGImageRef (*)(CGRect, CGWindowListOption, CGWindowID, CGWindowImageOption);
    static const auto createImage = reinterpret_cast<CreateImage>(dlsym(RTLD_DEFAULT, "CGWindowListCreateImage"));
    if (!createImage) return {-1, -1, -1};
    CGImageRef image = createImage(CGRectNull, kCGWindowListOptionIncludingWindow, CGWindowID(window.windowNumber),
                                   kCGWindowImageBoundsIgnoreFraming | kCGWindowImageBestResolution);
    if (!image) return {-1, -1, -1};
    // The image is the window's frame, top row first; the page area is its content rectangle.
    const size_t width = CGImageGetWidth(image), height = CGImageGetHeight(image);
    const CGFloat titleBar = (NSHeight(window.frame) - NSHeight(content)) * scale;
    const size_t px = std::min(width - 1, size_t(x * NSWidth(content) * scale));
    const size_t py = std::min(height - 1, size_t(titleBar + y * NSHeight(content) * scale));
    uint8_t pixel[4] = {0, 0, 0, 0};
    CGColorSpaceRef space = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    CGContextRef context = CGBitmapContextCreate(pixel, 1, 1, 8, 4, space, kCGImageAlphaPremultipliedLast);
    CGContextDrawImage(context, CGRectMake(-CGFloat(px), -CGFloat(height - 1 - py), width, height), image);
    CGContextRelease(context);
    CGColorSpaceRelease(space);
    CGImageRelease(image);
    return {pixel[0], pixel[1], pixel[2]};
}
