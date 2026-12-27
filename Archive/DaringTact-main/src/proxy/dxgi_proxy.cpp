#include "dxgi_proxy.h"
#include "logger.h"
#include "gui/gui.h"
#include "config.h"
#include "hooks/graphics_hook.h"
#include <stdio.h>
#include <mutex>
#include <d3d11.h>
#include <dxgi.h>

static HMODULE g_realDxgiDll = nullptr;
static std::mutex g_proxyInitMutex;
static std::recursive_mutex g_dxgiHookMutex;

#define DEFINE_PROC(name) static FARPROC o_##name = nullptr;
DEFINE_PROC(ApplyCompatResolutionQuirking)
DEFINE_PROC(CompatString)
DEFINE_PROC(CompatValue)
DEFINE_PROC(CreateDXGIFactory)
DEFINE_PROC(CreateDXGIFactory1)
DEFINE_PROC(CreateDXGIFactory2)
DEFINE_PROC(DXGID3D10CreateDevice)
DEFINE_PROC(DXGID3D10CreateLayeredDevice)
DEFINE_PROC(DXGID3D10GetLayeredDeviceSize)
DEFINE_PROC(DXGID3D10RegisterLayers)
DEFINE_PROC(DXGIDeclareAdapterRemovalSupport)
DEFINE_PROC(DXGIDisableVBlankVirtualization)
DEFINE_PROC(DXGIDumpJournal)
DEFINE_PROC(DXGIGetDebugInterface1)
DEFINE_PROC(DXGIReportAdapterConfiguration)
DEFINE_PROC(PIXBeginCapture)
DEFINE_PROC(PIXEndCapture)
DEFINE_PROC(PIXGetCaptureState)
DEFINE_PROC(SetAppCompatStringPointer)
DEFINE_PROC(UpdateHMDEmulationStatus)

#define BIND_PROC(name) o_##name = GetProcAddress(g_realDxgiDll, #name)

typedef HRESULT (WINAPI *D3D11CreateDeviceAndSwapChainFn)(
    IDXGIAdapter*, D3D_DRIVER_TYPE, HMODULE, UINT,
    const D3D_FEATURE_LEVEL*, UINT, UINT,
    const DXGI_SWAP_CHAIN_DESC*, IDXGISwapChain**, ID3D11Device**,
    D3D_FEATURE_LEVEL*, ID3D11DeviceContext**
);

typedef HRESULT (WINAPI *PresentFn)(IDXGISwapChain* this_ptr, UINT SyncInterval, UINT Flags);
static PresentFn o_Present = nullptr;

typedef HRESULT (WINAPI *ResizeBuffersFn)(
    IDXGISwapChain* pSwapChain,
    UINT BufferCount,
    UINT Width,
    UINT Height,
    DXGI_FORMAT NewFormat,
    UINT SwapChainFlags
);
static ResizeBuffersFn o_ResizeBuffers = nullptr;

extern void InitMod();

static HRESULT WINAPI Hook_Present(IDXGISwapChain* this_ptr, UINT SyncInterval, UINT Flags) {
    static bool s_firstFrame = true;
    if (s_firstFrame) {
        s_firstFrame = false;
        Log("[DaringTact] First DirectX Present call detected! Initializing mod hooks...\n");
        InitMod();
    }

    GUI::Render(this_ptr);

    if (!GraphicsHook::IsInBattle()) {
        SyncInterval = Config::Current.vsync.load() ? 1 : 0;
    }

    return o_Present(this_ptr, SyncInterval, Flags);
}

static HRESULT WINAPI Hook_ResizeBuffers(
    IDXGISwapChain* pSwapChain,
    UINT BufferCount,
    UINT Width,
    UINT Height,
    DXGI_FORMAT NewFormat,
    UINT SwapChainFlags
) {
    Log("[DaringTact] SwapChain::ResizeBuffers called (%ux%u)\n", Width, Height);
    GUI::OnPreResizeBuffers();
    HRESULT hr = o_ResizeBuffers(pSwapChain, BufferCount, Width, Height, NewFormat, SwapChainFlags);
    GUI::OnPostResizeBuffers(pSwapChain);
    return hr;
}

