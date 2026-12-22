#include "gui.h"
#include "config.h"
#include "translation/translation_mgr.h"
#include "translation/texture_mgr.h"
#include "translation/font_mgr.h"
#include "translation/text_setting_mgr.h"
#include "translation/bundle_mgr.h"
#include "hooks/graphics_hook.h"
#include "hooks/ui_hook.h"
#include "hook/detour.h"
#include "logger.h"
#include "imgui.h"
#include "backends/imgui_impl_win32.h"
#include "backends/imgui_impl_dx11.h"

#include "platform.h"
#include <d3d11.h>
#include <dxgi.h>
#include <string>
#include <atomic>
#include <algorithm>
#include <filesystem>

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);

namespace GUI {
    static std::atomic<bool> g_bIsOpen = false;
    static bool g_bImGuiInitialized = false;

    static HWND g_hGameWnd = nullptr;
    static WNDPROC o_GameWndProc = nullptr;

    static ID3D11Device* g_pd3dDevice = nullptr;
    static ID3D11DeviceContext* g_pd3dDeviceContext = nullptr;
    static ID3D11RenderTargetView* g_mainRenderTargetView = nullptr;

    static std::string s_statusMessage = "";
    static DWORD s_statusMessageTime = 0;

    static LRESULT CALLBACK GameWndProc(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam);

    typedef BOOL (WINAPI* EnableMenuItemFn)(HMENU hMenu, UINT uIDEnableItem, UINT uEnable);
    static EnableMenuItemFn o_EnableMenuItem = nullptr;

    typedef HMENU (WINAPI* GetSystemMenuFn)(HWND hWnd, BOOL bRevert);
    static GetSystemMenuFn o_GetSystemMenu = nullptr;

    typedef LONG (WINAPI* SetWindowLongAFn)(HWND hWnd, int nIndex, LONG dwNewLong);
    static SetWindowLongAFn o_SetWindowLongA = nullptr;

    typedef LONG (WINAPI* SetWindowLongWFn)(HWND hWnd, int nIndex, LONG dwNewLong);
    static SetWindowLongWFn o_SetWindowLongW = nullptr;

    typedef LONG_PTR (WINAPI* SetWindowLongPtrAFn)(HWND hWnd, int nIndex, LONG_PTR dwNewLong);
    static SetWindowLongPtrAFn o_SetWindowLongPtrA = nullptr;

    typedef LONG_PTR (WINAPI* SetWindowLongPtrWFn)(HWND hWnd, int nIndex, LONG_PTR dwNewLong);
    static SetWindowLongPtrWFn o_SetWindowLongPtrW = nullptr;

    static BOOL WINAPI Hook_EnableMenuItem(HMENU hMenu, UINT uIDEnableItem, UINT uEnable) {
        if (Config::Current.allow_window_resize && ((uIDEnableItem & 0xFFF0) == SC_MAXIMIZE || uIDEnableItem == SC_MAXIMIZE)) {
            uEnable &= ~(MF_GRAYED | MF_DISABLED);
            uEnable |= MF_ENABLED;
        }
        if (o_EnableMenuItem) {
            return o_EnableMenuItem(hMenu, uIDEnableItem, uEnable);
        }
        return FALSE;
    }

    static HMENU WINAPI Hook_GetSystemMenu(HWND hWnd, BOOL bRevert) {
        HMENU hMenu = o_GetSystemMenu ? o_GetSystemMenu(hWnd, bRevert) : nullptr;
        if (hMenu && Config::Current.allow_window_resize) {
            if (o_EnableMenuItem) {
                o_EnableMenuItem(hMenu, SC_MAXIMIZE, MF_BYCOMMAND | MF_ENABLED);
            }
        }
        return hMenu;
    }

    static LONG_PTR WINAPI Hook_SetWindowLongPtrW(HWND hWnd, int nIndex, LONG_PTR dwNewLong) {
        if (Config::Current.allow_window_resize && nIndex == GWL_STYLE) {
            dwNewLong |= (WS_THICKFRAME | WS_MAXIMIZEBOX);
        }
        if (nIndex == GWLP_WNDPROC && g_hGameWnd && hWnd == g_hGameWnd && (WNDPROC)dwNewLong != GameWndProc) {
            Log("[DaringTact] Hook_SetWindowLongPtrW: Chaining new WndProc %p\n", (void*)dwNewLong);
            o_GameWndProc = (WNDPROC)dwNewLong;
            return (LONG_PTR)GameWndProc;
        }
        if (o_SetWindowLongPtrW) {
            return o_SetWindowLongPtrW(hWnd, nIndex, dwNewLong);
        }
        return 0;
    }

    static LONG_PTR WINAPI Hook_SetWindowLongPtrA(HWND hWnd, int nIndex, LONG_PTR dwNewLong) {
        if (Config::Current.allow_window_resize && nIndex == GWL_STYLE) {
            dwNewLong |= (WS_THICKFRAME | WS_MAXIMIZEBOX);
        }
        if (nIndex == GWLP_WNDPROC && g_hGameWnd && hWnd == g_hGameWnd && (WNDPROC)dwNewLong != GameWndProc) {
            Log("[DaringTact] Hook_SetWindowLongPtrA: Chaining new WndProc %p\n", (void*)dwNewLong);
            o_GameWndProc = (WNDPROC)dwNewLong;
            return (LONG_PTR)GameWndProc;
        }
        if (o_SetWindowLongPtrA) {
            return o_SetWindowLongPtrA(hWnd, nIndex, dwNewLong);
        }
        return 0;
    }

