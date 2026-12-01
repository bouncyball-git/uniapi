// Copyright (C) 2026 bouncyball
// Licensed under the Apache License, Version 2.0; see the LICENSE file at the project's root.
// SPDX-License-Identifier: Apache-2.0

// The underlay test on Windows: a Direct3D 11 swapchain made for composition, cleared to one
// colour; the window read back with PrintWindow(PW_RENDERFULLCONTENT), which gives what the
// compositor shows (DirectComposition content and the web view's), also for a window behind others.

#include "surface.hpp"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <d3d11.h>
#include <dxgi1_2.h>
#include <wrl/client.h>

#include <algorithm>
#include <vector>

using Microsoft::WRL::ComPtr;

namespace {

class D3D11Surface final : public Surface {
public:
    explicit D3D11Surface(Rgb colour) : colour_(colour) {}

    bool init(std::string& error) {
        if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0,
                                     D3D11_SDK_VERSION, &device_, nullptr, &context_))) {
            error = "no Direct3D 11 device";
            return false;
        }
        ComPtr<IDXGIDevice> dxgi;
        ComPtr<IDXGIAdapter> adapter;
        ComPtr<IDXGIFactory2> factory;
        device_.As(&dxgi);
        dxgi->GetAdapter(&adapter);
        adapter->GetParent(IID_PPV_ARGS(&factory));
        DXGI_SWAP_CHAIN_DESC1 desc = {};
        desc.Width = 64;
        desc.Height = 64;
        desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        desc.SampleDesc.Count = 1;
        desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        desc.BufferCount = 2;
        desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
        desc.AlphaMode = DXGI_ALPHA_MODE_IGNORE;
        if (FAILED(factory->CreateSwapChainForComposition(device_.Get(), &desc, nullptr, &swapChain_))) {
            error = "CreateSwapChainForComposition failed";
            return false;
        }
        fill();
        return true;
    }

    void* native() override { return swapChain_.Get(); }
    void* notALayer() override { return device_.Get(); }  // an IUnknown, but not a swapchain

    void resize(int width, int height) override {
        swapChain_->ResizeBuffers(0, UINT(width), UINT(height), DXGI_FORMAT_UNKNOWN, 0);
        fill();
    }

private:
    void fill() {
        ComPtr<ID3D11Texture2D> back;
        ComPtr<ID3D11RenderTargetView> target;
        if (FAILED(swapChain_->GetBuffer(0, IID_PPV_ARGS(&back))) ||
            FAILED(device_->CreateRenderTargetView(back.Get(), nullptr, &target))) {
            return;
        }
        const float c[4] = {colour_.r / 255.0f, colour_.g / 255.0f, colour_.b / 255.0f, 1.0f};
        context_->ClearRenderTargetView(target.Get(), c);
        swapChain_->Present(0, 0);
    }

    Rgb colour_;
    ComPtr<ID3D11Device> device_;
    ComPtr<ID3D11DeviceContext> context_;
    ComPtr<IDXGISwapChain1> swapChain_;
};

}  // namespace

std::unique_ptr<Surface> MakeSurface(Rgb colour, std::string& error) {
    auto surface = std::make_unique<D3D11Surface>(colour);
    if (!surface->init(error)) return nullptr;
    return surface;
}

bool CanReadPixels() { return true; }

Rgb ReadPixel(const std::string& title, double x, double y) {
    HWND window = FindWindowW(L"uniapi.window", std::wstring(title.begin(), title.end()).c_str());
    if (!window) return {-1, -1, -1};
    RECT client;
    GetClientRect(window, &client);
    const int w = client.right, h = client.bottom;
    if (w <= 0 || h <= 0) return {-1, -1, -1};
    HDC screen = GetDC(nullptr);
    HDC memory = CreateCompatibleDC(screen);
    HBITMAP bitmap = CreateCompatibleBitmap(screen, w, h);
    HGDIOBJ old = SelectObject(memory, bitmap);
    // PW_CLIENTONLY | PW_RENDERFULLCONTENT: the client area as composed, DirectComposition included.
    PrintWindow(window, memory, PW_CLIENTONLY | 0x00000002);
    const int px = std::clamp(int(x * w), 0, w - 1), py = std::clamp(int(y * h), 0, h - 1);
    const COLORREF c = GetPixel(memory, px, py);
    SelectObject(memory, old);
    DeleteObject(bitmap);
    DeleteDC(memory);
    ReleaseDC(nullptr, screen);
    return {GetRValue(c), GetGValue(c), GetBValue(c)};
}
