#pragma once
#include "platform.h"
#include <d3d11.h>
#include <dxgi.h>

namespace GUI {
    void InitUser32Hooks();
    void Render(IDXGISwapChain* pSwapChain);
    void OnPreResizeBuffers();
    void OnPostResizeBuffers(IDXGISwapChain* pSwapChain);
    void ApplyWindowResizeStyle(HWND hWnd);
    void SetClientResolution(HWND hWnd, int clientWidth, int clientHeight);
    bool IsOpen();
    void ToggleMenu();
    void Shutdown();
}
