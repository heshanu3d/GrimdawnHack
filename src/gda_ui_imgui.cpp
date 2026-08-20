/* gda_ui_imgui.cpp — in-game Dear ImGui UI flavor (gda.imgui.x86/x64.dll).
 *
 * Reimplements the whole Win32 UI inside the game: the tabbed control panel
 * (teleport points / advanced features / settings) and the DPS monitor
 * window. All game-facing work goes through the shared gda_core.c API; this
 * file only draws state and forwards user actions.
 *
 * The panel is hidden until its hotkey (settings, default F1); the DPS window
 * likewise (default F9). While the DPS window is hidden its damage hooks stay
 * disabled (gda_dps_set_active), exactly like the Win32 flavor.
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

extern "C" {
#include "gda_core.h"
#include "gda_imgui_overlay.h"
}

#include "imgui.h"

#include <cstdio>
#include <cstring>

/* ================= HUD installation =================
 * The imgui flavor draws its own in-game panel; the managed flavors
 * (winform / wpf) disable it and run the panel in an external window while
 * keeping this HUD (anchor strip + DPS monitor) inside the game. */
static bool s_panelEnabled = true;   /* in-game control panel */

extern "C" void gda_imgui_set_panel_enabled(int v) { s_panelEnabled = v != 0; }

extern "C" void gda_imgui_hud_install(void) {
    if (gda_imgui_overlay_install_hooks())
        log_msg("ImGui overlay: DirectX render hooks installed (in-game UI)");
    else
        log_msg("WARN: ImGui overlay DirectX hooks were not installed");
}

/* ================= helpers ================= */

static void wide_to_utf8(const wchar_t *w, char *out, int n) {
    if (!w) { out[0] = 0; return; }
    WideCharToMultiByte(CP_UTF8, 0, w, -1, out, n, NULL, NULL);
    out[n - 1] = 0;
}

/* ================= window state ================= */

static bool s_panel = false;        /* control panel visible */
static bool s_dps = false;          /* DPS window visible (hooks enabled) */
static int  s_catSel = 0;           /* 0 = 全部, else category index + 1 */
static int  s_coordSel = -1;        /* selected global coord index */
static char s_nameBuf[96] = "";     /* rename buffer (UTF-8) */

static void toggle_dps(void) {
    if (s_dps) {
        s_dps = false;
        gda_dps_set_active(0);
        log_msg("dps: monitoring stopped (window hidden)");
    } else {
        if (!gda_dps_hooks_ok()) {
            log_msg("dps: hooks unavailable - see log");
            Beep(400, 80);
            return;
        }
        s_dps = true;
        gda_dps_set_active(1);
        log_msg("dps: monitoring started");
    }
}

/* append at the player position using the selected category; afterwards stay
 * in the category the entry went to and select the new entry (its index is
 * continuous with the category's previous last entry) */
static void finish_add(float x, float y, float z) {
    char used[64];
    int idx = -1;
    const char *cat = s_catSel > 0 && s_catSel <= g_ncats
                          ? g_catsA[s_catSel - 1] : NULL;
    if (!gda_append_position(x, y, z, cat, used, sizeof(used), &idx))
        return;
    s_catSel = 0;
    for (int i = 0; i < g_ncats; i++)
        if (strcmp(g_catsA[i], used) == 0) { s_catSel = i + 1; break; }
    s_coordSel = idx;
    strncpy(s_nameBuf, g_coords[idx].name, sizeof(s_nameBuf) - 1);
    s_nameBuf[sizeof(s_nameBuf) - 1] = 0;
    Beep(1400, 60);
}

static void add_position_ui(void) {
    float x, y, z;
    if (gda_cached_position(&x, &y, &z))
        finish_add(x, y, z);
    else
        gda_request_add_pos();   /* completes on a later frame */
}

