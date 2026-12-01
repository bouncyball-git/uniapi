// Copyright (C) 2026 bouncyball
// Licensed under the Apache License, Version 2.0; see the LICENSE file at the project's root.
// SPDX-License-Identifier: Apache-2.0

// The example's layer on Windows: a Direct3D 11 swapchain made for composition
// (CreateSwapChainForComposition), drawn on a thread of its own at the display's rate (Present 1).
// The picture is made with ClearView alone (rectangles of colour), so no shaders are needed.

#include "layer.hpp"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <d3d11_1.h>
#include <dxgi1_2.h>
#include <wrl/client.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <mutex>
#include <thread>

using Microsoft::WRL::ComPtr;

namespace {

class D3D11Layer final : public NativeLayer {
public:
    bool init(std::string& error) {
        const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_1};
        ComPtr<ID3D11DeviceContext> context;
        HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
                                       levels, 1, D3D11_SDK_VERSION, &device_, nullptr, &context);
        if (FAILED(hr) || FAILED(context.As(&context_))) {
            error = "no Direct3D 11.1 device";
            return false;
        }
        ComPtr<IDXGIDevice> dxgiDevice;
        ComPtr<IDXGIAdapter> adapter;
        ComPtr<IDXGIFactory2> factory;
        device_.As(&dxgiDevice);
        dxgiDevice->GetAdapter(&adapter);
        adapter->GetParent(IID_PPV_ARGS(&factory));
        DXGI_SWAP_CHAIN_DESC1 desc = {};
        desc.Width = 64;  // resized to the page area (onUnderlayResized) before anything is drawn
        desc.Height = 64;
        desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        desc.SampleDesc.Count = 1;
        desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        desc.BufferCount = 2;
        desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
        desc.AlphaMode = DXGI_ALPHA_MODE_IGNORE;
        hr = factory->CreateSwapChainForComposition(device_.Get(), &desc, nullptr, &swapChain_);
        if (FAILED(hr)) {
            error = "CreateSwapChainForComposition failed";
            return false;
        }
        thread_ = std::thread([this] { loop(); });
        return true;
    }

    ~D3D11Layer() override {
        quit_ = true;
        if (thread_.joinable()) thread_.join();
    }

    void* native() override { return swapChain_.Get(); }

    void resize(int width, int height) override {
        std::lock_guard<std::mutex> lock(mutex_);
        width_ = width;
        height_ = height;
        resized_ = true;
    }

    void setRunning(bool running) override { running_ = running; }
    long frames() const override { return frames_; }
    std::string api() const override { return "Direct3D 11 (composition swapchain)"; }

private:
    // The drawing thread: the swapchain is only touched here (ResizeBuffers included).
    void loop() {
        const auto start = std::chrono::steady_clock::now();
        while (!quit_) {
            int width = 0, height = 0;
            bool resize = false;
            {
                std::lock_guard<std::mutex> lock(mutex_);
                resize = resized_;
                resized_ = false;
                width = width_;
                height = height_;
            }
            if (width <= 0 || height <= 0 || (!running_ && !resize)) {
                std::this_thread::sleep_for(std::chrono::milliseconds(15));
                continue;
            }
            if (resize) swapChain_->ResizeBuffers(0, UINT(width), UINT(height), DXGI_FORMAT_UNKNOWN, 0);
            const double t = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
            draw(width, height, t);
            swapChain_->Present(1, 0);  // waits for the display's refresh
            ++frames_;
        }
    }

    void draw(int width, int height, double t) {
        ComPtr<ID3D11Texture2D> back;
        if (FAILED(swapChain_->GetBuffer(0, IID_PPV_ARGS(&back)))) return;
        ComPtr<ID3D11RenderTargetView> target;
        if (FAILED(device_->CreateRenderTargetView(back.Get(), nullptr, &target))) return;
        // The background: a hue going slowly round.
        const float h = float(std::fmod(t * 0.05, 1.0));
        const float background[4] = {0.35f + 0.25f * std::sin(6.2832f * h), 0.25f + 0.2f * std::sin(6.2832f * (h + 0.33f)),
                                     0.45f + 0.25f * std::sin(6.2832f * (h + 0.66f)), 1.0f};
        context_->ClearView(target.Get(), background, nullptr, 0);
        // Bars sliding across, each its own colour and speed.
        static const float colours[4][4] = {{1, 0.85f, 0.2f, 1}, {0.2f, 0.9f, 0.6f, 1}, {0.95f, 0.35f, 0.4f, 1}, {0.4f, 0.6f, 1, 1}};
        for (int i = 0; i < 4; ++i) {
            const int bar = std::max(8, width / 12);
            const double speed = 0.12 + 0.07 * i;
            const int x = int(std::fmod(t * speed + i * 0.25, 1.0) * (width + bar)) - bar;
            const D3D11_RECT rect = {LONG(x), LONG(height * (0.1 + 0.2 * i)), LONG(x + bar), LONG(height * (0.25 + 0.2 * i))};
            context_->ClearView(target.Get(), colours[i], &rect, 1);
        }
    }

    ComPtr<ID3D11Device> device_;
    ComPtr<ID3D11DeviceContext1> context_;
    ComPtr<IDXGISwapChain1> swapChain_;
    std::thread thread_;
    std::mutex mutex_;
    int width_ = 0, height_ = 0;
    bool resized_ = false;
    std::atomic<bool> running_{true};
    std::atomic<bool> quit_{false};
    std::atomic<long> frames_{0};
};

}  // namespace

std::unique_ptr<NativeLayer> MakeNativeLayer(std::string& error) {
    auto layer = std::make_unique<D3D11Layer>();
    if (!layer->init(error)) return nullptr;
    return layer;
}
