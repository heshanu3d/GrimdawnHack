#ifndef GDA_IMGUI_OVERLAY_H
#define GDA_IMGUI_OVERLAY_H

#ifdef __cplusplus
extern "C" {
#endif

/* Install Direct3D 9 and Direct3D 11 render hooks through the already
 * initialized MinHook instance. Returns non-zero when at least one render
 * backend was hooked. Each frame the overlay calls gda_imgui_frame() (draw
 * the UI + poll hotkeys), implemented in gda_ui_imgui.cpp. */
int gda_imgui_overlay_install_hooks(void);

#ifdef __cplusplus
extern "C" {
#endif

/* HUD entry points implemented in gda_ui_imgui.cpp: the in-game anchor strip
 * + DPS monitor, plus (optionally) the in-game control panel. */
void gda_imgui_hud_install(void);
void gda_imgui_set_panel_enabled(int v);   /* managed flavors pass 0 */

#ifdef __cplusplus
}

struct ImFont;
/* larger bold font for the anchor overlay strip (may be null) */
ImFont *gda_imgui_anchor_font(void);
#endif

#ifdef __cplusplus
}
#endif

#endif
