/* gda-x86 — 32-bit reimplementation of GDAssistant.MFCDLL.dll for Grim Dawn x86.
 *
 * Phase 4: tabbed UI (teleport / settings), configurable hotkeys w/ modifiers,
 *          per-category teleport tabs (dynamically built), speed-multiplier fix.
 *
 * Default hotkeys (all rebindable on the settings tab, combos supported):
 *   F9  panel    F5 tp-current   F6 tp-next   F7 tp-prev   F8 tp-+10
 *   F10 speed(xmult)   F11 god   F12 no-cooldown
 *
 * Cheat implementation map (all x86-decorated, resolved by GetProcAddress):
 *   teleport : GameEngine::InitiatePlayerTeleport(int,int,int,TeleportEffect,bool)
 *   god      : Character::SetGod(bool)
 *   speed    : Player::CapRunSpeed(float,float) — MinHook detour:
 *              original result * multiplier (bypassing the original crashed the
 *              game — the function's return contract must be preserved)
 *   cooldown : Skill::StartCooldown(bool) — no-op while enabled
 *   craft    : ItemArtifactFormula reagent getters -> 0 (requirement zero),
 *              GetMaximumCraftable -> 999999, GetCreationCost -> 0
 *
 * Build: ../build.sh (llvm-mingw i686 + bundled MinHook).
 * Inject: python 工具/inject_gdassistant.py --dll <gda_x86.dll> --launch
 */
#include <windows.h>
#include <commctrl.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "MinHook.h"

#if defined(_M_X64) || defined(__x86_64__)
  #define GD_ARCH_LABEL "gda-x64"
#else
  #define GD_ARCH_LABEL "gda-x86"
#endif
#define LOG_PREFIX "GDA86: "
/* Paths come from gda.cfg next to the DLL when present (key=value lines:
 * log / coords / settings); fall back to these defaults. */
static char CFG_LOG[MAX_PATH] = "\\\\?\\D:\\Game\\grimdawn.Build.24346246\\gda-x86\\gda_x86.log";
static char CFG_INI[MAX_PATH] = "\\\\?\\D:\\Game\\grimdawn.Build.24346246\\gda-x86\\coords.ini";
static char CFG_SET[MAX_PATH] = "\\\\?\\D:\\Game\\grimdawn.Build.24346246\\gda-x86\\settings.ini";
#define LOG_FILE CFG_LOG
#define INI_FILE  CFG_INI
#define SET_FILE  CFG_SET

/* tiny loader: reads gda.cfg beside our module */
static void load_paths_cfg(void) {
    char path[MAX_PATH], buf[2048];
    HMODULE self = NULL;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                       GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       (LPCWSTR)load_paths_cfg, &self);
    if (!self || !GetModuleFileNameW(self, (wchar_t *)path, MAX_PATH)) return;
    /* wide -> ansi path of the dll, then swap the filename for gda.cfg */
    char dir[MAX_PATH];
    GetModuleFileNameA(self, dir, MAX_PATH);
    char *slash = strrchr(dir, '\\');
    if (slash) *(slash + 1) = 0;
    _snprintf(path, MAX_PATH, "%sgda.cfg", dir);
    HANDLE f = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, NULL,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE) return;
    DWORD rd = 0; ReadFile(f, buf, sizeof(buf) - 1, &rd, NULL);
    CloseHandle(f);
    buf[rd] = 0;
    char *line = buf;
    while (line && *line) {
        char *nl = strchr(line, '\n'); if (nl) *nl = 0;
        char *cr = strchr(line, '\r'); if (cr) *cr = 0;
        char *eq = strchr(line, '=');
        if (eq) {
            *eq = 0;
            char *k = line, *v = eq + 1;
            while (*v == ' ') v++;
            if (!strcmp(k, "log"))      strncpy(CFG_LOG, v, MAX_PATH - 1);
            else if (!strcmp(k, "coords")) strncpy(CFG_INI, v, MAX_PATH - 1);
            else if (!strcmp(k, "settings")) strncpy(CFG_SET, v, MAX_PATH - 1);
        }
        line = nl ? nl + 1 : NULL;
    }
}

static CRITICAL_SECTION g_log_cs;

static void log_msg(const char *msg) {
    EnterCriticalSection(&g_log_cs);
    OutputDebugStringA(LOG_PREFIX);
    OutputDebugStringA(msg);
    OutputDebugStringA("\n");
    HANDLE f = CreateFileA(LOG_FILE, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE,
                           NULL, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f != INVALID_HANDLE_VALUE) {
        char line[2048];
        int n = wsprintfA(line, "%s%s\r\n", LOG_PREFIX, msg);
        DWORD wr; WriteFile(f, line, n, &wr, NULL);
        CloseHandle(f);
    }
    LeaveCriticalSection(&g_log_cs);
}
static void log_hex(const char *label, DWORD_PTR val) {
    char buf[128];
    _snprintf(buf, sizeof(buf), "%s = 0x%016llX", label, (unsigned long long)val);
    log_msg(buf);
}

/* ================= game symbols (arch-specific decorations) =================
 * x86 and x64 decorate the same methods differently (thiscall+ptr vs the x64
 * unified convention). Both sets verified against their Game.dll exports. */
#if defined(_M_X64) || defined(__x86_64__)
  #define SYM_gGameEngine      "?gGameEngine@GAME@@3PEAVGameEngine@1@EA"
  #define SYM_GetMainPlayer    "?GetMainPlayer@GameEngine@GAME@@QEBAPEAVPlayer@2@XZ"
  #define SYM_InitiateTeleport "?InitiatePlayerTeleport@GameEngine@GAME@@QEAAXHHHW4TeleportEffect@2@_N@Z"
  #define SYM_SetGod           "?SetGod@Character@GAME@@QEAAX_N@Z"
  #define SYM_CapRunSpeed      "?CapRunSpeed@Player@GAME@@UEBAMM@Z"
  #define SYM_StartCooldown    "?StartCooldown@Skill@GAME@@QEAAX_N@Z"
  #define SYM_ReagentBase      "?GetReagentBaseQuantityForFormula@ItemArtifactFormula@GAME@@QEBAHXZ"
  #define SYM_MaxCraftable     "?GetMaximumCraftable@ItemArtifactFormula@GAME@@UEAA?BHPEBVCharacter@2@@Z"
  #define SYM_CreationCost     "?GetCreationCost@ItemArtifactFormula@GAME@@QEBAIPEBVCharacter@2@@Z"
  #define SYM_ReagentFmt       "?GetReagent%dQuantityForFormula@ItemArtifactFormula@GAME@@QEBAHXZ"
#else
  #define SYM_gGameEngine      "?gGameEngine@GAME@@3PAVGameEngine@1@A"
  #define SYM_GetMainPlayer    "?GetMainPlayer@GameEngine@GAME@@QBEPAVPlayer@2@XZ"
  #define SYM_InitiateTeleport "?InitiatePlayerTeleport@GameEngine@GAME@@QAEXHHHW4TeleportEffect@2@_N@Z"
  #define SYM_SetGod           "?SetGod@Character@GAME@@QAEX_N@Z"
  #define SYM_CapRunSpeed      "?CapRunSpeed@Player@GAME@@UBEMM@Z"
  #define SYM_StartCooldown    "?StartCooldown@Skill@GAME@@QAEX_N@Z"
  #define SYM_ReagentBase      "?GetReagentBaseQuantityForFormula@ItemArtifactFormula@GAME@@QBEHXZ"
  #define SYM_MaxCraftable     "?GetMaximumCraftable@ItemArtifactFormula@GAME@@UAE?BHPBVCharacter@2@@Z"
  #define SYM_CreationCost     "?GetCreationCost@ItemArtifactFormula@GAME@@QBEIPBVCharacter@2@@Z"
  #define SYM_ReagentFmt       "?GetReagent%dQuantityForFormula@ItemArtifactFormula@GAME@@QBEHXZ"
#endif

/* x64 has a single calling convention; x86 Game.dll methods are __thiscall */
#if defined(_M_X64) || defined(__x86_64__)
  #define GD_THISCALL
#else
  #define GD_THISCALL __thiscall
#endif

typedef void     *(GD_THISCALL *FnGetMainPlayer)(void *ge);
typedef void      (GD_THISCALL *FnInitiateTeleport)(void *ge, int x, int y, int z, int effect, int b);
typedef void      (GD_THISCALL *FnSetGod)(void *ch, int god);
typedef float     (GD_THISCALL *FnCapRunSpeed)(void *self, float a, float b);
typedef void      (GD_THISCALL *FnStartCooldown)(void *self, int b);
typedef int       (GD_THISCALL *FnGetQty)(void *self);
typedef unsigned  (GD_THISCALL *FnGetMaxCraft)(void *self, const void *ch);
typedef unsigned  (GD_THISCALL *FnGetCost)(void *self, const void *ch);

static void             **g_pGameEngine = NULL;
static FnGetMainPlayer    g_GetMainPlayer = NULL;
static FnInitiateTeleport g_InitiateTeleport = NULL;
static FnSetGod           g_SetGod = NULL;

