/* gda_ui_managed.c — external managed-UI flavors (gda.winform.* / gda.wpf.*).
 *
 * Hybrid layout: the in-game HUD (top-left anchor strip + the F9 DPS monitor)
 * stays on the ImGui overlay, while the F1 control panel is an external
 * WinForms/WPF window. This file:
 *   - hosts the .NET Framework 4 CLR (loaded dynamically from mscoree.dll),
 *     launches the managed assembly (GDA_MANAGED_UI, defined per flavor) via
 *     ICLRRuntimeHost::ExecuteInDefaultAppDomain, and
 *   - exports the gdaui_* C API the managed panel P/Invokes.
 *
 * The managed UI resolves the exports with GetModuleHandle(<our dll name>) —
 * the name is passed to Entry::Launch as its single string argument.
 */
#include <windows.h>
#include <stdio.h>
#include <string.h>
#include "gda_core.h"
#include "gda_imgui_overlay.h"
#include "gda_clr_host.h"

#ifndef GDA_MANAGED_UI
#error "build with -DGDA_MANAGED_UI=\"gda.winform.ui.dll\" or gda.wpf.ui.dll"
#endif

/* ================= exported API for the managed panel ================= */

#define GDAUI_DLLEXPORT __declspec(dllexport)

static HWND s_panelHwnd = NULL;

GDAUI_DLLEXPORT void gdaui_set_panel_hwnd(void *hwnd) { s_panelHwnd = (HWND)hwnd; }
GDAUI_DLLEXPORT void gdaui_log(const char *msg) { log_msg(msg); }

GDAUI_DLLEXPORT int  gdaui_coords_count(void) { return g_ncoords; }
GDAUI_DLLEXPORT int  gdaui_cats_count(void)   { return g_ncats; }
GDAUI_DLLEXPORT int  gdaui_cur_idx(void)      { return g_cur; }

GDAUI_DLLEXPORT int gdaui_coord_get(int idx, char *name, int name_sz,
                                    float *x, float *y, float *z,
                                    char *cat, int cat_sz) {
    if (idx < 0 || idx >= g_ncoords) return 0;
    {
        Coord *c = &g_coords[idx];
        if (name && name_sz > 0) { strncpy(name, c->name, name_sz - 1); name[name_sz - 1] = 0; }
        if (cat && cat_sz > 0)   { strncpy(cat, c->cat, cat_sz - 1);   cat[cat_sz - 1] = 0; }
        if (x) *x = c->x;
        if (y) *y = c->y;
        if (z) *z = c->z;
    }
    return 1;
}

GDAUI_DLLEXPORT int gdaui_cat_get(int i, char *out, int sz) {
    if (i < 0 || i >= g_ncats) return 0;
    if (out && sz > 0) { strncpy(out, g_catsA[i], sz - 1); out[sz - 1] = 0; }
    return 1;
}

GDAUI_DLLEXPORT void gdaui_teleport(int idx) { gda_teleport_async(idx); }
GDAUI_DLLEXPORT int  gdaui_pos(float *x, float *y, float *z) { return gda_cached_position(x, y, z); }
GDAUI_DLLEXPORT int  gdaui_area(wchar_t *out, int n) { return gda_area_name(out, n); }
GDAUI_DLLEXPORT int  gdaui_engine_ok(void) { return gda_have_engine_syms(); }

/* returns 1 = appended now (out_idx = new global index); 0 = queued on the
 * game thread (completes via gdaui_add_completed) */
GDAUI_DLLEXPORT int gdaui_append_pos(const char *cat_utf8, int *out_idx) {
    float x, y, z;
    if (!gda_cached_position(&x, &y, &z)) {
        gda_request_add_pos();
        return 0;
    }
    return gda_append_position(x, y, z,
                               cat_utf8 && cat_utf8[0] ? cat_utf8 : NULL,
                               NULL, 0, out_idx);
}

/* 1 when a game-thread "add" (hotkey) completed and the position is cached */
GDAUI_DLLEXPORT int gdaui_add_completed(float *x, float *y, float *z) {
    return gda_take_add_completed(x, y, z);
}

GDAUI_DLLEXPORT void gdaui_rename(int idx, const char *name_utf8, int sync_pos) {
    char m[192];
    float x, y, z;
    if (idx < 0 || idx >= g_ncoords || !name_utf8) return;
    strncpy(g_coords[idx].name, name_utf8, sizeof(g_coords[idx].name) - 1);
    g_coords[idx].name[sizeof(g_coords[idx].name) - 1] = 0;
    MultiByteToWideChar(CP_UTF8, 0, g_coords[idx].name, -1, g_coords[idx].wname, 96);
    if (sync_pos && gda_cached_position(&x, &y, &z)) {
        g_coords[idx].x = x; g_coords[idx].y = y; g_coords[idx].z = z;
        _snprintf(m, sizeof(m), "edit: [%d] moved to current position (%.1f,%.1f,%.1f)",
                  idx, x, y, z);
        m[sizeof(m) - 1] = 0;
        log_msg(m);
    }
    save_coords();
}

GDAUI_DLLEXPORT void gdaui_delete(int idx) {
    if (idx < 0 || idx >= g_ncoords) return;
    for (int i = idx; i < g_ncoords - 1; i++) g_coords[i] = g_coords[i + 1];
    g_ncoords--;
    if (g_cur >= g_ncoords && g_ncoords > 0) g_cur = 0;
    save_coords();
}

GDAUI_DLLEXPORT void gdaui_reload(void) { load_coords(); }