    static LONG WINAPI Hook_SetWindowLongW(HWND hWnd, int nIndex, LONG dwNewLong) {
        if (Config::Current.allow_window_resize && nIndex == GWL_STYLE) {
            dwNewLong |= (LONG)(WS_THICKFRAME | WS_MAXIMIZEBOX);
        }
        if (nIndex == GWLP_WNDPROC && g_hGameWnd && hWnd == g_hGameWnd && (WNDPROC)(LONG_PTR)dwNewLong != GameWndProc) {
            Log("[DaringTact] Hook_SetWindowLongW: Chaining new WndProc %p\n", (void*)(LONG_PTR)dwNewLong);
            o_GameWndProc = (WNDPROC)(LONG_PTR)dwNewLong;
            return (LONG)(LONG_PTR)GameWndProc;
        }
        if (o_SetWindowLongW) {
            return o_SetWindowLongW(hWnd, nIndex, dwNewLong);
        }
        return 0;
    }

    static LONG WINAPI Hook_SetWindowLongA(HWND hWnd, int nIndex, LONG dwNewLong) {
        if (Config::Current.allow_window_resize && nIndex == GWL_STYLE) {
            dwNewLong |= (LONG)(WS_THICKFRAME | WS_MAXIMIZEBOX);
        }
        if (nIndex == GWLP_WNDPROC && g_hGameWnd && hWnd == g_hGameWnd && (WNDPROC)(LONG_PTR)dwNewLong != GameWndProc) {
            Log("[DaringTact] Hook_SetWindowLongA: Chaining new WndProc %p\n", (void*)(LONG_PTR)dwNewLong);
            o_GameWndProc = (WNDPROC)(LONG_PTR)dwNewLong;
            return (LONG)(LONG_PTR)GameWndProc;
        }
        if (o_SetWindowLongA) {
            return o_SetWindowLongA(hWnd, nIndex, dwNewLong);
        }
        return 0;
    }

    void InitUser32Hooks() {
        static bool s_installed = false;
        if (s_installed) return;
        s_installed = true;

        HMODULE hUser32 = GetModuleHandleA("user32.dll");
        if (!hUser32) hUser32 = LoadLibraryA("user32.dll");
        if (!hUser32) return;

        void* pEnableMenuItem = (void*)GetProcAddress(hUser32, "EnableMenuItem");
        if (pEnableMenuItem) {
            Hook::CreateHook(pEnableMenuItem, (void*)Hook_EnableMenuItem, (void**)&o_EnableMenuItem);
        }

        void* pGetSystemMenu = (void*)GetProcAddress(hUser32, "GetSystemMenu");
        if (pGetSystemMenu) {
            Hook::CreateHook(pGetSystemMenu, (void*)Hook_GetSystemMenu, (void**)&o_GetSystemMenu);
        }

        void* pSetWindowLongW = (void*)GetProcAddress(hUser32, "SetWindowLongW");
        if (pSetWindowLongW) {
            Hook::CreateHook(pSetWindowLongW, (void*)Hook_SetWindowLongW, (void**)&o_SetWindowLongW);
        }

        void* pSetWindowLongA = (void*)GetProcAddress(hUser32, "SetWindowLongA");
        if (pSetWindowLongA) {
            Hook::CreateHook(pSetWindowLongA, (void*)Hook_SetWindowLongA, (void**)&o_SetWindowLongA);
        }

        void* pSetWindowLongPtrW = (void*)GetProcAddress(hUser32, "SetWindowLongPtrW");
        if (pSetWindowLongPtrW) {
            Hook::CreateHook(pSetWindowLongPtrW, (void*)Hook_SetWindowLongPtrW, (void**)&o_SetWindowLongPtrW);
        }

        void* pSetWindowLongPtrA = (void*)GetProcAddress(hUser32, "SetWindowLongPtrA");
        if (pSetWindowLongPtrA) {
            Hook::CreateHook(pSetWindowLongPtrA, (void*)Hook_SetWindowLongPtrA, (void**)&o_SetWindowLongPtrA);
        }

        Log("[DaringTact] User32 window hooks successfully installed.\n");
    }

    bool IsOpen() {
        return g_bIsOpen.load();
    }

    void ToggleMenu() {
        static DWORD s_lastToggleTick = 0;
        DWORD now = GetTickCount();
        if (now - s_lastToggleTick < 200) return; // 200ms debounce
        s_lastToggleTick = now;
        g_bIsOpen = !g_bIsOpen.load();
        Log("[DaringTact] Menu toggled: %s\n", g_bIsOpen.load() ? "OPEN" : "CLOSED");
    }

