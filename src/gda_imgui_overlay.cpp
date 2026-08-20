/* In-game Dear ImGui overlay for gda (adapted from grimdawn-tools).
 *
 * Grim Dawn renders through Direct3D 9 (primarily the x86 executable) or
 * Direct3D 11 (normally the x64 executable), so hooks for both render paths
 * are installed. The first backend that renders a real game frame owns the
 * single ImGui context; every frame it calls gda_imgui_frame() from
 * gda_ui_imgui.cpp to draw the gda UI and poll hotkeys.
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <d3d9.h>
#include <d3d11.h>
#include <dxgi.h>

#include <cstdio>
#include <cstring>

#include <MinHook.h>
#include "imgui.h"
#include "backends/imgui_impl_win32.h"
#include "backends/imgui_impl_dx9.h"
#include "backends/imgui_impl_dx11.h"
#include "gda_imgui_overlay.h"
#include "gda_core.h"

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(
    HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam);

/* implemented in gda_ui_imgui.cpp: draw the gda UI + poll hotkeys */
extern "C" void gda_imgui_frame(const char *renderer_name);

namespace {

enum RenderBackend : LONG {
    BACKEND_NONE = 0,
    BACKEND_DX9 = 9,
    BACKEND_DX11 = 11
};

using D3D9EndSceneFn = HRESULT (STDMETHODCALLTYPE *)(IDirect3DDevice9 *);
using D3D9ResetFn = HRESULT (STDMETHODCALLTYPE *)(IDirect3DDevice9 *,
    D3DPRESENT_PARAMETERS *);
using DXGIPresentFn = HRESULT (STDMETHODCALLTYPE *)(IDXGISwapChain *, UINT,
    UINT);
using DXGIResizeBuffersFn = HRESULT (STDMETHODCALLTYPE *)(IDXGISwapChain *,
    UINT, UINT, UINT, DXGI_FORMAT, UINT);

D3D9EndSceneFn g_original_d3d9_end_scene = nullptr;
D3D9ResetFn g_original_d3d9_reset = nullptr;
DXGIPresentFn g_original_dxgi_present = nullptr;
DXGIResizeBuffersFn g_original_dxgi_resize_buffers = nullptr;

volatile LONG g_backend = BACKEND_NONE;
HWND g_game_window = nullptr;
WNDPROC g_original_wndproc = nullptr;

static ImFont *g_anchor_font = nullptr;

IDirect3DDevice9 *g_d3d9_device = nullptr;
ID3D11Device *g_d3d11_device = nullptr;
ID3D11DeviceContext *g_d3d11_context = nullptr;
ID3D11RenderTargetView *g_d3d11_rtv = nullptr;

void debug_log(const char *message) {
    OutputDebugStringA("GDA IMGUI: ");
    OutputDebugStringA(message);
    OutputDebugStringA("\n");
}

LRESULT CALLBACK overlay_wndproc(HWND hwnd, UINT message, WPARAM wparam,
    LPARAM lparam) {
    if (ImGui::GetCurrentContext()) {
        ImGui_ImplWin32_WndProcHandler(hwnd, message, wparam, lparam);
        /* Unless the user enabled click pass-through, swallow the input the
         * UI wants so it never reaches the game. Raw input (WM_INPUT) is
         * blocked too — otherwise clicks still leak through to the engine. */
        if (!gda_imgui_click_through()) {
            ImGuiIO &io = ImGui::GetIO();
            bool mouse = io.WantCaptureMouse &&
                ((message >= WM_MOUSEFIRST && message <= WM_MOUSELAST) ||
                 message == WM_INPUT || message == WM_SETCURSOR ||
                 message == WM_MOUSEACTIVATE);
            bool keyboard = io.WantCaptureKeyboard &&
                (message == WM_KEYDOWN || message == WM_KEYUP ||
                 message == WM_SYSKEYDOWN || message == WM_SYSKEYUP ||
                 message == WM_CHAR || message == WM_SYSCHAR);
            if (mouse || keyboard)
                return 1;
        }
    }
    return g_original_wndproc
        ? CallWindowProcW(g_original_wndproc, hwnd, message, wparam, lparam)
        : DefWindowProcW(hwnd, message, wparam, lparam);
}

bool attach_window(HWND hwnd) {
    if (!hwnd)
        return false;
    g_game_window = hwnd;
    SetLastError(0);
    LONG_PTR old_proc = SetWindowLongPtrW(hwnd, GWLP_WNDPROC,
        reinterpret_cast<LONG_PTR>(overlay_wndproc));
    if (!old_proc && GetLastError() != 0) {
        g_game_window = nullptr;
        return false;
    }
    g_original_wndproc = reinterpret_cast<WNDPROC>(old_proc);
    return true;
}

void create_imgui_context(void) {
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO &io = ImGui::GetIO();
    io.LogFilename = nullptr;

    /* persist window positions/sizes next to our DLL so the layout survives
     * re-injection; the buffer must outlive the context */
    static char ini_path[MAX_PATH] = {};
    HMODULE self = nullptr;
    if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                           GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           (LPCWSTR)create_imgui_context, &self) && self) {
        char dll_path[MAX_PATH];
        DWORD n = GetModuleFileNameA(self, dll_path, MAX_PATH);
        if (n > 0 && n < MAX_PATH) {
            char *slash = strrchr(dll_path, '\\');
            if (slash) {
                *slash = 0;
                snprintf(ini_path, sizeof(ini_path), "%s\\imgui_layout.ini",
                         dll_path);
            }
        }
    }
    io.IniFilename = ini_path[0] ? ini_path : "imgui_layout.ini";

    /* The built-in proggy font has no CJK glyphs, which garbles every Chinese
     * label. Load a Windows system font that covers simplified Chinese
     * (Microsoft YaHei first, then the usual fallbacks). */
    bool font_loaded = false;
    char windir[MAX_PATH] = {};
    UINT n = GetWindowsDirectoryA(windir, MAX_PATH);
    if (n > 0 && n < MAX_PATH - 64) {
        static const char *const candidates[] = {
            "msyh.ttc", "msyhl.ttc", "simhei.ttf", "simsun.ttc", "Deng.ttf",
        };
        char path[MAX_PATH];
        for (const char *name : candidates) {
            snprintf(path, sizeof(path), "%s\\Fonts\\%s", windir, name);
            if (GetFileAttributesA(path) == INVALID_FILE_ATTRIBUTES)
                continue;
            ImFont *font = io.Fonts->AddFontFromFileTTF(path, 18.0f, nullptr,
                io.Fonts->GetGlyphRangesChineseSimplifiedCommon());
            if (font) {
                font_loaded = true;
                break;
            }
        }
        /* bold/larger variant for the top-left anchor strip */
        static const char *const bold_candidates[] = {
            "msyhbd.ttc", "simhei.ttf", "Dengb.ttf",
        };
        for (const char *name : bold_candidates) {
            snprintf(path, sizeof(path), "%s\\Fonts\\%s", windir, name);
            if (GetFileAttributesA(path) == INVALID_FILE_ATTRIBUTES)
                continue;
            g_anchor_font = io.Fonts->AddFontFromFileTTF(path, 24.0f, nullptr,
                io.Fonts->GetGlyphRangesChineseSimplifiedCommon());
            if (g_anchor_font)
                break;
        }
    }
    debug_log(font_loaded ? "CJK system font loaded for the in-game UI"
                          : "no CJK system font found; Chinese text unreadable");
    ImGui::StyleColorsDark();
}