/* ================= cheat state ================= */
static volatile long g_speedOn = 0, g_godOn = 0, g_cdOn = 0, g_craftOn = 0;
static volatile long g_speedLogOnce = 0;
static float         g_speedMult = 2.0f;

/* ================= coords ================= */
typedef struct { char name[96]; wchar_t wname[96]; float x, y, z;
                 char cat[64]; wchar_t wcat[64]; char flag[16]; } Coord;
static Coord g_coords[1024];
static int   g_ncoords = 0;
static int   g_cur = 0;
static char  g_refreshCat[64];       /* category to reselect after WM_APP_REFRESH */
#define WM_APP_REFRESH (WM_APP + 1)
/* live position cache: game thread refreshes it every pumped message; the
 * GUI thread reads it directly so "add position" works instantly even while
 * the game is unfocused/paused (it stopped pumping -> the pending-bit path
 * froze until the user clicked back into the game). */
static volatile float g_px, g_py, g_pz;
static volatile long  g_havePos = 0;
static volatile long  g_addFlag = 0;
static char    g_catsA[64][64];
static wchar_t g_catsW[64][64];
static int     g_ncats = 0;

static void load_coords(void) {
    g_ncoords = 0; g_ncats = 0;
    HANDLE f = CreateFileA(INI_FILE, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                           NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE) { log_msg("ini: cannot open"); return; }
    static char buf[1 << 18];
    DWORD rd = 0; ReadFile(f, buf, sizeof(buf) - 1, &rd, NULL);
    CloseHandle(f);
    buf[rd] = 0;
    char *line = buf;
    while (line && *line && g_ncoords < 1024) {
        char *nl = strchr(line, '\n');
        if (nl) *nl = 0;
        char *cr = strchr(line, '\r'); if (cr) *cr = 0;
        if (*line) {
            char *c1 = strchr(line, ',');
            if (c1) {
                float x = 0, y = 0, z = 0;
                char cat[64] = "";
                int nf = sscanf(c1 + 1, "%f,%f,%f,%63[^,\r\n]", &x, &y, &z, cat);
                if (nf >= 3) {
                    size_t nlen = (size_t)(c1 - line); if (nlen >= 95) nlen = 95;
                    memcpy(g_coords[g_ncoords].name, line, nlen);
                    g_coords[g_ncoords].name[nlen] = 0;
                    MultiByteToWideChar(CP_UTF8, 0, g_coords[g_ncoords].name, -1,
                                        g_coords[g_ncoords].wname, 96);
                    g_coords[g_ncoords].x = x; g_coords[g_ncoords].y = y; g_coords[g_ncoords].z = z;
                    char *s = cat; size_t L = strlen(cat);
                    while (L && (s[L-1]==' '||s[L-1]=='\t')) s[--L] = 0;
                    while (*s == ' ' || *s == '\t') s++;
                    if (!*s) s = (char *)"未分类";
                    strncpy(g_coords[g_ncoords].cat, s, 63);
                    g_coords[g_ncoords].cat[63] = 0;
                    int found = -1;
                    for (int i = 0; i < g_ncats; i++)
                        if (strcmp(g_catsA[i], g_coords[g_ncoords].cat) == 0) { found = i; break; }
                    if (found < 0 && g_ncats < 64) {
                        strcpy(g_catsA[g_ncats], g_coords[g_ncoords].cat);
                        MultiByteToWideChar(CP_UTF8, 0, g_catsA[g_ncats], -1, g_catsW[g_ncats], 64);
                        found = g_ncats++;
                    }
                    MultiByteToWideChar(CP_UTF8, 0, g_coords[g_ncoords].cat, -1,
                                        g_coords[g_ncoords].wcat, 64);
                    /* optional 6th column: flag */
                    {
                        const char *c5 = strchr(c1 + 1, 0);   /* helper below re-scans */
                        /* find 5th comma after c1: name,x,y,z,cat,flag */
                        const char *p = c1 + 1;
                        int commas = 0;
                        while (*p && commas < 4) { if (*p == ',') commas++; p++; }
                        /* p now past the 4th comma (end of cat); the flag follows the 5th */
                        const char *f = p;
                        while (*f && *f != ',') f++;
                        if (*f == ',' && f[1]) {
                            int fi = 0;
                            for (const char *q = f + 1; *q && *q != ',' && *q != '\r' && *q != '\n' && fi < 15; q++)
                                g_coords[g_ncoords].flag[fi++] = *q;
                            g_coords[g_ncoords].flag[fi] = 0;
                        }
                        (void)c5;
                    }
                    g_ncoords++;
                }
            }
        }
        line = nl ? nl + 1 : NULL;
    }
    char m[128];
    _snprintf(m, sizeof(m), "ini: loaded %d coords / %d cats", g_ncoords, g_ncats);
    log_msg(m);
}

/* ================= actions / hotkeys ================= */
#define HK_CTRL  1
#define HK_ALT   2
#define HK_SHIFT 4

enum { A_PANEL, A_TP_CUR, A_TP_NEXT, A_TP_PREV, A_TP_P10,
       A_SPEED, A_GOD, A_CD, A_CRAFT, A_ADDPOS, N_ACT };

typedef struct { int vk, mod; } HK;
static HK g_hk[N_ACT];
static const char *g_actName[N_ACT] = {
    "呼出/隐藏面板", "传送到当前坐标", "传送到下一坐标", "传送到上一坐标",
    "传送到+10坐标", "移速解锁(已屏蔽)", "无敌", "免冷却", "制造免材料",
    "添加当前位置到分组"
};
static const char *g_actKey[N_ACT] = {
    "panel", "tp_cur", "tp_next", "tp_prev", "tp_p10",
    "speed", "god", "cd", "craft", "addpos"
};
static const char *g_actDef[N_ACT] = {
    "F1", "", "F2", "", "", "", "", "", "", ""
};

static const struct { int vk; const char *nm; } g_vkSpecials[] = {
    { VK_INSERT, "Insert" }, { VK_DELETE, "Delete" }, { VK_HOME, "Home" },
    { VK_END, "End" }, { VK_PRIOR, "PageUp" }, { VK_NEXT, "PageDown" },
    { VK_SPACE, "Space" }, { VK_TAB, "Tab" }, { VK_BACK, "Backspace" },
    { VK_OEM_3, "`" }, { VK_OEM_MINUS, "-" }, { VK_OEM_PLUS, "=" },
    { 0, NULL }
};

