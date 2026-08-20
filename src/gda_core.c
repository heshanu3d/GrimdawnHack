/* gda_core.c — shared business logic for every gda DLL flavor (see gda_core.h).
 *
 * Split from the original single-file dllmain.c: all game-facing features live
 * here; the Win32 and ImGui UIs are separate translation units that implement
 * the ui_*() callbacks declared in gda_core.h.
 *
 * Cheat implementation map (x86/x64-decorated, resolved by GetProcAddress):
 *   teleport : GameEngine::InitiatePlayerTeleport(int,int,int,TeleportEffect,bool)
 *   god      : Character::SetGod(bool)
 *   speed    : shelved (see the #if 0 block in the detours section)
 *   cooldown : Skill::StartCooldown(bool) — no-op while enabled
 *   craft    : ItemArtifactFormula reagent getters -> 0 (requirement zero),
 *              GetMaximumCraftable -> 999999, GetCreationCost -> 0
 */
#include <windows.h>
#include <commctrl.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "MinHook.h"
#include "gda_core.h"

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

void log_msg(const char *msg) {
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
void log_hex(const char *label, DWORD_PTR val) {
    char buf[128];
    _snprintf(buf, sizeof(buf), "%s = 0x%016llX", label, (unsigned long long)val);
    log_msg(buf);
}

void settings_save(void);   /* defined with the settings section below */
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
  /* automatic pickup (ported from grimdawn-tools) */
  #define SYM_ItemClassInfo    "?GetStaticClassInfo@Item@GAME@@SAAEBVRTTI_ClassInfo@2@XZ"
  #define SYM_BlueprintClassInfo "?GetStaticClassInfo@ItemArtifactFormula@GAME@@SAAEBVRTTI_ClassInfo@2@XZ"
  #define SYM_LoreClassInfo    "?GetStaticClassInfo@ItemNote@GAME@@SAAEBVRTTI_ClassInfo@2@XZ"
  #define SYM_RelicClassInfo   "?GetStaticClassInfo@ItemRelic@GAME@@SAAEBVRTTI_ClassInfo@2@XZ"
  #define SYM_QuestClassInfo   "?GetStaticClassInfo@QuestItem@GAME@@SAAEBVRTTI_ClassInfo@2@XZ"
  #define SYM_OneShotClassInfo "?GetStaticClassInfo@OneShot@GAME@@SAAEBVRTTI_ClassInfo@2@XZ"
  #define SYM_GetDropClassification "?GetDropClassification@Item@GAME@@QEBA?AW4ItemClassification@2@XZ"
  #define SYM_PassLootFilter   "?PassLootFilter@Item@GAME@@QEBA_NW4ItemIgnore@InGameUIActorCapture@2@@Z"
  #define ITEM_VTBL_CAN_AUTO_PICKUP 184
  #define ITEM_VTBL_AUTO_RADIUS     185
  /* world position + area name (resolved from Engine.dll) */
  #define SYM_GetCoords            "?GetCoords@Entity@GAME@@QEBA?AVWorldCoords@2@XZ"
  #define SYM_GetWorldPosition     "?GetWorldPosition@WorldVec3@GAME@@QEBA?AVVec3@2@XZ"
  #define SYM_GetAreaNameTag       "?GetAreaNameTag@Engine@GAME@@QEBAAEBV?$basic_string@DU?$char_traits@D@std@@V?$allocator@D@2@@std@@XZ"
  #define SYM_LocalizationInstance "?Instance@LocalizationManager@GAME@@SAAEAV12@XZ"
  #define SYM_LocalizeNoParams     "?LocalizeWithoutParams@LocalizationManager@GAME@@QEAAPEBGPEBD@Z"
  #define SYM_EngineGlobal         "?gEngine@GAME@@3PEAVEngine@1@EA"
  #define SYM_GetGameInfo          "?GetGameInfo@Engine@GAME@@QEAAPEAVGameInfo@2@XZ"
  #define SYM_GetLevelName         "?GetLevelName@GameInfo@GAME@@QEAAAEBV?$basic_string@DU?$char_traits@D@std@@V?$allocator@D@2@@std@@XZ"
  /* DPS monitor hooks + identity helpers */
  #define SYM_ApplyDamageCM        "?ApplyDamage@CombatManager@GAME@@QEAA_NMAEBUPlayStatsDamageType@2@W4CombatAttributeType@2@AEBV?$vector@I@mem@@@Z"
  #define SYM_SubtractLife         "?SubtractLife@Character@GAME@@QEAAXMAEBUPlayStatsDamageType@2@_N_N@Z"
  #define SYM_ExecuteDurationDamage "?ExecuteDamage@DurationDamageManager@GAME@@IEAAMAEAM@Z"
  #define SYM_GetAttackerIdCM      "?GetAttackerId@CombatManager@GAME@@QEBA?BIXZ"
  #define SYM_GetMasterAttacker    "?GetMasterAttacker@GameEngine@GAME@@QEBAII@Z"
  #define SYM_GetObjectId          "?GetObjectId@Object@GAME@@QEBAIXZ"
  #define COMBAT_TARGET_OFFSET     8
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
  /* automatic pickup (ported from grimdawn-tools) */
  #define SYM_ItemClassInfo    "?GetStaticClassInfo@Item@GAME@@SAABVRTTI_ClassInfo@2@XZ"
  #define SYM_BlueprintClassInfo "?GetStaticClassInfo@ItemArtifactFormula@GAME@@SAABVRTTI_ClassInfo@2@XZ"
  #define SYM_LoreClassInfo    "?GetStaticClassInfo@ItemNote@GAME@@SAABVRTTI_ClassInfo@2@XZ"
  #define SYM_RelicClassInfo   "?GetStaticClassInfo@ItemRelic@GAME@@SAABVRTTI_ClassInfo@2@XZ"
  #define SYM_QuestClassInfo   "?GetStaticClassInfo@QuestItem@GAME@@SAABVRTTI_ClassInfo@2@XZ"
  #define SYM_OneShotClassInfo "?GetStaticClassInfo@OneShot@GAME@@SAABVRTTI_ClassInfo@2@XZ"
  #define SYM_GetDropClassification "?GetDropClassification@Item@GAME@@QBE?AW4ItemClassification@2@XZ"
  #define SYM_PassLootFilter   "?PassLootFilter@Item@GAME@@QBE_NW4ItemIgnore@InGameUIActorCapture@2@@Z"
  #define ITEM_VTBL_CAN_AUTO_PICKUP 185
  #define ITEM_VTBL_AUTO_RADIUS     186
  /* world position + area name (resolved from Engine.dll) */
  #define SYM_GetCoords            "?GetCoords@Entity@GAME@@QBE?AVWorldCoords@2@XZ"
  #define SYM_GetWorldPosition     "?GetWorldPosition@WorldVec3@GAME@@QBE?AVVec3@2@XZ"
  #define SYM_GetAreaNameTag       "?GetAreaNameTag@Engine@GAME@@QBEABV?$basic_string@DU?$char_traits@D@std@@V?$allocator@D@2@@std@@XZ"
  #define SYM_LocalizationInstance "?Instance@LocalizationManager@GAME@@SAAAV12@XZ"
  #define SYM_LocalizeNoParams     "?LocalizeWithoutParams@LocalizationManager@GAME@@QAEPBGPBD@Z"
  #define SYM_EngineGlobal         "?gEngine@GAME@@3PAVEngine@1@A"
  #define SYM_GetGameInfo          "?GetGameInfo@Engine@GAME@@QAEPAVGameInfo@2@XZ"
  #define SYM_GetLevelName         "?GetLevelName@GameInfo@GAME@@QAEABV?$basic_string@DU?$char_traits@D@std@@V?$allocator@D@2@@std@@XZ"
  /* DPS monitor hooks + identity helpers */
  #define SYM_ApplyDamageCM        "?ApplyDamage@CombatManager@GAME@@QAE_NMABUPlayStatsDamageType@2@W4CombatAttributeType@2@ABV?$vector@I@mem@@@Z"
  #define SYM_SubtractLife         "?SubtractLife@Character@GAME@@QAEXMABUPlayStatsDamageType@2@_N_N@Z"
  #define SYM_ExecuteDurationDamage "?ExecuteDamage@DurationDamageManager@GAME@@IAEMAAM@Z"
  #define SYM_GetAttackerIdCM      "?GetAttackerId@CombatManager@GAME@@QBE?BIXZ"
  #define SYM_GetMasterAttacker    "?GetMasterAttacker@GameEngine@GAME@@QBEII@Z"
  #define SYM_GetObjectId          "?GetObjectId@Object@GAME@@QBEIXZ"
  #define COMBAT_TARGET_OFFSET     4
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
/* Engine.dll readers: GetCoords/GetWorldPosition return structs by value, so
 * the hidden return buffer is the first stack parameter after self */
typedef void     *(GD_THISCALL *FnGetCoords)(void *self, void *result);
typedef void     *(GD_THISCALL *FnGetWorldPosition)(void *self, void *result);
typedef const void *(GD_THISCALL *FnGetAreaNameTag)(void *self);
typedef void     *(*FnLocalizationInstance)(void);
typedef const wchar_t *(GD_THISCALL *FnLocalizeNoParams)(void *self, const char *tag);
typedef void     *(GD_THISCALL *FnGetPointer)(void *self);
typedef const void *(GD_THISCALL *FnGetStringReference)(void *self);
typedef unsigned  (GD_THISCALL *FnGetUInt)(void *self);

static void             **g_pGameEngine = NULL;
static FnGetMainPlayer    g_GetMainPlayer = NULL;
static FnInitiateTeleport g_InitiateTeleport = NULL;
static FnSetGod           g_SetGod = NULL;
/* Engine.dll world-position / area-name readers (resolved in worker) */
static FnGetCoords             g_fnGetCoords;
static FnGetWorldPosition      g_fnGetWorldPosition;
static FnGetAreaNameTag        g_fnGetAreaNameTag;
static FnLocalizationInstance  g_fnLocalizationInstance;
static FnLocalizeNoParams      g_fnLocalizeWithoutParams;
static void                  **g_pEngineGlobal;
static FnGetPointer            g_fnGetGameInfo;
static FnGetStringReference    g_fnGetLevelName;
static FnGetUInt               g_fnGetObjectId;     /* Engine.dll */
static volatile long g_haveEngineSyms;

/* ================= cheat state ================= */
volatile long g_speedOn = 0, g_godOn = 0, g_cdOn = 0, g_craftOn = 0;
volatile long g_tpBeepOn = 1;  /* teleport confirmation beep */
float         g_speedMult = 2.0f;
static int g_godRestore;            /* god persisted ON: reapply once a player exists */
/* player identity cache for the DPS classifier (game-thread refreshed) */
static void * volatile g_dps_player;
static volatile long  g_player_object_id;

/* ================= automatic item pickup (ported from grimdawn-tools) =================
 * Game.dll folds Item::CanAutoPickup and Item::GetAutoPickupRadius into shared
 * return-false/return-zero stubs. Hooking those code addresses would change
 * unrelated virtual methods. Instead, patch only the two slots in Object
 * vtables whose custom GAME RTTI says they derive from Item. The game's own
 * player update then remains responsible for scanning, synchronization, item
 * lifetime, inventory checks, and PickupItem calls. */
typedef const void *(*FnGetStaticClassInfo)(void);
typedef const void *(GD_THISCALL *FnGetClassInfo)(void *self);
typedef unsigned char (GD_THISCALL *FnCanAutoPickup)(void *self);
typedef float (GD_THISCALL *FnGetAutoPickupRadius)(void *self);
typedef int (GD_THISCALL *FnGetDropClassification)(void *self);
typedef unsigned char (GD_THISCALL *FnPassLootFilter)(void *self, int item_ignore);

#define AUTOLOOT_VTABLE_MAX 512
#define AUTOLOOT_RADIUS     3.0f
#define LOOT_N              8

typedef struct AutoLootVTablePatch {
    void **vtable;
    FnCanAutoPickup original_can_auto_pickup;
    FnGetAutoPickupRadius original_get_radius;
} AutoLootVTablePatch;

static AutoLootVTablePatch g_alVtables[AUTOLOOT_VTABLE_MAX];
static unsigned g_alVtableCount;
static int g_alReady;                      /* 1 once Item vtables were patched */
static const void *g_itemClassInfo;
static const void *g_blueprintClassInfo;
static const void *g_loreClassInfo;
static const void *g_relicClassInfo;
static const void *g_questClassInfo;
static const void *g_oneShotClassInfo;
static FnGetDropClassification g_fnGetDropClassification;
static FnPassLootFilter g_fnPassLootFilter;

static volatile long g_autoloot_enabled;
static volatile long g_autoloot_lore = 1;
static volatile long g_autoloot_blueprints = 1;
static volatile long g_autoloot_relics = 1;
static volatile long g_autoloot_one_shot = 1;
static volatile long g_autoloot_quest = 1;
static volatile long g_autoloot_rares;
static volatile long g_autoloot_filter = 1;

/* order matches the checkbox layout on the advanced page */
static volatile long *const g_lootFlags[LOOT_N] = {
    &g_autoloot_enabled, &g_autoloot_lore, &g_autoloot_blueprints,
    &g_autoloot_relics, &g_autoloot_one_shot, &g_autoloot_quest,
    &g_autoloot_rares, &g_autoloot_filter
};
static const char *const g_lootKeys[LOOT_N] = {
    "autoloot_enabled", "autoloot_lore", "autoloot_blueprints",
    "autoloot_relics", "autoloot_one_shot", "autoloot_quest",
    "autoloot_rares", "autoloot_filter"
};
static const char *const g_lootNames[LOOT_N] = {
    "master switch", "lore items", "blueprints", "components/relics",
    "iron/one-shot items", "quest items", "rare-or-better equipment",
    "game loot filter"
};

static void *gd_resolve(HMODULE module, const char *symbol, const char *label) {
    void *p = (void *)GetProcAddress(module, symbol);
    if (!p) {
        char line[192];
        _snprintf(line, sizeof(line), "WARN: unresolved %s", label);
        line[sizeof(line) - 1] = '\0';
        log_msg(line);
    }
    return p;
}

static int autoloot_flag(const volatile long *flag) {
    return InterlockedCompareExchange((volatile long *)flag, 0, 0) != 0;
}

int gda_loot_flag(int i) {
    if (i < 0 || i >= LOOT_N) return 0;
    return autoloot_flag(g_lootFlags[i]);
}

void gda_set_loot_flag(int i, int on) {
    char m[160];
    if (i < 0 || i >= LOOT_N) return;
    InterlockedExchange(g_lootFlags[i], on ? 1 : 0);
    _snprintf(m, sizeof(m), "autoloot %s: %s", g_lootNames[i], on ? "ON" : "OFF");
    m[sizeof(m) - 1] = 0;
    log_msg(m);
    settings_save();
}

int gda_loot_ready(void) { return g_alReady; }

void gda_set_tp_beep(int on) {
    InterlockedExchange(&g_tpBeepOn, on ? 1 : 0);
    log_msg(on ? "teleport beep: ON" : "teleport beep: OFF");
    settings_save();
}

void gda_set_speed_mult(float mult) {
    if (mult >= 1.0f && mult <= 20.0f) g_speedMult = mult;
}

static volatile long g_imguiClickThrough;   /* imgui: pass clicks to the game */

int gda_imgui_click_through(void) {
    return g_imguiClickThrough != 0;
}

void gda_set_imgui_click_through(int on) {
    InterlockedExchange(&g_imguiClickThrough, on ? 1 : 0);
    log_msg(on ? "imgui: click pass-through enabled"
               : "imgui: click pass-through disabled");
    settings_save();
}

static int class_is_or_derived(const void *class_info,
    const void *base_class_info) {
    unsigned depth = 0;
    while (class_info && base_class_info && depth++ < 64) {
        if (class_info == base_class_info)
            return 1;
        class_info = *(const void * const *)((const char *)class_info +
            2 * sizeof(void *));
    }
    return 0;
}

static const void *autoloot_object_class_info(void *self) {
    void **vtable;
    FnGetClassInfo get_class_info;
    if (!self)
        return NULL;
    vtable = *(void ***)self;
    if (!vtable || !vtable[0])
        return NULL;
    get_class_info = (FnGetClassInfo)vtable[0];
    return get_class_info(self);
}

static AutoLootVTablePatch *autoloot_find_vtable(void **vtable) {
    unsigned i;
    for (i = 0; i < g_alVtableCount; ++i) {
        if (g_alVtables[i].vtable == vtable)
            return &g_alVtables[i];
    }
    return NULL;
}

static int autoloot_item_selected(void *item) {
    const void *class_info = autoloot_object_class_info(item);
    int classification;

    if (!class_info)
        return 0;
    if (class_is_or_derived(class_info, g_loreClassInfo))
        return autoloot_flag(&g_autoloot_lore);
    if (class_is_or_derived(class_info, g_blueprintClassInfo))
        return autoloot_flag(&g_autoloot_blueprints);
    if (class_is_or_derived(class_info, g_relicClassInfo))
        return autoloot_flag(&g_autoloot_relics);
    if (class_is_or_derived(class_info, g_questClassInfo))
        return autoloot_flag(&g_autoloot_quest);
    if (class_is_or_derived(class_info, g_oneShotClassInfo))
        return autoloot_flag(&g_autoloot_one_shot);

    if (!autoloot_flag(&g_autoloot_rares) || !g_fnGetDropClassification)
        return 0;

    /* ItemClassification: Common=0, Magical=1, Rare=2, Epic=3, Legendary=4.
     * Only ordinary equipment reaches this fallback because the special item
     * classes above are handled before classification. */
    classification = g_fnGetDropClassification(item);
    if (classification < 2 || classification > 4)
        return 0;

    /* ItemIgnore 0 takes Game.dll's full current-player loot-filter path.
     * Filtering applies to equipment, not to quest/lore/currency. */
    if (autoloot_flag(&g_autoloot_filter) && g_fnPassLootFilter)
        return g_fnPassLootFilter(item, 0) != 0;
    return 1;
}

#if defined(_M_X64) || defined(__x86_64__)
static unsigned char AutoLoot_CanAutoPickup(void *self) {
    AutoLootVTablePatch *patch = autoloot_find_vtable(*(void ***)self);
    if (autoloot_flag(&g_autoloot_enabled) && autoloot_item_selected(self))
        return 1;
    return patch && patch->original_can_auto_pickup
        ? patch->original_can_auto_pickup(self) : 0;
}

static float AutoLoot_GetAutoPickupRadius(void *self) {
    AutoLootVTablePatch *patch = autoloot_find_vtable(*(void ***)self);
    if (autoloot_flag(&g_autoloot_enabled) && autoloot_item_selected(self))
        return AUTOLOOT_RADIUS;
    return patch && patch->original_get_radius
        ? patch->original_get_radius(self) : 0.0f;
}
#else
/* x86 virtual slots dispatch with this in ECX; __fastcall(self, edx) matches */
static unsigned char __fastcall AutoLoot_CanAutoPickup(void *self,
    void *unused_edx) {
    AutoLootVTablePatch *patch;
    (void)unused_edx;
    patch = autoloot_find_vtable(*(void ***)self);
    if (autoloot_flag(&g_autoloot_enabled) && autoloot_item_selected(self))
        return 1;
    return patch && patch->original_can_auto_pickup
        ? patch->original_can_auto_pickup(self) : 0;
}

static float __fastcall AutoLoot_GetAutoPickupRadius(void *self,
    void *unused_edx) {
    AutoLootVTablePatch *patch;
    (void)unused_edx;
    patch = autoloot_find_vtable(*(void ***)self);
    if (autoloot_flag(&g_autoloot_enabled) && autoloot_item_selected(self))
        return AUTOLOOT_RADIUS;
    return patch && patch->original_get_radius
        ? patch->original_get_radius(self) : 0.0f;
}
#endif

static int autoloot_patch_vtable(void **vtable) {
    AutoLootVTablePatch *patch;
    DWORD old_protect;
    DWORD ignored;
    SIZE_T patch_size;

    if (!vtable || autoloot_find_vtable(vtable))
        return 0;
    if (g_alVtableCount >= AUTOLOOT_VTABLE_MAX)
        return 0;

    patch_size = (ITEM_VTBL_AUTO_RADIUS - ITEM_VTBL_CAN_AUTO_PICKUP + 1) *
        sizeof(void *);
    if (!VirtualProtect(&vtable[ITEM_VTBL_CAN_AUTO_PICKUP], patch_size,
        PAGE_READWRITE, &old_protect))
        return 0;

    patch = &g_alVtables[g_alVtableCount];
    patch->vtable = vtable;
    patch->original_can_auto_pickup =
        (FnCanAutoPickup)vtable[ITEM_VTBL_CAN_AUTO_PICKUP];
    patch->original_get_radius =
        (FnGetAutoPickupRadius)vtable[ITEM_VTBL_AUTO_RADIUS];

    /* Publish the fallback entry before either virtual slot can dispatch to
     * us. Radius is patched first because native CanAutoPickup still gates it. */
    MemoryBarrier();
    ++g_alVtableCount;
    MemoryBarrier();
    vtable[ITEM_VTBL_AUTO_RADIUS] = (void *)&AutoLoot_GetAutoPickupRadius;
    vtable[ITEM_VTBL_CAN_AUTO_PICKUP] = (void *)&AutoLoot_CanAutoPickup;

    VirtualProtect(&vtable[ITEM_VTBL_CAN_AUTO_PICKUP], patch_size,
        old_protect, &ignored);
    return 1;
}

static unsigned autoloot_patch_item_vtables(HMODULE game) {
    const unsigned char *base = (const unsigned char *)game;
    const IMAGE_DOS_HEADER *dos = (const IMAGE_DOS_HEADER *)base;
    const IMAGE_NT_HEADERS *nt;
    const IMAGE_DATA_DIRECTORY *directory;
    const IMAGE_EXPORT_DIRECTORY *exports;
    const DWORD *names;
    unsigned i;
    unsigned patched = 0;

    if (!game || dos->e_magic != IMAGE_DOS_SIGNATURE)
        return 0;
    nt = (const IMAGE_NT_HEADERS *)(base + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE)
        return 0;
    directory = &nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXPORT];
    if (!directory->VirtualAddress || !directory->Size)
        return 0;
    exports = (const IMAGE_EXPORT_DIRECTORY *)(base +
        directory->VirtualAddress);
    names = (const DWORD *)(base + exports->AddressOfNames);

    for (i = 0; i < exports->NumberOfNames; ++i) {
        const char *name = (const char *)(base + names[i]);
        void **vtable;
        FnGetClassInfo get_class_info;
        const void *class_info;

        if (strncmp(name, "??_7", 4) != 0 ||
            !strstr(name, "@GAME@@6BObject@1@@"))
            continue;
        vtable = (void **)(void *)GetProcAddress(game, name);
        if (!vtable || !vtable[0])
            continue;
        get_class_info = (FnGetClassInfo)vtable[0];
        class_info = get_class_info(NULL);
        if (!class_is_or_derived(class_info, g_itemClassInfo))
            continue;
        patched += (unsigned)autoloot_patch_vtable(vtable);
    }
    return patched;
}