bool InitDxgiHooks() {
    std::lock_guard<std::recursive_mutex> lock(g_dxgiHookMutex);

    static bool s_done = false;
    if (s_done) return true;

    // Prevent re-entrancy: D3D11CreateDeviceAndSwapChain internally calls CreateDXGIFactory!
    static bool s_inProgress = false;
    if (s_inProgress) return false;
    s_inProgress = true;

    Config::Load();
    GUI::InitUser32Hooks();

    Log("[DaringTact] InitDxgiHooks: Hooking IDXGISwapChain::Present and ResizeBuffers via vtable...\n");

    WNDCLASSEXA wc = { sizeof(WNDCLASSEXA) };
    wc.lpfnWndProc = DefWindowProcA;
    wc.hInstance = GetModuleHandleA(nullptr);
    wc.lpszClassName = "DaringTactDummyDX";
    RegisterClassExA(&wc);

    HWND hDummy = CreateWindowExA(0, "DaringTactDummyDX", "", WS_DISABLED, 0, 0, 100, 100, nullptr, nullptr, wc.hInstance, nullptr);
    if (!hDummy) {
        Log("[DaringTact] Failed to create dummy window\n");
        s_inProgress = false;
        return false;
    }

    DXGI_SWAP_CHAIN_DESC sd = {};
    sd.BufferCount = 1;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sd.OutputWindow = hDummy;
    sd.SampleDesc.Count = 1;
    sd.Windowed = TRUE;

    HMODULE hD3D11 = LoadLibraryA("d3d11.dll");
    if (!hD3D11) {
        Log("[DaringTact] Failed to load d3d11.dll\n");
        DestroyWindow(hDummy);
        UnregisterClassA("DaringTactDummyDX", wc.hInstance);
        s_inProgress = false;
        return false;
    }

    auto pCreate = (D3D11CreateDeviceAndSwapChainFn)GetProcAddress(hD3D11, "D3D11CreateDeviceAndSwapChain");
    if (!pCreate) {
        Log("[DaringTact] Failed to find D3D11CreateDeviceAndSwapChain\n");
        DestroyWindow(hDummy);
        UnregisterClassA("DaringTactDummyDX", wc.hInstance);
        s_inProgress = false;
        return false;
    }

    IDXGISwapChain* pSwapChain = nullptr;
    ID3D11Device* pDevice = nullptr;
    D3D_FEATURE_LEVEL fl;
    D3D_FEATURE_LEVEL levels[] = { D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1, D3D_FEATURE_LEVEL_10_0 };

    HRESULT hr = pCreate(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, levels, 3, D3D11_SDK_VERSION, &sd, &pSwapChain, &pDevice, &fl, nullptr);
    if (FAILED(hr) || !pSwapChain) {
        hr = pCreate(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, levels, 3, D3D11_SDK_VERSION, &sd, &pSwapChain, &pDevice, &fl, nullptr);
    }

    if (SUCCEEDED(hr) && pSwapChain) {
        void** vtable = *(void***)pSwapChain;
        Log("[DaringTact] Got SwapChain vtable: %p, Present: %p, ResizeBuffers: %p\n", vtable, vtable[8], vtable[13]);

        DWORD oldProtect;
        // Protect vtable[8] through vtable[13] (6 pointers = 48 bytes)
        if (VirtualProtect(&vtable[8], sizeof(void*) * 6, PAGE_READWRITE, &oldProtect)) {
            o_Present = (PresentFn)vtable[8];
            vtable[8] = (void*)Hook_Present;

            o_ResizeBuffers = (ResizeBuffersFn)vtable[13];
            vtable[13] = (void*)Hook_ResizeBuffers;

            VirtualProtect(&vtable[8], sizeof(void*) * 6, oldProtect, &oldProtect);
            Log("[DaringTact] Successfully hooked IDXGISwapChain::Present vtable[8] and ResizeBuffers vtable[13]!\n");
            s_done = true;
        } else {
            Log("[DaringTact] VirtualProtect failed on SwapChain vtable\n");
        }

        pSwapChain->Release();
        if (pDevice) pDevice->Release();
    } else {
        Log("[DaringTact] D3D11CreateDeviceAndSwapChain failed with hr=0x%08X\n", hr);
    }

    DestroyWindow(hDummy);
    UnregisterClassA("DaringTactDummyDX", wc.hInstance);
    s_inProgress = false;
    return s_done;
}