static int vk_from_name(const char *s) {
    if (!s || !*s) return 0;
    if ((s[0] == 'F' || s[0] == 'f') && s[1] >= '0' && s[1] <= '9') {
        int n = atoi(s + 1);
        if (n >= 1 && n <= 24) return VK_F1 + n - 1;
    }
    if (strlen(s) == 1) {
        char c = (char)toupper((unsigned char)s[0]);
        if ((c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z')) return (int)c;
    }
    for (int i = 0; g_vkSpecials[i].nm; i++)
        if (_stricmp(s, g_vkSpecials[i].nm) == 0) return g_vkSpecials[i].vk;
    return 0;
}
static const char *name_from_vk(int vk) {
    static char b[8];
    if (vk >= VK_F1 && vk <= VK_F24) { _snprintf(b, 8, "F%d", vk - VK_F1 + 1); return b; }
    if ((vk >= '0' && vk <= '9') || (vk >= 'A' && vk <= 'Z')) { b[0] = (char)vk; b[1] = 0; return b; }
    for (int i = 0; g_vkSpecials[i].nm; i++)
        if (g_vkSpecials[i].vk == vk) return g_vkSpecials[i].nm;
    return "?";
}
static void hk_disp(int a, char *out, int cbOut) {
    if (!g_hk[a].vk) { _snprintf(out, cbOut, "(未设置)"); return; }
    out[0] = 0;
    if (g_hk[a].mod & HK_CTRL)  strcat(out, "Ctrl+");
    if (g_hk[a].mod & HK_ALT)   strcat(out, "Alt+");
    if (g_hk[a].mod & HK_SHIFT) strcat(out, "Shift+");
    strcat(out, name_from_vk(g_hk[a].vk));
}
static int parse_hotkey(const char *s, HK *out) {   /* "Ctrl+Shift+F9" */
    out->vk = 0; out->mod = 0;
    char tmp[128]; strncpy(tmp, s ? s : "", 127); tmp[127] = 0;
    char *ctx = NULL;
    for (char *tok = strtok_r(tmp, "+", &ctx); tok; tok = strtok_r(NULL, "+", &ctx)) {
        if (_stricmp(tok, "Ctrl") == 0 || _stricmp(tok, "Control") == 0) out->mod |= HK_CTRL;
        else if (_stricmp(tok, "Alt") == 0)   out->mod |= HK_ALT;
        else if (_stricmp(tok, "Shift") == 0) out->mod |= HK_SHIFT;
        else { int v = vk_from_name(tok); if (v) out->vk = v; }
    }
    return out->vk != 0;
}
/* position-reader state (defined in the calibration section below) */
static int g_markN;
static int g_posInd;
static int g_posOff;
static void settings_save(void) {
    HANDLE f = CreateFileA(SET_FILE, GENERIC_WRITE, FILE_SHARE_READ, NULL,
                           CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE) { log_msg("settings: save failed"); return; }
    char buf[1024]; DWORD wr; int n = 0;
    n += _snprintf(buf + n, sizeof(buf) - n, "config=2\r\n");
    for (int i = 0; i < N_ACT; i++) {
        char d[64]; hk_disp(i, d, sizeof(d));
        if (!g_hk[i].vk) d[0] = 0;
        n += _snprintf(buf + n, sizeof(buf) - n, "%s=%s\r\n", g_actKey[i], d);
    }
    n += _snprintf(buf + n, sizeof(buf) - n, "speed_mult=%.2f\r\n", g_speedMult);
    n += _snprintf(buf + n, sizeof(buf) - n, "mark_n=%d\r\n", g_markN);
    n += _snprintf(buf + n, sizeof(buf) - n, "pos_ind=%d\r\n", g_posInd);
    n += _snprintf(buf + n, sizeof(buf) - n, "pos_off=%d\r\n", g_posOff);
    WriteFile(f, buf, n, &wr, NULL);
    CloseHandle(f);
    log_msg("settings: saved");
}
static void settings_load(void) {
    /* defaults first */
    for (int i = 0; i < N_ACT; i++) parse_hotkey(g_actDef[i], &g_hk[i]);
    HANDLE f = CreateFileA(SET_FILE, GENERIC_READ, FILE_SHARE_READ, NULL,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE) { settings_save(); return; }   /* first run */
    static char buf[4096];
    DWORD rd = 0; ReadFile(f, buf, sizeof(buf) - 1, &rd, NULL);
    CloseHandle(f);
    buf[rd] = 0;
    if (!strstr(buf, "config=2")) {
        log_msg("settings: old version - rewriting with new defaults");
        settings_save();
        return;
    }
    char *line = buf;
    while (line && *line) {
        char *nl = strchr(line, '\n'); if (nl) *nl = 0;
        char *cr = strchr(line, '\r'); if (cr) *cr = 0;
        char *eq = strchr(line, '=');
        if (eq) {
            *eq = 0;
            char *k = line, *v = eq + 1;
            if (strcmp(k, "speed_mult") == 0) {
                float m = (float)atof(v);
                if (m >= 1.0f && m <= 20.0f) g_speedMult = m;
            } else if (strcmp(k, "mark_n") == 0) {
                g_markN = atoi(v);
            } else if (strcmp(k, "pos_ind") == 0) {
                g_posInd = atoi(v);
            } else if (strcmp(k, "pos_off") == 0) {
                g_posOff = atoi(v);
            } else {
                for (int i = 0; i < N_ACT; i++)
                    if (strcmp(k, g_actKey[i]) == 0) {
                        if (*v) parse_hotkey(v, &g_hk[i]);
                        else g_hk[i].vk = 0;
                    }
            }
        }
        line = nl ? nl + 1 : NULL;
    }
    log_msg("settings: loaded");
}

/* ================= teleport / god / toggles ================= */
static void sync_checkboxes(void);
static void refresh_hotkey_labels(void);
static volatile long g_vtSpeedPatched;   /* defined in the detours section */

static void *get_player(void) {
    if (!g_pGameEngine || !g_GetMainPlayer) return NULL;
    void *ge = *g_pGameEngine;
    if (!ge) return NULL;
    return g_GetMainPlayer(ge);
}

static void teleport_idx(int idx) {
    if (!g_pGameEngine || !g_InitiateTeleport) { log_msg("teleport: symbols not resolved"); return; }
    void *ge = *g_pGameEngine;
    if (!ge) { log_msg("teleport: GameEngine NULL"); return; }
    if (idx < 0 || idx >= g_ncoords) { log_msg("teleport: bad idx"); return; }
    Coord *c = &g_coords[idx];
    char m[256];
    _snprintf(m, sizeof(m), "teleport -> [%d] %s (%d,%d,%d)", idx, c->name,
              (int)c->x, (int)c->y, (int)c->z);
    log_msg(m);
    Beep(1600, 60);
    g_InitiateTeleport(ge, (int)c->x, (int)c->y, (int)c->z, 0, 0);
    log_msg("teleport: OK");
}

static void apply_god(int on) {
    if (g_godOn == (long)!!on) return;
    if (on) {
        void *pl = get_player();
        if (!pl || !g_SetGod) { log_msg("god: player not ready"); return; }
        g_SetGod(pl, 1);
        g_godOn = 1;
        log_msg("god: ON");
    } else {
        void *pl = get_player();
        if (pl && g_SetGod) g_SetGod(pl, 0);
        g_godOn = 0;
        log_msg("god: OFF");
    }
    sync_checkboxes();
}
static void toggle_speed(void) {
    log_msg("speed: feature shelved for now (unstable on this build)");
    g_speedOn = 0; sync_checkboxes(); }
static void toggle_craft(void) { g_craftOn = !g_craftOn;
    log_msg(g_craftOn ? "craft: ON" : "craft: OFF"); sync_checkboxes(); }
static void toggle_cd(void)    { g_cdOn = !g_cdOn;
    log_msg(g_cdOn ? "cooldown-skip: ON" : "cooldown-skip: OFF"); sync_checkboxes(); }

/* ================= MinHook detours ================= */
static FnStartCooldown  o_StartCooldown = NULL;
static FnGetMaxCraft    o_MaxCraftable = NULL;
static FnGetCost        o_CreationCost = NULL;
static FnGetQty         o_Qty[7];            /* [0]=Base, [1..6]=ReagentN */

#if 0   /* SPEED FEATURE SHELVED (user request): MinHook freeze + vtable attempt still froze; revisit later */
/* ---- speed via VTABLE PATCH (no code modification) ----
 * MinHook-ing CapRunSpeed's code froze the game on movement (the .rne shell
 * appears to integrity-check this hot function's bytes). CapRunSpeed is
 * virtual, so instead we patch the Player vtable SLOT — pure data write —
 * and call the saved original directly. No trampoline, no code patch. */
static FnCapRunSpeed    g_origCapRunSpeed = NULL;
static volatile long    g_vtSpeedPatched = 0;   /* 0=todo 1=done -1=failed */

static float GD_THISCALL hk_CapRunSpeed(void *self, float a, float b) {
    float r = g_origCapRunSpeed ? g_origCapRunSpeed(self, a, b) : 0.0f;
    if (g_speedOn) {
        if (g_speedLogOnce) {
            char m[128];
            _snprintf(m, sizeof(m), "speed: a=%.2f b=%.2f orig=%.2f mult=%.1f", a, b, r, g_speedMult);
            log_msg(m);
            g_speedLogOnce = 0;
        }
        r *= g_speedMult;
    }
    return r;
}

/* call on the game thread once the main player exists */
static void try_patch_speed_vtable(void) {
    if (g_vtSpeedPatched != 0) return;
    void *pl = get_player();
    if (!pl) return;
    HMODULE game = GetModuleHandleW(L"Game.dll");
    if (!game) return;
    void *target = (void *)GetProcAddress(game, SYM_CapRunSpeed);
    if (!target) { log_msg("speed: CapRunSpeed not resolved"); g_vtSpeedPatched = -1; return; }
    void **vt = *(void ***)pl;                    /* Player vtable */
    if (!vt || (DWORD)(DWORD_PTR)vt < 0x10000) { log_msg("speed: bad vtable"); g_vtSpeedPatched = -1; return; }
    for (int k = 0; k < 1024; k++) {
        if (vt[k] == target) {
            DWORD oldp = 0;
            if (VirtualProtect(&vt[k], 4, PAGE_READWRITE, &oldp)) {
                g_origCapRunSpeed = (FnCapRunSpeed)vt[k];
                vt[k] = (void *)hk_CapRunSpeed;
                VirtualProtect(&vt[k], 4, oldp, &oldp);
                g_vtSpeedPatched = 1;
                char m[128];
                _snprintf(m, sizeof(m), "speed: player vtable slot %d patched (data-only)", k);
                log_msg(m);
            } else {
                log_msg("speed: vtable write protect failed");
                g_vtSpeedPatched = -1;
            }
            return;
        }
    }
    log_msg("speed: CapRunSpeed not in player vtable [0..1023]");
    g_vtSpeedPatched = -1;
}
#endif
static void GD_THISCALL hk_StartCooldown(void *self, int b) {
    if (!g_cdOn) o_StartCooldown(self, b);
}
static unsigned GD_THISCALL hk_MaxCraftable(void *self, const void *ch) {
    return g_craftOn ? 999999u : o_MaxCraftable(self, ch);
}
static unsigned GD_THISCALL hk_CreationCost(void *self, const void *ch) {
    return g_craftOn ? 0u : o_CreationCost(self, ch);
}
#define DEF_QTY(n) \
    static int GD_THISCALL hk_Qty##n(void *self) { \
        return g_craftOn ? 0 : o_Qty[n](self); \
    }
DEF_QTY(0) DEF_QTY(1) DEF_QTY(2) DEF_QTY(3) DEF_QTY(4) DEF_QTY(5) DEF_QTY(6)

static int install_hooks(HMODULE game) {
    if (MH_Initialize() != MH_OK) { log_msg("MinHook init failed"); return 0; }
    int ok = 1;
    #define HOOK(sym, detour, pOrig) do { \
        void *t = (void *)GetProcAddress(game, sym); \
        if (!t) { log_msg("hook: missing " sym); ok = 0; break; } \
        if (MH_CreateHook(t, (void *)(detour), (void **)(pOrig)) != MH_OK) { \
            log_msg("hook: create failed " sym); ok = 0; } \
    } while (0)
    /* CapRunSpeed is NOT MinHook-ed: patching its code froze the game
     * (suspected shell integrity check). The speed feature uses a vtable
     * patch instead — see try_patch_speed_vtable(). */
    HOOK(SYM_StartCooldown, hk_StartCooldown, &o_StartCooldown);
    HOOK(SYM_MaxCraftable,  hk_MaxCraftable,  &o_MaxCraftable);
    HOOK(SYM_CreationCost,  hk_CreationCost,  &o_CreationCost);
    HOOK(SYM_ReagentBase,   hk_Qty0,          &o_Qty[0]);
    {
        static const struct { int n; void *hk; FnGetQty *po; } tbl[6] = {
            {1, hk_Qty1, &o_Qty[1]}, {2, hk_Qty2, &o_Qty[2]}, {3, hk_Qty3, &o_Qty[3]},
            {4, hk_Qty4, &o_Qty[4]}, {5, hk_Qty5, &o_Qty[5]}, {6, hk_Qty6, &o_Qty[6]},
        };
        char sym[128];
        for (int i = 0; i < 6; i++) {
            _snprintf(sym, sizeof(sym), SYM_ReagentFmt, tbl[i].n);
            void *t = (void *)GetProcAddress(game, sym);
            if (!t || MH_CreateHook(t, tbl[i].hk, (void **)tbl[i].po) != MH_OK) {
                log_msg("hook: reagent failed"); ok = 0;
            }
        }
    }
    if (MH_EnableHook(MH_ALL_HOOKS) != MH_OK) { log_msg("MinHook enable failed"); return 0; }
    log_msg(ok ? "hooks installed (all)" : "hooks installed (partial)");
    return ok;
}