/* which: 0=god 1=cd 2=craft 3=tp_beep 4=imgui_clickthrough */
GDAUI_DLLEXPORT int gdaui_get_flag(int which) {
    switch (which) {
    case 0: return g_godOn != 0;
    case 1: return g_cdOn != 0;
    case 2: return g_craftOn != 0;
    case 3: return g_tpBeepOn != 0;
    case 4: return gda_imgui_click_through();
    default: return 0;
    }
}

GDAUI_DLLEXPORT void gdaui_set_flag(int which, int v) {
    switch (which) {
    case 0: gda_latch(A_GOD);   (void)v; break;   /* toggled on the game thread */
    case 1: gda_latch(A_CD);    (void)v; break;
    case 2: gda_latch(A_CRAFT); (void)v; break;
    case 3: gda_set_tp_beep(v); break;
    case 4: gda_set_imgui_click_through(v); break;
    default: break;
    }
}

GDAUI_DLLEXPORT int  gdaui_loot(int i)           { return gda_loot_flag(i); }
GDAUI_DLLEXPORT void gdaui_set_loot(int i, int v) { gda_set_loot_flag(i, v); }
GDAUI_DLLEXPORT int  gdaui_loot_ready(void)      { return gda_loot_ready(); }

GDAUI_DLLEXPORT int gdaui_hk_count(void) { return N_ACT; }

GDAUI_DLLEXPORT void gdaui_hk_get(int i, char *name, int nsz, char *disp, int dsz) {
    if (i < 0 || i >= N_ACT) {
        if (name && nsz > 0) name[0] = 0;
        if (disp && dsz > 0) disp[0] = 0;
        return;
    }
    if (name && nsz > 0) { strncpy(name, g_actName[i], nsz - 1); name[nsz - 1] = 0; }
    if (disp && dsz > 0) {
        gda_hk_disp(i, disp, dsz);
        disp[dsz - 1] = 0;
    }
}

GDAUI_DLLEXPORT void gdaui_hk_capture(int i) { gda_begin_capture(i); }
GDAUI_DLLEXPORT int  gdaui_hk_capturing(void) { return gda_capture_action(); }
GDAUI_DLLEXPORT void gdaui_settings_save(void) { settings_save(); }
GDAUI_DLLEXPORT float gdaui_speed_mult(void) { return g_speedMult; }

/* edge-detected F1 press so the managed timer can toggle its window; the
 * in-game panel hotkey is disabled in this flavor */
GDAUI_DLLEXPORT int gdaui_panel_hotkey_pressed(void) {
    static int prev = 0;
    int now, edge;
    /* the low bit means "pressed since the last GetAsyncKeyState call", so
     * even a tap shorter than the UI poll interval is never missed */
    short st = g_hk[A_PANEL].vk ? GetAsyncKeyState(g_hk[A_PANEL].vk) : 0;
    now = (st & 0x8000) != 0 || (st & 1) != 0;
    edge = now && !prev;
    prev = now;
    return edge;
}

/* ================= ui_* callbacks for the core ================= */

void ui_update_status(void)        {}
void ui_sync_state(void)           {}
void ui_on_hotkeys_changed(void)   {}
void ui_on_coords_changed(void)    {}

int ui_owns_window(HWND h) { return h == s_panelHwnd; }

/* ================= .NET Framework 4 CLR hosting ================= */

static int managed_start(void) {
    char dll_path[MAX_PATH], ui_path[MAX_PATH], our_name[MAX_PATH];
    wchar_t wui[MAX_PATH], warg[MAX_PATH];
    HMODULE self = NULL;
    DWORD n, ret = 0;
    char m[256];
    HRESULT hr;

    /* assembly next to our DLL; pass our own module name so the managed side
     * can GetModuleHandle it for the gdaui_* exports */
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                            GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            (LPCWSTR)managed_start, &self) || !self) {
        log_msg("managed: module handle failed");
        return 0;
    }
    n = GetModuleFileNameA(self, dll_path, MAX_PATH);
    if (!n || n >= MAX_PATH) { log_msg("managed: module path failed"); return 0; }
    {
        char *slash = strrchr(dll_path, '\\');
        if (!slash) return 0;
        *slash = 0;
        strncpy(our_name, slash + 1, MAX_PATH - 1);
        our_name[MAX_PATH - 1] = 0;
        _snprintf(ui_path, MAX_PATH, "%s\\%s", dll_path, GDA_MANAGED_UI);
        ui_path[MAX_PATH - 1] = 0;
    }
    if (GetFileAttributesA(ui_path) == INVALID_FILE_ATTRIBUTES) {
        _snprintf(m, sizeof(m), "managed: %s not found", ui_path);
        m[sizeof(m) - 1] = 0;
        log_msg(m);
        return 0;
    }

    MultiByteToWideChar(CP_UTF8, 0, ui_path, -1, wui, MAX_PATH);
    MultiByteToWideChar(CP_UTF8, 0, our_name, -1, warg, MAX_PATH);

    hr = gda_clr_run(wui, warg, &ret);
    if (FAILED(hr)) {
        _snprintf(m, sizeof(m), "managed: CLR/Launch failed, hr=0x%08lX",
                  (unsigned long)hr);
        m[sizeof(m) - 1] = 0;
        log_msg(m);
        return 0;
    }
    _snprintf(m, sizeof(m), "managed UI up: %s (Launch=%lu)", GDA_MANAGED_UI,
              (unsigned long)ret);
    m[sizeof(m) - 1] = 0;
    log_msg(m);
    return 1;
}

void ui_init(HINSTANCE hInst) {
    (void)hInst;
    gda_imgui_set_panel_enabled(0);      /* panel is external (winform/wpf) */
    gda_imgui_hud_install();             /* anchor strip + F9 DPS stay in-game */
    managed_start();
}