/* per-frame pump: hotkeys + deferred "add current position" completions */
static void frame_poll(void) {
    /* a game-thread add (hotkey) may have completed; consume it first so it
     * works even while a text field has keyboard focus. Managed flavors
     * (winform/wpf) disable the in-game panel and must NOT consume it here —
     * their C# timer picks it up through gdaui_add_completed together with
     * the panel's selected category. */
    if (s_panelEnabled) {
        float x, y, z;
        if (gda_take_add_completed(&x, &y, &z)) finish_add(x, y, z);
    }

    ImGuiIO &io = ImGui::GetIO();

    /* don't fight ImGui over the keyboard while a text field has focus */
    if (!io.WantCaptureKeyboard) {
        if (gda_capture_action() >= 0) {
            gda_poll_hotkeys();     /* capture mode only */
            return;
        }
        static bool prevP = false, prevD = false;
        bool p = s_panelEnabled && gda_hk_down(A_PANEL) != 0;
        bool d = gda_hk_down(A_DPS) != 0;
        if (p && !prevP) s_panel = !s_panel;
        if (d && !prevD) toggle_dps();
        prevP = p;
        prevD = d;
        gda_poll_hotkeys();
    }
}

/* ================= teleport tab ================= */

static void draw_info_bar(void) {
    char area[192];
    wchar_t areaW[128];
    float x, y, z;
    bool hp = gda_cached_position(&x, &y, &z) != 0;
    bool ha = gda_area_name(areaW, 128) != 0;
    if (ha) wide_to_utf8(areaW, area, sizeof(area));
    else area[0] = 0;

    if (hp && ha)      ImGui::TextColored(ImVec4(0.45f, 0.85f, 1.0f, 1.0f),
                          "地图 %s   世界坐标 X %.1f  Y %.1f  Z %.1f",
                          area, x, y, z);
    else if (hp)       ImGui::TextColored(ImVec4(0.45f, 0.85f, 1.0f, 1.0f),
                          "世界坐标 X %.1f  Y %.1f  Z %.1f（地图名暂不可用）",
                          x, y, z);
    else if (ha)       ImGui::Text("地图 %s   坐标暂不可用", area);
    else               ImGui::TextDisabled("等待角色载入…");
}