/* ================= UI ================= */
static HWND g_hwndOverlay = NULL, g_hlabel = NULL;
static HWND g_hwndPanel = NULL;
static HWND g_gameHwnd = NULL;
static wchar_t g_label[256];

/* top-level tabs */
static HWND g_tabMain = NULL;
/* teleport page: two-pane (category list left, coords right) */
static HWND g_lstCat = NULL, g_hList = NULL, g_btnReload = NULL, g_btnTp = NULL;
static HWND g_edName = NULL, g_btnEdit = NULL;   /* rename */
static HWND g_btnDel = NULL;                     /* delete selected */
static int   g_listMap[1024], g_listN = 0;
/* advanced page */
static HWND g_chk[4];                 /* speed god cd craft */
static HWND g_btnAddPos = NULL, g_stAddPos = NULL;
/* settings page */
static HWND g_hkLbl[N_ACT], g_hkTxt[N_ACT], g_hkBtn[N_ACT];
static HWND g_edMult = NULL, g_btnSave = NULL;
static int   g_capAction = -1;        /* hotkey-capture mode */
static int   g_page = 0;              /* 0=teleport 1=advanced 2=settings */

static void update_label(void) {
    if (!g_hlabel) return;
    if (g_ncoords == 0) {
        wcscpy(g_label, L"gda-x86: (no coords)");
    } else {
        Coord *c = &g_coords[g_cur];
        _snwprintf(g_label, 256, L"[%d/%d] %s  F9=面板", g_cur + 1, g_ncoords, c->wname);
    }
    SetWindowTextW(g_hlabel, g_label);
}

static BOOL CALLBACK find_game_hwnd_cb(HWND h, LPARAM lp) {
    (void)lp;
    DWORD pid = 0; GetWindowThreadProcessId(h, &pid);
    if (pid == GetCurrentProcessId() && IsWindowVisible(h)
        && h != g_hwndOverlay && h != g_hwndPanel
        && GetWindow(h, GW_OWNER) == NULL && IsWindowEnabled(h)) {
        g_gameHwnd = h;
        return FALSE;
    }
    return TRUE;
}
static void find_game_hwnd(void) { if (!g_gameHwnd) EnumWindows(find_game_hwnd_cb, 0); }

static void refill_list(int catIdx) {
    if (!g_hList) return;
    SendMessageW(g_hList, LB_RESETCONTENT, 0, 0);
    g_listN = 0;
    wchar_t entry[256];
    for (int i = 0; i < g_ncoords && g_listN < 1024; i++) {
        if (catIdx > 0 && wcscmp(g_coords[i].wcat, g_catsW[catIdx - 1]) != 0) continue;
        _snwprintf(entry, 256, L"[%d] %s  (%.1f, %.1f, %.1f)",
                   i + 1, g_coords[i].wname, g_coords[i].x, g_coords[i].y, g_coords[i].z);
        SendMessageW(g_hList, LB_ADDSTRING, 0, (LPARAM)entry);
        g_listMap[g_listN++] = i;
    }
}

static void rebuild_cat_list(void) {
    if (!g_lstCat) return;
    SendMessageW(g_lstCat, LB_RESETCONTENT, 0, 0);
    wchar_t ent[128];
    _snwprintf(ent, 128, L"全部 (%d)", g_ncoords);
    SendMessageW(g_lstCat, LB_ADDSTRING, 0, (LPARAM)ent);
    for (int i = 0; i < g_ncats; i++) {
        int cnt = 0;
        for (int j = 0; j < g_ncoords; j++)
            if (wcscmp(g_coords[j].wcat, g_catsW[i]) == 0) cnt++;
        _snwprintf(ent, 128, L"%s (%d)", g_catsW[i], cnt);
        SendMessageW(g_lstCat, LB_ADDSTRING, 0, (LPARAM)ent);
    }
    SendMessageW(g_lstCat, LB_SETCURSEL, 0, 0);
    refill_list(0);
}

static void sync_checkboxes(void) {
    long v[4] = { g_speedOn, g_godOn, g_cdOn, g_craftOn };
    for (int i = 0; i < 4; i++)
        if (g_chk[i]) SendMessageW(g_chk[i], BM_SETCHECK, v[i] ? BST_CHECKED : BST_UNCHECKED, 0);
}

static void refresh_hotkey_labels(void) {
    char d[64]; wchar_t w[96];
    for (int i = 0; i < N_ACT; i++) {
        if (!g_hkTxt[i]) continue;
        hk_disp(i, d, sizeof(d));
        if (g_capAction == i) strcat(d, "  <-按新组合键(Esc取消)");
        MultiByteToWideChar(CP_UTF8, 0, d, -1, w, 96);
        SetWindowTextW(g_hkTxt[i], w);
    }
}

static void update_addpos_status(void) {
    if (!g_stAddPos) return;
    wchar_t w[128];
    if (g_posOff >= 0)
        _snwprintf(w, 128, L"\x5750\x6807\x8bfb\x53d6\x5c31\x7eea (\x504f\x79fb 0x%X)", g_posOff);  /* 坐标读取就绪 (偏移 0x%X) */
    else
        wcscpy(w, L"\x9996\x6b21\x4f7f\x7528\x4f1a\x5148\x81ea\x52a8\x6807\x5b9a(\x4f20\x9001\x4e00\x6b21)");  /* 首次使用会先自动标定(传送一次) */
    SetWindowTextW(g_stAddPos, w);
}

static void show_page(int p) {
    g_page = p;
    BOOL tp = (p == 0), adv = (p == 1), st = (p == 2);
    if (g_lstCat)   ShowWindow(g_lstCat,   tp ? SW_SHOW : SW_HIDE);
    if (g_hList)    ShowWindow(g_hList,    tp ? SW_SHOW : SW_HIDE);
    if (g_btnReload)ShowWindow(g_btnReload,tp ? SW_SHOW : SW_HIDE);
    if (g_btnTp)    ShowWindow(g_btnTp,    tp ? SW_SHOW : SW_HIDE);
    for (int i = 0; i < 4; i++) if (g_chk[i]) ShowWindow(g_chk[i], adv ? SW_SHOW : SW_HIDE);
    if (g_btnAddPos)ShowWindow(g_btnAddPos,tp ? SW_SHOW : SW_HIDE);
    if (g_stAddPos) ShowWindow(g_stAddPos, tp ? SW_SHOW : SW_HIDE);
    if (g_btnDel)  ShowWindow(g_btnDel,  tp ? SW_SHOW : SW_HIDE);
    if (g_edName)  ShowWindow(g_edName,  tp ? SW_SHOW : SW_HIDE);
    if (g_btnEdit) ShowWindow(g_btnEdit, tp ? SW_SHOW : SW_HIDE);
    for (int i = 0; i < N_ACT; i++) {
        if (g_hkLbl[i]) ShowWindow(g_hkLbl[i], st ? SW_SHOW : SW_HIDE);
        if (g_hkTxt[i]) ShowWindow(g_hkTxt[i], st ? SW_SHOW : SW_HIDE);
        if (g_hkBtn[i]) ShowWindow(g_hkBtn[i], st ? SW_SHOW : SW_HIDE);
    }
    if (g_edMult)   ShowWindow(g_edMult,   st ? SW_SHOW : SW_HIDE);
    if (g_btnSave)  ShowWindow(g_btnSave,  st ? SW_SHOW : SW_HIDE);
    InvalidateRect(g_hwndPanel, NULL, TRUE);
}