static unsigned autoloot_initialize(HMODULE game) {
    FnGetStaticClassInfo get_class_info;
    unsigned patched;
    char line[160];

#define RESOLVE_CLASS_INFO(target, symbol, label) do { \
    get_class_info = (FnGetStaticClassInfo)gd_resolve(game, symbol, label); \
    target = get_class_info ? get_class_info() : NULL; \
} while (0)

    RESOLVE_CLASS_INFO(g_itemClassInfo, SYM_ItemClassInfo,
        "Item::GetStaticClassInfo");
    RESOLVE_CLASS_INFO(g_blueprintClassInfo, SYM_BlueprintClassInfo,
        "ItemArtifactFormula::GetStaticClassInfo");
    RESOLVE_CLASS_INFO(g_loreClassInfo, SYM_LoreClassInfo,
        "ItemNote::GetStaticClassInfo");
    RESOLVE_CLASS_INFO(g_relicClassInfo, SYM_RelicClassInfo,
        "ItemRelic::GetStaticClassInfo");
    RESOLVE_CLASS_INFO(g_questClassInfo, SYM_QuestClassInfo,
        "QuestItem::GetStaticClassInfo");
    RESOLVE_CLASS_INFO(g_oneShotClassInfo, SYM_OneShotClassInfo,
        "OneShot::GetStaticClassInfo");