static void draw_teleport_tab(void) {
    draw_info_bar();
    ImGui::Spacing();

    /* left: categories; right: coords of the selected category */
    float footer = 156.0f;
    if (ImGui::BeginChild("cats", ImVec2(210.0f, -footer), true)) {
        char label[200];
        snprintf(label, sizeof(label), "全部 (%d)", g_ncoords);
        if (ImGui::Selectable(label, s_catSel == 0)) s_catSel = 0;
        for (int i = 0; i < g_ncats; i++) {
            int cnt = 0;
            for (int j = 0; j < g_ncoords; j++)
                if (wcscmp(g_coords[j].wcat, g_catsW[i]) == 0) cnt++;
            snprintf(label, sizeof(label), "%s (%d)", g_catsA[i], cnt);
            if (ImGui::Selectable(label, s_catSel == i + 1)) {
                s_catSel = i + 1;
                s_coordSel = -1;
            }
        }
    }
    ImGui::EndChild();

    ImGui::SameLine();
    if (ImGui::BeginChild("coords", ImVec2(0.0f, -footer), true)) {
        char label[256];
        int shown = 0;
        for (int i = 0; i < g_ncoords; i++) {
            if (s_catSel > 0 && wcscmp(g_coords[i].wcat, g_catsW[s_catSel - 1]) != 0)
                continue;
            snprintf(label, sizeof(label), "[%d] %s  (%.1f, %.1f, %.1f)",
                     i + 1, g_coords[i].name, g_coords[i].x, g_coords[i].y,
                     g_coords[i].z);
            if (ImGui::Selectable(label, s_coordSel == i)) {
                s_coordSel = i;
                strncpy(s_nameBuf, g_coords[i].name, sizeof(s_nameBuf) - 1);
                s_nameBuf[sizeof(s_nameBuf) - 1] = 0;
            }
            if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(0)) {
                gda_teleport_async(i);
                s_panel = false;
            }
            shown++;
        }
        if (!shown) ImGui::TextDisabled("（该分类暂无坐标）");
    }
    ImGui::EndChild();

    /* row 1: big sky-blue teleport button, alone */
    ImGui::PushStyleColor(ImGuiCol_Button,        ImVec4(0.53f, 0.81f, 0.92f, 1.0f));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.62f, 0.87f, 0.97f, 1.0f));
    ImGui::PushStyleColor(ImGuiCol_ButtonActive,  ImVec4(0.40f, 0.69f, 0.84f, 1.0f));
    bool tp = ImGui::Button("传  送", ImVec2(170.0f, 52.0f));
    ImGui::PopStyleColor(3);
    if (tp && s_coordSel >= 0 && s_coordSel < g_ncoords) {
        gda_teleport_async(s_coordSel);
        s_panel = false;
    }

    /* row 2: add-position + name input + edit + reload */
    if (ImGui::Button("添加当前位置", ImVec2(130.0f, 34.0f))) {
        add_position_ui();
    }
    ImGui::SameLine();
    ImGui::SetNextItemWidth(300.0f);
    ImGui::InputTextWithHint("##name", "名称", s_nameBuf, sizeof(s_nameBuf));
    ImGui::SameLine();
    if (ImGui::Button("Edit", ImVec2(70.0f, 34.0f))) {
        if (s_coordSel >= 0 && s_coordSel < g_ncoords) {
            Coord *c = &g_coords[s_coordSel];
            strncpy(c->name, s_nameBuf, sizeof(c->name) - 1);
            c->name[sizeof(c->name) - 1] = 0;
            MultiByteToWideChar(CP_UTF8, 0, c->name, -1, c->wname, 96);
            float x, y, z;
            if (gda_cached_position(&x, &y, &z)) {   /* move point to player */
                c->x = x; c->y = y; c->z = z;
                char m[192];
                snprintf(m, sizeof(m),
                         "edit: [%d] moved to current position (%.1f,%.1f,%.1f)",
                         s_coordSel, x, y, z);
                log_msg(m);
            }
            save_coords();
            Beep(1500, 40);
        }
    }
    ImGui::SameLine();
    if (ImGui::Button("重载", ImVec2(70.0f, 34.0f))) load_coords();

    /* row 3: delete + status */
    if (ImGui::Button("删除选中", ImVec2(110.0f, 30.0f))) {
        if (s_coordSel >= 0 && s_coordSel < g_ncoords) {
            char m[160];
            /* remember the deleted entry's position inside the current view */
            const wchar_t *filter = s_catSel > 0 && s_catSel <= g_ncats
                                        ? g_catsW[s_catSel - 1] : NULL;
            int posInList = 0;
            for (int i = 0; i < s_coordSel; i++)
                if (!filter || wcscmp(g_coords[i].wcat, filter) == 0) posInList++;
            snprintf(m, sizeof(m), "del: [%d] %s", s_coordSel, g_coords[s_coordSel].name);
            log_msg(m);
            for (int i = s_coordSel; i < g_ncoords - 1; i++) g_coords[i] = g_coords[i + 1];
            g_ncoords--;
            if (g_cur >= g_ncoords && g_ncoords > 0) g_cur = 0;
            save_coords();
            /* select the next entry of this group; when the last one was
             * deleted, select the group's new last entry */
            s_coordSel = -1;
            {
                int count = 0, seen = 0, p;
                for (int i = 0; i < g_ncoords; i++)
                    if (!filter || wcscmp(g_coords[i].wcat, filter) == 0) count++;
                p = posInList < count ? posInList : count - 1;
                for (int i = 0; i < g_ncoords && p >= 0; i++) {
                    if (!filter || wcscmp(g_coords[i].wcat, filter) == 0) {
                        if (seen == p) { s_coordSel = i; break; }
                        seen++;
                    }
                }
            }
            if (s_coordSel >= 0) {
                strncpy(s_nameBuf, g_coords[s_coordSel].name, sizeof(s_nameBuf) - 1);
                s_nameBuf[sizeof(s_nameBuf) - 1] = 0;
            }
            Beep(700, 50);
        }
    }
    ImGui::SameLine();
    ImGui::TextDisabled("%s", gda_have_pos() ? "坐标读取就绪（世界坐标）"
                        : gda_have_engine_syms()
                            ? "等待角色载入后读取世界坐标"
                            : "坐标读取不可用：Engine.dll 符号未解析（详见日志）");
}