static void show_panel(int show) {
    if (!g_hwndPanel) return;
    if (show) {
        find_game_hwnd();
        sync_checkboxes();
        refresh_hotkey_labels();
        ShowWindow(g_hwndPanel, SW_SHOW);
        SetWindowPos(g_hwndPanel, HWND_TOPMOST, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_SHOWWINDOW);
    } else {
        ShowWindow(g_hwndPanel, SW_HIDE);
        find_game_hwnd();
        if (g_gameHwnd) SetForegroundWindow(g_gameHwnd);
    }
}
static void toggle_panel(void) { if (g_hwndPanel) show_panel(!IsWindowVisible(g_hwndPanel)); }

/* ================= current-position reader (runtime-calibrated) =================
 * GetFootCoords returns a 12-byte struct by value (hidden-pointer ABI, and
 * on-disk bytes are shell-faked) - too risky to call blind. Instead we
 * CALIBRATE at runtime: teleport to a known coord, then scan the player object
 * for the float triple matching that destination. The offset persists in
 * settings.ini; afterwards reading position is a plain memory read. */
static int g_posInd = -1;            /* 0: player+off, 1: *(player+4)+off */
static int g_posOff = -1;
static int g_markN = 0;              /* mark counter for auto names */
static volatile long g_calState = 0; /* 1 = counting game-thread ticks */
static int   g_calTicks = 0;
static float g_calX, g_calY, g_calZ;

static void update_addpos_status(void);

static void cal_finish(void) {
    g_calState = 0;
    void *pl = get_player();
    if (!pl) { log_msg("addpos: calibration failed (no player)"); return; }
    BYTE *bases[2]; int nb = 0;
    bases[nb++] = (BYTE *)pl;
    void *p4 = *(void **)((BYTE *)pl + 4);
    if (p4 && (DWORD)(DWORD_PTR)p4 > 0x10000 && !IsBadReadPtr(p4, 512))
        bases[nb++] = (BYTE *)p4;
    for (int b = 0; b < nb; b++) {
        for (int off = 0; off + 12 <= 512; off += 4) {
            float x = *(float *)(bases[b] + off);
            float y = *(float *)(bases[b] + off + 4);
            float z = *(float *)(bases[b] + off + 8);
            float dx = x - g_calX; if (dx < 0) dx = -dx;
            float dy = y - g_calY; if (dy < 0) dy = -dy;
            float dz = z - g_calZ; if (dz < 0) dz = -dz;
            if (dx < 1.5f && dy < 1.5f && dz < 1.5f) {
                g_posInd = b; g_posOff = off;
                char m[128];
                _snprintf(m, sizeof(m), "addpos: calibrated ind=%d off=0x%X", b, off);
                log_msg(m);
                settings_save();
                update_addpos_status();
                log_msg("addpos: calibration done - move to the spot you want, press add AGAIN");
                Beep(1800, 60);
                return;
            }
        }
    }
    log_msg("addpos: no float triple matched the teleport destination");
}

static int read_pos(float *ox, float *oy, float *oz) {
    void *pl = get_player();
    if (!pl || g_posOff < 0) return 0;
    BYTE *base = (BYTE *)pl;
    if (g_posInd == 1) {
        base = *(BYTE **)(base + 4);
        if (!base) return 0;
    }
    *ox = *(float *)(base + g_posOff);
    *oy = *(float *)(base + g_posOff + 4);
    *oz = *(float *)(base + g_posOff + 8);
    return 1;
}

/* appends current position to coords.ini under the selected category */
static void add_current_pos(void) {
    if (g_posOff < 0) {
        if (g_ncoords == 0) { log_msg("addpos: no coords loaded"); return; }
        Coord *c = &g_coords[g_cur];
        g_calX = c->x; g_calY = c->y; g_calZ = c->z;
        g_calTicks = 40;
        g_calState = 1;
        log_msg("addpos: first use - calibrating (this teleports you once); afterwards move back and press again");
        Beep(1000, 60);
        teleport_idx(g_cur);
        return;
    }
    float x, y, z;
    if (!read_pos(&x, &y, &z)) { log_msg("addpos: player not ready"); return; }
    /* cache + ask the GUI thread (which owns the controls) to do the append */
    g_px = x; g_py = y; g_pz = z; g_havePos = 1; g_addFlag = 1;
    if (g_hwndPanel) PostMessageW(g_hwndPanel, WM_APP_REFRESH, 0, 0);
}

/* derive a default name like the original GDAssistant: nearest known coord's
 * map prefix (text before the full-width paren) + '-'. e.g. standing near
 * "恶魔十字（仓库）" gives "恶魔十字-". No Game.dll calls (the x64-only
 * localization symbols are not exported in the x86 build). */
static void default_name_for(float x, float y, float z, char *out, int cbOut) {
    float best = 3.4e38f; int bi = -1;
    for (int i = 0; i < g_ncoords; i++) {
        float dx = g_coords[i].x - x, dy = g_coords[i].y - y, dz = g_coords[i].z - z;
        float d = dx * dx + dy * dy + dz * dz;
        if (d < best) { best = d; bi = i; }
    }
    out[0] = 0;
    if (bi >= 0) {
        /* copy up to the full-width '(' (UTF-8 EF BC 88) or plain '(' */
        const char *src = g_coords[bi].name;
        int n = 0;
        while (src[n] && src[n] != '(' && n < 90) {
            if ((unsigned char)src[n] == 0xEF && (unsigned char)src[n+1] == 0xBC
                && (unsigned char)src[n+2] == 0x88)
                break;
            n++;
        }
        if (n > 0 && n < cbOut - 2) {
            memcpy(out, src, n);
            out[n] = '-'; out[n + 1] = 0;
            return;
        }
    }
    _snprintf(out, cbOut, "\xe6\xa0\x87\xe8\xae\xb0-%d", ++g_markN);  /* 标记-N fallback */
}

/* runs on OUR gui thread: append a position and refresh everything in place */
static void append_pos_ui(float x, float y, float z) {
    int sel = g_lstCat ? (int)SendMessageW(g_lstCat, LB_GETCURSEL, 0, 0) : 0;
    char cat[64];
    if (sel > 0 && sel <= g_ncats) strcpy(cat, g_catsA[sel - 1]);
    else strcpy(cat, "\xe8\x87\xaa\xe5\xae\x9a\xe4\xb9\x89");   /* 自定义 */
    char name[96];
    default_name_for(x, y, z, name, sizeof(name));
    char line[256];
    _snprintf(line, sizeof(line), "%s,%.2f,%.2f,%.2f,%s,0,\r\n", name, x, y, z, cat);
    HANDLE f = CreateFileA(INI_FILE, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE,
                           NULL, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE) { log_msg("addpos: ini append failed"); return; }
    DWORD wr; WriteFile(f, line, (DWORD)strlen(line), &wr, NULL);
    CloseHandle(f);
    char m[192];
    _snprintf(m, sizeof(m), "addpos: %s (%.1f,%.1f,%.1f) -> [%s]", name, x, y, z, cat);
    log_msg(m);
    settings_save();
    load_coords();
    rebuild_cat_list();
    int ci = 0;
    for (int i = 0; i < g_ncats; i++)
        if (strcmp(g_catsA[i], cat) == 0) { ci = i + 1; break; }
    SendMessageW(g_lstCat, LB_SETCURSEL, ci, 0);
    refill_list(ci);
    if (g_hList && g_listN > 0)
        SendMessageW(g_hList, LB_SETCURSEL, g_listN - 1, 0);
    update_label();
    Beep(1400, 60);
}

/* rewrite coords.ini from the in-memory table (persist renames) */
static void save_coords(void) {
    HANDLE f = CreateFileA(INI_FILE, GENERIC_WRITE, FILE_SHARE_READ, NULL,
                           CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE) { log_msg("coords: rewrite failed"); return; }
    char line[512]; DWORD wr;
    for (int i = 0; i < g_ncoords; i++) {
        Coord *c = &g_coords[i];
        int n = _snprintf(line, sizeof(line), "%s,%.2f,%.2f,%.2f,%s,%s,\r\n",
                          c->name, c->x, c->y, c->z, c->cat, c->flag);
        if (n > 0) WriteFile(f, line, n, &wr, NULL);
    }
    CloseHandle(f);
    log_msg("coords: rewritten");
}