#undef RESOLVE_CLASS_INFO

    g_fnGetDropClassification = (FnGetDropClassification)gd_resolve(game,
        SYM_GetDropClassification, "Item::GetDropClassification");
    g_fnPassLootFilter = (FnPassLootFilter)gd_resolve(game,
        SYM_PassLootFilter, "Item::PassLootFilter");

    if (!g_itemClassInfo) {
        log_msg("WARN: automatic pickup disabled; Item RTTI unavailable");
        return 0;
    }
    patched = autoloot_patch_item_vtables(game);
    g_alReady = patched > 0;
    _snprintf(line, sizeof(line),
        "automatic pickup ready: %u Item-derived Object vtables patched, radius %.1f",
        patched, (double)AUTOLOOT_RADIUS);
    line[sizeof(line) - 1] = '\0';
    log_msg(line);
    return patched;
}


/* ================= DPS monitor (ported from grimdawn-tools) =================
 * Four DPYes-style meters (player dealt / incoming / pets / other) with 64
 * damage types, direct/DOT lanes, 500 ms buckets and a rolling 5 s window.
 * The three damage hooks are created DISABLED and are only enabled while the
 * DPS window is visible — when it is hidden the original Game.dll functions
 * run untouched, so a DPS-side problem cannot affect the other gda features. */
typedef unsigned char (GD_THISCALL *FnApplyDamageCM)(void *self, float damage,
    const void *dmgType, int attr, const void *vec);
typedef void (GD_THISCALL *FnSubtractLife)(void *self, float damage,
    const void *dmgType, unsigned char a, unsigned char b);
typedef float (GD_THISCALL *FnExecuteDurationDamage)(void *self,
    float *accumulated_damage);
typedef unsigned (GD_THISCALL *FnGetMasterAttacker)(void *engine,
    unsigned objectId);

#define DPS_TYPE_COUNT       64
#define DPS_BUCKET_COUNT     10
#define DPS_BUCKET_MS        500u
#define DPS_WINDOW_MS        5000u
#define DPS_MIN_DIVISOR_MS   1000u
#define BEST_MIN_SPAN_MS     2500u
#define BEST_RETENTION_MS    120000u
#define DAMAGE_CONTEXT_DEPTH 8

static CRITICAL_SECTION g_dps_cs;
static FnApplyDamageCM        o_ApplyDamageCM;
static FnSubtractLife         o_SubtractLife;
static FnExecuteDurationDamage o_ExecuteDurationDamage;
static void *g_pApplyDamageCM, *g_pSubtractLife, *g_pExecuteDurationDamage;
static int g_dpsHooksReady;         /* all three hooks created */
static volatile long g_dpsActive;   /* 1 only while the DPS window is shown */
static FnGetUInt g_fnGetAttackerIdCM;
static FnGetMasterAttacker g_fnGetMasterAttackerDps;
static volatile LONG g_use_mitigated = 1;   /* DPYes default: mitigated */
static volatile LONG g_show_true_environment = 0;
static volatile LONG g_classification_logs;
static unsigned g_debug_event_logs;
static int g_identity_symbols_ready;

typedef enum DamagePhase {
    DAMAGE_DIRECT = 0,
    DAMAGE_DOT,
    DAMAGE_PHASE_COUNT
} DamagePhase;

typedef enum MeterKind {
    METER_PLAYER_DEALT = 0,
    METER_PLAYER_INCOMING,
    METER_PET_DEALT,
    METER_OTHER,
    METER_COUNT
} MeterKind;

typedef struct DpsBucket {
    DWORD bucket_ms;
    DWORD first_event_ms;
    DWORD last_event_ms;
    float damage[DAMAGE_PHASE_COUNT][DPS_TYPE_COUNT];
    int valid;
} DpsBucket;

typedef struct DpsMeter {
    DpsBucket buckets[DPS_BUCKET_COUNT];
    unsigned bucket_index;
    double type_total[DAMAGE_PHASE_COUNT][DPS_TYPE_COUNT];
    double total_damage;
    unsigned event_count;

    float best_dps[DAMAGE_PHASE_COUNT][DPS_TYPE_COUNT];
    float best_total_dps;
    DWORD best_at_ms;
} DpsMeter;

typedef struct MeterView {
    float dps[DAMAGE_PHASE_COUNT][DPS_TYPE_COUNT];
    float best_dps[DAMAGE_PHASE_COUNT][DPS_TYPE_COUNT];
    double type_total[DAMAGE_PHASE_COUNT][DPS_TYPE_COUNT];
    float total_dps;
    float best_total_dps;
    double total_damage;
    DWORD active_span_ms;
    unsigned event_count;
} MeterView;

static DpsMeter g_meters[METER_COUNT];
static unsigned g_event_count;

/* DPYes's 64-entry display order */
static const unsigned char g_type_order[DPS_TYPE_COUNT] = {
     6,  5,  8,  7,  4, 15,  9, 11, 10,  2,  1,  3, 14, 57, 12, 13,
    16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31,
    32, 33, 34, 35, 36, 37, 38, 39, 40, 41, 42, 43, 44, 45, 46, 47,
    48, 49, 50, 51, 52, 53, 55, 56, 58, 59, 60, 62, 54, 61, 63,  0
};

static wchar_t g_unknown_type_names[DPS_TYPE_COUNT][16];