    static void CreateRenderTarget(IDXGISwapChain* pSwapChain) {
        if (!pSwapChain || !g_pd3dDevice) return;
        ID3D11Texture2D* pBackBuffer = nullptr;
        if (SUCCEEDED(pSwapChain->GetBuffer(0, __uuidof(ID3D11Texture2D), (void**)&pBackBuffer)) && pBackBuffer) {
            g_pd3dDevice->CreateRenderTargetView(pBackBuffer, nullptr, &g_mainRenderTargetView);
            pBackBuffer->Release();
        }
    }

    static void CleanupRenderTarget() {
        if (g_mainRenderTargetView) {
            g_mainRenderTargetView->Release();
            g_mainRenderTargetView = nullptr;
        }
    }

    void OnPreResizeBuffers() {
        Log("[DaringTact] GUI::OnPreResizeBuffers: Releasing RenderTargetView\n");
        CleanupRenderTarget();
    }

    void OnPostResizeBuffers(IDXGISwapChain* pSwapChain) {
        Log("[DaringTact] GUI::OnPostResizeBuffers: Recreating RenderTargetView\n");
        CreateRenderTarget(pSwapChain);
    }

#define WM_USER_APPLY_STYLE (WM_USER + 0x442)
#define WM_USER_SET_RES     (WM_USER + 0x443)

    static void ApplyWindowResizeStyleInternal(HWND hWnd) {
        if (!hWnd) return;
        LONG_PTR style = GetWindowLongPtrW(hWnd, GWL_STYLE);
        if (Config::Current.allow_window_resize) {
            style |= (WS_THICKFRAME | WS_MAXIMIZEBOX);
            SetWindowLongPtrW(hWnd, GWL_STYLE, style);

            HMENU hMenu = GetSystemMenu(hWnd, FALSE);
            if (hMenu) {
                EnableMenuItem(hMenu, SC_MAXIMIZE, MF_BYCOMMAND | MF_ENABLED);
            }

            SetWindowPos(hWnd, nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_FRAMECHANGED);
        } else {
            style &= ~(WS_THICKFRAME | WS_MAXIMIZEBOX);
            SetWindowLongPtrW(hWnd, GWL_STYLE, style);

            HMENU hMenu = GetSystemMenu(hWnd, FALSE);
            if (hMenu) {
                EnableMenuItem(hMenu, SC_MAXIMIZE, MF_BYCOMMAND | MF_GRAYED);
            }

            SetWindowPos(hWnd, nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_FRAMECHANGED);
        }
    }

    void ApplyWindowResizeStyle(HWND hWnd) {
        if (!hWnd) return;
        DWORD wndThread = GetWindowThreadProcessId(hWnd, nullptr);
        if (wndThread == GetCurrentThreadId()) {
            ApplyWindowResizeStyleInternal(hWnd);
        } else {
            PostMessageW(hWnd, WM_USER_APPLY_STYLE, 0, 0);
        }
    }

    static void SetClientResolutionInternal(HWND hWnd, int clientWidth, int clientHeight) {
        if (!hWnd) return;

        // Ensure window is in resizable restored state
        if (IsZoomed(hWnd)) {
            ShowWindow(hWnd, SW_RESTORE);
        }

        RECT wr = { 0, 0, clientWidth, clientHeight };
        DWORD style = (DWORD)GetWindowLongPtrW(hWnd, GWL_STYLE);
        DWORD exStyle = (DWORD)GetWindowLongPtrW(hWnd, GWL_EXSTYLE);
        AdjustWindowRectEx(&wr, style, FALSE, exStyle);

        int windowWidth = wr.right - wr.left;
        int windowHeight = wr.bottom - wr.top;

        RECT currentWr;
        GetWindowRect(hWnd, &currentWr);
        int posX = currentWr.left;
        int posY = currentWr.top;

        HMONITOR hMon = MonitorFromWindow(hWnd, MONITOR_DEFAULTTONEAREST);
        MONITORINFO mi = { sizeof(mi) };
        if (GetMonitorInfo(hMon, &mi)) {
            if (posX + windowWidth > mi.rcWork.right) posX = mi.rcWork.right - windowWidth;
            if (posY + windowHeight > mi.rcWork.bottom) posY = mi.rcWork.bottom - windowHeight;
            if (posX < mi.rcWork.left) posX = mi.rcWork.left;
            if (posY < mi.rcWork.top) posY = mi.rcWork.top;
        }

        SetWindowPos(hWnd, nullptr, posX, posY, windowWidth, windowHeight, SWP_NOZORDER | SWP_FRAMECHANGED);
    }

    void SetClientResolution(HWND hWnd, int clientWidth, int clientHeight) {
        if (!hWnd) return;
        DWORD wndThread = GetWindowThreadProcessId(hWnd, nullptr);
        if (wndThread == GetCurrentThreadId()) {
            SetClientResolutionInternal(hWnd, clientWidth, clientHeight);
        } else {
            PostMessageW(hWnd, WM_USER_SET_RES, (WPARAM)clientWidth, (LPARAM)clientHeight);
        }
    }