/* ================= game-thread execution (WH_GETMESSAGE hook) =================
 * All Game.dll calls (GetMainPlayer / teleport / SetGod) must run on the game's
 * main thread: calling them from our worker/GUI thread races with engine
 * rebuilds during world/area loading and crashes the game probabilistically.
 * The timer/panel only LATCH action bits; this hook — installed on the game's
 * message thread, exactly like the original GDAssistant — drains and executes
 * them safely. */
static HHOOK g_gameHook = NULL;
static volatile long g_pending = 0;
static volatile long g_hookReady = 0;   /* 1 once the game-thread hook is live */
static volatile long g_selIdx = -1;     /* panel-selected teleport target */
static int g_logged_ready = 0;

#define PBIT(act) (1L << (act))
#define P_SEL     (1L << N_ACT)

static void exec_actions(long bits) {
    if (!g_pGameEngine) return;
    void *ge = *g_pGameEngine;
    if (!ge) return;
    void *player = g_GetMainPlayer ? g_GetMainPlayer(ge) : NULL;
    if (!player) return;                       /* not in-game: drop pending */
    if (!g_logged_ready) {
        log_msg("READY (executing on game thread)");
        g_logged_ready = 1;
        update_label();
    }
    if (bits & PBIT(A_SPEED)) toggle_speed();
    if (bits & PBIT(A_GOD))   apply_god(!g_godOn);
    if (bits & PBIT(A_CD))    toggle_cd();
    if (bits & PBIT(A_CRAFT)) toggle_craft();
    if (bits & PBIT(A_ADDPOS)) add_current_pos();
    if (g_ncoords > 0) {
        if (bits & PBIT(A_TP_CUR))  teleport_idx(g_cur);
        if (bits & PBIT(A_TP_NEXT)) { g_cur = (g_cur + 1) % g_ncoords; update_label(); teleport_idx(g_cur); }
        if (bits & PBIT(A_TP_PREV)) { g_cur = (g_cur - 1 + g_ncoords) % g_ncoords; update_label(); teleport_idx(g_cur); }
        if (bits & PBIT(A_TP_P10))  { g_cur = (g_cur + 10) % g_ncoords; update_label(); teleport_idx(g_cur); }
    }
    if ((bits & P_SEL) && g_selIdx >= 0 && g_selIdx < g_ncoords) {
        g_cur = (int)g_selIdx;
        update_label();
        teleport_idx(g_cur);
    }
}

static LRESULT CALLBACK game_msg_proc(int code, WPARAM w, LPARAM l) {
    if (code >= 0) {
        if (g_calState == 1 && --g_calTicks <= 0) cal_finish();
        if (g_posOff >= 0 && !g_calState) {
            float x, y, z;
            if (read_pos(&x, &y, &z)) { g_px = x; g_py = y; g_pz = z; g_havePos = 1; }
        }
        long bits = InterlockedExchange(&g_pending, 0);
        if (bits || !g_logged_ready) exec_actions(bits);
    }
    return CallNextHookEx(g_gameHook, code, w, l);
}

static void teleport_selected(void) {
    int sel = (int)SendMessageW(g_hList, LB_GETCURSEL, 0, 0);
    if (sel == LB_ERR || sel >= g_listN) return;
    g_selIdx = g_listMap[sel];                 /* executed on the game thread */
    InterlockedOr(&g_pending, P_SEL);
}

static void save_mult_from_edit(void) {
    if (!g_edMult) return;
    char t[32]; GetWindowTextA(g_edMult, t, sizeof(t));
    float m = (float)atof(t);
    if (m >= 1.0f && m <= 20.0f) g_speedMult = m;
    else { _snprintf(t, sizeof(t), "%.2f", g_speedMult); SetWindowTextA(g_edMult, t); }
}

static LRESULT CALLBACK PanelProc(HWND h, UINT msg, WPARAM w, LPARAM l) {
    if (msg == WM_APP_REFRESH) {
        if (g_addFlag) { g_addFlag = 0; append_pos_ui(g_px, g_py, g_pz); return 0; }
        /* plain refresh: reload + reselect */
        load_coords();
        rebuild_cat_list();
        int ci = 0;
        for (int i = 0; i < g_ncats; i++)
            if (strcmp(g_catsA[i], g_refreshCat) == 0) { ci = i + 1; break; }
        SendMessageW(g_lstCat, LB_SETCURSEL, ci, 0);
        refill_list(ci);
        if (g_hList && g_listN > 0)
            SendMessageW(g_hList, LB_SETCURSEL, g_listN - 1, 0);
        update_label();
        return 0;
    }
    if (msg == WM_NOTIFY) {
        NMHDR *nm = (NMHDR *)l;
        if (nm->hwndFrom == g_tabMain && nm->code == TCN_SELCHANGE) {
            int sel = (int)SendMessageW(g_tabMain, TCM_GETCURSEL, 0, 0);
            show_page(sel);
            return 0;
        }

    }
    switch (msg) {
    case WM_COMMAND:
        if (HIWORD(w) == BN_CLICKED) {
            HWND ctl = (HWND)l;
            /* cheat toggles latch pending bits; execution happens on the game thread */
            if (ctl == g_chk[0]) { InterlockedOr(&g_pending, PBIT(A_SPEED)); return 0; }
            if (ctl == g_chk[1]) { InterlockedOr(&g_pending, PBIT(A_GOD));   return 0; }
            if (ctl == g_chk[2]) { InterlockedOr(&g_pending, PBIT(A_CD));    return 0; }
            if (ctl == g_chk[3]) { InterlockedOr(&g_pending, PBIT(A_CRAFT)); return 0; }
            if (ctl == g_btnTp)  { teleport_selected(); show_panel(0); return 0; }
            if (ctl == g_btnReload) {
                load_coords();
                rebuild_cat_list();
                update_label();
                return 0;
            }
            if (ctl == g_btnAddPos) {
                if (g_posOff >= 0 && g_havePos) append_pos_ui(g_px, g_py, g_pz);
                else InterlockedOr(&g_pending, PBIT(A_ADDPOS));  /* calibrate via game thread */
                return 0;
            }
            if (ctl == g_btnEdit) {
                int sel = g_hList ? (int)SendMessageW(g_hList, LB_GETCURSEL, 0, 0) : LB_ERR;
                if (sel == LB_ERR || sel >= g_listN) return 0;   /* nothing selected */
                int gi = g_listMap[sel];
                wchar_t wnew[96];
                if (!g_edName || GetWindowTextW(g_edName, wnew, 96) <= 0) return 0;
                char utf8[96];
                WideCharToMultiByte(CP_UTF8, 0, wnew, -1, utf8, 96, NULL, NULL);
                strncpy(g_coords[gi].name, utf8, 95);
                g_coords[gi].name[95] = 0;
                MultiByteToWideChar(CP_UTF8, 0, utf8, -1, g_coords[gi].wname, 96);
                save_coords();                    /* persist to coords.ini */
                refill_list(g_lstCat ? (int)SendMessageW(g_lstCat, LB_GETCURSEL, 0, 0) : 0);
                SendMessageW(g_hList, LB_SETCURSEL, sel, 0);
                if (g_cur == gi) update_label();
                Beep(1500, 40);
                return 0;
            }
            if (ctl == g_btnDel) {
                int sel = g_hList ? (int)SendMessageW(g_hList, LB_GETCURSEL, 0, 0) : LB_ERR;
                if (sel == LB_ERR || sel >= g_listN) return 0;   /* nothing selected */
                int gi = g_listMap[sel];
                char m[160];
                _snprintf(m, sizeof(m), "del: [%d] %s", gi, g_coords[gi].name);
                log_msg(m);
                for (int i = gi; i < g_ncoords - 1; i++) g_coords[i] = g_coords[i + 1];
                g_ncoords--;
                if (g_cur >= g_ncoords && g_ncoords > 0) g_cur = 0;
                save_coords();                 /* rewrite coords.ini */
                refill_list(g_lstCat ? (int)SendMessageW(g_lstCat, LB_GETCURSEL, 0, 0) : 0);
                int nn = SendMessageW(g_hList, LB_GETCOUNT, 0, 0);
                SendMessageW(g_hList, LB_SETCURSEL, sel < nn ? sel : nn - 1, 0);
                update_label();
                Beep(700, 50);
                return 0;
            }
            if (ctl == g_btnSave) {
                save_mult_from_edit();
                settings_save();
                refresh_hotkey_labels();
                return 0;
            }
            for (int i = 0; i < N_ACT; i++)
                if (ctl == g_hkBtn[i]) { g_capAction = i; refresh_hotkey_labels(); return 0; }
        }
        if (HIWORD(w) == LBN_SELCHANGE && (HWND)l == g_lstCat) {
            int sel = (int)SendMessageW(g_lstCat, LB_GETCURSEL, 0, 0);
            if (sel != LB_ERR) refill_list(sel);
            return 0;
        }
        if (HIWORD(w) == LBN_SELCHANGE && (HWND)l == g_hList) {
            int sel = (int)SendMessageW(g_hList, LB_GETCURSEL, 0, 0);
            if (sel != LB_ERR && sel < g_listN && g_edName)
                SetWindowTextW(g_edName, g_coords[g_listMap[sel]].wname);  /* sync name */
            return 0;
        }
        if (HIWORD(w) == LBN_DBLCLK && (HWND)l == g_hList) {
            teleport_selected();
            show_panel(0);
            return 0;
        }
        break;
    case WM_CLOSE: show_panel(0); return 0;
    }
    return DefWindowProcW(h, msg, w, l);
}