/* ================= advanced tab ================= */

static const char *const s_lootLabels[GDA_LOOT_N] = {
    "启用自动拾取（半径 3 米）",
    "文献", "蓝图", "组件/遗物", "金币/药水等", "任务物品",
    "稀有/史诗/传奇装备", "装备使用游戏拾取过滤器"
};

static void cheat_checkbox(const char *label, int action, long state) {
    bool v = state != 0;
    if (ImGui::Checkbox(label, &v))
        gda_latch(action);   /* display refreshes when the game thread runs it */
}

static void draw_advanced_tab(void) {
    ImGui::TextDisabled("点选后自动生效，再点一次关闭");
    ImGui::Spacing();

    bool disabled = true;
    ImGui::BeginDisabled();
    ImGui::Checkbox("移速解锁(已屏蔽)", &disabled);
    ImGui::EndDisabled();
    ImGui::SameLine();
    cheat_checkbox("无敌", A_GOD, g_godOn);
    ImGui::SameLine();
    cheat_checkbox("免冷却", A_CD, g_cdOn);
    ImGui::SameLine();
    cheat_checkbox("制造免材料", A_CRAFT, g_craftOn);

    bool beep = g_tpBeepOn != 0;
    if (ImGui::Checkbox("传送提示音", &beep))
        gda_set_tp_beep(beep);
    ImGui::SameLine();
    bool ct = gda_imgui_click_through() != 0;
    if (ImGui::Checkbox("透传点击事件", &ct))
        gda_set_imgui_click_through(ct);

    ImGui::Spacing();
    ImGui::Separator();
    /* the autoloot group, framed like the Win32 group box */
    ImGui::TextUnformatted("自动拾取");
    ImGui::BeginChild("loot", ImVec2(0.0f, 168.0f), true);
    for (int i = 0; i < GDA_LOOT_N; i++) {
        bool v = gda_loot_flag(i) != 0;
        if (i == 1) ImGui::NewLine();          /* master on its own line */
        else if (i > 1 && i != 6) ImGui::SameLine();
        if (ImGui::Checkbox(s_lootLabels[i], &v))
            gda_set_loot_flag(i, v);
    }
    ImGui::EndChild();
    ImGui::TextDisabled("%s", gda_loot_ready()
        ? "启用后靠近物品自动捡起；分类开关决定拾取范围"
        : "自动拾取不可用：未能补丁 Item vtable（详见日志）");
}

/* ================= settings tab ================= */

static void draw_settings_tab(void) {
    int cap = gda_capture_action();
    if (cap >= 0)
        ImGui::TextColored(ImVec4(1.0f, 0.8f, 0.3f, 1.0f),
                           "正在捕获 [%s] 的新组合键…（Esc 取消）", g_actName[cap]);
    for (int i = 0; i < N_ACT; i++) {
        ImGui::PushID(i);
        ImGui::Text("%s", g_actName[i]);
        ImGui::SameLine(230.0f);
        char d[64];
        gda_hk_disp(i, d, sizeof(d));
        ImGui::TextDisabled("%s", d);
        ImGui::SameLine(430.0f);
        if (ImGui::Button("修改", ImVec2(70.0f, 0.0f)))
            gda_begin_capture(i);
        ImGui::PopID();
    }
    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Text("移速倍率(已屏蔽): %.2f", g_speedMult);
    if (ImGui::Button("保存设置", ImVec2(110.0f, 30.0f))) {
        settings_save();
        log_msg("settings: saved");
    }
}