bool create_d3d11_render_target(IDXGISwapChain *swap_chain) {
    ID3D11Texture2D *back_buffer = nullptr;
    if (FAILED(swap_chain->GetBuffer(0, IID_PPV_ARGS(&back_buffer))))
        return false;
    HRESULT hr = g_d3d11_device->CreateRenderTargetView(back_buffer, nullptr,
        &g_d3d11_rtv);
    back_buffer->Release();
    return SUCCEEDED(hr);
}

bool initialize_d3d11(IDXGISwapChain *swap_chain) {
    if (InterlockedCompareExchange(&g_backend, BACKEND_NONE, BACKEND_NONE) !=
        BACKEND_NONE)
        return g_backend == BACKEND_DX11;

    ID3D11Device *device = nullptr;
    if (FAILED(swap_chain->GetDevice(IID_PPV_ARGS(&device))))
        return false;
    ID3D11DeviceContext *context = nullptr;
    device->GetImmediateContext(&context);

    DXGI_SWAP_CHAIN_DESC desc = {};
    if (FAILED(swap_chain->GetDesc(&desc)) || !desc.OutputWindow) {
        context->Release();
        device->Release();
        return false;
    }

    create_imgui_context();
    if (!attach_window(desc.OutputWindow) ||
        !ImGui_ImplWin32_Init(desc.OutputWindow) ||
        !ImGui_ImplDX11_Init(device, context)) {
        debug_log("failed to initialize Direct3D 11 ImGui backend");
        if (ImGui::GetCurrentContext())
            ImGui::DestroyContext();
        context->Release();
        device->Release();
        return false;
    }

    g_d3d11_device = device;
    g_d3d11_context = context;
    create_d3d11_render_target(swap_chain);
    InterlockedExchange(&g_backend, BACKEND_DX11);
    debug_log("Direct3D 11 ImGui backend initialized");
    return true;
}