    static LRESULT CALLBACK GameWndProc(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam) {
        if (uMsg == WM_USER_APPLY_STYLE) {
            ApplyWindowResizeStyleInternal(hWnd);
            return 0;
        }
        if (uMsg == WM_USER_SET_RES) {
            SetClientResolutionInternal(hWnd, (int)wParam, (int)lParam);
            return 0;
        }

        // Toggle menu hotkey (F1, Insert, or configured menu_hotkey) check
        if (uMsg == WM_KEYDOWN && ((int)wParam == Config::Current.menu_hotkey || wParam == VK_INSERT || wParam == VK_F1)) {
            bool isRepeat = (lParam & (1 << 30)) != 0;
            if (!isRepeat) {
                ToggleMenu();
            }
            return true;
        }

        // Close menu with Escape key if open
        if (g_bIsOpen.load() && uMsg == WM_KEYDOWN && wParam == VK_ESCAPE) {
            ToggleMenu();
            return true;
        }

        if (!o_GameWndProc) {
            return DefWindowProcW(hWnd, uMsg, wParam, lParam);
        }

        if (g_bIsOpen.load()) {
            if (ImGui_ImplWin32_WndProcHandler(hWnd, uMsg, wParam, lParam)) {
                return true;
            }

            ImGuiIO& io = ImGui::GetIO();
            if (io.WantCaptureMouse && (uMsg >= WM_MOUSEFIRST && uMsg <= WM_MOUSELAST)) {
                return true;
            }
            if (io.WantCaptureKeyboard && (uMsg >= WM_KEYFIRST && uMsg <= WM_KEYLAST)) {
                return true;
            }
        }

        if (Config::Current.allow_window_resize) {
            if (uMsg == WM_SYSCOMMAND) {
                UINT cmd = (wParam & 0xFFF0);
                if (cmd == SC_MAXIMIZE || cmd == SC_RESTORE) {
                    if (IsWindowUnicode(hWnd)) {
                        return DefWindowProcW(hWnd, uMsg, wParam, lParam);
                    } else {
                        return DefWindowProcA(hWnd, uMsg, wParam, lParam);
                    }
                }
            }
            if (uMsg == WM_INITMENUPOPUP || uMsg == WM_NCACTIVATE || uMsg == WM_NCPAINT || uMsg == WM_ACTIVATE) {
                HMENU hMenu = GetSystemMenu(hWnd, FALSE);
                if (hMenu) {
                    EnableMenuItem(hMenu, SC_MAXIMIZE, MF_BYCOMMAND | MF_ENABLED);
                }
            }

            if (uMsg == WM_GETMINMAXINFO) {
                if (IsWindowUnicode(hWnd)) CallWindowProcW(o_GameWndProc, hWnd, uMsg, wParam, lParam);
                else CallWindowProcA(o_GameWndProc, hWnd, uMsg, wParam, lParam);

                MINMAXINFO* mmi = (MINMAXINFO*)lParam;
                mmi->ptMinTrackSize.x = 640;
                mmi->ptMinTrackSize.y = 360;
                mmi->ptMaxTrackSize.x = GetSystemMetrics(SM_CXMAXTRACK);
                mmi->ptMaxTrackSize.y = GetSystemMetrics(SM_CYMAXTRACK);

                HMONITOR hMon = MonitorFromWindow(hWnd, MONITOR_DEFAULTTONEAREST);
                MONITORINFO mi = { sizeof(mi) };
                if (GetMonitorInfo(hMon, &mi)) {
                    int workWidth = mi.rcWork.right - mi.rcWork.left;
                    int workHeight = mi.rcWork.bottom - mi.rcWork.top;
                    mmi->ptMaxSize.x = workWidth;
                    mmi->ptMaxSize.y = workHeight;
                    mmi->ptMaxPosition.x = mi.rcWork.left - mi.rcMonitor.left;
                    mmi->ptMaxPosition.y = mi.rcWork.top - mi.rcMonitor.top;
                }
                return 0;
            }
            if (uMsg == WM_SIZING && Config::Current.lock_aspect_ratio) {
                RECT* rect = (RECT*)lParam;
                RECT clientRect, windowRect;
                GetClientRect(hWnd, &clientRect);
                GetWindowRect(hWnd, &windowRect);
                int borderWidth = (windowRect.right - windowRect.left) - (clientRect.right - clientRect.left);
                int borderHeight = (windowRect.bottom - windowRect.top) - (clientRect.bottom - clientRect.top);

                int currentWidth = (rect->right - rect->left) - borderWidth;
                int currentHeight = (rect->bottom - rect->top) - borderHeight;
                const float targetRatio = 16.0f / 9.0f;

                switch (wParam) {
                    case WMSZ_LEFT:
                    case WMSZ_RIGHT:
                        currentHeight = (int)(currentWidth / targetRatio);
                        rect->bottom = rect->top + currentHeight + borderHeight;
                        break;
                    case WMSZ_TOP:
                    case WMSZ_BOTTOM:
                        currentWidth = (int)(currentHeight * targetRatio);
                        rect->right = rect->left + currentWidth + borderWidth;
                        break;
                    case WMSZ_TOPLEFT:
                    case WMSZ_BOTTOMLEFT:
                        currentHeight = (int)(currentWidth / targetRatio);
                        rect->top = rect->bottom - (currentHeight + borderHeight);
                        break;
                    case WMSZ_TOPRIGHT:
                    case WMSZ_BOTTOMRIGHT:
                        currentHeight = (int)(currentWidth / targetRatio);
                        rect->bottom = rect->top + currentHeight + borderHeight;
                        break;
                }
                return TRUE;
            }
        }

        if (IsWindowUnicode(hWnd)) {
            return CallWindowProcW(o_GameWndProc, hWnd, uMsg, wParam, lParam);
        } else {
            return CallWindowProcA(o_GameWndProc, hWnd, uMsg, wParam, lParam);
        }
    }