static const wchar_t *damage_type_wname(unsigned type) {
    /* Game.dll's CombatAttributeType values are one-based; these are the
     * direct/base names, DOT ticks get their own names in
     * damage_phase_wname(). */
    switch (type) {
    case 0:  return L"环境";
    case 1:  return L"物理穿刺";
    case 2:  return L"物理";
    case 3:  return L"穿刺比例";
    case 4:  return L"穿刺";
    case 5:  return L"冰冷";
    case 6:  return L"火焰";
    case 7:  return L"酸性";
    case 8:  return L"闪电";
    case 9:  return L"活力";
    case 10: return L"混乱";
    case 11: return L"虚化";
    case 12: return L"法力燃烧";
    case 13: return L"技能打断";
    case 14: return L"当前生命百分比";
    case 15: return L"流血";
    case 16: return L"总速度";
    case 17: return L"攻击速度";
    case 18: return L"施法速度";
    case 19: return L"移动速度";
    case 20: return L"生命偷取";
    case 21: return L"法力偷取";
    case 22: return L"攻击能力";
    case 23: return L"防御能力";
    case 24: return L"攻击能力降低";
    case 25: return L"防御能力降低";
    case 26: return L"近战失误";
    case 27: return L"远程失误";
    case 28: return L"总伤害降低%";
    case 29: return L"总伤害降低";
    case 30: return L"物理伤害降低%";
    case 31: return L"元素伤害降低%";
    case 32: return L"总抗性降低%";
    case 33: return L"总抗性降低";
    case 34: return L"物理抗性降低%";
    case 35: return L"物理抗性降低";
    case 36: return L"元素抗性降低%";
    case 37: return L"元素抗性降低";
    case 38: return L"吸收保护";
    case 39: return L"伤害吸收";
    case 40: return L"保护";
    case 41: return L"护甲";
    case 42: return L"眩晕";
    case 43: return L"睡眠";
    case 44: return L"陷阱";
    case 45: return L"冻结";
    case 46: return L"石化";
    case 47: return L"定身";
    case 48: return L"击倒";
    case 49: return L"受击";
    case 50: return L"嘲讽";
    case 51: return L"转换";
    case 52: return L"恐惧";
    case 53: return L"混乱控制";
    case 54: return L"未知54";
    case 55: return L"格挡修正";
    case 56: return L"格挡量修正";
    case 57: return L"反射";
    case 58: return L"元素组";
    case 59: return L"暴击伤害修正";
    case 60: return L"总伤害修正";
    case 61: return L"未知61";
    case 62: return L"法力燃烧比例";
    default:
        if (type >= DPS_TYPE_COUNT) type = DPS_TYPE_COUNT - 1;
        return g_unknown_type_names[type];
    }
}

static const wchar_t *damage_phase_wname(DamagePhase phase, unsigned type) {
    if (phase == DAMAGE_DOT) {
        switch (type) {
        case 2:  return L"创伤";
        case 5:  return L"霜燃";
        case 6:  return L"燃烧";
        case 7:  return L"毒素";
        case 8:  return L"电击";
        case 9:  return L"活力衰减";
        case 15: return L"流血";
        default: break;
        }
    }
    return damage_type_wname(type);
}

static const wchar_t *meter_wname(MeterKind kind) {
    switch (kind) {
    case METER_PLAYER_DEALT:    return L"玩家输出 / Dealt damage";
    case METER_PLAYER_INCOMING: return L"玩家承伤 / Incoming damage";
    case METER_PET_DEALT:       return L"宠物输出 / Pet damage";
    default:                    return L"其他伤害 / Other damage";
    }
}

static void reset_stats_locked(void) {
    unsigned i;
    memset(g_meters, 0, sizeof(g_meters));
    for (i = 0; i < METER_COUNT; ++i)
        g_meters[i].bucket_index = DPS_BUCKET_COUNT - 1;
    g_event_count = 0;
}

static void reset_stats(void) {
    EnterCriticalSection(&g_dps_cs);
    reset_stats_locked();
    LeaveCriticalSection(&g_dps_cs);
}

static void meter_record_locked(DpsMeter *meter, DWORD now,
    float damage, unsigned type, DamagePhase phase) {
    DWORD aligned = now - (now % DPS_BUCKET_MS);
    DpsBucket *bucket = &meter->buckets[meter->bucket_index];

    if (!bucket->valid || bucket->bucket_ms != aligned) {
        meter->bucket_index = (meter->bucket_index + 1) % DPS_BUCKET_COUNT;
        bucket = &meter->buckets[meter->bucket_index];
        memset(bucket, 0, sizeof(*bucket));
        bucket->valid = 1;
        bucket->bucket_ms = aligned;
        bucket->first_event_ms = now;
    }

    bucket->last_event_ms = now;
    if (phase >= DAMAGE_PHASE_COUNT) phase = DAMAGE_DIRECT;
    bucket->damage[phase][type] += damage;
    meter->type_total[phase][type] += damage;
    meter->total_damage += damage;
    meter->event_count++;
}

static void meter_make_view_locked(DpsMeter *meter, DWORD now,
    MeterView *view) {
    unsigned i, phase, t;
    DWORD oldest_age = 0;
    DWORD newest_age = 0xFFFFFFFFu;
    int have_event = 0;
    DWORD actual_span = 0;
    DWORD divisor_ms;

    memset(view, 0, sizeof(*view));
    for (phase = 0; phase < DAMAGE_PHASE_COUNT; ++phase)
        for (t = 0; t < DPS_TYPE_COUNT; ++t)
            view->type_total[phase][t] = meter->type_total[phase][t];
    view->total_damage = meter->total_damage;
    view->event_count = meter->event_count;

    for (i = 0; i < DPS_BUCKET_COUNT; ++i) {
        DpsBucket *bucket = &meter->buckets[i];
        DWORD bucket_age;
        if (!bucket->valid) continue;
        bucket_age = now - bucket->bucket_ms;
        if (bucket_age > DPS_WINDOW_MS) continue;

        for (phase = 0; phase < DAMAGE_PHASE_COUNT; ++phase)
            for (t = 0; t < DPS_TYPE_COUNT; ++t)
                view->dps[phase][t] += bucket->damage[phase][t];

        {
            DWORD first_age = now - bucket->first_event_ms;
            DWORD last_age = now - bucket->last_event_ms;
            if (!have_event || first_age > oldest_age) oldest_age = first_age;
            if (!have_event || last_age < newest_age) newest_age = last_age;
            have_event = 1;
        }
    }

    if (have_event && oldest_age >= newest_age)
        actual_span = oldest_age - newest_age;
    divisor_ms = actual_span < DPS_MIN_DIVISOR_MS
        ? DPS_MIN_DIVISOR_MS : actual_span;
    view->active_span_ms = actual_span;

    if (have_event) {
        float seconds = (float)divisor_ms / 1000.0f;
        for (phase = 0; phase < DAMAGE_PHASE_COUNT; ++phase) {
            for (t = 0; t < DPS_TYPE_COUNT; ++t) {
                view->dps[phase][t] /= seconds;
                view->total_dps += view->dps[phase][t];
            }
        }
    }

    if (meter->best_at_ms && now - meter->best_at_ms > BEST_RETENTION_MS) {
        memset(meter->best_dps, 0, sizeof(meter->best_dps));
        meter->best_total_dps = 0;
        meter->best_at_ms = 0;
    }

    if (have_event && actual_span >= BEST_MIN_SPAN_MS &&
        view->total_dps > meter->best_total_dps) {
        memcpy(meter->best_dps, view->dps, sizeof(meter->best_dps));
        meter->best_total_dps = view->total_dps;
        meter->best_at_ms = now;
    }

    memcpy(view->best_dps, meter->best_dps, sizeof(meter->best_dps));
    view->best_total_dps = meter->best_total_dps;
}

static void record_selected_damage(MeterKind kind, float damage,
    unsigned type, DamagePhase phase) {
    DWORD now;
    unsigned event_number;
    int write_debug_log;

    if (!(damage > 0.0f)) return;
    if (type >= DPS_TYPE_COUNT) type = DPS_TYPE_COUNT - 1;
    if (phase >= DAMAGE_PHASE_COUNT) phase = DAMAGE_DIRECT;
    now = GetTickCount();

    EnterCriticalSection(&g_dps_cs);
    meter_record_locked(&g_meters[kind], now, damage, type, phase);
    event_number = ++g_event_count;
    LeaveCriticalSection(&g_dps_cs);

    write_debug_log = g_debug_event_logs < 40;
    if (write_debug_log) g_debug_event_logs++;
    if (write_debug_log) {
        char line[192];
        _snprintf(line, sizeof(line),
            "DPS#%u meter=%u dmg=%.1f type=%u phase=%s stream=%s",
            event_number, (unsigned)kind, damage, type,
            phase == DAMAGE_DOT ? "dot" : "direct",
            InterlockedCompareExchange(&g_use_mitigated, 0, 0)
                ? "mitigated" : "raw");
        line[sizeof(line) - 1] = '\0';
        log_msg(line);
    }
}

/* ---------------- ApplyDamage -> SubtractLife context ---------------- */
typedef struct DamageContext {
    void *target;
    MeterKind meter;
    unsigned damage_type;
    unsigned stats_kind;
    unsigned raw_damage_type;
    unsigned combat_attr;
    unsigned attacker_id;
    unsigned target_object_id;
    unsigned attacker_master;
    unsigned target_master;
    DamagePhase phase;
    int mitigated;
    int valid;
} DamageContext;

typedef struct ThreadDamageContexts {
    DamageContext stack[DAMAGE_CONTEXT_DEPTH];
    unsigned depth;
    unsigned duration_depth;
} ThreadDamageContexts;

static DWORD g_context_tls = TLS_OUT_OF_INDEXES;

static ThreadDamageContexts *thread_contexts(int create) {
    ThreadDamageContexts *contexts;
    if (g_context_tls == TLS_OUT_OF_INDEXES) return NULL;
    contexts = (ThreadDamageContexts *)TlsGetValue(g_context_tls);
    if (!contexts && create) {
        contexts = (ThreadDamageContexts *)HeapAlloc(GetProcessHeap(),
            HEAP_ZERO_MEMORY, sizeof(*contexts));
        if (contexts && !TlsSetValue(g_context_tls, contexts)) {
            HeapFree(GetProcessHeap(), 0, contexts);
            contexts = NULL;
        }
    }
    return contexts;
}

static unsigned read_damage_type(const void *dmgType, unsigned attr,
    int show_true_environment) {
    unsigned type = 0;
    if (dmgType)
        type = *(const unsigned *)((const char *)dmgType + 4);

    /* PlayStatsDamageType+4 verbatim; environment (zero) uses the combat
     * attribute unless true-environment display is enabled. Only the bounds
     * clamp is kept so unexpected values cannot index past the local table. */
    if (type == 0 && !show_true_environment)
        type = attr;
    if (type >= DPS_TYPE_COUNT)
        type = DPS_TYPE_COUNT - 1;
    return type;
}