namespace Proxy {
    bool Init() {
        std::lock_guard<std::mutex> lock(g_proxyInitMutex);
        if (g_realDxgiDll) return true;

        Log("[DaringTact] Proxy::Init: Loading system dxgi.dll...\n");

        wchar_t sysDir[MAX_PATH];
        GetSystemDirectoryW(sysDir, MAX_PATH);
        wchar_t realDllPath[MAX_PATH];
        swprintf_s(realDllPath, L"%s\\dxgi.dll", sysDir);

        g_realDxgiDll = LoadLibraryW(realDllPath);
        if (!g_realDxgiDll) {
            Log("[DaringTact] Failed to load system dxgi.dll from %ls\n", realDllPath);
            return false;
        }

        BIND_PROC(ApplyCompatResolutionQuirking);
        BIND_PROC(CompatString);
        BIND_PROC(CompatValue);
        BIND_PROC(CreateDXGIFactory);
        BIND_PROC(CreateDXGIFactory1);
        BIND_PROC(CreateDXGIFactory2);
        BIND_PROC(DXGID3D10CreateDevice);
        BIND_PROC(DXGID3D10CreateLayeredDevice);
        BIND_PROC(DXGID3D10GetLayeredDeviceSize);
        BIND_PROC(DXGID3D10RegisterLayers);
        BIND_PROC(DXGIDeclareAdapterRemovalSupport);
        BIND_PROC(DXGIDisableVBlankVirtualization);
        BIND_PROC(DXGIDumpJournal);
        BIND_PROC(DXGIGetDebugInterface1);
        BIND_PROC(DXGIReportAdapterConfiguration);
        BIND_PROC(PIXBeginCapture);
        BIND_PROC(PIXEndCapture);
        BIND_PROC(PIXGetCaptureState);
        BIND_PROC(SetAppCompatStringPointer);
        BIND_PROC(UpdateHMDEmulationStatus);

        Log("[DaringTact] System dxgi.dll loaded and bound successfully.\n");
        return true;
    }

    void Shutdown() {
        std::lock_guard<std::mutex> lock(g_proxyInitMutex);
        if (g_realDxgiDll) {
            FreeLibrary(g_realDxgiDll);
            g_realDxgiDll = nullptr;
        }
    }
}