    static void SetupImGuiStyle() {
        ImGuiStyle& style = ImGui::GetStyle();
        style.WindowRounding = 8.0f;
        style.FrameRounding = 5.0f;
        style.PopupRounding = 6.0f;
        style.ScrollbarRounding = 6.0f;
        style.GrabRounding = 4.0f;
        style.TabRounding = 5.0f;
        style.WindowBorderSize = 1.0f;
        style.FrameBorderSize = 0.0f;
        style.ItemSpacing = ImVec2(10.0f, 8.0f);
        style.ItemInnerSpacing = ImVec2(8.0f, 6.0f);
        style.WindowPadding = ImVec2(16.0f, 16.0f);

        ImVec4* colors = style.Colors;
        colors[ImGuiCol_Text]                  = ImVec4(0.95f, 0.96f, 0.98f, 1.00f);
        colors[ImGuiCol_TextDisabled]          = ImVec4(0.50f, 0.55f, 0.60f, 1.00f);
        colors[ImGuiCol_WindowBg]              = ImVec4(0.09f, 0.10f, 0.14f, 0.96f);
        colors[ImGuiCol_ChildBg]               = ImVec4(0.12f, 0.13f, 0.18f, 0.60f);
        colors[ImGuiCol_PopupBg]               = ImVec4(0.11f, 0.12f, 0.16f, 0.98f);
        colors[ImGuiCol_Border]                = ImVec4(0.20f, 0.25f, 0.35f, 0.60f);
        colors[ImGuiCol_FrameBg]               = ImVec4(0.16f, 0.18f, 0.25f, 0.80f);
        colors[ImGuiCol_FrameBgHovered]        = ImVec4(0.22f, 0.26f, 0.36f, 0.90f);
        colors[ImGuiCol_FrameBgActive]         = ImVec4(0.26f, 0.32f, 0.44f, 1.00f);
        colors[ImGuiCol_TitleBg]               = ImVec4(0.10f, 0.12f, 0.18f, 1.00f);
        colors[ImGuiCol_TitleBgActive]         = ImVec4(0.14f, 0.22f, 0.35f, 1.00f);
        colors[ImGuiCol_CheckMark]             = ImVec4(0.28f, 0.70f, 0.95f, 1.00f);
        colors[ImGuiCol_SliderGrab]            = ImVec4(0.28f, 0.70f, 0.95f, 1.00f);
        colors[ImGuiCol_SliderGrabActive]      = ImVec4(0.40f, 0.82f, 1.00f, 1.00f);
        colors[ImGuiCol_Button]                = ImVec4(0.18f, 0.32f, 0.48f, 0.85f);
        colors[ImGuiCol_ButtonHovered]         = ImVec4(0.24f, 0.44f, 0.65f, 1.00f);
        colors[ImGuiCol_ButtonActive]          = ImVec4(0.30f, 0.52f, 0.78f, 1.00f);
        colors[ImGuiCol_Header]                = ImVec4(0.20f, 0.28f, 0.40f, 0.75f);
        colors[ImGuiCol_HeaderHovered]         = ImVec4(0.26f, 0.38f, 0.55f, 0.85f);
        colors[ImGuiCol_HeaderActive]          = ImVec4(0.32f, 0.46f, 0.65f, 1.00f);
        colors[ImGuiCol_Tab]                   = ImVec4(0.14f, 0.18f, 0.26f, 0.85f);
        colors[ImGuiCol_TabHovered]            = ImVec4(0.24f, 0.38f, 0.56f, 0.95f);
        colors[ImGuiCol_TabSelected]           = ImVec4(0.20f, 0.34f, 0.52f, 1.00f);
    }