static MeterKind classify_damage(void *target, unsigned attacker_id,
    unsigned target_object_id, unsigned attacker_master,
    unsigned target_master) {
    unsigned player_object_id =
        (unsigned)InterlockedCompareExchange(&g_player_object_id, 0, 0);

    /* Compare CombatManager::GetAttackerId() against the main player's
     * Object::GetObjectId(); GetMasterAttacker() consumes the same ids. */
    if (player_object_id) {
        if (attacker_id == player_object_id)
            return METER_PLAYER_DEALT;
        if (target_object_id == player_object_id)
            return METER_PLAYER_INCOMING;
        if (attacker_id != player_object_id &&
            attacker_master == player_object_id)
            return METER_PET_DEALT;
        if (target_object_id != player_object_id &&
            target_master == player_object_id)
            return METER_COUNT; /* damage to the player's pets is excluded */
    } else if (target && target == (void *)g_dps_player) {
        return METER_PLAYER_INCOMING;
    }

    return METER_OTHER;
}

static DamageContext make_damage_context(void *combatManager,
    const void *dmgType, unsigned attr) {
    DamageContext ctx;
    void *target = NULL;
    int show_true_environment = (int)InterlockedCompareExchange(
        &g_show_true_environment, 0, 0);

    memset(&ctx, 0, sizeof(ctx));
    if (combatManager)
        target = *(void **)((char *)combatManager + COMBAT_TARGET_OFFSET);
    ctx.target = target;
    {
        ThreadDamageContexts *contexts = thread_contexts(0);
        ctx.phase = contexts && contexts->duration_depth
            ? DAMAGE_DOT : DAMAGE_DIRECT;
    }
    ctx.mitigated = (int)InterlockedCompareExchange(&g_use_mitigated, 0, 0);
    ctx.stats_kind = dmgType
        ? *(const unsigned *)((const char *)dmgType + 0) : 0;
    ctx.raw_damage_type = dmgType
        ? *(const unsigned *)((const char *)dmgType + 4) : 0;
    ctx.combat_attr = attr;
    ctx.damage_type = read_damage_type(dmgType, attr, show_true_environment);

    if (g_fnGetAttackerIdCM)
        ctx.attacker_id = g_fnGetAttackerIdCM(combatManager);
    if (g_fnGetObjectId && target)
        ctx.target_object_id = g_fnGetObjectId(target);
    if (g_fnGetMasterAttackerDps && g_pGameEngine && *g_pGameEngine) {
        ctx.attacker_master = g_fnGetMasterAttackerDps(*g_pGameEngine,
            ctx.attacker_id);
        ctx.target_master = g_fnGetMasterAttackerDps(*g_pGameEngine,
            ctx.target_object_id);
    }

    ctx.meter = classify_damage(target, ctx.attacker_id,
        ctx.target_object_id, ctx.attacker_master, ctx.target_master);
    /* Drop loading-screen/world events until the local player identity
     * exists. */
    ctx.valid = g_dps_player && ctx.meter < METER_COUNT;

    /* A little identity diagnostics keeps version-specific id mismatches
     * visible without flooding the log forever. */
    {
        LONG n = g_dps_player ? InterlockedIncrement(&g_classification_logs) : 41;
        if (n <= 40) {
            char line[256];
            _snprintf(line, sizeof(line),
                "CLASS#%ld statsKind=%u rawType=0x%08X attr=%u normalized=%u "
                "attacker=%u targetObj=%u attackerMaster=%u targetMaster=%u "
                "meter=%u",
                n, ctx.stats_kind, ctx.raw_damage_type, ctx.combat_attr,
                ctx.damage_type, ctx.attacker_id, ctx.target_object_id,
                ctx.attacker_master, ctx.target_master, (unsigned)ctx.meter);
            line[sizeof(line) - 1] = '\0';
            log_msg(line);
        }
    }
    return ctx;
}

static DamageContext *push_damage_context(DamageContext ctx) {
    ThreadDamageContexts *contexts = thread_contexts(1);
    DamageContext *slot;
    if (!contexts) return NULL;
    if (contexts->depth < DAMAGE_CONTEXT_DEPTH) {
        slot = &contexts->stack[contexts->depth++];
    } else {
        memmove(&contexts->stack[0], &contexts->stack[1],
            sizeof(contexts->stack[0]) * (DAMAGE_CONTEXT_DEPTH - 1));
        slot = &contexts->stack[DAMAGE_CONTEXT_DEPTH - 1];
    }
    *slot = ctx;
    return slot;
}

static void pop_damage_context(void) {
    ThreadDamageContexts *contexts = thread_contexts(0);
    if (contexts && contexts->depth)
        --contexts->depth;
}

static DamageContext *current_damage_context(void) {
    ThreadDamageContexts *contexts = thread_contexts(0);
    if (!contexts || !contexts->depth) return NULL;
    return &contexts->stack[contexts->depth - 1];
}

