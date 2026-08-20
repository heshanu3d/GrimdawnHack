/* gda_ui_imgui_app.c — glue for the pure-ImGui flavor (gda.imgui.*.dll).
 * The whole UI (panel + HUD) runs in-game. */
#include <windows.h>
#include "gda_core.h"
#include "gda_imgui_overlay.h"

void ui_update_status(void)        {}   /* the anchor strip reads state live */
void ui_sync_state(void)           {}   /* state is read fresh every frame   */
void ui_on_hotkeys_changed(void)   {}
void ui_on_coords_changed(void)    {}
int  ui_owns_window(HWND h)        { (void)h; return 0; }  /* no ext windows */

void ui_init(HINSTANCE hInst) {
    (void)hInst;
    gda_imgui_set_panel_enabled(1);
    gda_imgui_hud_install();
}