static void poll(void);

static LRESULT CALLBACK OverlayProc(HWND h, UINT msg, WPARAM w, LPARAM l) {
    switch (msg) {
    case WM_TIMER: poll(); return 0;
    case WM_DESTROY: PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(h, msg, w, l);
}

/* ================= hotkey polling ================= */
static int hk_down(const HK *h) {
    if (!h->vk) return 0;
    if ((h->mod & HK_CTRL)  && !(GetAsyncKeyState(VK_CONTROL) & 0x8000)) return 0;
    if ((h->mod & HK_ALT)   && !(GetAsyncKeyState(VK_MENU)    & 0x8000)) return 0;
    if ((h->mod & HK_SHIFT) && !(GetAsyncKeyState(VK_SHIFT)   & 0x8000)) return 0;
    return (GetAsyncKeyState(h->vk) & 0x8000) != 0;
}

static int vk_is_modifier(int vk) {
    return vk == VK_CONTROL || vk == VK_MENU || vk == VK_SHIFT;
}

/* capture-mode: wait for a non-modifier key; Esc cancels */
static void poll_capture(void) {
    if (GetAsyncKeyState(VK_ESCAPE) & 0x8000) {
        g_capAction = -1; refresh_hotkey_labels(); return;
    }
    int mod = 0;
    if (GetAsyncKeyState(VK_CONTROL) & 0x8000) mod |= HK_CTRL;
    if (GetAsyncKeyState(VK_MENU)    & 0x8000) mod |= HK_ALT;
    if (GetAsyncKeyState(VK_SHIFT)   & 0x8000) mod |= HK_SHIFT;
    for (int vk = 8; vk < 256; vk++) {
        if (vk_is_modifier(vk)) continue;
        if (GetAsyncKeyState(vk) & 0x8000) {
            g_hk[g_capAction].vk = vk;
            g_hk[g_capAction].mod = mod;
            g_capAction = -1;
            settings_save();
            refresh_hotkey_labels();
            return;
        }
    }
}

static void poll(void) {
    /* hotkey capture has priority */
    if (g_capAction >= 0) { poll_capture(); return; }

    /* panel toggle (edge) — pure UI, safe on this thread */
    {
        static int prev = 0;
        int now = hk_down(&g_hk[A_PANEL]);
        if (now && !prev && g_hwndPanel) toggle_panel();
        prev = now;
    }

    /* edge-checked action detection; execution is deferred to the game thread
     * (WH_GETMESSAGE hook) when available, otherwise runs here as fallback */
    #define DO_EDGE(act, stmt) do { \
        static int prev_ = 0; \
        int now_ = hk_down(&g_hk[act]); \
        if (now_ && !prev_) { stmt; } \
        prev_ = now_; \
    } while (0)
    if (g_hookReady) {
        DO_EDGE(A_SPEED, InterlockedOr(&g_pending, PBIT(A_SPEED)));
        DO_EDGE(A_GOD,   InterlockedOr(&g_pending, PBIT(A_GOD)));
        DO_EDGE(A_CD,    InterlockedOr(&g_pending, PBIT(A_CD)));
        DO_EDGE(A_CRAFT, InterlockedOr(&g_pending, PBIT(A_CRAFT)));
        DO_EDGE(A_TP_CUR,  InterlockedOr(&g_pending, PBIT(A_TP_CUR)));
        DO_EDGE(A_TP_NEXT, InterlockedOr(&g_pending, PBIT(A_TP_NEXT)));
        DO_EDGE(A_TP_PREV, InterlockedOr(&g_pending, PBIT(A_TP_PREV)));
        DO_EDGE(A_TP_P10,  InterlockedOr(&g_pending, PBIT(A_TP_P10)));
        return;
    }
    /* fallback: no game-thread hook — direct execution (racy, last resort) */
    if (!g_pGameEngine) return;
    void *ge = *g_pGameEngine;
    if (!ge) return;
    void *player = g_GetMainPlayer ? g_GetMainPlayer(ge) : NULL;
    if (!player) return;
    if (!g_logged_ready) {
        log_msg("READY (fallback direct mode)");
        g_logged_ready = 1;
        update_label();
    }
    DO_EDGE(A_SPEED, toggle_speed());
    DO_EDGE(A_GOD,   apply_god(!g_godOn));
    DO_EDGE(A_CD,    toggle_cd());
    DO_EDGE(A_CRAFT, toggle_craft());
    if (g_ncoords > 0) {
        DO_EDGE(A_TP_CUR,  teleport_idx(g_cur));
        DO_EDGE(A_TP_NEXT, (g_cur = (g_cur + 1) % g_ncoords, update_label(), teleport_idx(g_cur)));
        DO_EDGE(A_TP_PREV, (g_cur = (g_cur - 1 + g_ncoords) % g_ncoords, update_label(), teleport_idx(g_cur)));
        DO_EDGE(A_TP_P10,  (g_cur = (g_cur + 10) % g_ncoords, update_label(), teleport_idx(g_cur)));
    }
    #undef DO_EDGE
}