#if defined(_M_X64) || defined(__x86_64__)
static unsigned char dps_HK_ApplyDamageCM(void *self, float damage,
    const void *dmgType, int attr, const void *vec) {
#else
static unsigned char __fastcall dps_HK_ApplyDamageCM(void *self,
    void *unused_edx, float damage, const void *dmgType, int attr,
    const void *vec) {
    (void)unused_edx;
#endif
    DamageContext ctx = make_damage_context(self, dmgType, (unsigned)attr);
    unsigned char result;
    push_damage_context(ctx);

    if (ctx.valid && !ctx.mitigated)
        record_selected_damage(ctx.meter, damage, ctx.damage_type, ctx.phase);

    result = o_ApplyDamageCM(self, damage, dmgType, attr, vec);
    pop_damage_context();
    return result;
}

#if defined(_M_X64) || defined(__x86_64__)
static float dps_HK_ExecuteDurationDamage(void *self,
    float *accumulated_damage) {
#else
static float __fastcall dps_HK_ExecuteDurationDamage(void *self,
    void *unused_edx, float *accumulated_damage) {
    (void)unused_edx;
#endif
    /* ExecuteDurationDamage encloses the ApplyDamage calls that apply periodic
     * ticks, so it marks them as DOT (e.g. direct 冰冷 vs DOT 霜燃). */
    ThreadDamageContexts *contexts = thread_contexts(1);
    float result;
    if (contexts) ++contexts->duration_depth;
    result = o_ExecuteDurationDamage(self, accumulated_damage);
    if (contexts && contexts->duration_depth) --contexts->duration_depth;
    return result;
}

#if defined(_M_X64) || defined(__x86_64__)
static void dps_HK_SubtractLife(void *self, float damage, const void *dmgType,
    unsigned char a, unsigned char b) {
#else
static void __fastcall dps_HK_SubtractLife(void *self, void *unused_edx,
    float damage, const void *dmgType, unsigned char a, unsigned char b) {
    (void)unused_edx;
#endif
    DamageContext *ctx = current_damage_context();
    static volatile LONG mismatch_logs;

    (void)dmgType; /* the context captured by ApplyDamage is authoritative */
    if (ctx && ctx->valid && ctx->mitigated) {
        if (ctx->target == self) {
            record_selected_damage(ctx->meter, damage, ctx->damage_type,
                ctx->phase);
        } else if (InterlockedIncrement(&mismatch_logs) <= 10) {
            char line[160];
            _snprintf(line, sizeof(line),
                "Unexpected attacked character: %p instead of %p", self,
                ctx->target);
            line[sizeof(line) - 1] = '\0';
            log_msg(line);
        }
    }
    o_SubtractLife(self, damage, dmgType, a, b);
}

/* Hooks are (re)enabled only while the DPS window is visible; disabling makes
 * the game call the pristine originals again. */
static void dps_set_active(int on) {
    if (!g_dpsHooksReady) return;
    if (on) {
        reset_stats();
        g_debug_event_logs = 0;
        g_classification_logs = 0;
        InterlockedExchange(&g_dpsActive, 1);
        if (MH_EnableHook(g_pApplyDamageCM) != MH_OK ||
            MH_EnableHook(g_pSubtractLife) != MH_OK ||
            MH_EnableHook(g_pExecuteDurationDamage) != MH_OK)
            log_msg("dps: WARN - hook enable incomplete");
    } else {
        MH_DisableHook(g_pApplyDamageCM);
        MH_DisableHook(g_pSubtractLife);
        MH_DisableHook(g_pExecuteDurationDamage);
        InterlockedExchange(&g_dpsActive, 0);
        reset_stats();
    }
}

/* ================= coords ================= (Coord in gda_core.h) */
Coord g_coords[1024];
int   g_ncoords = 0;
int   g_cur = 0;
char  g_refreshCat[64];       /* category to reselect after a coords refresh */
/* live position cache: game thread refreshes it every pumped message; the
 * GUI thread reads it directly so "add position" works instantly even while
 * the game is unfocused/paused (it stopped pumping -> the pending-bit path
 * froze until the user clicked back into the game). */
static volatile float g_px, g_py, g_pz;
static volatile long  g_havePos = 0;
static volatile long  g_addFlag = 0;
/* current area name refreshed by the game thread (see position readers) */
static wchar_t g_areaW[128];
static volatile long  g_haveArea = 0;
char    g_catsA[64][64];
wchar_t g_catsW[64][64];
int     g_ncats = 0;

void load_coords(void) {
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

/* ================= actions / hotkeys ================= (enums/HK in gda_core.h) */
HK g_hk[N_ACT];
const char *g_actName[N_ACT] = {
    "呼出/隐藏面板", "传送到当前坐标", "传送到下一坐标", "传送到上一坐标",
    "传送到+10坐标", "移速解锁(已屏蔽)", "无敌", "免冷却", "制造免材料",
    "添加当前位置到分组", "呼出/隐藏DPS监控"
};
const char *g_actKey[N_ACT] = {
    "panel", "tp_cur", "tp_next", "tp_prev", "tp_p10",
    "speed", "god", "cd", "craft", "addpos", "dps"
};
static const char *g_actDef[N_ACT] = {
    "F1", "", "F2", "", "", "", "", "", "", "", "F9"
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
void gda_hk_disp(int action, char *out, int cbOut) { hk_disp(action, out, cbOut); }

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
/* mark counter for auto names (defined with the position readers below) */
static int g_markN;
void settings_save(void) {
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
    n += _snprintf(buf + n, sizeof(buf) - n, "cheat_god=%d\r\n", (int)g_godOn);
    n += _snprintf(buf + n, sizeof(buf) - n, "cheat_cd=%d\r\n", (int)g_cdOn);
    n += _snprintf(buf + n, sizeof(buf) - n, "cheat_craft=%d\r\n", (int)g_craftOn);
    n += _snprintf(buf + n, sizeof(buf) - n, "tp_beep=%d\r\n", (int)g_tpBeepOn);
    n += _snprintf(buf + n, sizeof(buf) - n, "imgui_clickthrough=%d\r\n", (int)g_imguiClickThrough);
    for (int i = 0; i < LOOT_N; i++)
        n += _snprintf(buf + n, sizeof(buf) - n, "%s=%d\r\n", g_lootKeys[i],
                       (int)InterlockedCompareExchange(g_lootFlags[i], 0, 0));
    WriteFile(f, buf, n, &wr, NULL);
    CloseHandle(f);
    log_msg("settings: saved");
}
void settings_load(void) {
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
            } else if (strcmp(k, "cheat_god") == 0) {
                g_godRestore = atoi(v) != 0;   /* applied once a player exists */
            } else if (strcmp(k, "cheat_cd") == 0) {
                g_cdOn = atoi(v) != 0;
            } else if (strcmp(k, "cheat_craft") == 0) {
                g_craftOn = atoi(v) != 0;
            } else if (strcmp(k, "tp_beep") == 0) {
                g_tpBeepOn = atoi(v) != 0;
            } else if (strcmp(k, "imgui_clickthrough") == 0) {
                g_imguiClickThrough = atoi(v) != 0;
            } else {
                for (int i = 0; i < LOOT_N; i++)
                    if (strcmp(k, g_lootKeys[i]) == 0)
                        InterlockedExchange(g_lootFlags[i], (LONG)(atoi(v) != 0));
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
    if (g_tpBeepOn) Beep(1600, 60);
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
    settings_save();
    ui_sync_state();
}
static void toggle_speed(void) {
    log_msg("speed: feature shelved for now (unstable on this build)");
    g_speedOn = 0; ui_sync_state(); }
static void toggle_craft(void) { g_craftOn = !g_craftOn;
    log_msg(g_craftOn ? "craft: ON" : "craft: OFF"); settings_save(); ui_sync_state(); }
static void toggle_cd(void)    { g_cdOn = !g_cdOn;
    log_msg(g_cdOn ? "cooldown-skip: ON" : "cooldown-skip: OFF"); settings_save(); ui_sync_state(); }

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

    /* DPS monitor hooks: created but left DISABLED — they are only enabled
     * while the DPS window is visible (see dps_set_active). */
    g_pApplyDamageCM = (void *)GetProcAddress(game, SYM_ApplyDamageCM);
    g_pSubtractLife = (void *)GetProcAddress(game, SYM_SubtractLife);
    g_pExecuteDurationDamage = (void *)GetProcAddress(game, SYM_ExecuteDurationDamage);
    if (g_pApplyDamageCM && g_pSubtractLife && g_pExecuteDurationDamage) {
        int okd = 1;
        if (MH_CreateHook(g_pApplyDamageCM, (void *)&dps_HK_ApplyDamageCM,
                          (void **)&o_ApplyDamageCM) != MH_OK) {
            log_msg("dps: create ApplyDamage failed"); okd = 0;
        }
        if (MH_CreateHook(g_pSubtractLife, (void *)&dps_HK_SubtractLife,
                          (void **)&o_SubtractLife) != MH_OK) {
            log_msg("dps: create SubtractLife failed"); okd = 0;
        }
        if (MH_CreateHook(g_pExecuteDurationDamage,
                          (void *)&dps_HK_ExecuteDurationDamage,
                          (void **)&o_ExecuteDurationDamage) != MH_OK) {
            log_msg("dps: create ExecuteDamage failed"); okd = 0;
        }
        g_dpsHooksReady = okd;
        log_msg(okd ? "dps hooks created (disabled until the window is shown)"
                    : "dps hooks partial - monitoring unavailable");
    } else {
        log_msg("dps: damage symbols missing - monitoring unavailable");
    }
    return ok;
}

/* ================= game window detection =================
 * The worker installs the WH_GETMESSAGE hook on the game's main thread; the
 * Win32 UI also uses this to hand focus back after hiding its windows. */
static HWND g_gameHwnd = NULL;

static BOOL CALLBACK find_game_hwnd_cb(HWND h, LPARAM lp) {
    (void)lp;
    DWORD pid = 0; GetWindowThreadProcessId(h, &pid);
    if (pid == GetCurrentProcessId() && IsWindowVisible(h)
        && !ui_owns_window(h)
        && GetWindow(h, GW_OWNER) == NULL && IsWindowEnabled(h)) {
        g_gameHwnd = h;
        return FALSE;
    }
    return TRUE;
}

HWND gda_game_hwnd(void) {
    if (!g_gameHwnd) EnumWindows(find_game_hwnd_cb, 0);
    return g_gameHwnd;
}

void gda_focus_game(void) {
    gda_game_hwnd();
    if (g_gameHwnd) SetForegroundWindow(g_gameHwnd);
}

/* ================= world position + area name (Engine.dll, game thread only) =================
 * Entity::GetCoords returns region-relative WorldCoords; WorldVec3::
 * GetWorldPosition folds in the region's world offset and returns the absolute
 * Vec3 accepted by InitiatePlayerTeleport — this replaces the old calibrated
 * memory scan, which could latch onto a map-relative float triple.
 * Area names: Engine::GetAreaNameTag -> LocalizationManager, falling back to
 * GameInfo::GetLevelName, then the raw tag. Engine member calls need the real
 * Engine* from Engine.dll's exported GAME::gEngine — the GameEngine* resolved
 * from Game.dll is not guaranteed to share its Engine base at offset zero. */
static int g_markN = 0;              /* mark counter for auto names */
/* g_areaW / g_haveArea are declared with the position cache above */

static int read_player_world_position(float *x, float *y, float *z) {
    unsigned char world_coords[64] __attribute__((aligned(16)));
    float world_position[4] __attribute__((aligned(16)));
    void *player = get_player();

    if (!player || !g_fnGetCoords || !g_fnGetWorldPosition)
        return 0;
    memset(world_coords, 0, sizeof(world_coords));
    memset(world_position, 0, sizeof(world_position));
    g_fnGetCoords(player, world_coords);
    g_fnGetWorldPosition(world_coords, world_position);
    *x = world_position[0];
    *y = world_position[1];
    *z = world_position[2];
    return 1;
}

static int copy_msvc_string(const void *string_object, char *out,
    SIZE_T out_count) {
    /* Engine.dll was built with Microsoft's std::string ABI: a 16-byte SSO
     * union followed by size and capacity. We build with llvm-mingw, so copy
     * the returned const reference instead of touching the C++ type. */
    const unsigned char *raw = (const unsigned char *)string_object;
    const char *data;
    SIZE_T size;
    SIZE_T capacity;

    if (!raw || !out || out_count < 2)
        return 0;
    memcpy(&size, raw + 16, sizeof(size));
    memcpy(&capacity, raw + 16 + sizeof(size), sizeof(capacity));
    if (!size || size >= out_count || capacity < size || capacity > 0x100000)
        return 0;
    if (capacity < 16) {
        data = (const char *)raw;
    } else {
        memcpy(&data, raw, sizeof(data));
        if (!data)
            return 0;
    }
    memcpy(out, data, size);
    out[size] = '\0';
    return 1;
}

static int game_string_to_wide(const void *string_object, wchar_t *out,
    int out_count) {
    char text[512];
    int written;

    if (!copy_msvc_string(string_object, text, sizeof(text)))
        return 0;
    written = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text, -1,
        out, out_count);
    if (!written)
        written = MultiByteToWideChar(CP_ACP, 0, text, -1, out, out_count);
    if (!written) {
        out[0] = L'\0';
        return 0;
    }
    out[out_count - 1] = L'\0';
    return out[0] != L'\0';
}

static int read_current_area_name(wchar_t *out, int out_count) {
    char tag[256];
    const void *tag_string = NULL;
    void *engine;
    void *localization;
    const wchar_t *localized;

    if (!out || out_count < 2)
        return 0;
    out[0] = L'\0';

    /* Prefer Engine.dll's exported GAME::gEngine; the GameEngine* from
     * Game.dll is only a last-resort fallback (its Engine base may not be at
     * offset zero, which is what made map names wrong before). */
    engine = g_pEngineGlobal ? *g_pEngineGlobal : NULL;
    if (!engine && g_pGameEngine)
        engine = *g_pGameEngine;
    if (!engine)
        return 0;

    if (g_fnGetAreaNameTag) {
        tag_string = g_fnGetAreaNameTag(engine);
        if (copy_msvc_string(tag_string, tag, sizeof(tag)) &&
            g_fnLocalizationInstance && g_fnLocalizeWithoutParams) {
            localization = g_fnLocalizationInstance();
            localized = localization
                ? g_fnLocalizeWithoutParams(localization, tag) : NULL;
            if (localized && localized[0]) {
                lstrcpynW(out, localized, out_count);
                if (out[0])
                    return 1;
            }
        }
    }

    /* Some maps do not expose an area tag at all times. Fall back to the
     * current level name so the UI never drops the map field completely. */
    if (g_fnGetGameInfo && g_fnGetLevelName) {
        void *game_info = g_fnGetGameInfo(engine);
        const void *level_name = game_info ? g_fnGetLevelName(game_info) : NULL;
        if (game_string_to_wide(level_name, out, out_count))
            return 1;
    }

    /* If localization failed but an area tag exists, the raw tag is still more
     * useful for debugging than omitting the map name altogether. */
    return game_string_to_wide(tag_string, out, out_count);
}

/* truncate a UTF-8 string to max bytes without splitting a character */
static void utf8_trunc_copy(char *dst, const char *src, int max) {
    int n = (int)strlen(src);
    if (n > max) {
        n = max;
        while (n > 0 && ((unsigned char)src[n] & 0xC0) == 0x80) n--;
    }
    memcpy(dst, src, n);
    dst[n] = 0;
}

/* game-thread pump: refresh the cached world position (every message, cheap),
 * the localized area name (throttled to ~2 Hz) and the player identity cache
 * used by the DPS classifier — all for the GUI thread */
static void game_thread_refresh_pos_area(void) {
    float x, y, z;
    {
        void *pl = get_player();
        g_dps_player = pl;
        if (pl && g_fnGetObjectId)
            InterlockedExchange(&g_player_object_id,
                                (LONG)g_fnGetObjectId(pl));
    }
    if (read_player_world_position(&x, &y, &z)) {
        g_px = x; g_py = y; g_pz = z; g_havePos = 1;
    } else {
        g_havePos = 0;
    }
    {
        static DWORD last_area_ms;
        DWORD now = GetTickCount();
        if ((DWORD)(now - last_area_ms) > 500) {
            last_area_ms = now;
            g_haveArea = read_current_area_name(g_areaW, 128);
        }
    }
}

/* runs on the game thread: read the absolute world position fresh, then ask
 * the GUI thread (which owns the controls) to do the actual append */
static void add_current_pos(void) {
    float x, y, z;
    if (!read_player_world_position(&x, &y, &z)) { log_msg("addpos: player not ready"); return; }
    g_px = x; g_py = y; g_pz = z; g_havePos = 1; g_addFlag = 1;
}

/* position / area accessors for the UI threads ---------------- */
static volatile long g_pending;      /* defined with the game-thread section */

int gda_cached_position(float *x, float *y, float *z) {
    if (!g_havePos) return 0;
    *x = g_px; *y = g_py; *z = g_pz;
    return 1;
}

int gda_have_pos(void) { return g_havePos != 0; }
int gda_have_engine_syms(void) { return g_haveEngineSyms != 0; }

int gda_area_name(wchar_t *out, int out_count) {
    if (!g_haveArea || !g_areaW[0]) return 0;
    lstrcpynW(out, g_areaW, out_count);
    return out[0] != L'\0';
}

int gda_request_add_pos(void) {
    if (g_havePos) return 1;
    InterlockedOr(&g_pending, 1L << A_ADDPOS);   /* read on the game thread */
    return 0;
}

int gda_take_add_completed(float *x, float *y, float *z) {
    if (!g_addFlag || !g_havePos) return 0;
    g_addFlag = 0;
    return gda_cached_position(x, y, z);
}

/* core append: derive the name ("current map-"), pick the category, write
 * coords.ini and reload the table. The owning UI refreshes itself through
 * ui_on_coords_changed(). */
int gda_append_position(float x, float y, float z, const char *cat_utf8,
                        char *cat_out, int cat_out_sz, int *out_idx) {
    char cat[64];
    char name[96];
    char utf8area[128];
    int have_area = g_haveArea && g_areaW[0]
        && WideCharToMultiByte(CP_UTF8, 0, g_areaW, -1, utf8area,
                               sizeof(utf8area), NULL, NULL) > 0;

    /* category: explicit request wins; otherwise group by the actual current
     * map instead of a generic "自定义" bucket */
    if (cat_utf8 && cat_utf8[0]) {
        utf8_trunc_copy(cat, cat_utf8, 60);
    } else if (have_area) {
        utf8_trunc_copy(cat, utf8area, 60);
    } else {
        strcpy(cat, "\xe8\x87\xaa\xe5\xae\x9a\xe4\xb9\x89");   /* 自定义 */
    }

    /* name: strictly "current map + "-" (never user input); without a map
     * name fall back to an auto-incrementing 标记-N */
    if (have_area) {
        utf8_trunc_copy(name, utf8area, 80);
        strcat(name, "-");
    } else {
        _snprintf(name, sizeof(name), "\xe6\xa0\x87\xe8\xae\xb0-%d", ++g_markN);
    }
    /* insert right after this category's last entry (append when the
     * category is new) so indices inside the category stay continuous */
    int pos = g_ncoords;
    for (int i = g_ncoords - 1; i >= 0; --i) {
        if (strcmp(g_coords[i].cat, cat) == 0) { pos = i + 1; break; }
    }
    if (g_ncoords >= 1024) { log_msg("addpos: table full"); return 0; }
    memmove(&g_coords[pos + 1], &g_coords[pos],
            sizeof(Coord) * (size_t)(g_ncoords - pos));
    memset(&g_coords[pos], 0, sizeof(Coord));
    strncpy(g_coords[pos].name, name, sizeof(g_coords[pos].name) - 1);
    MultiByteToWideChar(CP_UTF8, 0, g_coords[pos].name, -1, g_coords[pos].wname, 96);
    strncpy(g_coords[pos].cat, cat, sizeof(g_coords[pos].cat) - 1);
    MultiByteToWideChar(CP_UTF8, 0, g_coords[pos].cat, -1, g_coords[pos].wcat, 64);
    g_coords[pos].x = x; g_coords[pos].y = y; g_coords[pos].z = z;
    g_coords[pos].flag[0] = 0;
    g_ncoords++;

    char m[192];
    _snprintf(m, sizeof(m), "addpos: #%d %s (%.1f,%.1f,%.1f) -> [%s]",
              pos + 1, name, x, y, z, cat);
    log_msg(m);
    settings_save();
    save_coords();
    /* a new category needs to appear in the category table */
    {
        int found = 0;
        for (int i = 0; i < g_ncats; i++)
            if (strcmp(g_catsA[i], cat) == 0) { found = 1; break; }
        if (!found && g_ncats < 64) {
            strcpy(g_catsA[g_ncats], cat);
            MultiByteToWideChar(CP_UTF8, 0, cat, -1, g_catsW[g_ncats], 64);
            g_ncats++;
        }
    }
    if (cat_out && cat_out_sz > 0)
        utf8_trunc_copy(cat_out, cat, cat_out_sz - 1);
    if (out_idx) *out_idx = pos;
    ui_on_coords_changed();
    return 1;
}

/* rewrite coords.ini from the in-memory table (persist renames) */
void save_coords(void) {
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
        ui_update_status();
        if (g_godRestore) {
            g_godRestore = 0;
            apply_god(1);            /* re-apply persisted god mode */
        }
    }
    if (bits & PBIT(A_SPEED)) toggle_speed();
    if (bits & PBIT(A_GOD))   apply_god(!g_godOn);
    if (bits & PBIT(A_CD))    toggle_cd();
    if (bits & PBIT(A_CRAFT)) toggle_craft();
    if (bits & PBIT(A_ADDPOS)) add_current_pos();
    if (g_ncoords > 0) {
        if (bits & PBIT(A_TP_CUR))  teleport_idx(g_cur);
        if (bits & PBIT(A_TP_NEXT)) { g_cur = (g_cur + 1) % g_ncoords; ui_update_status(); teleport_idx(g_cur); }
        if (bits & PBIT(A_TP_PREV)) { g_cur = (g_cur - 1 + g_ncoords) % g_ncoords; ui_update_status(); teleport_idx(g_cur); }
        if (bits & PBIT(A_TP_P10))  { g_cur = (g_cur + 10) % g_ncoords; ui_update_status(); teleport_idx(g_cur); }
    }
    if ((bits & P_SEL) && g_selIdx >= 0 && g_selIdx < g_ncoords) {
        g_cur = (int)g_selIdx;
        ui_update_status();
        teleport_idx(g_cur);
    }
}

static LRESULT CALLBACK game_msg_proc(int code, WPARAM w, LPARAM l) {
    if (code >= 0) {
        game_thread_refresh_pos_area();
        long bits = InterlockedExchange(&g_pending, 0);
        if (bits || !g_logged_ready) exec_actions(bits);
    }
    return CallNextHookEx(g_gameHook, code, w, l);
}

void gda_teleport_async(int global_idx) {
    if (global_idx < 0 || global_idx >= g_ncoords) return;
    g_selIdx = global_idx;                     /* executed on the game thread */
    InterlockedOr(&g_pending, P_SEL);
}

void gda_latch(int action) {                   /* executed on the game thread */
    if (action < 0 || action >= N_ACT) return;
    InterlockedOr(&g_pending, PBIT(action));
}

/* ================= DPS presentation API (UI-agnostic) ================= */
const wchar_t *gda_dps_row_wname(int phase, unsigned type) {
    return damage_phase_wname(phase ? DAMAGE_DOT : DAMAGE_DIRECT, type);
}

const wchar_t *gda_dps_meter_wname(int meter) {
    return meter_wname((MeterKind)meter);
}

int  gda_dps_hooks_ok(void)    { return g_dpsHooksReady; }
void gda_dps_set_active(int on) { dps_set_active(on); }
void gda_dps_reset(void)       { reset_stats(); }
int  gda_dps_identity_ok(void) { return g_identity_symbols_ready; }

int gda_dps_mitigated(void) {
    return InterlockedCompareExchange(&g_use_mitigated, 0, 0) != 0;
}
void gda_dps_set_mitigated(int on) {
    InterlockedExchange(&g_use_mitigated, on ? 1 : 0);
    reset_stats();   /* never mix RAW and mitigated totals */
    log_msg(on ? "damage stream changed: mitigated" : "damage stream changed: raw");
}

int gda_dps_true_env(void) {
    return InterlockedCompareExchange(&g_show_true_environment, 0, 0) != 0;
}
void gda_dps_set_true_env(int on) {
    InterlockedExchange(&g_show_true_environment, on ? 1 : 0);
    reset_stats();
}

/* Builds pre-sorted per-meter row tables (total damage, descending) under the
 * meter lock; both UIs render straight from this snapshot. */
int gda_dps_snapshot(GdaDpsMeterView out[GDA_DPS_METERS]) {
    MeterView views[METER_COUNT];
    DWORD now = GetTickCount();
    unsigned i, phase, m;

    if (!out) return 0;
    EnterCriticalSection(&g_dps_cs);
    for (i = 0; i < METER_COUNT; ++i)
        meter_make_view_locked(&g_meters[i], now, &views[i]);
    LeaveCriticalSection(&g_dps_cs);

    for (m = 0; m < METER_COUNT && m < GDA_DPS_METERS; ++m) {
        GdaDpsMeterView *v = &out[m];
        const MeterView *src = &views[m];
        unsigned row_count = 0;
        v->row_count = 0;
        v->total_dps = src->total_dps;
        v->best_total_dps = src->best_total_dps;
        v->total_damage = src->total_damage;
        v->active_span_ms = src->active_span_ms;
        v->event_count = src->event_count;

        /* DPYes's type order is the stable tie-breaker; rank rows by total */
        for (i = 0; i < DPS_TYPE_COUNT; ++i) {
            unsigned type = g_type_order[i];
            for (phase = 0; phase < DAMAGE_PHASE_COUNT; ++phase) {
                GdaDpsRow *row;
                if (src->dps[phase][type] <= 0.05f &&
                    src->best_dps[phase][type] <= 0.05f &&
                    src->type_total[phase][type] <= 0.5)
                    continue;
                row = &v->rows[row_count++];
                row->phase = (int)phase;
                row->type = type;
                row->dps = src->dps[phase][type];
                row->best_dps = src->best_dps[phase][type];
                row->total = src->type_total[phase][type];
            }
        }
        v->row_count = (int)row_count;
        for (i = 1; i < row_count; ++i) {   /* stable insertion sort */
            GdaDpsRow key = v->rows[i];
            unsigned j = i;
            while (j > 0 && v->rows[j - 1].total < key.total) {
                v->rows[j] = v->rows[j - 1];
                --j;
            }
            v->rows[j] = key;
        }
    }
    return 1;
}

/* ================= hotkey polling (core) ================= */
int gda_hk_down(int action) {
    HK *h = &g_hk[action];
    if (!h->vk) return 0;
    if ((h->mod & HK_CTRL)  && !(GetAsyncKeyState(VK_CONTROL) & 0x8000)) return 0;
    if ((h->mod & HK_ALT)   && !(GetAsyncKeyState(VK_MENU)    & 0x8000)) return 0;
    if ((h->mod & HK_SHIFT) && !(GetAsyncKeyState(VK_SHIFT)   & 0x8000)) return 0;
    return (GetAsyncKeyState(h->vk) & 0x8000) != 0;
}

static int vk_is_modifier(int vk) {
    return vk == VK_CONTROL || vk == VK_MENU || vk == VK_SHIFT;
}

static int g_capAction = -1;        /* hotkey-capture mode */

int gda_capture_action(void) { return g_capAction; }

void gda_begin_capture(int action) {
    g_capAction = action;
    ui_on_hotkeys_changed();
}

/* capture-mode: wait for a non-modifier key; Esc cancels */
static void poll_capture(void) {
    if (GetAsyncKeyState(VK_ESCAPE) & 0x8000) {
        g_capAction = -1; ui_on_hotkeys_changed(); return;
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
            ui_on_hotkeys_changed();
            return;
        }
    }
}

/* per-tick hotkey pump shared by both UI flavors: capture mode first, then
 * the action hotkeys (latched to the game thread when available, executed
 * directly as a fallback otherwise). Window toggles (A_PANEL / A_DPS) are
 * UI-specific and checked by each flavor itself via gda_hk_down(). */
void gda_poll_hotkeys(void) {
    if (g_capAction >= 0) { poll_capture(); return; }

    #define DO_EDGE(act, stmt) do { \
        static int prev_ = 0; \
        int now_ = gda_hk_down(act); \
        if (now_ && !prev_) { stmt; } \
        prev_ = now_; \
    } while (0)
    if (g_hookReady) {
        DO_EDGE(A_SPEED, InterlockedOr(&g_pending, PBIT(A_SPEED)));
        DO_EDGE(A_GOD,   InterlockedOr(&g_pending, PBIT(A_GOD)));
        DO_EDGE(A_CD,    InterlockedOr(&g_pending, PBIT(A_CD)));
        DO_EDGE(A_CRAFT, InterlockedOr(&g_pending, PBIT(A_CRAFT)));
        DO_EDGE(A_ADDPOS,  InterlockedOr(&g_pending, PBIT(A_ADDPOS)));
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
        ui_update_status();
        if (g_godRestore) {
            g_godRestore = 0;
            apply_god(1);            /* re-apply persisted god mode */
        }
    }
    DO_EDGE(A_SPEED, toggle_speed());
    DO_EDGE(A_GOD,   apply_god(!g_godOn));
    DO_EDGE(A_CD,    toggle_cd());
    DO_EDGE(A_CRAFT, toggle_craft());
    if (g_ncoords > 0) {
        DO_EDGE(A_TP_CUR,  teleport_idx(g_cur));
        DO_EDGE(A_TP_NEXT, (g_cur = (g_cur + 1) % g_ncoords, ui_update_status(), teleport_idx(g_cur)));
        DO_EDGE(A_TP_PREV, (g_cur = (g_cur - 1 + g_ncoords) % g_ncoords, ui_update_status(), teleport_idx(g_cur)));
        DO_EDGE(A_TP_P10,  (g_cur = (g_cur + 10) % g_ncoords, ui_update_status(), teleport_idx(g_cur)));
    }
    #undef DO_EDGE
}

