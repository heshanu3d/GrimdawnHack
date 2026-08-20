/* gda_ui_win.c — external Win32 UI flavor (gda.win.x86/x64.dll).
 *
 * Everything game-facing lives in gda_core.c; this file only presents it:
 * the tabbed control panel, the top-left status overlay and the separate DPS
 * monitor window. All game calls go through the core API / pending bits.
 */
#include <windows.h>
#include <commctrl.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "gda_core.h"

#define WM_APP_REFRESH (WM_APP + 1)   /* ask the panel to reload + reselect */

/* ================= windows and controls ================= */
static HWND g_hwndOverlay = NULL, g_hlabel = NULL;
static HWND g_hwndPanel = NULL;
static HWND g_hwndDps = NULL;         /* separate DPS monitor window */
static wchar_t g_label[256];

/* top-level tabs */
static HWND g_tabMain = NULL;
/* teleport page: info bar + two-pane (category list left, coords right) */
static HWND g_stInfo = NULL;
static HWND g_lstCat = NULL, g_hList = NULL, g_btnReload = NULL, g_btnTp = NULL;
static HWND g_edName = NULL, g_btnEdit = NULL;   /* rename */
static HWND g_btnDel = NULL;                     /* delete selected */
static int   g_listMap[1024], g_listN = 0;
/* advanced page */
static HWND g_chk[4];                 /* speed god cd craft */
static HWND g_chkTpBeep = NULL;       /* teleport confirmation beep */
static HWND g_btnAddPos = NULL, g_stAddPos = NULL;
/* advanced page: automatic pickup group (bordered box + its checkboxes) */
static HWND g_grpLoot = NULL, g_stLootTip = NULL;
static HWND g_chkLoot[GDA_LOOT_N];
/* settings page */
static HWND g_hkLbl[N_ACT], g_hkTxt[N_ACT], g_hkBtn[N_ACT];
static HWND g_edMult = NULL, g_btnSave = NULL;
static int   g_page = 0;              /* 0=teleport 1=advanced 2=settings */

int ui_owns_window(HWND h) {
    return h == g_hwndOverlay || h == g_hwndPanel || h == g_hwndDps;
}

static void update_addpos_status_win(void);

/* ================= overlay label ================= */
void ui_update_status(void) {
    if (!g_hlabel) return;
    if (g_ncoords == 0) {
        wcscpy(g_label, L"gda: (no coords)");
    } else {
        Coord *c = &g_coords[g_cur];
        _snwprintf(g_label, 256, L"[%d/%d] %s", g_cur + 1, g_ncoords, c->wname);
    }
    SetWindowTextW(g_hlabel, g_label);
}

/* ================= coordinate lists ================= */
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

/* core reloaded the coords table (external append); refresh + reselect */
void ui_on_coords_changed(void) {
    rebuild_cat_list();
    int ci = 0;
    for (int i = 0; i < g_ncats; i++)
        if (strcmp(g_catsA[i], g_refreshCat) == 0) { ci = i + 1; break; }
    SendMessageW(g_lstCat, LB_SETCURSEL, ci, 0);
    refill_list(ci);
    if (g_hList && g_listN > 0)
        SendMessageW(g_hList, LB_SETCURSEL, g_listN - 1, 0);
    ui_update_status();
}

static void append_pos_ui(float x, float y, float z) {
    int sel = g_lstCat ? (int)SendMessageW(g_lstCat, LB_GETCURSEL, 0, 0) : 0;
    char cat[64] = "";
    char used[64];
    int newIdx = -1;
    if (sel > 0 && sel <= g_ncats) strcpy(cat, g_catsA[sel - 1]);
    if (!gda_append_position(x, y, z, cat[0] ? cat : NULL, used, sizeof(used),
                             &newIdx))
        return;
    /* stay in the category the entry went to and select the new entry */
    rebuild_cat_list();
    int ci = 0;
    for (int i = 0; i < g_ncats; i++)
        if (strcmp(g_catsA[i], used) == 0) { ci = i + 1; break; }
    SendMessageW(g_lstCat, LB_SETCURSEL, ci, 0);
    refill_list(ci);
    for (int j = 0; j < g_listN; j++)
        if (g_listMap[j] == newIdx) {
            SendMessageW(g_hList, LB_SETCURSEL, j, 0);
            SetWindowTextW(g_edName, g_coords[newIdx].wname);
            break;
        }
    ui_update_status();
    update_addpos_status_win();
    Beep(1400, 60);
}