// Export forwarders
extern "C" {
    HRESULT WINAPI Proxy_CreateDXGIFactory(REFIID riid, void **ppFactory) {
        if (!o_CreateDXGIFactory) Proxy::Init();
        InitDxgiHooks();
        if (!o_CreateDXGIFactory) return E_FAIL;
        typedef HRESULT (WINAPI *Fn)(REFIID, void**);
        return ((Fn)o_CreateDXGIFactory)(riid, ppFactory);
    }

    HRESULT WINAPI Proxy_CreateDXGIFactory1(REFIID riid, void **ppFactory) {
        if (!o_CreateDXGIFactory1) Proxy::Init();
        InitDxgiHooks();
        if (!o_CreateDXGIFactory1) return E_FAIL;
        typedef HRESULT (WINAPI *Fn)(REFIID, void**);
        return ((Fn)o_CreateDXGIFactory1)(riid, ppFactory);
    }

    HRESULT WINAPI Proxy_CreateDXGIFactory2(UINT Flags, REFIID riid, void **ppFactory) {
        if (!o_CreateDXGIFactory2) Proxy::Init();
        InitDxgiHooks();
        if (!o_CreateDXGIFactory2) return E_FAIL;
        typedef HRESULT (WINAPI *Fn)(UINT, REFIID, void**);
        return ((Fn)o_CreateDXGIFactory2)(Flags, riid, ppFactory);
    }

    HRESULT WINAPI Proxy_DXGIGetDebugInterface1(UINT Flags, REFIID riid, void **pDebug) {
        if (!o_DXGIGetDebugInterface1) Proxy::Init();
        if (!o_DXGIGetDebugInterface1) return E_NOINTERFACE;
        typedef HRESULT (WINAPI *Fn)(UINT, REFIID, void**);
        return ((Fn)o_DXGIGetDebugInterface1)(Flags, riid, pDebug);
    }

    HRESULT WINAPI Proxy_DXGIDeclareAdapterRemovalSupport() {
        if (!o_DXGIDeclareAdapterRemovalSupport) Proxy::Init();
        if (!o_DXGIDeclareAdapterRemovalSupport) return S_OK;
        typedef HRESULT (WINAPI *Fn)();
        return ((Fn)o_DXGIDeclareAdapterRemovalSupport)();
    }

    // Generic forwarders for remaining functions
    typedef void* (WINAPI *GenericFn)(void*, void*, void*, void*, void*, void*);

    void* WINAPI Proxy_ApplyCompatResolutionQuirking(void* a1, void* a2, void* a3, void* a4) {
        if (!o_ApplyCompatResolutionQuirking) Proxy::Init();
        if (!o_ApplyCompatResolutionQuirking) return nullptr;
        return ((GenericFn)o_ApplyCompatResolutionQuirking)(a1, a2, a3, a4, nullptr, nullptr);
    }

    void* WINAPI Proxy_CompatString(void* a1, void* a2, void* a3, void* a4) {
        if (!o_CompatString) Proxy::Init();
        if (!o_CompatString) return nullptr;
        return ((GenericFn)o_CompatString)(a1, a2, a3, a4, nullptr, nullptr);
    }

    void* WINAPI Proxy_CompatValue(void* a1, void* a2) {
        if (!o_CompatValue) Proxy::Init();
        if (!o_CompatValue) return nullptr;
        return ((GenericFn)o_CompatValue)(a1, a2, nullptr, nullptr, nullptr, nullptr);
    }

    void* WINAPI Proxy_DXGID3D10CreateDevice(void* a1, void* a2, void* a3, void* a4, void* a5, void* a6) {
        if (!o_DXGID3D10CreateDevice) Proxy::Init();
        if (!o_DXGID3D10CreateDevice) return nullptr;
        return ((GenericFn)o_DXGID3D10CreateDevice)(a1, a2, a3, a4, a5, a6);
    }

    void* WINAPI Proxy_DXGID3D10CreateLayeredDevice(void* a1, void* a2, void* a3, void* a4, void* a5, void* a6) {
        if (!o_DXGID3D10CreateLayeredDevice) Proxy::Init();
        if (!o_DXGID3D10CreateLayeredDevice) return nullptr;
        return ((GenericFn)o_DXGID3D10CreateLayeredDevice)(a1, a2, a3, a4, a5, a6);
    }

    void* WINAPI Proxy_DXGID3D10GetLayeredDeviceSize(void* a1, void* a2) {
        if (!o_DXGID3D10GetLayeredDeviceSize) Proxy::Init();
        if (!o_DXGID3D10GetLayeredDeviceSize) return nullptr;
        return ((GenericFn)o_DXGID3D10GetLayeredDeviceSize)(a1, a2, nullptr, nullptr, nullptr, nullptr);
    }

    void* WINAPI Proxy_DXGID3D10RegisterLayers(void* a1, void* a2) {
        if (!o_DXGID3D10RegisterLayers) Proxy::Init();
        if (!o_DXGID3D10RegisterLayers) return nullptr;
        return ((GenericFn)o_DXGID3D10RegisterLayers)(a1, a2, nullptr, nullptr, nullptr, nullptr);
    }

    void* WINAPI Proxy_DXGIDisableVBlankVirtualization() {
        if (!o_DXGIDisableVBlankVirtualization) Proxy::Init();
        if (!o_DXGIDisableVBlankVirtualization) return nullptr;
        return ((GenericFn)o_DXGIDisableVBlankVirtualization)(nullptr, nullptr, nullptr, nullptr, nullptr, nullptr);
    }

    void* WINAPI Proxy_DXGIDumpJournal(void* a1) {
        if (!o_DXGIDumpJournal) Proxy::Init();
        if (!o_DXGIDumpJournal) return nullptr;
        return ((GenericFn)o_DXGIDumpJournal)(a1, nullptr, nullptr, nullptr, nullptr, nullptr);
    }

    void* WINAPI Proxy_DXGIReportAdapterConfiguration(void* a1) {
        if (!o_DXGIReportAdapterConfiguration) Proxy::Init();
        if (!o_DXGIReportAdapterConfiguration) return nullptr;
        return ((GenericFn)o_DXGIReportAdapterConfiguration)(a1, nullptr, nullptr, nullptr, nullptr, nullptr);
    }

    void* WINAPI Proxy_PIXBeginCapture(void* a1, void* a2) {
        if (!o_PIXBeginCapture) Proxy::Init();
        if (!o_PIXBeginCapture) return nullptr;
        return ((GenericFn)o_PIXBeginCapture)(a1, a2, nullptr, nullptr, nullptr, nullptr);
    }

    void* WINAPI Proxy_PIXEndCapture() {
        if (!o_PIXEndCapture) Proxy::Init();
        if (!o_PIXEndCapture) return nullptr;
        return ((GenericFn)o_PIXEndCapture)(nullptr, nullptr, nullptr, nullptr, nullptr, nullptr);
    }

    void* WINAPI Proxy_PIXGetCaptureState() {
        if (!o_PIXGetCaptureState) Proxy::Init();
        if (!o_PIXGetCaptureState) return nullptr;
        return ((GenericFn)o_PIXGetCaptureState)(nullptr, nullptr, nullptr, nullptr, nullptr, nullptr);
    }

    void* WINAPI Proxy_SetAppCompatStringPointer(void* a1, void* a2) {
        if (!o_SetAppCompatStringPointer) Proxy::Init();
        if (!o_SetAppCompatStringPointer) return nullptr;
        return ((GenericFn)o_SetAppCompatStringPointer)(a1, a2, nullptr, nullptr, nullptr, nullptr);
    }

    void* WINAPI Proxy_UpdateHMDEmulationStatus(void* a1) {
        if (!o_UpdateHMDEmulationStatus) Proxy::Init();
        if (!o_UpdateHMDEmulationStatus) return nullptr;
        return ((GenericFn)o_UpdateHMDEmulationStatus)(a1, nullptr, nullptr, nullptr, nullptr, nullptr);
    }
}
