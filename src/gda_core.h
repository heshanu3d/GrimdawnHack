/* gda_core.h — shared business-logic API for the two UI flavors.
 *
 * gda_core.c holds every game-facing feature (teleport / cheats / autoloot /
 * DPS meters / coords / settings / hotkeys / game-thread pump).  Each DLL
 * flavor links exactly one UI implementation against it:
 *   gda.win.*.dll   -> gda_ui_win.c   (external Win32 windows)
 *   gda.imgui.*.dll -> gda_ui_imgui.cpp + gda_imgui_overlay.cpp (in-game)
 */
#ifndef GDA_CORE_H
#define GDA_CORE_H

#include <windows.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ---------------- logging / config ---------------- */
void log_msg(const char *msg);
void log_hex(const char *label, DWORD_PTR val);

/* ---------------- coords ---------------- */
typedef struct { char name[96]; wchar_t wname[96]; float x, y, z;
                 char cat[64]; wchar_t wcat[64]; char flag[16]; } Coord;

extern Coord  g_coords[1024];
extern int    g_ncoords, g_cur, g_ncats;
extern char   g_catsA[64][64];
extern wchar_t g_catsW[64][64];
extern char   g_refreshCat[64];        /* category to reselect after refresh */

void load_coords(void);
void save_coords(void);

/* append a position under cat_utf8 (NULL = auto: current map / 自定义).
 * The entry is INSERTED right after the category's last entry so numbering
 * inside the category stays continuous (later entries shift down, their
 * displayed indices renumber automatically). On success returns 1, copies
 * the category actually used and stores the new entry's global index. */
int  gda_append_position(float x, float y, float z, const char *cat_utf8,
                         char *cat_out, int cat_out_sz, int *out_idx);

/* cached world position + area name (refreshed by the game thread) */
int  gda_cached_position(float *x, float *y, float *z);
int  gda_have_pos(void);
int  gda_have_engine_syms(void);
int  gda_area_name(wchar_t *out, int out_count);

/* add-position flow: returns 1 when the position is cached and the caller
 * may append immediately; otherwise the request is queued on the game thread
 * and completes through gda_take_add_completed(). */
int  gda_request_add_pos(void);
int  gda_take_add_completed(float *x, float *y, float *z);

/* teleport target executed safely on the game thread */
void gda_teleport_async(int global_idx);

/* ---------------- settings ---------------- */
void settings_save(void);
void settings_load(void);

/* ---------------- actions / hotkeys ---------------- */
#define HK_CTRL  1
#define HK_ALT   2
#define HK_SHIFT 4

enum { A_PANEL, A_TP_CUR, A_TP_NEXT, A_TP_PREV, A_TP_P10,
       A_SPEED, A_GOD, A_CD, A_CRAFT, A_ADDPOS, A_DPS, N_ACT };

typedef struct { int vk, mod; } HK;
extern HK g_hk[N_ACT];
extern const char *g_actName[N_ACT];
extern const char *g_actKey[N_ACT];

void gda_hk_disp(int action, char *out, int cbOut);
int  gda_hk_down(int action);          /* edge detection left to the caller */

/* hotkey capture (settings UI) */
int  gda_capture_action(void);         /* -1 or the action being rebound */
void gda_begin_capture(int action);

/* per-tick hotkey pump: handles capture mode first, then the action hotkeys
 * (latched to the game thread when available, direct fallback otherwise).
 * UI window toggles (A_PANEL / A_DPS) are NOT handled here — each flavor
 * checks them itself with gda_hk_down(). */
void gda_poll_hotkeys(void);

/* ---------------- cheat / feature state ---------------- */
extern volatile long g_speedOn, g_godOn, g_cdOn, g_craftOn, g_tpBeepOn;
extern float g_speedMult;

/* latch a cheat action for game-thread execution (A_GOD/A_CD/A_CRAFT/...) */
void gda_latch(int action);
void gda_set_tp_beep(int on);
void gda_set_speed_mult(float mult);

/* ---------------- automatic pickup ---------------- */
#define GDA_LOOT_N 8
int  gda_loot_flag(int i);
void gda_set_loot_flag(int i, int on);  /* logs + persists */
int  gda_loot_ready(void);              /* vtables patched */

/* imgui flavor: forward clicks to the game even while the UI captures them */
int  gda_imgui_click_through(void);
void gda_set_imgui_click_through(int on);

/* imgui flavor: forward clicks to the game even while the UI captures them */
int  gda_imgui_click_through(void);
void gda_set_imgui_click_through(int on);

/* ---------------- DPS monitor ---------------- */
#define GDA_DPS_METERS 4

typedef struct {
    int phase;                          /* 0 direct, 1 dot */
    unsigned type;
    float dps, best_dps;
    double total;
} GdaDpsRow;

typedef struct {
    GdaDpsRow rows[128];                /* pre-sorted by total desc */
    int row_count;
    float total_dps, best_total_dps;
    double total_damage;
    DWORD active_span_ms;
    unsigned event_count;
} GdaDpsMeterView;

int  gda_dps_snapshot(GdaDpsMeterView out[GDA_DPS_METERS]);
const wchar_t *gda_dps_row_wname(int phase, unsigned type);
const wchar_t *gda_dps_meter_wname(int meter);
int  gda_dps_hooks_ok(void);
void gda_dps_set_active(int on);        /* enable hooks while window visible */
void gda_dps_reset(void);
int  gda_dps_mitigated(void);
void gda_dps_set_mitigated(int on);
int  gda_dps_true_env(void);
void gda_dps_set_true_env(int on);
int  gda_dps_identity_ok(void);

/* ---------------- game window helpers ---------------- */
HWND gda_game_hwnd(void);               /* find + return the game main window */
void gda_focus_game(void);

/* ---------------- callbacks implemented by each UI flavor ---------------- */
void ui_init(HINSTANCE hInst);          /* called by the worker thread */
void ui_update_status(void);            /* status/label text changed */
void ui_sync_state(void);               /* cheat toggles changed */
void ui_on_hotkeys_changed(void);       /* hotkey table changed */
void ui_on_coords_changed(void);        /* coords table reloaded */
int  ui_owns_window(HWND h);            /* exclude UI windows from game-hwnd detection */

#ifdef __cplusplus
}
#endif

#endif /* GDA_CORE_H */