/* ================= worker ================= */
static DWORD WINAPI worker(LPVOID _) {
    (void)_;
    load_paths_cfg();
    log_msg(GD_ARCH_LABEL " attached (" __DATE__ ").");
    InitCommonControls();

    HMODULE game = NULL, engineDll = NULL;
    for (int i = 0; i < 60 && (!game || !engineDll); ++i) {
        if (!game) game = GetModuleHandleW(L"Game.dll");
        if (!engineDll) engineDll = GetModuleHandleW(L"Engine.dll");
        if (!game || !engineDll) Sleep(1000);
    }
    if (!game) { log_msg("Game.dll not found after 60s"); return 1; }
    log_hex("Game.dll base", (DWORD)(DWORD_PTR)game);

    g_pGameEngine      = (void **)GetProcAddress(game, SYM_gGameEngine);
    g_GetMainPlayer    = (FnGetMainPlayer)GetProcAddress(game, SYM_GetMainPlayer);
    g_InitiateTeleport = (FnInitiateTeleport)GetProcAddress(game, SYM_InitiateTeleport);
    g_SetGod           = (FnSetGod)GetProcAddress(game, SYM_SetGod);
    if (!g_pGameEngine || !g_InitiateTeleport) { log_msg("FATAL: core symbols missing"); return 1; }
    log_hex("gGameEngine", (DWORD)(DWORD_PTR)g_pGameEngine);

    /* DPS identity helpers (optional: degrade to more "other" meter hits) */
    g_fnGetAttackerIdCM = (FnGetUInt)gd_resolve(game,
        SYM_GetAttackerIdCM, "CombatManager::GetAttackerId");
    g_fnGetMasterAttackerDps = (FnGetMasterAttacker)gd_resolve(game,
        SYM_GetMasterAttacker, "GameEngine::GetMasterAttacker");

    /* Engine.dll readers for absolute world position + accurate map names.
     * Optional: teleport still works without them, position/map features
     * degrade (see update_addpos_status). */
    if (engineDll) {
        log_hex("Engine.dll base", (DWORD)(DWORD_PTR)engineDll);
        g_fnGetCoords = (FnGetCoords)gd_resolve(engineDll,
            SYM_GetCoords, "Engine.dll!Entity::GetCoords");
        g_fnGetWorldPosition = (FnGetWorldPosition)gd_resolve(engineDll,
            SYM_GetWorldPosition, "Engine.dll!WorldVec3::GetWorldPosition");
        g_fnGetAreaNameTag = (FnGetAreaNameTag)gd_resolve(engineDll,
            SYM_GetAreaNameTag, "Engine.dll!Engine::GetAreaNameTag");
        g_fnLocalizationInstance = (FnLocalizationInstance)gd_resolve(engineDll,
            SYM_LocalizationInstance, "Engine.dll!LocalizationManager::Instance");
        g_fnLocalizeWithoutParams = (FnLocalizeNoParams)gd_resolve(engineDll,
            SYM_LocalizeNoParams,
            "Engine.dll!LocalizationManager::LocalizeWithoutParams");
        g_pEngineGlobal = (void **)gd_resolve(engineDll,
            SYM_EngineGlobal, "Engine.dll!GAME::gEngine");
        g_fnGetGameInfo = (FnGetPointer)gd_resolve(engineDll,
            SYM_GetGameInfo, "Engine.dll!Engine::GetGameInfo");
        g_fnGetLevelName = (FnGetStringReference)gd_resolve(engineDll,
            SYM_GetLevelName, "Engine.dll!GameInfo::GetLevelName");
        g_fnGetObjectId = (FnGetUInt)gd_resolve(engineDll,
            SYM_GetObjectId, "Engine.dll!Object::GetObjectId");
    } else {
        log_msg("WARN: Engine.dll not found; world position / area name unavailable");
    }
    g_haveEngineSyms = g_fnGetCoords && g_fnGetWorldPosition;
    g_identity_symbols_ready = g_fnGetAttackerIdCM && g_fnGetObjectId &&
        g_fnGetMasterAttackerDps;

    load_coords();
    settings_load();
    install_hooks(game);
    autoloot_initialize(game);
    ui_init(GetModuleHandleW(NULL));   /* flavor-specific UI (win / imgui) */

    /* install the WH_GETMESSAGE hook on the game's main thread so ALL game
     * calls execute there (see "game-thread execution" section) */
    for (int i = 0; i < 120 && !g_gameHwnd; i++) {   /* up to ~60s for the window */
        gda_game_hwnd();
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
        InitializeCriticalSection(&g_dps_cs);
        g_context_tls = TlsAlloc();
        {
            unsigned i;
            for (i = 0; i < DPS_TYPE_COUNT; ++i)
                _snwprintf(g_unknown_type_names[i], 16, L"类型%u", i);
        }
        DisableThreadLibraryCalls(hMod);
        HANDLE h = CreateThread(NULL, 0, worker, NULL, 0, NULL);
        if (h) CloseHandle(h);
    }
    return TRUE;
}
