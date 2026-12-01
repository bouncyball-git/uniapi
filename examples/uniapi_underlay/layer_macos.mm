// Copyright (C) 2026 bouncyball
// Licensed under the Apache License, Version 2.0; see the LICENSE file at the project's root.
// SPDX-License-Identifier: Apache-2.0

// The example's layer on macOS: a CAMetalLayer drawn with Metal at the display's own rate: a
// CADisplayLink from the screen (macOS 14), asking for its highest rate (120 Hz on ProMotion),
// on the main run loop in its common modes (it keeps drawing while the window is resized). The
// bars are drawn by a tiny shader: one quad per bar, its rectangle and colour per instance.

#include "layer.hpp"

#import <Cocoa/Cocoa.h>
#import <Metal/Metal.h>
#import <QuartzCore/QuartzCore.h>

#include <algorithm>
#include <cmath>
#include <functional>

// The display link's target: calls `tick` at each of the display's frames.
@interface UnderlayTicker : NSObject
@property(nonatomic, assign) std::function<void()>* tick;
- (void)step:(CADisplayLink*)link;
@end
@implementation UnderlayTicker
- (void)step:(CADisplayLink*)link {
    if (self.tick && *self.tick) (*self.tick)();
}
@end

namespace {

const char* kShaders = R"(
#include <metal_stdlib>
using namespace metal;
struct Bar { float4 rect; float4 colour; };  // rect: x0, y0, x1, y1 in clip space
struct Out { float4 position [[position]]; float4 colour; };
vertex Out bars(uint v [[vertex_id]], uint i [[instance_id]], constant Bar* list [[buffer(0)]]) {
    const float4 r = list[i].rect;
    const float2 corner = float2((v & 1) ? r.z : r.x, (v & 2) ? r.w : r.y);
    Out out;
    out.position = float4(corner, 0, 1);
    out.colour = list[i].colour;
    return out;
}
fragment float4 colour(Out in [[stage_in]]) { return in.colour; }
)";

struct Bar {
    float rect[4];
    float colour[4];
};

class MetalLayer final : public NativeLayer {
public:
    bool init(std::string& error) {
        device_ = MTLCreateSystemDefaultDevice();
        if (!device_) {
            error = "no Metal device";
            return false;
        }
        layer_ = [CAMetalLayer layer];
        layer_.device = device_;
        layer_.pixelFormat = MTLPixelFormatBGRA8Unorm;
        layer_.framebufferOnly = YES;
        queue_ = [device_ newCommandQueue];
        NSError* failure = nil;
        id<MTLLibrary> library = [device_ newLibraryWithSource:@(kShaders) options:nil error:&failure];
        if (!library) {
            error = failure ? failure.localizedDescription.UTF8String : "the shaders don't compile";
            return false;
        }
        MTLRenderPipelineDescriptor* pipeline = [MTLRenderPipelineDescriptor new];
        pipeline.vertexFunction = [library newFunctionWithName:@"bars"];
        pipeline.fragmentFunction = [library newFunctionWithName:@"colour"];
        pipeline.colorAttachments[0].pixelFormat = layer_.pixelFormat;
        pipeline_ = [device_ newRenderPipelineStateWithDescriptor:pipeline error:&failure];
        if (!pipeline_) {
            error = "no render pipeline";
            return false;
        }
        start_ = CACurrentMediaTime();
        tick_ = [this] {
            if (running_) draw();
        };
        ticker_ = [UnderlayTicker new];
        ticker_.tick = &tick_;
        NSScreen* screen = NSScreen.mainScreen;
        link_ = [screen displayLinkWithTarget:ticker_ selector:@selector(step:)];
        const float fastest = float(std::max<NSInteger>(60, screen.maximumFramesPerSecond));
        link_.preferredFrameRateRange = CAFrameRateRangeMake(60, fastest, fastest);
        [link_ addToRunLoop:NSRunLoop.mainRunLoop forMode:NSRunLoopCommonModes];
        return true;
    }

    ~MetalLayer() override {
        [link_ invalidate];
        ticker_.tick = nullptr;
    }

    void* native() override { return (__bridge void*)layer_; }
    void resize(int width, int height) override { layer_.drawableSize = CGSizeMake(width, height); }
    void setRunning(bool running) override { running_ = running; }
    long frames() const override { return frames_; }
    std::string api() const override { return "Metal (CAMetalLayer)"; }

private:
    void draw() {
        const CGSize size = layer_.drawableSize;
        if (size.width < 1 || size.height < 1) return;
        id<CAMetalDrawable> drawable = [layer_ nextDrawable];
        if (!drawable) return;
        const double t = CACurrentMediaTime() - start_;
        const double h = std::fmod(t * 0.05, 1.0);
        MTLRenderPassDescriptor* pass = [MTLRenderPassDescriptor renderPassDescriptor];
        pass.colorAttachments[0].texture = drawable.texture;
        pass.colorAttachments[0].loadAction = MTLLoadActionClear;
        pass.colorAttachments[0].storeAction = MTLStoreActionStore;
        pass.colorAttachments[0].clearColor = MTLClearColorMake(0.35 + 0.25 * std::sin(6.2832 * h), 0.25 + 0.2 * std::sin(6.2832 * (h + 0.33)),
                                                                0.45 + 0.25 * std::sin(6.2832 * (h + 0.66)), 1);
        static const float colours[4][3] = {{1, 0.85f, 0.2f}, {0.2f, 0.9f, 0.6f}, {0.95f, 0.35f, 0.4f}, {0.4f, 0.6f, 1}};
        Bar bars[4];
        for (int i = 0; i < 4; ++i) {
            const double bar = 1.0 / 12;  // of the width
            const double x = std::fmod(t * (0.12 + 0.07 * i) + i * 0.25, 1.0) * (1 + bar) - bar;
            const double top = 0.1 + 0.2 * i, bottom = 0.25 + 0.2 * i;
            bars[i] = {{float(x * 2 - 1), float(1 - bottom * 2), float((x + bar) * 2 - 1), float(1 - top * 2)},
                       {colours[i][0], colours[i][1], colours[i][2], 1}};
        }
        id<MTLCommandBuffer> commands = [queue_ commandBuffer];
        id<MTLRenderCommandEncoder> encoder = [commands renderCommandEncoderWithDescriptor:pass];
        [encoder setRenderPipelineState:pipeline_];
        [encoder setVertexBytes:bars length:sizeof bars atIndex:0];
        [encoder drawPrimitives:MTLPrimitiveTypeTriangleStrip vertexStart:0 vertexCount:4 instanceCount:4];
        [encoder endEncoding];
        [commands presentDrawable:drawable];
        [commands commit];
        ++frames_;
    }

    id<MTLDevice> device_ = nil;
    id<MTLCommandQueue> queue_ = nil;
    id<MTLRenderPipelineState> pipeline_ = nil;
    CAMetalLayer* layer_ = nil;
    UnderlayTicker* ticker_ = nil;
    CADisplayLink* link_ = nil;
    std::function<void()> tick_;
    double start_ = 0;
    bool running_ = true;
    long frames_ = 0;
};

}  // namespace

std::unique_ptr<NativeLayer> MakeNativeLayer(std::string& error) {
    auto layer = std::make_unique<MetalLayer>();
    if (!layer->init(error)) return nullptr;
    return layer;
}