/* ================= state sync / status ================= */
void ui_sync_state(void) {
    long v[4] = { g_speedOn, g_godOn, g_cdOn, g_craftOn };
    for (int i = 0; i < 4; i++)
        if (g_chk[i]) SendMessageW(g_chk[i], BM_SETCHECK, v[i] ? BST_CHECKED : BST_UNCHECKED, 0);
}

void ui_on_hotkeys_changed(void) {
    char d[64]; wchar_t w[96];
    for (int i = 0; i < N_ACT; i++) {
        if (!g_hkTxt[i]) continue;
        gda_hk_disp(i, d, sizeof(d));
        if (gda_capture_action() == i) strcat(d, "  <-按新组合键(Esc取消)");
        MultiByteToWideChar(CP_UTF8, 0, d, -1, w, 96);
        SetWindowTextW(g_hkTxt[i], w);
    }
}

static void update_addpos_status_win(void) {
    if (!g_stAddPos) return;
    wchar_t w[160], area[128];
    if (gda_have_pos()) {
        if (gda_area_name(area, 128))
            _snwprintf(w, 160, L"坐标读取就绪（世界坐标） 地图: %s", area);
        else
            wcscpy(w, L"坐标读取就绪（世界坐标）");
    } else if (!gda_have_engine_syms()) {
        wcscpy(w, L"坐标读取不可用：Engine.dll 符号未解析（详见日志）");
    } else {
        wcscpy(w, L"等待角色载入后读取世界坐标");
    }
    w[159] = 0;
    SetWindowTextW(g_stAddPos, w);
}

/* top line of the teleport page: current map + absolute world position */
static void update_info_bar(void) {
    if (!g_stInfo) return;
    wchar_t w[192], area[128];
    float x, y, z;
    int hp = gda_cached_position(&x, &y, &z);
    int ha = gda_area_name(area, 128);
    if (hp && ha) {
        _snwprintf(w, 192, L"地图 %s   世界坐标 X %.1f   Y %.1f   Z %.1f",
                   area, x, y, z);
    } else if (hp) {
        _snwprintf(w, 192, L"世界坐标 X %.1f   Y %.1f   Z %.1f（地图名暂不可用）",
                   x, y, z);
    } else if (ha) {
        _snwprintf(w, 192, L"地图 %s   坐标暂不可用", area);
    } else {
        wcscpy(w, L"等待角色载入…");
    }
    w[191] = 0;
    SetWindowTextW(g_stInfo, w);
}

/* ================= pages / panel ================= */
static void show_page(int p) {
    g_page = p;
    BOOL tp = (p == 0), adv = (p == 1), st = (p == 2);
    if (g_stInfo)   ShowWindow(g_stInfo,   tp ? SW_SHOW : SW_HIDE);
    if (g_lstCat)   ShowWindow(g_lstCat,   tp ? SW_SHOW : SW_HIDE);
    if (g_hList)    ShowWindow(g_hList,    tp ? SW_SHOW : SW_HIDE);
    if (g_btnReload)ShowWindow(g_btnReload,tp ? SW_SHOW : SW_HIDE);
    if (g_btnTp)    ShowWindow(g_btnTp,    tp ? SW_SHOW : SW_HIDE);
    for (int i = 0; i < 4; i++) if (g_chk[i]) ShowWindow(g_chk[i], adv ? SW_SHOW : SW_HIDE);
    if (g_chkTpBeep) ShowWindow(g_chkTpBeep, adv ? SW_SHOW : SW_HIDE);
    if (g_grpLoot)  ShowWindow(g_grpLoot,  adv ? SW_SHOW : SW_HIDE);
    for (int i = 0; i < GDA_LOOT_N; i++)
        if (g_chkLoot[i]) ShowWindow(g_chkLoot[i], adv ? SW_SHOW : SW_HIDE);
    if (g_stLootTip) ShowWindow(g_stLootTip, adv ? SW_SHOW : SW_HIDE);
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
        gda_game_hwnd();
        ui_sync_state();
        ui_on_hotkeys_changed();
        update_addpos_status_win();
        update_info_bar();
        ShowWindow(g_hwndPanel, SW_SHOW);
        SetWindowPos(g_hwndPanel, HWND_TOPMOST, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_SHOWWINDOW);
    } else {
        ShowWindow(g_hwndPanel, SW_HIDE);
        gda_focus_game();
    }
}
static void toggle_panel(void) { if (g_hwndPanel) show_panel(!IsWindowVisible(g_hwndPanel)); }