bool initialize_d3d9(IDirect3DDevice9 *device) {
    if (InterlockedCompareExchange(&g_backend, BACKEND_NONE, BACKEND_NONE) !=
        BACKEND_NONE)
        return g_backend == BACKEND_DX9;

    D3DDEVICE_CREATION_PARAMETERS params = {};
    if (FAILED(device->GetCreationParameters(&params)) || !params.hFocusWindow)
        return false;

    create_imgui_context();
    if (!attach_window(params.hFocusWindow) ||
        !ImGui_ImplWin32_Init(params.hFocusWindow) ||
        !ImGui_ImplDX9_Init(device)) {
        debug_log("failed to initialize Direct3D 9 ImGui backend");
        if (ImGui::GetCurrentContext())
            ImGui::DestroyContext();
        return false;
    }

    device->AddRef();
    g_d3d9_device = device;
    InterlockedExchange(&g_backend, BACKEND_DX9);
    debug_log("Direct3D 9 ImGui backend initialized");
    return true;
}

HRESULT STDMETHODCALLTYPE hook_dxgi_present(IDXGISwapChain *swap_chain,
    UINT sync_interval, UINT flags) {
    if (initialize_d3d11(swap_chain) && g_backend == BACKEND_DX11) {
        if (!g_d3d11_rtv)
            create_d3d11_render_target(swap_chain);
        ImGui_ImplDX11_NewFrame();
        ImGui_ImplWin32_NewFrame();
        ImGui::NewFrame();
        gda_imgui_frame("Direct3D 11");
        ImGui::Render();
        if (g_d3d11_rtv) {
            ID3D11RenderTargetView *old_rtv = nullptr;
            ID3D11DepthStencilView *old_dsv = nullptr;
            g_d3d11_context->OMGetRenderTargets(1, &old_rtv, &old_dsv);
            g_d3d11_context->OMSetRenderTargets(1, &g_d3d11_rtv, nullptr);
            ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
            g_d3d11_context->OMSetRenderTargets(1, &old_rtv, old_dsv);
            if (old_dsv)
                old_dsv->Release();
            if (old_rtv)
                old_rtv->Release();
        }
    }
    return g_original_dxgi_present(swap_chain, sync_interval, flags);
}

HRESULT STDMETHODCALLTYPE hook_dxgi_resize_buffers(IDXGISwapChain *swap_chain,
    UINT buffer_count, UINT width, UINT height, DXGI_FORMAT format,
    UINT swap_chain_flags) {
    if (g_backend == BACKEND_DX11 && g_d3d11_rtv) {
        g_d3d11_rtv->Release();
        g_d3d11_rtv = nullptr;
    }
    HRESULT hr = g_original_dxgi_resize_buffers(swap_chain, buffer_count,
        width, height, format, swap_chain_flags);
    if (SUCCEEDED(hr) && g_backend == BACKEND_DX11)
        create_d3d11_render_target(swap_chain);
    return hr;
}