    static void RenderSettingsWindow() {
        ImGui::SetNextWindowSize(ImVec2(620, 520), ImGuiCond_FirstUseEver);
        ImGui::SetNextWindowPos(ImVec2(80, 80), ImGuiCond_FirstUseEver);

        ImGuiIO& io = ImGui::GetIO();
        float currentFps = io.Framerate;
        float frameTimeMs = (currentFps > 0.0f) ? (1000.0f / currentFps) : 0.0f;

        bool open = g_bIsOpen.load();
        if (!ImGui::Begin("Princess Connect! Re:Dive - DaringTact Settings [F1]", &open, ImGuiWindowFlags_NoCollapse)) {
            g_bIsOpen.store(open);
            ImGui::End();
            return;
        }
        g_bIsOpen.store(open);

        if (ImGui::BeginTabBar("DaringTactTabs")) {
            // TAB 1: GRAPHICS & DISPLAY
            if (ImGui::BeginTabItem("Display & Graphics")) {
                ImGui::Spacing();
                ImGui::TextColored(ImVec4(0.35f, 0.80f, 1.0f, 1.0f), "Framerate Settings");
                ImGui::Separator();

                ImGui::TextColored(ImVec4(0.25f, 0.95f, 0.55f, 1.0f), "Current Framerate: %.1f FPS (%.2f ms/frame)", currentFps, frameTimeMs);
                ImGui::Spacing();

                bool fpsUnlock = Config::Current.fps_unlock;
                if (ImGui::Checkbox("Unlock Menu/Story Framerate", &fpsUnlock)) {
                    Config::Current.fps_unlock = fpsUnlock;
                    GraphicsHook::Apply();
                    Config::Save();
                }

                int targetFps = Config::Current.target_fps;
                if (ImGui::SliderInt("Target FPS (Menus & Stories)", &targetFps, 30, 60)) {
                    Config::Current.target_fps = targetFps;
                    GraphicsHook::Apply();
                    Config::Save();
                }

                if (GraphicsHook::IsInBattle()) {
                    ImGui::TextColored(ImVec4(1.0f, 0.85f, 0.3f, 1.0f), "Status: In Battle (Strict 30/60 FPS enforced for game sync & ban safety)");
                } else {
                    ImGui::TextColored(ImVec4(0.4f, 0.9f, 0.4f, 1.0f), "Status: Menus / Story Mode (Active Cap: %d FPS)", Config::Current.target_fps);
                }

                bool vsync = Config::Current.vsync;
                if (ImGui::Checkbox("Vertical Sync (VSync)", &vsync)) {
                    Config::Current.vsync = vsync;
                    GraphicsHook::Apply();
                    Config::Save();
                }

                ImGui::Spacing();
                ImGui::Spacing();
                ImGui::TextColored(ImVec4(0.35f, 0.80f, 1.0f, 1.0f), "Window Sizing & Resolution");
                ImGui::Separator();

                bool allowResize = Config::Current.allow_window_resize;
                if (ImGui::Checkbox("Enable Window Resizing & Maximize", &allowResize)) {
                    Config::Current.allow_window_resize = allowResize;
                    ApplyWindowResizeStyle(g_hGameWnd);
                    Config::Save();
                }

                if (Config::Current.allow_window_resize) {
                    bool lockAspect = Config::Current.lock_aspect_ratio;
                    if (ImGui::Checkbox("Lock 16:9 Aspect Ratio on Drag Resize", &lockAspect)) {
                        Config::Current.lock_aspect_ratio = lockAspect;
                        Config::Save();
                    }

                    ImGui::Spacing();
                    ImGui::Text("Quick Resolution Presets (16:9):");
                    if (ImGui::Button("1280 x 720 (720p)")) {
                        SetClientResolution(g_hGameWnd, 1280, 720);
                    }
                    ImGui::SameLine();
                    if (ImGui::Button("1600 x 900 (900p)")) {
                        SetClientResolution(g_hGameWnd, 1600, 900);
                    }
                    ImGui::SameLine();
                    if (ImGui::Button("1920 x 1080 (1080p FHD)")) {
                        SetClientResolution(g_hGameWnd, 1920, 1080);
                    }

                    if (ImGui::Button("2560 x 1440 (1440p QHD)")) {
                        SetClientResolution(g_hGameWnd, 2560, 1440);
                    }
                    ImGui::SameLine();
                    if (ImGui::Button("3840 x 2160 (4K UHD)")) {
                        SetClientResolution(g_hGameWnd, 3840, 2160);
                    }

                    ImGui::Spacing();
                    bool isMaximized = IsZoomed(g_hGameWnd);
                    if (ImGui::Button(isMaximized ? "Restore Window Size" : "Maximize Window", ImVec2(200, 28))) {
                        PostMessageW(g_hGameWnd, WM_SYSCOMMAND, isMaximized ? SC_RESTORE : SC_MAXIMIZE, 0);
                    }
                }

                ImGui::EndTabItem();
            }

            // TAB 2: TRANSLATIONS
            if (ImGui::BeginTabItem("Translations")) {
                ImGui::Spacing();
                ImGui::TextColored(ImVec4(0.35f, 0.80f, 1.0f, 1.0f), "Localization Layers");
                ImGui::Separator();

                bool uiTrans = Config::Current.enable_ui_translation;
                if (ImGui::Checkbox("Translate UI & Menus (const_text & ui_paths)", &uiTrans)) {
                    Config::Current.enable_ui_translation = uiTrans;
                    Config::Save();
                    UIHook::RequestRefreshLabels();
                }

                bool masterTrans = Config::Current.enable_master_translation;
                if (ImGui::Checkbox("Translate Master DB (Characters, Skills, Items)", &masterTrans)) {
                    Config::Current.enable_master_translation = masterTrans;
                    Config::Save();
                }

                bool storyTrans = Config::Current.enable_story_translation;
                if (ImGui::Checkbox("Translate Story Dialogue & Choices", &storyTrans)) {
                    Config::Current.enable_story_translation = storyTrans;
                    Config::Save();
                }

                bool texTrans = Config::Current.enable_texture_replacement;
                if (ImGui::Checkbox("Translate Textures & Atlases (DaringTact/translations/textures)", &texTrans)) {
                    Config::Current.enable_texture_replacement = texTrans;
                    Config::Save();
                }

                bool customFont = Config::Current.enable_custom_font;
                if (ImGui::Checkbox("Custom Font Replacement (DaringTact/translations/fonts)", &customFont)) {
                    Config::Current.enable_custom_font = customFont;
                    Config::Save();
                    UIHook::SyncUIFonts();
                }

                bool textSettings = Config::Current.enable_text_settings;
                if (ImGui::Checkbox("Text Layout & Sizing Overrides (text_settings.json)", &textSettings)) {
                    Config::Current.enable_text_settings = textSettings;
                    Config::Save();
                    UIHook::SyncUIFonts();
                }

                bool bundleRedir = Config::Current.enable_bundle_redirection;
                if (ImGui::Checkbox("Asset & Bundle Redirection (DaringTact/translations/bundles, movies, audio)", &bundleRedir)) {
                    Config::Current.enable_bundle_redirection = bundleRedir;
                    Config::Save();
                }

                ImGui::Spacing();
                ImGui::TextColored(ImVec4(0.35f, 0.80f, 1.0f, 1.0f), "Asset Auto-Dumper");
                ImGui::Separator();

                bool dumpStrings = Config::Current.dump_missing_strings;
                if (ImGui::Checkbox("Dump Untranslated Strings to Disk", &dumpStrings)) {
                    Config::Current.dump_missing_strings = dumpStrings;
                    Config::Save();
                }

                bool dumpTextures = Config::Current.dump_textures;
                if (ImGui::Checkbox("Dump Textures & Atlases to Disk (DaringTact/Dumps/dumped_textures/[Atlas|Texture2D])", &dumpTextures)) {
                    Config::Current.dump_textures = dumpTextures;
                    Config::Save();
                }

                ImGui::Spacing();
                ImGui::Spacing();
                if (ImGui::Button("Reload Translations from Disk", ImVec2(240, 32))) {
                    Translation::Reload();
                    FontManager::Reload();
                    TextSettingManager::Reload();
                    BundleManager::Reload();
                    UIHook::RequestRefreshLabels();
                    s_statusMessage = "Translations & layout settings reloaded successfully!";
                    s_statusMessageTime = GetTickCount();
                }

                if (!s_statusMessage.empty() && (GetTickCount() - s_statusMessageTime < 4000)) {
                    ImGui::Spacing();
                    ImGui::TextColored(ImVec4(0.4f, 1.0f, 0.4f, 1.0f), "%s", s_statusMessage.c_str());
                }

                ImGui::EndTabItem();
            }

            // TAB 3: STATUS & METRICS
            if (ImGui::BeginTabItem("Status & Info")) {
                ImGui::Spacing();
                ImGui::TextColored(ImVec4(0.35f, 0.80f, 1.0f, 1.0f), "Translation Cache Metrics");
                ImGui::Separator();

                ImGui::BulletText("ConstText IDs Cached: %zu", Translation::GetLoadedConstTextCount());
                ImGui::BulletText("UI Path Entries Cached: %zu (%zu Paths)", Translation::GetLoadedUIPathCount(), Translation::GetLoadedUIPathNodeCount());
                ImGui::BulletText("MasterDB Entries Cached: %zu (%zu Tables)", Translation::GetLoadedMasterDBCount(), Translation::GetLoadedMasterDBTableCount());
                ImGui::BulletText("Story Lines Cached: %zu", Translation::GetLoadedStoryCount());
                ImGui::BulletText("Story Timelines Loaded: %zu", Translation::GetLoadedStoryTimelineCount());
                ImGui::BulletText("Custom Textures Loaded: %zu", TextureManager::GetLoadedTextureCount());
                ImGui::BulletText("Textures Dumped: %zu", TextureManager::GetDumpedTextureCount());
                ImGui::BulletText("Custom Bundles Loaded: %zu", BundleManager::GetBundleCount());
                ImGui::BulletText("Custom Movies Loaded: %zu", BundleManager::GetMovieCount());
                ImGui::BulletText("Custom Audio Loaded: %zu", BundleManager::GetAudioCount());
                ImGui::BulletText("Active Custom Font: %s", FontManager::HasCustomFont() ? FontManager::GetDefaultFontName().c_str() : "None (Default Game Font)");
                ImGui::BulletText("Text Layout Settings: %s", TextSettingManager::HasAnySettings() ? "Loaded (DaringTact/translations/text_settings.json)" : "None");

                ImGui::Spacing();
                ImGui::TextColored(ImVec4(0.35f, 0.80f, 1.0f, 1.0f), "Active Story Timeline");
                ImGui::Separator();
                int32_t activeStory = Translation::GetActiveStoryId();
                if (activeStory <= 0) {
                    ImGui::BulletText("Active Story ID: None (Common)");
                } else {
                    ImGui::BulletText("Active Story ID: %d (saving to storytimeline_%d.json)", activeStory, activeStory);
                }

                ImGui::Spacing();
                ImGui::TextColored(ImVec4(0.35f, 0.80f, 1.0f, 1.0f), "About");
                ImGui::Separator();
                ImGui::Text("DaringTact - Princess Connect! Re:Dive JP Proxy Mod");
                ImGui::Text("Renderer: DirectX 11 (ImGui Overlay)");
                ImGui::Text("Press F1 to open/close this settings panel.");

                ImGui::EndTabItem();
            }

            ImGui::EndTabBar();
        }

        ImGui::End();
    }