/* ================= DPS monitor window ================= */
#define IDCD_PS_LIST      200
#define IDCD_PS_RESET     300
#define IDCD_PS_MITIGATED 301
#define IDCD_PS_TRUEENV   302

static void dps_add_line(HWND list, const wchar_t *line) {
    SendMessageW(list, LB_ADDSTRING, 0, (LPARAM)line);
}

static void dps_refresh(HWND h) {
    HWND list = GetDlgItem(h, IDCD_PS_LIST);
    GdaDpsMeterView views[GDA_DPS_METERS];
    wchar_t line[256];

    if (!list) return;
    gda_dps_snapshot(views);

    SendMessageW(list, WM_SETREDRAW, FALSE, 0);
    SendMessageW(list, LB_RESETCONTENT, 0, 0);

    _snwprintf(line, 256, L"当前口径：%s（隐藏窗口即停止监控）",
        gda_dps_mitigated() ? L"减伤后实际伤害" : L"减伤前 RAW");
    line[255] = L'\0';
    dps_add_line(list, line);
    if (!gda_dps_identity_ok())
        dps_add_line(list, L"警告：身份分类符号未完整解析，Other 分类可能增多");
    dps_add_line(list, L"");

    for (int m = 0; m < GDA_DPS_METERS; m++) {
        const GdaDpsMeterView *v = &views[m];
        _snwprintf(line, 256, L"―― %s ――", gda_dps_meter_wname(m));
        line[255] = L'\0';
        dps_add_line(list, line);
        dps_add_line(list, L"  类型             DPS       Best        Total");
        for (int r = 0; r < v->row_count; r++) {
            const GdaDpsRow *row = &v->rows[r];
            _snwprintf(line, 256, L"  %-7s %10.0f %10.0f %12.0f",
                gda_dps_row_wname(row->phase, row->type),
                row->dps, row->best_dps, row->total);
            line[255] = L'\0';
            dps_add_line(list, line);
        }
        if (!v->row_count)
            dps_add_line(list, L"  （暂无伤害）");
        _snwprintf(line, 256,
            L"  合计      %10.0f %10.0f %12.0f  [%u事件/跨度%.1fs]",
            v->total_dps, v->best_total_dps, v->total_damage,
            v->event_count, (double)v->active_span_ms / 1000.0);
        line[255] = L'\0';
        dps_add_line(list, line);
        dps_add_line(list, L"");
    }

    SendMessageW(list, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(list, NULL, TRUE);
}

/* show + start monitoring, or hide + stop. Runs on the GUI thread. */
static void toggle_dps_window(void) {
    if (!g_hwndDps) return;
    if (IsWindowVisible(g_hwndDps)) {
        gda_dps_set_active(0);
        ShowWindow(g_hwndDps, SW_HIDE);
        gda_focus_game();
        log_msg("dps: monitoring stopped (window hidden)");
    } else {
        if (!gda_dps_hooks_ok()) {
            log_msg("dps: hooks unavailable - see log");
            Beep(400, 80);
            return;
        }
        gda_dps_set_active(1);
        ShowWindow(g_hwndDps, SW_SHOW);
        SetWindowPos(g_hwndDps, HWND_TOPMOST, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_SHOWWINDOW);
        SetForegroundWindow(g_hwndDps);
        dps_refresh(g_hwndDps);
        log_msg("dps: monitoring started");
    }
}

static LRESULT CALLBACK DpsWndProc(HWND h, UINT msg, WPARAM w, LPARAM l) {
    switch (msg) {
    case WM_TIMER:
        if (w == 1 && IsWindowVisible(h)) dps_refresh(h);
        return 0;
    case WM_COMMAND:
        if (HIWORD(w) == BN_CLICKED) {
            int checked;
            switch (LOWORD(w)) {
            case IDCD_PS_RESET:
                gda_dps_reset();
                log_msg("DPS meters reset");
                dps_refresh(h);
                return 0;
            case IDCD_PS_MITIGATED:
                checked = SendMessageW(GetDlgItem(h, IDCD_PS_MITIGATED),
                    BM_GETCHECK, 0, 0) == BST_CHECKED;
                gda_dps_set_mitigated(checked);
                return 0;
            case IDCD_PS_TRUEENV:
                checked = SendMessageW(GetDlgItem(h, IDCD_PS_TRUEENV),
                    BM_GETCHECK, 0, 0) == BST_CHECKED;
                gda_dps_set_true_env(checked);
                return 0;
            }
        }
        return 0;
    case WM_CLOSE:
        gda_dps_set_active(0);        /* closing the window stops monitoring too */
        ShowWindow(h, SW_HIDE);
        return 0;
    }
    return DefWindowProcW(h, msg, w, l);
}

/* ================= control panel ================= */
static LRESULT CALLBACK PanelProc(HWND h, UINT msg, WPARAM w, LPARAM l) {
    if (msg == WM_NOTIFY) {
        NMHDR *nm = (NMHDR *)l;
        if (nm->hwndFrom == g_tabMain && nm->code == TCN_SELCHANGE) {
            int sel = (int)SendMessageW(g_tabMain, TCM_GETCURSEL, 0, 0);
            show_page(sel);
            return 0;
        }
    }
    if (msg == WM_DRAWITEM) {
        /* oversized sky-blue teleport button (BS_OWNERDRAW) */
        DRAWITEMSTRUCT *dis = (DRAWITEMSTRUCT *)l;
        if (dis->hwndItem == g_btnTp) {
            COLORREF bg = (dis->itemState & ODS_SELECTED)
                ? RGB(102, 175, 215) : RGB(135, 206, 235);   /* sky blue */
            HBRUSH br = CreateSolidBrush(bg);
            wchar_t txt[64];
            HFONT f = (HFONT)SendMessageW(dis->hwndItem, WM_GETFONT, 0, 0);
            FillRect(dis->hDC, &dis->rcItem, br);
            DeleteObject(br);
            FrameRect(dis->hDC, &dis->rcItem, (HBRUSH)GetStockObject(GRAY_BRUSH));
            if (f) SelectObject(dis->hDC, f);
            SetBkMode(dis->hDC, TRANSPARENT);
            SetTextColor(dis->hDC, RGB(0, 0, 0));
            GetWindowTextW(dis->hwndItem, txt, 64);
            InflateRect(&dis->rcItem, -2, -2);
            DrawTextW(dis->hDC, txt, -1, &dis->rcItem,
                      DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            return TRUE;
        }
        return FALSE;
    }
    switch (msg) {
    case WM_COMMAND:
        if (HIWORD(w) == BN_CLICKED) {
            HWND ctl = (HWND)l;
            /* cheat toggles latch pending bits; execution happens on the game thread */
            if (ctl == g_chk[0]) { gda_latch(A_SPEED); return 0; }
            if (ctl == g_chk[1]) { gda_latch(A_GOD);   return 0; }
            if (ctl == g_chk[2]) { gda_latch(A_CD);    return 0; }
            if (ctl == g_chk[3]) { gda_latch(A_CRAFT); return 0; }
            if (ctl == g_chkTpBeep) {
                gda_set_tp_beep(SendMessageW(g_chkTpBeep, BM_GETCHECK, 0, 0)
                                == BST_CHECKED);
                return 0;
            }
            for (int i = 0; i < GDA_LOOT_N; i++)
                if (ctl == g_chkLoot[i]) {
                    gda_set_loot_flag(i, SendMessageW(g_chkLoot[i], BM_GETCHECK, 0, 0)
                                      == BST_CHECKED);
                    return 0;
                }
            if (ctl == g_btnTp) {
                int sel = g_hList ? (int)SendMessageW(g_hList, LB_GETCURSEL, 0, 0) : LB_ERR;
                if (sel != LB_ERR && sel < g_listN) {
                    gda_teleport_async(g_listMap[sel]);
                    show_panel(0);
                }
                return 0;
            }
            if (ctl == g_btnReload) {
                load_coords();
                rebuild_cat_list();
                ui_update_status();
                return 0;
            }
            if (ctl == g_btnAddPos) {
                float x, y, z;
                if (gda_cached_position(&x, &y, &z)) append_pos_ui(x, y, z);
                else gda_request_add_pos();   /* completes via poll() */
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
                {
                    float x, y, z;
                    if (gda_cached_position(&x, &y, &z)) {  /* move point to player */
                        char m[192];
                        g_coords[gi].x = x; g_coords[gi].y = y; g_coords[gi].z = z;
                        _snprintf(m, sizeof(m),
                                  "edit: [%d] moved to current position (%.1f,%.1f,%.1f)",
                                  gi, x, y, z);
                        m[sizeof(m) - 1] = 0;
                        log_msg(m);
                    }
                }
                save_coords();                    /* persist to coords.ini */
                refill_list(g_lstCat ? (int)SendMessageW(g_lstCat, LB_GETCURSEL, 0, 0) : 0);
                SendMessageW(g_hList, LB_SETCURSEL, sel, 0);
                if (g_cur == gi) ui_update_status();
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
                ui_update_status();
                Beep(700, 50);
                return 0;
            }
            if (ctl == g_btnSave) {
                char t[32];
                float mult = g_speedMult;
                if (g_edMult) {
                    GetWindowTextA(g_edMult, t, sizeof(t));
                    mult = (float)atof(t);
                    if (!(mult >= 1.0f && mult <= 20.0f)) {
                        mult = g_speedMult;
                        _snprintf(t, sizeof(t), "%.2f", g_speedMult);
                        SetWindowTextA(g_edMult, t);
                    }
                }
                gda_set_speed_mult(mult);
                settings_save();
                ui_on_hotkeys_changed();
                return 0;
            }
            for (int i = 0; i < N_ACT; i++)
                if (ctl == g_hkBtn[i]) { gda_begin_capture(i); return 0; }
        }
        if (HIWORD(w) == LBN_SELCHANGE && (HWND)l == g_lstCat) {
            int sel = (int)SendMessageW(g_lstCat, LB_GETCURSEL, 0, 0);
            if (sel != LB_ERR) {
                refill_list(sel);
                if (sel > 0 && sel <= g_ncats)
                    strncpy(g_refreshCat, g_catsA[sel - 1], 63), g_refreshCat[63] = 0;
            }
            return 0;
        }
        if (HIWORD(w) == LBN_SELCHANGE && (HWND)l == g_hList) {
            int sel = (int)SendMessageW(g_hList, LB_GETCURSEL, 0, 0);
            if (sel != LB_ERR && sel < g_listN && g_edName)
                SetWindowTextW(g_edName, g_coords[g_listMap[sel]].wname);  /* sync name */
            return 0;
        }
        if (HIWORD(w) == LBN_DBLCLK && (HWND)l == g_hList) {
            int sel = (int)SendMessageW(g_hList, LB_GETCURSEL, 0, 0);
            if (sel != LB_ERR && sel < g_listN) {
                gda_teleport_async(g_listMap[sel]);
                show_panel(0);
            }
            return 0;
        }
        break;
    case WM_TIMER:
        if (w == 2 && g_page == 0 && IsWindowVisible(h)) update_info_bar();
        return 0;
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

/* 50 ms tick: window toggles, action hotkeys (via core) and deferred appends */
static void poll(void) {
    if (gda_capture_action() >= 0) { gda_poll_hotkeys(); return; }

    {
        static int prev = 0;
        int now = gda_hk_down(A_PANEL);
        if (now && !prev && g_hwndPanel) toggle_panel();
        prev = now;
    }
    {
        static int prevD = 0;
        int nowD = gda_hk_down(A_DPS);
        if (nowD && !prevD) toggle_dps_window();
        prevD = nowD;
    }

    gda_poll_hotkeys();

    {
        float x, y, z;
        if (gda_take_add_completed(&x, &y, &z)) append_pos_ui(x, y, z);
    }
}

/* ================= ui_init: create all windows ================= */
void ui_init(HINSTANCE hInst) {
    /* small overlay strip */
    WNDCLASSW wo; memset(&wo, 0, sizeof(wo));
    wo.lpfnWndProc = OverlayProc; wo.hInstance = hInst;
    wo.lpszClassName = L"GDA86Overlay"; wo.hbrBackground = (HBRUSH)(COLOR_INFOBK + 1);
    RegisterClassW(&wo);
    g_hwndOverlay = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
                                    wo.lpszClassName, L"gda", WS_POPUP | WS_VISIBLE,
                                    8, 8, 400, 30, NULL, NULL, hInst, NULL);
    if (g_hwndOverlay) {
        g_hlabel = CreateWindowExW(0, L"STATIC", L"gda: loading...",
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
                                  wp.lpszClassName, L"gda 控制台（Win32）",
                                  WS_POPUP | WS_CAPTION | WS_SYSMENU,
                                  60, 60, 720, 620, NULL, NULL, hInst, NULL);
    if (!g_hwndPanel) { log_msg("panel create FAILED"); return; }
    HFONT hf = (HFONT)GetStockObject(DEFAULT_GUI_FONT);
    #define FONT(c) if (hf) SendMessageW(c, WM_SETFONT, (WPARAM)hf, 0)

    /* top-level tabs: teleport / advanced / settings */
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

    /* --- teleport page: info bar + left category pane + right coord pane --- */
    g_stInfo = CreateWindowExW(0, L"STATIC", L"等待角色载入…",
                               WS_CHILD | SS_LEFT | SS_CENTERIMAGE,
                               12, 34, 684, 20, g_hwndPanel, NULL, hInst, NULL);
    FONT(g_stInfo);
    g_lstCat = CreateWindowExW(WS_EX_CLIENTEDGE, L"LISTBOX", NULL,
                               WS_CHILD | WS_VISIBLE | WS_VSCROLL | LBS_NOTIFY | LBS_NOINTEGRALHEIGHT,
                               12, 58, 190, 374, g_hwndPanel, (HMENU)(INT_PTR)31, hInst, NULL);
    FONT(g_lstCat);
    g_hList = CreateWindowExW(WS_EX_CLIENTEDGE, L"LISTBOX", NULL,
                              WS_CHILD | WS_VISIBLE | WS_VSCROLL | LBS_NOTIFY | LBS_NOINTEGRALHEIGHT,
                              210, 58, 486, 374, g_hwndPanel, (HMENU)(INT_PTR)9, hInst, NULL);
    FONT(g_hList);
    /* bottom rows: row 1 = teleport alone (oversized, sky blue, owner-drawn);
     * row 2 = add-position + name input + edit + reload; row 3 = delete + status */
    g_btnTp = CreateWindowExW(0, L"BUTTON", L"传送",
                              WS_CHILD | WS_VISIBLE | BS_OWNERDRAW,
                              12, 442, 180, 48, g_hwndPanel, (HMENU)(INT_PTR)10, hInst, NULL);
    FONT(g_btnTp);
    g_btnAddPos = CreateWindowExW(0, L"BUTTON",
                                  L"添加当前位置",
                                  WS_CHILD | WS_VISIBLE,
                                  12, 500, 140, 30, g_hwndPanel, (HMENU)(INT_PTR)90, hInst, NULL);
    FONT(g_btnAddPos);
    g_edName = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", NULL,
                               WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL,
                               160, 501, 360, 26, g_hwndPanel, (HMENU)(INT_PTR)91, hInst, NULL);
    if (hf) SendMessageW(g_edName, WM_SETFONT, (WPARAM)hf, 0);
    g_btnEdit = CreateWindowExW(0, L"BUTTON", L"Edit",
                                WS_CHILD | WS_VISIBLE,
                                528, 500, 74, 30, g_hwndPanel, (HMENU)(INT_PTR)92, hInst, NULL);
    FONT(g_btnEdit);
    g_btnReload = CreateWindowExW(0, L"BUTTON", L"重载",
                                  WS_CHILD | WS_VISIBLE,
                                  610, 500, 80, 30, g_hwndPanel, (HMENU)(INT_PTR)11, hInst, NULL);
    FONT(g_btnReload);
    g_btnDel = CreateWindowExW(0, L"BUTTON",
                               L"\x5220\x9664\x9009\x4e2d",  /* 删除选中 */
                               WS_CHILD | WS_VISIBLE,
                               530, 540, 160, 28, g_hwndPanel, (HMENU)(INT_PTR)93, hInst, NULL);
    FONT(g_btnDel);
    g_stAddPos = CreateWindowExW(0, L"STATIC", L"-", WS_CHILD | WS_VISIBLE | SS_LEFT,
                                 12, 542, 510, 20, g_hwndPanel, NULL, hInst, NULL);
    FONT(g_stAddPos);
    rebuild_cat_list();

    /* --- advanced page: cheat toggles + beep --- */
    static const wchar_t *chktxt[4] = { L"移速解锁(已屏蔽)", L"无敌", L"免冷却", L"制造免材料" };
    for (int i = 0; i < 4; i++) {
        g_chk[i] = CreateWindowExW(0, L"BUTTON", chktxt[i],
                                   WS_CHILD | BS_AUTOCHECKBOX,
                                   20 + (i % 2) * 220, 44 + (i / 2) * 36, 210, 28, g_hwndPanel, (HMENU)(INT_PTR)(40 + i), hInst, NULL);
        FONT(g_chk[i]);
    }
    /* teleport beep toggle: plain setting, third column of the cheat grid */
    g_chkTpBeep = CreateWindowExW(0, L"BUTTON", L"传送提示音",
                                  WS_CHILD | BS_AUTOCHECKBOX,
                                  460, 44, 210, 28, g_hwndPanel, (HMENU)(INT_PTR)44, hInst, NULL);
    FONT(g_chkTpBeep);
    SendMessageW(g_chkTpBeep, BM_SETCHECK,
                 g_tpBeepOn ? BST_CHECKED : BST_UNCHECKED, 0);
    {
        HWND tip = CreateWindowExW(0, L"STATIC",
            L"\x70b9\x9009\x540e\x81ea\x52a8\x751f\x6548\xff0c\x518d\x70b9\x4e00\x6b21\x5173\x95ed",  /* 点选后自动生效，再点一次关闭 */
            WS_CHILD | SS_LEFT, 20, 128, 420, 22, g_hwndPanel, NULL, hInst, NULL);
        FONT(tip);
    }
    /* --- advanced page: automatic pickup, boxed together as one group --- */
    g_grpLoot = CreateWindowExW(0, L"BUTTON", L"自动拾取",
                                WS_CHILD | BS_GROUPBOX,
                                14, 160, 686, 176, g_hwndPanel,
                                (HMENU)(INT_PTR)108, hInst, NULL);
    FONT(g_grpLoot);
    {
        static const wchar_t *loottxt[GDA_LOOT_N] = {
            L"启用自动拾取（半径 3 米）",
            L"文献", L"蓝图", L"组件/遗物", L"金币/药水等", L"任务物品",
            L"稀有/史诗/传奇装备", L"装备使用游戏拾取过滤器"
        };
        static const struct { int x, y, w; } lootpos[GDA_LOOT_N] = {
            { 32, 190, 250 },                                /* master switch */
            { 32, 224, 70 }, { 108, 224, 70 }, { 184, 224, 120 },
            { 312, 224, 130 }, { 450, 224, 110 },            /* categories */
            { 32, 258, 200 }, { 240, 258, 250 },             /* equipment row */
        };
        for (int i = 0; i < GDA_LOOT_N; i++) {
            g_chkLoot[i] = CreateWindowExW(0, L"BUTTON", loottxt[i],
                                           WS_CHILD | BS_AUTOCHECKBOX,
                                           lootpos[i].x, lootpos[i].y, lootpos[i].w, 24,
                                           g_hwndPanel, (HMENU)(INT_PTR)(100 + i), hInst, NULL);
            FONT(g_chkLoot[i]);
            SendMessageW(g_chkLoot[i], BM_SETCHECK,
                         gda_loot_flag(i) ? BST_CHECKED : BST_UNCHECKED, 0);
        }
        g_stLootTip = CreateWindowExW(0, L"STATIC",
            gda_loot_ready() ? L"启用后靠近物品自动捡起；分类开关决定拾取范围"
                             : L"自动拾取不可用：未能补丁 Item vtable（详见日志）",
            WS_CHILD | SS_LEFT, 32, 296, 640, 20, g_hwndPanel, NULL, hInst, NULL);
        FONT(g_stLootTip);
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
    /* --- separate DPS monitor window: hidden until its hotkey fires --- */
    {
        WNDCLASSW wd; memset(&wd, 0, sizeof(wd));
        wd.lpfnWndProc = DpsWndProc; wd.hInstance = hInst;
        wd.hCursor = LoadCursor(NULL, IDC_ARROW);
        wd.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
        wd.lpszClassName = L"GDA86DPS";
        RegisterClassW(&wd);
        g_hwndDps = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW,
                                    wd.lpszClassName, L"GDA DPS 监控",
                                    WS_OVERLAPPEDWINDOW,
                                    120, 90, 520, 560, NULL, NULL, hInst, NULL);
        if (g_hwndDps) {
            HWND dlist = CreateWindowExW(WS_EX_CLIENTEDGE, L"LISTBOX", NULL,
                WS_CHILD | WS_VISIBLE | WS_VSCROLL | WS_HSCROLL |
                LBS_NOTIFY | LBS_NOINTEGRALHEIGHT,
                8, 8, 488, 436, g_hwndDps, (HMENU)(INT_PTR)IDCD_PS_LIST, hInst, NULL);
            HWND dreset = CreateWindowExW(0, L"BUTTON", L"重置 DPS",
                WS_CHILD | WS_VISIBLE,
                8, 456, 88, 26, g_hwndDps, (HMENU)(INT_PTR)IDCD_PS_RESET, hInst, NULL);
            HWND dmit = CreateWindowExW(0, L"BUTTON", L"减伤后实际伤害",
                WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX,
                104, 458, 150, 22, g_hwndDps, (HMENU)(INT_PTR)IDCD_PS_MITIGATED, hInst, NULL);
            HWND dtev = CreateWindowExW(0, L"BUTTON", L"显示真实环境类型",
                WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX,
                262, 458, 160, 22, g_hwndDps, (HMENU)(INT_PTR)IDCD_PS_TRUEENV, hInst, NULL);
            if (hf) {
                SendMessageW(dlist, WM_SETFONT, (WPARAM)hf, 0);
                SendMessageW(dreset, WM_SETFONT, (WPARAM)hf, 0);
                SendMessageW(dmit, WM_SETFONT, (WPARAM)hf, 0);
                SendMessageW(dtev, WM_SETFONT, (WPARAM)hf, 0);
            }
            SendMessageW(dmit, BM_SETCHECK,
                gda_dps_mitigated() ? BST_CHECKED : BST_UNCHECKED, 0);
            SetTimer(g_hwndDps, 1, 500, NULL);
            ShowWindow(g_hwndDps, SW_HIDE);
        }
    }

    SetTimer(g_hwndPanel, 2, 500, NULL);   /* info-bar refresh */
    show_page(0);
    ShowWindow(g_hwndPanel, SW_HIDE);
    ui_on_hotkeys_changed();
    ui_update_status();
    log_msg("UI ready (win32): tabs=[传送点|高级功能|设置], dps window on hotkey");
}