HRESULT STDMETHODCALLTYPE hook_d3d9_end_scene(IDirect3DDevice9 *device) {
    if (initialize_d3d9(device) && g_backend == BACKEND_DX9) {
        ImGui_ImplDX9_NewFrame();
        ImGui_ImplWin32_NewFrame();
        ImGui::NewFrame();
        gda_imgui_frame("Direct3D 9");
        ImGui::Render();
        ImGui_ImplDX9_RenderDrawData(ImGui::GetDrawData());
    }
    return g_original_d3d9_end_scene(device);
}

HRESULT STDMETHODCALLTYPE hook_d3d9_reset(IDirect3DDevice9 *device,
    D3DPRESENT_PARAMETERS *params) {
    if (g_backend == BACKEND_DX9)
        ImGui_ImplDX9_InvalidateDeviceObjects();
    HRESULT hr = g_original_d3d9_reset(device, params);
    if (SUCCEEDED(hr) && g_backend == BACKEND_DX9)
        ImGui_ImplDX9_CreateDeviceObjects();
    return hr;
}

LRESULT CALLBACK dummy_wndproc(HWND hwnd, UINT message, WPARAM wparam,
    LPARAM lparam) {
    return DefWindowProcW(hwnd, message, wparam, lparam);
}

HWND create_dummy_window(const wchar_t *class_name) {
    WNDCLASSEXW wc = {};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = dummy_wndproc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = class_name;
    if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
        return nullptr;
    return CreateWindowExW(0, class_name, L"gda dummy", WS_OVERLAPPED,
        0, 0, 100, 100, nullptr, nullptr, wc.hInstance, nullptr);
}

bool hook_function(void *target, void *detour, void **original) {
    if (!target)
        return false;
    MH_STATUS status = MH_CreateHook(target, detour, original);
    if (status != MH_OK && status != MH_ERROR_ALREADY_CREATED)
        return false;
    status = MH_EnableHook(target);
    return status == MH_OK || status == MH_ERROR_ENABLED;
}

/* The engine also polls mouse buttons through GetAsyncKeyState, which no
 * amount of window-message blocking can stop — mask the pressed bit there
 * while the UI wants the input and pass-through is disabled. */
using GetAsyncKeyStateFn = SHORT (WINAPI *)(int);
static GetAsyncKeyStateFn o_GetAsyncKeyState;

static SHORT WINAPI hk_GetAsyncKeyState(int vkey) {
    SHORT r = o_GetAsyncKeyState(vkey);
    if (!ImGui::GetCurrentContext() || gda_imgui_click_through())
        return r;
    ImGuiIO &io = ImGui::GetIO();
    bool mouse_button = vkey == VK_LBUTTON || vkey == VK_RBUTTON ||
                        vkey == VK_MBUTTON || vkey == VK_XBUTTON1 ||
                        vkey == VK_XBUTTON2;
    if (io.WantCaptureMouse && mouse_button)
        r &= static_cast<SHORT>(~0x8000);
    else if (io.WantCaptureKeyboard && !mouse_button)
        r &= static_cast<SHORT>(~0x8000);
    return r;
}

static bool install_input_poll_hook(void) {
    void *target = (void *)GetProcAddress(GetModuleHandleW(L"user32.dll"),
                                          "GetAsyncKeyState");
    if (!target)
        return false;
    return hook_function(target, reinterpret_cast<void *>(hk_GetAsyncKeyState),
                         reinterpret_cast<void **>(&o_GetAsyncKeyState));
}