/* ================= panel window ================= */

static void draw_panel(void) {
    ImGui::SetNextWindowSize(ImVec2(780.0f, 640.0f), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowPos(ImVec2(60.0f, 60.0f), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("gda 控制台（ImGui）", &s_panel, ImGuiWindowFlags_NoCollapse)) {
        ImGui::End();
        return;
    }
    if (ImGui::BeginTabBar("##main")) {
        if (ImGui::BeginTabItem("传送点")) {
            draw_teleport_tab();
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("高级功能")) {
            draw_advanced_tab();
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("设置")) {
            draw_settings_tab();
            ImGui::EndTabItem();
        }
        ImGui::EndTabBar();
    }
    ImGui::End();
}

/* ================= DPS monitor: three independent windows =================
 * F9 shows/hides all of them together; each window covers one meter
 * (player dealt / pet / incoming — "other" is not displayed). Positions and
 * sizes persist through imgui_layout.ini like every other window. */

struct DpsWindowSpec {
    int meter;                 /* GDA meter index */
    const char *title;
    float x, y;                /* FirstUseEver position */
};

static const DpsWindowSpec s_dpsWins[3] = {
    { 0, "DPS·人物输出",   940.0f, 40.0f },
    { 2, "DPS·宠物输出",   940.0f, 400.0f },
    { 1, "DPS·承受伤害",   940.0f, 660.0f },
};

static void draw_dps_meter_window(const DpsWindowSpec *spec,
                                  const GdaDpsMeterView *views,
                                  bool with_controls) {
    const GdaDpsMeterView *v = &views[spec->meter];
    char utf8[64];

    ImGui::SetNextWindowPos(ImVec2(spec->x, spec->y), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize(ImVec2(430.0f, 280.0f), ImGuiCond_FirstUseEver);
    bool open = true;
    /* NoBackground: only the damage data floats over the game view */
    if (!ImGui::Begin(spec->title, &open,
            ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoBackground)) {
        ImGui::End();
    } else {
        if (with_controls) {
            bool mit = gda_dps_mitigated();
            bool tev = gda_dps_true_env();
            if (ImGui::Checkbox("减伤后实际伤害", &mit)) gda_dps_set_mitigated(mit);
            ImGui::SameLine();
            if (ImGui::Checkbox("显示真实环境类型", &tev)) gda_dps_set_true_env(tev);
            ImGui::SameLine();
            if (ImGui::Button("重置 DPS")) {
                gda_dps_reset();
                log_msg("DPS meters reset");
            }
            ImGui::TextDisabled("当前口径：%s（F9 隐藏即停止监控）",
                                gda_dps_mitigated() ? "减伤后实际伤害" : "减伤前 RAW");
            if (!gda_dps_identity_ok())
                ImGui::TextColored(ImVec4(1.0f, 0.6f, 0.3f, 1.0f),
                    "警告：身份分类符号未完整解析，Other 分类可能增多");
        }
        if (ImGui::BeginTable("##meter", 4)) {
            /* plain text header row — table row/header backgrounds would
             * shade the game view behind the stats */
            ImGui::TableNextRow();
            ImGui::TableNextColumn(); ImGui::TextDisabled("类型");
            ImGui::TableNextColumn(); ImGui::TextDisabled("DPS");
            ImGui::TableNextColumn(); ImGui::TextDisabled("Best");
            ImGui::TableNextColumn(); ImGui::TextDisabled("Total");
            for (int r = 0; r < v->row_count; r++) {
                const GdaDpsRow *row = &v->rows[r];
                wide_to_utf8(gda_dps_row_wname(row->phase, row->type),
                             utf8, sizeof(utf8));
                ImGui::TableNextRow();
                ImGui::TableNextColumn(); ImGui::TextUnformatted(utf8);
                ImGui::TableNextColumn(); ImGui::Text("%.0f", row->dps);
                ImGui::TableNextColumn(); ImGui::Text("%.0f", row->best_dps);
                ImGui::TableNextColumn(); ImGui::Text("%.0f", row->total);
            }
            ImGui::TableNextRow();
            ImGui::TableNextColumn(); ImGui::TextUnformatted("合计");
            ImGui::TableNextColumn(); ImGui::Text("%.0f", v->total_dps);
            ImGui::TableNextColumn(); ImGui::Text("%.0f", v->best_total_dps);
            ImGui::TableNextColumn(); ImGui::Text("%.0f  [%u事件/跨度%.1fs]",
                v->total_damage, v->event_count,
                (double)v->active_span_ms / 1000.0);
            ImGui::EndTable();
        }
        if (!v->row_count)
            ImGui::TextDisabled("（暂无伤害）");
        ImGui::End();
    }
    if (!open && s_dps)
        toggle_dps();   /* closing any DPS window hides them all */
}

static void draw_dps_windows(void) {
    static GdaDpsMeterView s_views[GDA_DPS_METERS];
    static DWORD s_lastSnap;
    DWORD now = GetTickCount();
    if (now - s_lastSnap > 200 || !s_lastSnap) {
        s_lastSnap = now;
        gda_dps_snapshot(s_views);
    }
    for (int i = 0; i < 3; i++)
        draw_dps_meter_window(&s_dpsWins[i], s_views, i == 0);
}

/* ================= frame entry (called by the render hooks) ================= */

/* always-on top-left strip mirroring the win flavor's overlay: current
 * teleport anchor. NoInputs so it never steals clicks from the game. */
static void draw_anchor_overlay(void) {
    ImGui::SetNextWindowPos(ImVec2(108.0f, 8.0f), ImGuiCond_FirstUseEver);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
    if (ImGui::Begin("##gda_anchor", nullptr,
            ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoInputs |
            ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_AlwaysAutoResize |
            ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav |
            ImGuiWindowFlags_NoSavedSettings)) {
        char buf[300];
        if (g_ncoords > 0) {
            char name[96 * 3 / 2];
            wide_to_utf8(g_coords[g_cur].wname, name, sizeof(name));
            snprintf(buf, sizeof(buf), "[%d/%d] %s", g_cur + 1, g_ncoords,
                     name);
        } else {
            snprintf(buf, sizeof(buf), "gda: (no coords)");
        }
        ImFont *f = gda_imgui_anchor_font();
        if (f)
            ImGui::PushFont(f);
        ImVec2 sz = ImGui::CalcTextSize(buf);
        ImGui::Dummy(sz);
        ImVec2 p = ImGui::GetItemRectMin();
        ImFont *cf = ImGui::GetFont();
        float fs = ImGui::GetFontSize();
        /* black offset shadow first so the text stays readable on bright
         * game scenes */
        ImGui::GetWindowDrawList()->AddText(cf, fs,
            ImVec2(p.x + 1.5f, p.y + 1.5f), IM_COL32(0, 0, 0, 210), buf);
        ImGui::GetWindowDrawList()->AddText(cf, fs, p,
            IM_COL32(114, 217, 255, 255), buf);
        if (f)
            ImGui::PopFont();
    }
    ImGui::End();
    ImGui::PopStyleVar(2);
}

extern "C" void gda_imgui_frame(const char *renderer_name) {
    (void)renderer_name;
    frame_poll();
    draw_anchor_overlay();
    if (s_panel && s_panelEnabled) draw_panel();
    if (s_dps) draw_dps_windows();
}