    void Render(IDXGISwapChain* pSwapChain) {
        if (!pSwapChain) return;

        InitUser32Hooks();

        // One-time initialization on first Present call
        if (!g_bImGuiInitialized) {
            Log("[DaringTact] GUI::Render: Initializing DirectX 11 ImGui...\n");

            if (FAILED(pSwapChain->GetDevice(__uuidof(ID3D11Device), (void**)&g_pd3dDevice)) || !g_pd3dDevice) {
                Log("[DaringTact] GUI::Render: FAILED to get ID3D11Device from SwapChain!\n");
                return;
            }
            g_pd3dDevice->GetImmediateContext(&g_pd3dDeviceContext);
            Log("[DaringTact] GUI::Render: Got D3D11 Device and Context\n");

            DXGI_SWAP_CHAIN_DESC desc = {};
            pSwapChain->GetDesc(&desc);
            g_hGameWnd = desc.OutputWindow;
            Log("[DaringTact] GUI::Render: Game HWND = %p (Buffer: %ux%u)\n", g_hGameWnd, desc.BufferDesc.Width, desc.BufferDesc.Height);

            if (g_hGameWnd) {
                if (IsWindowUnicode(g_hGameWnd)) {
                    o_GameWndProc = (WNDPROC)SetWindowLongPtrW(g_hGameWnd, GWLP_WNDPROC, (LONG_PTR)GameWndProc);
                } else {
                    o_GameWndProc = (WNDPROC)SetWindowLongPtrA(g_hGameWnd, GWLP_WNDPROC, (LONG_PTR)GameWndProc);
                }
                Log("[DaringTact] GUI::Render: Subclassed WndProc (original: %p)\n", o_GameWndProc);
                ApplyWindowResizeStyle(g_hGameWnd);
            }

            CreateRenderTarget(pSwapChain);
            Log("[DaringTact] GUI::Render: Created RenderTargetView (%p)\n", g_mainRenderTargetView);

            IMGUI_CHECKVERSION();
            ImGui::CreateContext();
            ImGuiIO& io = ImGui::GetIO();
            io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;

            io.Fonts->AddFontDefault();
            Log("[DaringTact] GUI::Render: Loaded ImGui default font\n");

            SetupImGuiStyle();

            ImGui_ImplWin32_Init(g_hGameWnd);
            Log("[DaringTact] GUI::Render: ImGui_ImplWin32_Init complete\n");

            ImGui_ImplDX11_Init(g_pd3dDevice, g_pd3dDeviceContext);
            Log("[DaringTact] GUI::Render: ImGui_ImplDX11_Init complete\n");

            g_bImGuiInitialized = true;
            Log("[DaringTact] ImGui DirectX 11 + Win32 successfully initialized!\n");
        }

        // Fallback hotkey check via GetAsyncKeyState in case game window WndProc is bypassed
        static bool s_hotkeyPrevDown = false;
        bool hotkeyDown = ((GetAsyncKeyState(Config::Current.menu_hotkey) & 0x8000) != 0) ||
                          ((GetAsyncKeyState(VK_INSERT) & 0x8000) != 0) ||
                          ((GetAsyncKeyState(VK_F1) & 0x8000) != 0);
        if (hotkeyDown && !s_hotkeyPrevDown) {
            ToggleMenu();
        }
        s_hotkeyPrevDown = hotkeyDown;

        // Periodically verify window style matches allow_window_resize setting
        static int s_styleCheckCounter = 0;
        if (++s_styleCheckCounter > 60) {
            s_styleCheckCounter = 0;
            ApplyWindowResizeStyle(g_hGameWnd);
        }

        // Render ImGui overlay if open
        if (g_bIsOpen.load() && g_mainRenderTargetView) {
            ImGui_ImplDX11_NewFrame();
            ImGui_ImplWin32_NewFrame();
            ImGui::NewFrame();

            RenderSettingsWindow();

            ImGui::Render();
            g_pd3dDeviceContext->OMSetRenderTargets(1, &g_mainRenderTargetView, nullptr);
            ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
        }
    }

    void Shutdown() {
        if (g_bImGuiInitialized) {
            ImGui_ImplDX11_Shutdown();
            ImGui_ImplWin32_Shutdown();
            ImGui::DestroyContext();
            CleanupRenderTarget();
            if (g_pd3dDeviceContext) { g_pd3dDeviceContext->Release(); g_pd3dDeviceContext = nullptr; }
            if (g_pd3dDevice) { g_pd3dDevice->Release(); g_pd3dDevice = nullptr; }
            if (g_hGameWnd && o_GameWndProc) {
                SetWindowLongPtrW(g_hGameWnd, GWLP_WNDPROC, (LONG_PTR)o_GameWndProc);
            }
            g_bImGuiInitialized = false;
        }
    }
}