bool install_d3d11_hooks(void) {
    HWND window = create_dummy_window(L"GDADummyDX11");
    if (!window)
        return false;

    DXGI_SWAP_CHAIN_DESC desc = {};
    desc.BufferCount = 2;
    desc.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    desc.OutputWindow = window;
    desc.SampleDesc.Count = 1;
    desc.Windowed = TRUE;
    desc.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;

    IDXGISwapChain *swap_chain = nullptr;
    ID3D11Device *device = nullptr;
    ID3D11DeviceContext *context = nullptr;
    D3D_FEATURE_LEVEL level;
    HRESULT hr = D3D11CreateDeviceAndSwapChain(nullptr,
        D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION,
        &desc, &swap_chain, &device, &level, &context);
    if (FAILED(hr)) {
        hr = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_WARP,
            nullptr, 0, nullptr, 0, D3D11_SDK_VERSION,
            &desc, &swap_chain, &device, &level, &context);
    }

    bool hooked = false;
    if (SUCCEEDED(hr)) {
        void **vtable = *reinterpret_cast<void ***>(swap_chain);
        bool present = hook_function(vtable[8],
            reinterpret_cast<void *>(hook_dxgi_present),
            reinterpret_cast<void **>(&g_original_dxgi_present));
        bool resize = hook_function(vtable[13],
            reinterpret_cast<void *>(hook_dxgi_resize_buffers),
            reinterpret_cast<void **>(&g_original_dxgi_resize_buffers));
        hooked = present;
        if (present && !resize)
            debug_log("warning: DXGI ResizeBuffers hook was not installed");
    }

    if (context)
        context->Release();
    if (device)
        device->Release();
    if (swap_chain)
        swap_chain->Release();
    DestroyWindow(window);
    UnregisterClassW(L"GDADummyDX11", GetModuleHandleW(nullptr));
    return hooked;
}

bool install_d3d9_hooks(void) {
    HWND window = create_dummy_window(L"GDADummyDX9");
    if (!window)
        return false;

    IDirect3D9 *d3d = Direct3DCreate9(D3D_SDK_VERSION);
    IDirect3DDevice9 *device = nullptr;
    if (d3d) {
        D3DPRESENT_PARAMETERS params = {};
        params.Windowed = TRUE;
        params.SwapEffect = D3DSWAPEFFECT_DISCARD;
        params.hDeviceWindow = window;
        params.BackBufferFormat = D3DFMT_UNKNOWN;
        d3d->CreateDevice(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, window,
            D3DCREATE_SOFTWARE_VERTEXPROCESSING, &params, &device);
    }

    bool hooked = false;
    if (device) {
        void **vtable = *reinterpret_cast<void ***>(device);
        bool reset = hook_function(vtable[16],
            reinterpret_cast<void *>(hook_d3d9_reset),
            reinterpret_cast<void **>(&g_original_d3d9_reset));
        bool end_scene = hook_function(vtable[42],
            reinterpret_cast<void *>(hook_d3d9_end_scene),
            reinterpret_cast<void **>(&g_original_d3d9_end_scene));
        hooked = end_scene;
        if (end_scene && !reset)
            debug_log("warning: Direct3D 9 Reset hook was not installed");
    }

    if (device)
        device->Release();
    if (d3d)
        d3d->Release();
    DestroyWindow(window);
    UnregisterClassW(L"GDADummyDX9", GetModuleHandleW(nullptr));
    return hooked;
}

} // namespace

extern "C" ImFont *gda_imgui_anchor_font(void) { return g_anchor_font; }

extern "C" int gda_imgui_overlay_install_hooks(void) {
    bool dx11 = install_d3d11_hooks();
    bool dx9 = install_d3d9_hooks();
    if (dx11)
        debug_log("Direct3D 11 hooks installed");
    if (dx9)
        debug_log("Direct3D 9 hooks installed");
    if (!dx11 && !dx9)
        debug_log("no Direct3D render hook could be installed");
    if (install_input_poll_hook())
        debug_log("GetAsyncKeyState input mask installed");
    else
        debug_log("warning: GetAsyncKeyState hook not installed; clicks may "
                  "still reach the game");
    return dx11 || dx9;
}