static void create_ui(HINSTANCE hInst) {
    /* small overlay strip */
    WNDCLASSW wo; memset(&wo, 0, sizeof(wo));
    wo.lpfnWndProc = OverlayProc; wo.hInstance = hInst;
    wo.lpszClassName = L"GDA86Overlay"; wo.hbrBackground = (HBRUSH)(COLOR_INFOBK + 1);
    RegisterClassW(&wo);
    g_hwndOverlay = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
                                    wo.lpszClassName, L"gda86", WS_POPUP | WS_VISIBLE,
                                    8, 8, 400, 30, NULL, NULL, hInst, NULL);
    if (g_hwndOverlay) {
        g_hlabel = CreateWindowExW(0, L"STATIC", L"gda-x86: loading...",
                                   WS_CHILD | WS_VISIBLE | SS_LEFT,
                                   6, 5, 388, 20, g_hwndOverlay, NULL, hInst, NULL);
        if (g_hlabel) {
            HFONT hf = (HFONT)GetStockObject(DEFAULT_GUI_FONT);
            if (hf) SendMessageW(g_hlabel, WM_SETFONT, (WPARAM)hf, 0);
        }
        SetTimer(g_hwndOverlay, 1, 50, NULL);
    }

    /* main panel with tabs */
    WNDCLASSW wp; memset(&wp, 0, sizeof(wp));
    wp.lpfnWndProc = PanelProc; wp.hInstance = hInst;
    wp.lpszClassName = L"GDA86Panel"; wp.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
    RegisterClassW(&wp);
    g_hwndPanel = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW,
                                  wp.lpszClassName, L"gda-x86 控制台",
                                  WS_POPUP | WS_CAPTION | WS_SYSMENU,
                                  60, 60, 720, 620, NULL, NULL, hInst, NULL);
    if (!g_hwndPanel) { log_msg("panel create FAILED"); return; }
    HFONT hf = (HFONT)GetStockObject(DEFAULT_GUI_FONT);
    #define FONT(c) if (hf) SendMessageW(c, WM_SETFONT, (WPARAM)hf, 0)

    /* top-level tabs: teleport / settings */
    g_tabMain = CreateWindowExW(0, WC_TABCONTROLW, NULL,
                                WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS,
                                4, 4, 700, 576, g_hwndPanel, (HMENU)(INT_PTR)30, hInst, NULL);
    FONT(g_tabMain);
    {
        TCITEMW ti; memset(&ti, 0, sizeof(ti));
        ti.mask = TCIF_TEXT;
        wchar_t t1[] = L"传送点", t2[] = L"高级功能", t3[] = L"设置";
        ti.pszText = t1; SendMessageW(g_tabMain, TCM_INSERTITEMW, 0, (LPARAM)&ti);
        ti.pszText = t2; SendMessageW(g_tabMain, TCM_INSERTITEMW, 1, (LPARAM)&ti);
        ti.pszText = t3; SendMessageW(g_tabMain, TCM_INSERTITEMW, 2, (LPARAM)&ti);
    }

    /* --- teleport page: left category pane + right coord pane --- */
    g_lstCat = CreateWindowExW(WS_EX_CLIENTEDGE, L"LISTBOX", NULL,
                               WS_CHILD | WS_VISIBLE | WS_VSCROLL | LBS_NOTIFY | LBS_NOINTEGRALHEIGHT,
                               12, 32, 190, 478, g_hwndPanel, (HMENU)(INT_PTR)31, hInst, NULL);
    FONT(g_lstCat);
    g_hList = CreateWindowExW(WS_EX_CLIENTEDGE, L"LISTBOX", NULL,
                              WS_CHILD | WS_VISIBLE | WS_VSCROLL | LBS_NOTIFY | LBS_NOINTEGRALHEIGHT,
                              210, 32, 486, 478, g_hwndPanel, (HMENU)(INT_PTR)9, hInst, NULL);
    FONT(g_hList);
    g_btnTp = CreateWindowExW(0, L"BUTTON", L"传送",
                              WS_CHILD | WS_VISIBLE,
                              12, 518, 100, 30, g_hwndPanel, (HMENU)(INT_PTR)10, hInst, NULL);
    FONT(g_btnTp);
    g_btnReload = CreateWindowExW(0, L"BUTTON", L"重载",
                                  WS_CHILD | WS_VISIBLE,
                                  116, 518, 80, 30, g_hwndPanel, (HMENU)(INT_PTR)11, hInst, NULL);
    FONT(g_btnReload);
    g_edName = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", NULL,
                               WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL,
                               346, 519, 256, 26, g_hwndPanel, (HMENU)(INT_PTR)91, hInst, NULL);
    if (hf) SendMessageW(g_edName, WM_SETFONT, (WPARAM)hf, 0);
    g_btnEdit = CreateWindowExW(0, L"BUTTON", L"Edit",
                                WS_CHILD | WS_VISIBLE,
                                606, 518, 74, 30, g_hwndPanel, (HMENU)(INT_PTR)92, hInst, NULL);
    FONT(g_btnEdit);
    g_btnDel = CreateWindowExW(0, L"BUTTON",
                               L"\x5220\x9664\x9009\x4e2d",  /* 删除选中 */
                               WS_CHILD | WS_VISIBLE,
                               530, 550, 150, 28, g_hwndPanel, (HMENU)(INT_PTR)93, hInst, NULL);
    FONT(g_btnDel);
    g_btnAddPos = CreateWindowExW(0, L"BUTTON",
                                  L"添加当前位置",
                                  WS_CHILD | WS_VISIBLE,
                                  200, 518, 140, 30, g_hwndPanel, (HMENU)(INT_PTR)90, hInst, NULL);
    FONT(g_btnAddPos);
    g_stAddPos = CreateWindowExW(0, L"STATIC", L"-", WS_CHILD | WS_VISIBLE | SS_LEFT,
                                 12, 552, 500, 20, g_hwndPanel, NULL, hInst, NULL);
    FONT(g_stAddPos);
    rebuild_cat_list();

    /* --- advanced page: cheat toggles + add-current-position --- */
    static const wchar_t *chktxt[4] = { L"移速解锁(已屏蔽)", L"无敌", L"免冷却", L"制造免材料" };
    for (int i = 0; i < 4; i++) {
        g_chk[i] = CreateWindowExW(0, L"BUTTON", chktxt[i],
                                   WS_CHILD | BS_AUTOCHECKBOX,
                                   20 + (i % 2) * 220, 44 + (i / 2) * 36, 210, 28, g_hwndPanel, (HMENU)(INT_PTR)(40 + i), hInst, NULL);
        FONT(g_chk[i]);
    }
    {
        HWND tip = CreateWindowExW(0, L"STATIC",
            L"\x70b9\x9009\x540e\x81ea\x52a8\x751f\x6548\xff0c\x518d\x70b9\x4e00\x6b21\x5173\x95ed",  /* 点选后自动生效，再点一次关闭 */
            WS_CHILD | SS_LEFT, 20, 128, 420, 22, g_hwndPanel, NULL, hInst, NULL);
        FONT(tip);
    }
    /* --- settings page --- */
    for (int i = 0; i < N_ACT; i++) {
        int y = 60 + i * 34;
        wchar_t wn[64];
        MultiByteToWideChar(CP_UTF8, 0, g_actName[i], -1, wn, 64);
        g_hkLbl[i] = CreateWindowExW(0, L"STATIC", wn, WS_CHILD | SS_LEFT,
                                     20, y, 150, 24, g_hwndPanel, NULL, hInst, NULL);
        FONT(g_hkLbl[i]);
        g_hkTxt[i] = CreateWindowExW(WS_EX_CLIENTEDGE, L"STATIC", L"-",
                                     WS_CHILD | SS_LEFT,
                                     175, y - 3, 220, 24, g_hwndPanel, NULL, hInst, NULL);
        FONT(g_hkTxt[i]);
        g_hkBtn[i] = CreateWindowExW(0, L"BUTTON", L"修改",
                                     WS_CHILD,
                                     405, y - 4, 70, 26, g_hwndPanel, (HMENU)(INT_PTR)(60 + i), hInst, NULL);
        FONT(g_hkBtn[i]);
    }
    {
        HWND lm = CreateWindowExW(0, L"STATIC", L"移速倍率(已屏蔽):",
                                  WS_CHILD, 20, 60 + N_ACT * 34 + 8, 160, 24,
                                  g_hwndPanel, NULL, hInst, NULL);
        FONT(lm);
        char mv[16]; _snprintf(mv, sizeof(mv), "%.2f", g_speedMult);
        g_edMult = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", NULL,
                                   WS_CHILD | ES_AUTOHSCROLL,
                                   185, 60 + N_ACT * 34 + 5, 70, 24, g_hwndPanel, (HMENU)(INT_PTR)80, hInst, NULL);
        if (hf) SendMessageW(g_edMult, WM_SETFONT, (WPARAM)hf, 0);
        SetWindowTextA(g_edMult, mv);
        g_btnSave = CreateWindowExW(0, L"BUTTON", L"保存设置",
                                    WS_CHILD, 405, 60 + N_ACT * 34 + 4, 100, 26,
                                    g_hwndPanel, (HMENU)(INT_PTR)81, hInst, NULL);
        FONT(g_btnSave);
    }
    show_page(0);
    ShowWindow(g_hwndPanel, SW_HIDE);
    refresh_hotkey_labels();
    update_label();
    log_msg("UI ready: tabs=[传送点|设置], hotkeys configurable");
}

/* ================= worker ================= */
static DWORD WINAPI worker(LPVOID _) {
    (void)_;
    load_paths_cfg();
    log_msg(GD_ARCH_LABEL " attached (" __DATE__ ").");
    InitCommonControls();

    HMODULE game = NULL;
    for (int i = 0; i < 60 && !game; ++i) {
        game = GetModuleHandleW(L"Game.dll");
        if (!game) Sleep(1000);
    }
    if (!game) { log_msg("Game.dll not found after 60s"); return 1; }
    log_hex("Game.dll base", (DWORD)(DWORD_PTR)game);

    g_pGameEngine      = (void **)GetProcAddress(game, SYM_gGameEngine);
    g_GetMainPlayer    = (FnGetMainPlayer)GetProcAddress(game, SYM_GetMainPlayer);
    g_InitiateTeleport = (FnInitiateTeleport)GetProcAddress(game, SYM_InitiateTeleport);
    g_SetGod           = (FnSetGod)GetProcAddress(game, SYM_SetGod);
    if (!g_pGameEngine || !g_InitiateTeleport) { log_msg("FATAL: core symbols missing"); return 1; }
    log_hex("gGameEngine", (DWORD)(DWORD_PTR)g_pGameEngine);

    load_coords();
    settings_load();
    install_hooks(game);
    create_ui(GetModuleHandleW(NULL));

    /* install the WH_GETMESSAGE hook on the game's main thread so ALL game
     * calls execute there (see "game-thread execution" section) */
    for (int i = 0; i < 120 && !g_gameHwnd; i++) {   /* up to ~60s for the window */
        find_game_hwnd();
        if (!g_gameHwnd) Sleep(500);
    }
    if (g_gameHwnd) {
        DWORD tid = GetWindowThreadProcessId(g_gameHwnd, NULL);
        g_gameHook = SetWindowsHookExW(WH_GETMESSAGE, game_msg_proc,
                                       GetModuleHandleW(NULL), tid);
        if (g_gameHook) {
            g_hookReady = 1;
            log_msg("game-thread hook installed (thread-safe mode)");
        } else {
            log_msg("game-thread hook FAILED — falling back to direct mode");
        }
    } else {
        log_msg("game window not found — falling back to direct mode");
    }

    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return 0;
}

BOOL APIENTRY DllMain(HMODULE hMod, DWORD reason, LPVOID _) {
    (void)_;
    if (reason == DLL_PROCESS_ATTACH) {
        InitializeCriticalSection(&g_log_cs);
        DisableThreadLibraryCalls(hMod);
        HANDLE h = CreateThread(NULL, 0, worker, NULL, 0, NULL);
        if (h) CloseHandle(h);
    }
    return TRUE;
}
