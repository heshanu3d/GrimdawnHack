/* Standalone harness for the managed WPF/WinForms panel: exports the
 * gdaui_* API with dummy data, hosts the CLR via gda_clr_host.c, simulates
 * quick F1 taps with keybd_event, and reports whether the panel window
 * becomes visible / hides on each press. Not part of the shipped DLLs. */
#include <windows.h>
#include <stdio.h>
#include <string.h>
#include "gda_clr_host.h"

#define DLLEX __declspec(dllexport)

static volatile long s_panelHwndVal;

DLLEX void gdaui_set_panel_hwnd(void *h) { s_panelHwndVal = (long)(LONG_PTR)h; }
DLLEX void gdaui_log(const char *msg) { printf("[managed] %s\n", msg); }

DLLEX int gdaui_coords_count(void) { return 2; }
DLLEX int gdaui_cats_count(void) { return 1; }
DLLEX int gdaui_cur_idx(void) { return 0; }

DLLEX int gdaui_coord_get(int idx, char *name, int nsz, float *x, float *y, float *z, char *cat, int csz) {
    if (idx < 0 || idx > 1) return 0;
    if (name) { strncpy(name, idx ? "WPF-test-B" : "WPF-test-A", nsz - 1); name[nsz - 1] = 0; }
    if (cat) { strncpy(cat, "test-cat", csz - 1); cat[csz - 1] = 0; }
    if (x) *x = 1.5f * idx;
    if (y) *y = 2.5f;
    if (z) *z = 3.5f;
    return 1;
}

DLLEX int gdaui_cat_get(int i, char *out, int sz) {
    if (i != 0) return 0;
    if (out) { strncpy(out, "test-cat", sz - 1); out[sz - 1] = 0; }
    return 1;
}

DLLEX void gdaui_teleport(int idx) { printf("[native] teleport %d\n", idx); }
DLLEX int gdaui_pos(float *x, float *y, float *z) { if (x) *x = 10; if (y) *y = 20; if (z) *z = 30; return 1; }
DLLEX int gdaui_area(wchar_t *out, int n) { if (out && n > 0) wcscpy(out, L"Test-Map"); return 1; }
DLLEX int gdaui_engine_ok(void) { return 1; }
DLLEX int gdaui_append_pos(const char *cat) { printf("[native] append_pos cat=%s\n", cat ? cat : "(auto)"); return 1; }
DLLEX void gdaui_rename(int idx, const char *name, int sync) { printf("[native] rename %d -> %s sync=%d\n", idx, name, sync); }
DLLEX void gdaui_delete(int idx) { printf("[native] delete %d\n", idx); }
DLLEX void gdaui_reload(void) { printf("[native] reload\n"); }

DLLEX int gdaui_get_flag(int which) { return which == 3 ? 1 : 0; }
DLLEX void gdaui_set_flag(int which, int v) { printf("[native] set_flag %d=%d\n", which, v); }
DLLEX int gdaui_loot(int i) { return i == 0 ? 0 : 1; }
DLLEX void gdaui_set_loot(int i, int v) { printf("[native] set_loot %d=%d\n", i, v); }
DLLEX int gdaui_loot_ready(void) { return 1; }

DLLEX int gdaui_hk_count(void) { return 4; }
DLLEX void gdaui_hk_get(int i, char *name, int nsz, char *disp, int dsz) {
    static const char *n[4] = { "panel", "tp", "god", "dps" };
    static const char *d[4] = { "F1", "F2", "", "F9" };
    if (name) { strncpy(name, n[i], nsz - 1); name[nsz - 1] = 0; }
    if (disp) { strncpy(disp, d[i], dsz - 1); disp[dsz - 1] = 0; }
}
DLLEX void gdaui_hk_capture(int i) { printf("[native] capture %d\n", i); }
DLLEX int gdaui_hk_capturing(void) { return -1; }
DLLEX void gdaui_settings_save(void) { printf("[native] settings_save\n"); }
DLLEX float gdaui_speed_mult(void) { return 2.0f; }

/* same fast-tap-proof detector as the shipped gda_ui_managed.c */
DLLEX int gdaui_panel_hotkey_pressed(void) {
    static int prev = 0;
    short st = GetAsyncKeyState(VK_F1);
    int now = (st & 0x8000) != 0 || (st & 1) != 0;
    int edge = now && !prev;
    prev = now;
    if (edge) printf("[native] F1 edge\n");
    return edge;
}

static int panel_window_visible(void) {
    HWND h = FindWindowW(NULL, L"gda 控制台（WPF）");
    return h && IsWindowVisible(h);
}

static void tap_f1(void) {
    keybd_event(VK_F1, 0, 0, 0);
    Sleep(50);    /* quick tap: must be caught via the low-bit fallback */
    keybd_event(VK_F1, 0, KEYEVENTF_KEYUP, 0);
}

int main(int argc, char **argv) {
    wchar_t asm_path[MAX_PATH], warg[MAX_PATH];
    char exe[MAX_PATH], *slash, ui[64], exename[MAX_PATH];
    DWORD ret = 0;
    HRESULT hr;
    int i;

    if (argc > 1) snprintf(ui, sizeof(ui), "%s", argv[1]);
    else snprintf(ui, sizeof(ui), "gda.wpf.ui.dll");

    GetModuleFileNameA(NULL, exe, MAX_PATH);
    slash = strrchr(exe, '\\');
    *slash = 0;
    {
        char full[MAX_PATH];
        snprintf(full, MAX_PATH, "%s\\%s", exe, ui);
        MultiByteToWideChar(CP_UTF8, 0, full, -1, asm_path, MAX_PATH);
        _snprintf(exename, MAX_PATH, "harness%s.exe",
                  sizeof(void *) == 8 ? "64" : "32");
        MultiByteToWideChar(CP_UTF8, 0, exename, -1, warg, MAX_PATH);
    }

    hr = gda_clr_run(asm_path, warg, &ret);
    printf("clr hr=0x%08lX ret=%lu\n", (unsigned long)hr, (unsigned long)ret);
    if (FAILED(hr)) return 1;

    for (i = 0; i < 50 && !s_panelHwndVal; i++) Sleep(100);
    Sleep(500);

    printf("visible before press: %d\n", panel_window_visible());
    tap_f1();
    for (i = 0; i < 20; i++) { Sleep(100); if (panel_window_visible()) break; }
    printf("visible after 1st press: %d\n", panel_window_visible());

    Sleep(500);
    tap_f1();
    for (i = 0; i < 15; i++) {
        Sleep(100);
        printf("  +%dms vis=%d\n", (i + 1) * 100, panel_window_visible());
    }
    return 0;
}
