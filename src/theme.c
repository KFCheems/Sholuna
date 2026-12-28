#include "sholuna.h"

#include <gdk/gdkx.h>
#include <X11/Xlib.h>
#include <X11/Xatom.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

static GtkCssProvider *g_css = NULL;
static GtkWidget *g_ball = NULL;
static bool g_ball_dragging = false;
static bool g_ball_moved = false;
static bool g_ball_hover = false;
static int g_ball_rx = 0, g_ball_ry = 0, g_ball_wx = 0, g_ball_wy = 0;

bool theme_is_dark(void) {
    return strcmp(g_app.cfg.ui_theme, "dark") == 0;
}

static gboolean hud_shell_draw_cb(GtkWidget *w, cairo_t *cr, gpointer d) {
    (void)w; (void)d;
    cairo_save(cr);
    cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
    cairo_set_source_rgba(cr, 0, 0, 0, 0);
    cairo_paint(cr);
    cairo_restore(cr);
    return FALSE;
}

static void theme_set_x11_variant(GtkWidget *w, gpointer data) {
    (void)data;
    GdkWindow *gw = gtk_widget_get_window(w);
    if (!gw) return;
    Display *dpy = gdk_x11_display_get_xdisplay(gdk_window_get_display(gw));
    Window xid = GDK_WINDOW_XID(gw);
    if (!dpy || !xid) return;
    Atom prop = XInternAtom(dpy, "_GTK_THEME_VARIANT", False);
    Atom utf8 = XInternAtom(dpy, "UTF8_STRING", False);
    Atom kde_prop = XInternAtom(dpy, "_KDE_NET_WM_COLOR_SCHEME", False);
    if (theme_is_dark()) {
        const char *val = "dark";
        XChangeProperty(dpy, xid, prop, utf8, 8, PropModeReplace, (const unsigned char *)val, 4);
        static const char *KDE_DARK_SCHEME = "/usr/share/color-schemes/BreezeDark.colors";
        if (access(KDE_DARK_SCHEME, R_OK) == 0) {
            XChangeProperty(dpy, xid, kde_prop, utf8, 8, PropModeReplace,
                            (const unsigned char *)KDE_DARK_SCHEME, (int)strlen(KDE_DARK_SCHEME));
        }
    } else {
        const char *val = "light";
        XChangeProperty(dpy, xid, prop, utf8, 8, PropModeReplace, (const unsigned char *)val, 5);
        XDeleteProperty(dpy, xid, kde_prop);
    }
}

void theme_apply_window(GtkWidget *win) {
    if (!win) return;
    theme_init();
    gtk_style_context_add_class(gtk_widget_get_style_context(win), "sholuna-dark");
    if (gtk_widget_get_realized(win)) theme_set_x11_variant(win, NULL);
    g_signal_connect(win, "realize", G_CALLBACK(theme_set_x11_variant), NULL);
}

void theme_apply_hud_window(GtkWidget *win) {
    if (!win) return;
    theme_init();
    gtk_window_set_decorated(GTK_WINDOW(win), FALSE);
    gtk_widget_set_app_paintable(win, TRUE);
    GdkVisual *vis = gdk_screen_get_rgba_visual(gtk_widget_get_screen(win));
    if (vis) gtk_widget_set_visual(win, vis);
    gtk_style_context_add_class(gtk_widget_get_style_context(win), "sholuna-hud-shell");
    g_signal_connect(win, "draw", G_CALLBACK(hud_shell_draw_cb), NULL);
}

void theme_apply_menu(GtkWidget *menu) {
    if (!menu) return;
    theme_init();
    gtk_style_context_add_class(gtk_widget_get_style_context(menu), "sholuna-menu");
}

void theme_apply_dark_window(GtkWidget *win) { theme_apply_window(win); }
void theme_apply_dark_menu(GtkWidget *menu) { theme_apply_menu(menu); }

static const char *SHOLUNA_CSS_LIGHT =
    /* ── Moonlight Pearl · 月光琉璃 (Light Default) ── */
    ".sholuna-dark, .sholuna-dark window, .sholuna-dark dialog {"
    "  background-image: none;"
    "  background-color: #F4F6FB;"
    "  color: #0F172A;"
    "  font-family: 'Noto Sans CJK SC', sans-serif;"
    "}"
    ".sholuna-dark headerbar, .sholuna-dark .dialog-action-area {"
    "  background-image: none;"
    "  background-color: #EDF1F8;"
    "  border-top: 1px solid rgba(148,163,184,0.22);"
    "  padding: 8px 14px;"
    "}"
    ".sholuna-hud-shell, window.sholuna-hud-shell {"
    "  background-image: none;"
    "  background-color: transparent;"
    "  border: none;"
    "  box-shadow: none;"
    "}"
    ".sholuna-hud {"
    "  background-image: none;"
    "  background-color: rgba(255, 255, 255, 0.96);"
    "  color: #0F172A;"
    "  border: 1px solid rgba(148,163,184,0.28);"
    "  border-radius: 16px;"
    "  box-shadow: 0 8px 22px rgba(15,23,42,0.12), 0 2px 6px rgba(59,130,246,0.08);"
    "  padding: 6px 10px;"
    "  margin: 8px;"
    "}"
    ".sholuna-hud label, .sholuna-dark label {"
    "  color: #1E293B;"
    "  text-shadow: none;"
    "}"
    /* ── Cards & semantic typography ── */
    ".sholuna-card {"
    "  background-image: none;"
    "  background-color: #FFFFFF;"
    "  border: 1px solid rgba(148,163,184,0.22);"
    "  border-radius: 16px;"
    "  box-shadow: 0 3px 14px rgba(15,23,42,0.05), 0 1px 2px rgba(15,23,42,0.04);"
    "  padding: 14px 16px;"
    "}"
    ".sholuna-card-title {"
    "  color: #64748B;"
    "  font-size: 11px;"
    "  font-weight: bold;"
    "  margin-bottom: 4px;"
    "}"
    ".sholuna-section-title {"
    "  color: #1D4ED8;"
    "  font-size: 15px;"
    "  font-weight: bold;"
    "  margin-bottom: 4px;"
    "}"
    ".sholuna-dark label.sholuna-dim, .sholuna-hud label.sholuna-dim, .sholuna-dim {"
    "  color: #64748B;"
    "  font-size: 11px;"
    "}"
    ".sholuna-dark label.sholuna-ok, .sholuna-ok {"
    "  color: #059669;"
    "  font-weight: bold;"
    "}"
    ".sholuna-dark label.sholuna-warn, .sholuna-warn {"
    "  color: #D97706;"
    "  font-weight: bold;"
    "}"
    ".sholuna-mono {"
    "  font-family: 'Noto Sans Mono CJK SC', monospace;"
    "  font-weight: bold;"
    "}"
    /* ── Buttons (rounded + silky transitions) ── */
    ".sholuna-hud button, .sholuna-dark button {"
    "  background-image: none;"
    "  background-color: #FFFFFF;"
    "  color: #1E293B;"
    "  text-shadow: none;"
    "  box-shadow: 0 1px 2px rgba(15,23,42,0.05);"
    "  border: 1px solid rgba(148,163,184,0.34);"
    "  border-radius: 10px;"
    "  padding: 5px 12px;"
    "  font-size: 12px;"
    "  font-weight: 500;"
    "  min-height: 24px;"
    "  transition: background-color 160ms ease, border-color 160ms ease, color 160ms ease, box-shadow 160ms ease;"
    "}"
    ".sholuna-hud button label, .sholuna-dark button label {"
    "  color: #1E293B;"
    "  text-shadow: none;"
    "}"
    ".sholuna-hud button:hover, .sholuna-dark button:hover {"
    "  background-image: none;"
    "  background-color: #F4F8FF;"
    "  border-color: rgba(59,130,246,0.58);"
    "  box-shadow: 0 2px 8px rgba(59,130,246,0.12);"
    "}"
    ".sholuna-hud button:active, .sholuna-dark button:active {"
    "  background-image: none;"
    "  background-color: #E0ECFF;"
    "  border-color: #3B82F6;"
    "}"
    ".sholuna-dark button:disabled, .sholuna-hud button:disabled {"
    "  background-image: none;"
    "  background-color: #F1F5F9;"
    "  border-color: rgba(148,163,184,0.22);"
    "  box-shadow: none;"
    "  color: #94A3B8;"
    "  opacity: 0.78;"
    "}"
    ".sholuna-dark button:disabled label, .sholuna-hud button:disabled label {"
    "  color: #94A3B8;"
    "}"
    ".sholuna-dark button.sholuna-accent, .sholuna-hud button.sholuna-accent,"
    ".sholuna-dark button.sholuna-accent:checked, .sholuna-hud button.sholuna-accent:checked {"
    "  background-image: linear-gradient(to bottom right, #38BDF8, #3B82F6, #6366F1);"
    "  color: #FFFFFF;"
    "  border: 1px solid rgba(59,130,246,0.55);"
    "  box-shadow: 0 3px 10px rgba(59,130,246,0.28);"
    "  font-weight: bold;"
    "}"
    ".sholuna-dark button.sholuna-accent label, .sholuna-hud button.sholuna-accent label {"
    "  color: #FFFFFF;"
    "  font-weight: bold;"
    "}"
    ".sholuna-dark button.sholuna-accent:hover, .sholuna-hud button.sholuna-accent:hover {"
    "  background-image: linear-gradient(to bottom right, #60CCFB, #4F8FF9, #7376F4);"
    "  box-shadow: 0 4px 14px rgba(59,130,246,0.36);"
    "}"
    ".sholuna-dark button.sholuna-danger, .sholuna-hud button.sholuna-danger {"
    "  background-image: linear-gradient(to bottom right, #FB7185, #EF4444, #E11D48);"
    "  color: #FFFFFF;"
    "  border: 1px solid rgba(239,68,68,0.52);"
    "  box-shadow: 0 3px 10px rgba(239,68,68,0.26);"
    "  font-weight: bold;"
    "}"
    ".sholuna-dark button.sholuna-danger label, .sholuna-hud button.sholuna-danger label {"
    "  color: #FFFFFF;"
    "  font-weight: bold;"
    "}"
    ".sholuna-dark button.sholuna-danger:hover, .sholuna-hud button.sholuna-danger:hover {"
    "  background-image: linear-gradient(to bottom right, #FC8899, #F25555, #EC2F58);"
    "  box-shadow: 0 4px 14px rgba(239,68,68,0.34);"
    "}"
    ".sholuna-dark button.sholuna-active, .sholuna-hud button.sholuna-active,"
    ".sholuna-dark togglebutton:checked, .sholuna-hud togglebutton:checked {"
    "  background-image: linear-gradient(to bottom right, rgba(59,130,246,0.16), rgba(99,102,241,0.14));"
    "  color: #1D4ED8;"
    "  border-color: #3B82F6;"
    "  box-shadow: 0 1px 6px rgba(59,130,246,0.16);"
    "  font-weight: bold;"
    "}"
    ".sholuna-dark button.sholuna-active label, .sholuna-hud button.sholuna-active label,"
    ".sholuna-dark togglebutton:checked label, .sholuna-hud togglebutton:checked label {"
    "  color: #1D4ED8;"
    "  font-weight: bold;"
    "}"
    /* ── Entries, textviews, spinbuttons & comboboxes ── */
    ".sholuna-dark entry, .sholuna-hud entry, .sholuna-dark textview text,"
    ".sholuna-dark spinbutton, .sholuna-hud spinbutton,"
    ".sholuna-dark combobox button.combo, .sholuna-hud combobox button.combo {"
    "  background-image: none;"
    "  background-color: #F8FAFC;"
    "  color: #0F172A;"
    "  caret-color: #3B82F6;"
    "  border: 1px solid rgba(148,163,184,0.34);"
    "  border-radius: 10px;"
    "  padding: 5px 10px;"
    "  transition: background-color 160ms ease, border-color 160ms ease, box-shadow 160ms ease;"
    "}"
    ".sholuna-dark entry:focus, .sholuna-hud entry:focus,"
    ".sholuna-dark spinbutton:focus, .sholuna-hud spinbutton:focus {"
    "  background-color: #FFFFFF;"
    "  border-color: #3B82F6;"
    "  box-shadow: 0 0 0 3px rgba(59,130,246,0.16);"
    "}"
    ".sholuna-dark spinbutton entry, .sholuna-hud spinbutton entry {"
    "  background-color: transparent;"
    "  border: none;"
    "  box-shadow: none;"
    "  padding: 0 4px;"
    "}"
    ".sholuna-dark spinbutton button, .sholuna-hud spinbutton button {"
    "  background-color: #EDF1F8;"
    "  border: none;"
    "  box-shadow: none;"
    "  border-radius: 7px;"
    "  margin: 1px;"
    "  padding: 2px 7px;"
    "  color: #334155;"
    "}"
    ".sholuna-dark spinbutton button:hover, .sholuna-hud spinbutton button:hover {"
    "  background-color: #DBEAFE;"
    "  color: #1D4ED8;"
    "}"
    /* ── Rounded Squircle Checkbuttons ── */
    ".sholuna-dark checkbutton, .sholuna-hud checkbutton {"
    "  color: #1E293B;"
    "  padding: 2px 0;"
    "}"
    ".sholuna-dark checkbutton check, .sholuna-hud checkbutton check {"
    "  background-image: none;"
    "  background-color: #FFFFFF;"
    "  border: 1.5px solid #94A3B8;"
    "  border-radius: 6px;"
    "  min-width: 16px;"
    "  min-height: 16px;"
    "  margin-right: 5px;"
    "  color: #FFFFFF;"
    "  -gtk-icon-shadow: none;"
    "  transition: background-color 150ms ease, border-color 150ms ease;"
    "}"
    ".sholuna-dark checkbutton:hover check, .sholuna-hud checkbutton:hover check {"
    "  border-color: #3B82F6;"
    "}"
    ".sholuna-dark checkbutton check:checked, .sholuna-hud checkbutton check:checked {"
    "  background-image: linear-gradient(to bottom right, #38BDF8, #3B82F6, #6366F1);"
    "  border-color: #3B82F6;"
    "  color: #FFFFFF;"
    "}"
    ".sholuna-dark checkbutton:disabled, .sholuna-hud checkbutton:disabled {"
    "  color: #94A3B8;"
    "}"
    ".sholuna-dark checkbutton:disabled check, .sholuna-hud checkbutton:disabled check {"
    "  background-color: #F1F5F9;"
    "  border-color: #CBD5E1;"
    "}"
    /* ── Frosted Pearl Popup Menus ── */
    ".sholuna-dark menu, .sholuna-hud menu, menu.sholuna-menu {"
    "  background-image: none;"
    "  background-color: #FFFFFF;"
    "  color: #1E293B;"
    "  border: 1px solid rgba(148,163,184,0.28);"
    "  border-radius: 14px;"
    "  box-shadow: 0 10px 28px rgba(15,23,42,0.12);"
    "  padding: 6px;"
    "}"
    ".sholuna-dark menu menuitem, .sholuna-hud menu menuitem, menu.sholuna-menu menuitem {"
    "  background-image: none;"
    "  background-color: transparent;"
    "  color: #1E293B;"
    "  padding: 6px 12px;"
    "  border-radius: 8px;"
    "  transition: background-color 140ms ease, color 140ms ease;"
    "}"
    ".sholuna-dark menu menuitem label, .sholuna-hud menu menuitem label, menu.sholuna-menu menuitem label {"
    "  color: #1E293B;"
    "}"
    ".sholuna-dark menu menuitem:hover, .sholuna-hud menu menuitem:hover, menu.sholuna-menu menuitem:hover {"
    "  background-image: none;"
    "  background-color: rgba(59,130,246,0.12);"
    "  color: #1D4ED8;"
    "}"
    ".sholuna-dark menu menuitem:hover label, .sholuna-hud menu menuitem:hover label, menu.sholuna-menu menuitem:hover label {"
    "  color: #1D4ED8;"
    "  font-weight: 500;"
    "}"
    ".sholuna-dark menu separator, .sholuna-hud menu separator, menu.sholuna-menu separator {"
    "  background-color: rgba(148,163,184,0.24);"
    "  margin: 4px 8px;"
    "  min-height: 1px;"
    "}"
    /* ── Soft Pearl StackSidebar ── */
    ".sholuna-dark stacksidebar, .sholuna-dark stacksidebar viewport,"
    ".sholuna-dark stacksidebar list, .sholuna-dark list {"
    "  background-image: none;"
    "  background-color: #EDF1F8;"
    "  border: none;"
    "}"
    ".sholuna-dark stacksidebar list {"
    "  border-right: 1px solid rgba(148,163,184,0.22);"
    "  padding: 10px 0;"
    "}"
    ".sholuna-dark stacksidebar row {"
    "  background-image: none;"
    "  background-color: transparent;"
    "  box-shadow: none;"
    "  border: 1px solid transparent;"
    "  padding: 10px 16px;"
    "  border-radius: 12px;"
    "  margin: 3px 10px;"
    "  transition: background-color 160ms ease, border-color 160ms ease;"
    "}"
    ".sholuna-dark stacksidebar row label {"
    "  color: #475569;"
    "  font-weight: 500;"
    "}"
    ".sholuna-dark stacksidebar row:hover {"
    "  background-image: none;"
    "  background-color: rgba(59,130,246,0.08);"
    "}"
    ".sholuna-dark stacksidebar row:hover label {"
    "  color: #1E293B;"
    "}"
    ".sholuna-dark stacksidebar row:selected {"
    "  background-image: linear-gradient(to bottom right, rgba(59,130,246,0.16), rgba(99,102,241,0.12));"
    "  border-color: rgba(59,130,246,0.34);"
    "}"
    ".sholuna-dark stacksidebar row:selected label {"
    "  color: #1D4ED8;"
    "  font-weight: bold;"
    "}"
    /* ── Floating Pill Notebook Tabs ── */
    ".sholuna-dark notebook header {"
    "  background-image: none;"
    "  background-color: #EDF1F8;"
    "  border-bottom: 1px solid rgba(148,163,184,0.22);"
    "  padding: 5px 8px;"
    "}"
    ".sholuna-dark notebook tab {"
    "  background-image: none;"
    "  background-color: transparent;"
    "  color: #64748B;"
    "  padding: 6px 14px;"
    "  margin: 0 3px;"
    "  border: 1px solid transparent;"
    "  border-radius: 10px;"
    "  box-shadow: none;"
    "  transition: background-color 160ms ease, box-shadow 160ms ease, color 160ms ease;"
    "}"
    ".sholuna-dark notebook tab label { color: #64748B; }"
    ".sholuna-dark notebook tab:hover { background-color: rgba(255,255,255,0.55); }"
    ".sholuna-dark notebook tab:checked {"
    "  background-image: none;"
    "  background-color: #FFFFFF;"
    "  color: #2563EB;"
    "  border-color: rgba(148,163,184,0.22);"
    "  box-shadow: 0 2px 6px rgba(15,23,42,0.06);"
    "}"
    ".sholuna-dark notebook tab:checked label { color: #2563EB; font-weight: bold; }"
    ".sholuna-dark notebook > stack {"
    "  background-image: none;"
    "  background-color: #F4F6FB;"
    "}"
    /* ── Scales, scrollbars, separators, treeviews ── */
    ".sholuna-dark scale trough, .sholuna-hud scale trough {"
    "  background-color: #CBD5E1;"
    "  border-radius: 99px;"
    "  min-height: 6px;"
    "}"
    ".sholuna-dark scale highlight, .sholuna-hud scale highlight {"
    "  background-image: linear-gradient(to right, #38BDF8, #3B82F6);"
    "  border-radius: 99px;"
    "}"
    ".sholuna-dark scale slider, .sholuna-hud scale slider {"
    "  background-image: none;"
    "  background-color: #FFFFFF;"
    "  border: 2px solid #3B82F6;"
    "  border-radius: 99px;"
    "  box-shadow: 0 2px 5px rgba(15,23,42,0.16);"
    "  min-width: 15px;"
    "  min-height: 15px;"
    "  margin: -5px;"
    "}"
    ".sholuna-dark scrollbar, .sholuna-dark scrollbar trough {"
    "  background-color: transparent;"
    "  border: none;"
    "}"
    ".sholuna-dark scrollbar slider {"
    "  background-color: rgba(100,116,139,0.28);"
    "  border-radius: 99px;"
    "  min-width: 6px;"
    "  min-height: 6px;"
    "}"
    ".sholuna-dark scrollbar slider:hover {"
    "  background-color: rgba(59,130,246,0.48);"
    "}"
    ".sholuna-dark separator, .sholuna-hud separator {"
    "  background-color: rgba(148,163,184,0.28);"
    "  min-width: 1px;"
    "  min-height: 1px;"
    "}"
    ".sholuna-dark treeview, .sholuna-dark treeview view {"
    "  background-color: #FFFFFF;"
    "  color: #1E293B;"
    "}"
    ".sholuna-dark treeview header button {"
    "  background-image: none;"
    "  background-color: #EDF1F8;"
    "  color: #475569;"
    "  border-radius: 0;"
    "  border-bottom: 1px solid rgba(148,163,184,0.28);"
    "}"
    ".sholuna-dark scrolledwindow { background-color: transparent; }"
    ".sholuna-dark flowboxchild { padding: 0; background: transparent; }";

static const char *SHOLUNA_CSS_DARK =
    /* ── Midnight Frost · 暗夜磨砂 (Optional Dark Mode) ── */
    ".sholuna-dark, .sholuna-dark window, .sholuna-dark dialog {"
    "  background-image: none;"
    "  background-color: #161A24;"
    "  color: #F1F5F9;"
    "  font-family: 'Noto Sans CJK SC', sans-serif;"
    "}"
    ".sholuna-dark headerbar, .sholuna-dark .dialog-action-area {"
    "  background-image: none;"
    "  background-color: #11141C;"
    "  border-top: 1px solid rgba(255,255,255,0.08);"
    "  padding: 8px 14px;"
    "}"
    ".sholuna-hud-shell, window.sholuna-hud-shell {"
    "  background-image: none;"
    "  background-color: transparent;"
    "  border: none;"
    "  box-shadow: none;"
    "}"
    ".sholuna-hud {"
    "  background-image: none;"
    "  background-color: rgba(22, 26, 36, 0.96);"
    "  color: #F1F5F9;"
    "  border: 1px solid rgba(255,255,255,0.14);"
    "  border-radius: 16px;"
    "  box-shadow: 0 10px 26px rgba(0,0,0,0.42);"
    "  padding: 6px 10px;"
    "  margin: 8px;"
    "}"
    ".sholuna-hud label, .sholuna-dark label { color: #E2E8F0; text-shadow: none; }"
    ".sholuna-card {"
    "  background-image: none;"
    "  background-color: #1F2533;"
    "  border: 1px solid rgba(255,255,255,0.08);"
    "  border-radius: 16px;"
    "  padding: 14px 16px;"
    "}"
    ".sholuna-card-title { color: #94A3B8; font-size: 11px; font-weight: bold; margin-bottom: 4px; }"
    ".sholuna-section-title { color: #38BDF8; font-size: 15px; font-weight: bold; margin-bottom: 4px; }"
    ".sholuna-dark label.sholuna-dim, .sholuna-hud label.sholuna-dim, .sholuna-dim { color: #94A3B8; font-size: 11px; }"
    ".sholuna-dark label.sholuna-ok, .sholuna-ok { color: #22C55E; font-weight: bold; }"
    ".sholuna-dark label.sholuna-warn, .sholuna-warn { color: #F59E0B; font-weight: bold; }"
    ".sholuna-mono { font-family: 'Noto Sans Mono CJK SC', monospace; font-weight: bold; }"
    ".sholuna-hud button, .sholuna-dark button {"
    "  background-image: none;"
    "  background-color: #262D3F;"
    "  color: #F1F5F9;"
    "  text-shadow: none;"
    "  box-shadow: none;"
    "  border: 1px solid rgba(255,255,255,0.12);"
    "  border-radius: 10px;"
    "  padding: 5px 12px;"
    "  font-size: 12px;"
    "  font-weight: 500;"
    "  min-height: 24px;"
    "  transition: background-color 160ms ease, border-color 160ms ease, box-shadow 160ms ease;"
    "}"
    ".sholuna-hud button label, .sholuna-dark button label { color: #F1F5F9; text-shadow: none; }"
    ".sholuna-hud button:hover, .sholuna-dark button:hover { background-color: #323C54; border-color: rgba(56,189,248,0.65); }"
    ".sholuna-hud button:active, .sholuna-dark button:active { background-color: #1D4ED8; border-color: #38BDF8; }"
    ".sholuna-dark button:disabled, .sholuna-hud button:disabled { background-color: #1B202C; border-color: rgba(255,255,255,0.06); color: #525B70; opacity: 0.72; }"
    ".sholuna-dark button:disabled label, .sholuna-hud button:disabled label { color: #525B70; }"
    ".sholuna-dark button.sholuna-accent, .sholuna-hud button.sholuna-accent {"
    "  background-image: linear-gradient(to bottom right, #38BDF8, #3B82F6, #6366F1);"
    "  color: #FFFFFF; border-color: #60C2FF; font-weight: bold;"
    "  box-shadow: 0 3px 12px rgba(59,130,246,0.34);"
    "}"
    ".sholuna-dark button.sholuna-accent label, .sholuna-hud button.sholuna-accent label { color: #FFFFFF; font-weight: bold; }"
    ".sholuna-dark button.sholuna-danger, .sholuna-hud button.sholuna-danger {"
    "  background-image: linear-gradient(to bottom right, #FB7185, #EF4444, #E11D48);"
    "  color: #FFFFFF; border-color: #FF6B74; font-weight: bold;"
    "}"
    ".sholuna-dark button.sholuna-danger label, .sholuna-hud button.sholuna-danger label { color: #FFFFFF; font-weight: bold; }"
    ".sholuna-dark button.sholuna-active, .sholuna-hud button.sholuna-active,"
    ".sholuna-dark togglebutton:checked, .sholuna-hud togglebutton:checked {"
    "  background-image: none; background-color: rgba(56,189,248,0.24);"
    "  color: #FFFFFF; border-color: #38BDF8; font-weight: bold;"
    "}"
    ".sholuna-dark button.sholuna-active label, .sholuna-hud button.sholuna-active label,"
    ".sholuna-dark togglebutton:checked label, .sholuna-hud togglebutton:checked label { color: #FFFFFF; }"
    ".sholuna-dark entry, .sholuna-hud entry, .sholuna-dark textview text,"
    ".sholuna-dark spinbutton, .sholuna-hud spinbutton,"
    ".sholuna-dark combobox button.combo, .sholuna-hud combobox button.combo {"
    "  background-image: none; background-color: #11141C; color: #F1F5F9; caret-color: #38BDF8;"
    "  border: 1px solid rgba(255,255,255,0.14); border-radius: 10px; padding: 5px 10px;"
    "}"
    ".sholuna-dark entry:focus, .sholuna-hud entry:focus { border-color: #38BDF8; box-shadow: 0 0 0 2px rgba(56,189,248,0.24); }"
    ".sholuna-dark spinbutton entry, .sholuna-hud spinbutton entry { background-color: transparent; border: none; box-shadow: none; padding: 0 4px; }"
    ".sholuna-dark spinbutton button, .sholuna-hud spinbutton button { background-color: #262D3F; border: none; border-radius: 7px; margin: 1px; padding: 2px 7px; }"
    ".sholuna-dark checkbutton check, .sholuna-hud checkbutton check {"
    "  background-image: none; background-color: #11141C; border: 1.5px solid rgba(255,255,255,0.32);"
    "  border-radius: 6px; min-width: 16px; min-height: 16px; margin-right: 5px; color: #FFFFFF; -gtk-icon-shadow: none;"
    "}"
    ".sholuna-dark checkbutton check:checked, .sholuna-hud checkbutton check:checked {"
    "  background-image: linear-gradient(to bottom right, #38BDF8, #3B82F6, #6366F1); border-color: #38BDF8; color: #FFFFFF;"
    "}"
    ".sholuna-dark menu, .sholuna-hud menu, menu.sholuna-menu {"
    "  background-image: none; background-color: #1B202E; color: #E2E8F0;"
    "  border: 1px solid rgba(255,255,255,0.14); border-radius: 14px; padding: 6px;"
    "}"
    ".sholuna-dark menu menuitem, .sholuna-hud menu menuitem, menu.sholuna-menu menuitem {"
    "  background-image: none; background-color: transparent; color: #E2E8F0; padding: 6px 12px; border-radius: 8px;"
    "}"
    ".sholuna-dark menu menuitem label, .sholuna-hud menu menuitem label, menu.sholuna-menu menuitem label { color: #E2E8F0; }"
    ".sholuna-dark menu menuitem:hover, .sholuna-hud menu menuitem:hover, menu.sholuna-menu menuitem:hover {"
    "  background-color: rgba(56,189,248,0.22); color: #FFFFFF;"
    "}"
    ".sholuna-dark menu menuitem:hover label, .sholuna-hud menu menuitem:hover label, menu.sholuna-menu menuitem:hover label { color: #FFFFFF; }"
    ".sholuna-dark menu separator, .sholuna-hud menu separator, menu.sholuna-menu separator {"
    "  background-color: rgba(255,255,255,0.10); margin: 4px 8px; min-height: 1px;"
    "}"
    ".sholuna-dark stacksidebar, .sholuna-dark stacksidebar viewport, .sholuna-dark stacksidebar list, .sholuna-dark list {"
    "  background-image: none; background-color: #11141C; border: none;"
    "}"
    ".sholuna-dark stacksidebar list { border-right: 1px solid rgba(255,255,255,0.08); padding: 10px 0; }"
    ".sholuna-dark stacksidebar row {"
    "  background-image: none; background-color: transparent; box-shadow: none;"
    "  border: 1px solid transparent; padding: 10px 16px; border-radius: 12px; margin: 3px 10px;"
    "}"
    ".sholuna-dark stacksidebar row label { color: #94A3B8; font-weight: 500; }"
    ".sholuna-dark stacksidebar row:hover { background-color: rgba(255,255,255,0.06); }"
    ".sholuna-dark stacksidebar row:selected { background-color: rgba(56,189,248,0.20); border-color: rgba(56,189,248,0.45); }"
    ".sholuna-dark stacksidebar row:selected label { color: #FFFFFF; font-weight: bold; }"
    ".sholuna-dark notebook header { background-image: none; background-color: #11141C; border-bottom: 1px solid rgba(255,255,255,0.10); padding: 5px 8px; }"
    ".sholuna-dark notebook tab { background-image: none; background-color: transparent; color: #94A3B8; padding: 6px 14px; margin: 0 3px; border: 1px solid transparent; border-radius: 10px; box-shadow: none; }"
    ".sholuna-dark notebook tab label { color: #94A3B8; }"
    ".sholuna-dark notebook tab:checked { background-color: rgba(56,189,248,0.18); border-color: rgba(56,189,248,0.36); color: #FFFFFF; }"
    ".sholuna-dark notebook tab:checked label { color: #FFFFFF; font-weight: bold; }"
    ".sholuna-dark notebook > stack { background-image: none; background-color: #161A24; }"
    ".sholuna-dark scale trough, .sholuna-hud scale trough { background-color: #2B3245; border-radius: 99px; min-height: 6px; }"
    ".sholuna-dark scale highlight, .sholuna-hud scale highlight { background-image: linear-gradient(to right, #38BDF8, #6366F1); border-radius: 99px; }"
    ".sholuna-dark scale slider, .sholuna-hud scale slider { background-image: none; background-color: #F1F5F9; border: 2px solid #38BDF8; border-radius: 99px; min-width: 15px; min-height: 15px; margin: -5px; }"
    ".sholuna-dark scrollbar, .sholuna-dark scrollbar trough { background-color: transparent; border: none; }"
    ".sholuna-dark scrollbar slider { background-color: rgba(148,163,184,0.30); border-radius: 99px; min-width: 6px; min-height: 6px; }"
    ".sholuna-dark separator, .sholuna-hud separator { background-color: rgba(255,255,255,0.12); min-width: 1px; min-height: 1px; }"
    ".sholuna-dark treeview, .sholuna-dark treeview view { background-color: #11141C; color: #E2E8F0; }"
    ".sholuna-dark treeview header button { background-image: none; background-color: #1F2533; color: #94A3B8; border-radius: 0; border-bottom: 1px solid rgba(255,255,255,0.10); }"
    ".sholuna-dark scrolledwindow { background-color: transparent; }"
    ".sholuna-dark flowboxchild { padding: 0; background: transparent; }";

void theme_reload(void) {
    if (!g_css) {
        g_css = gtk_css_provider_new();
        GdkScreen *scr = gdk_screen_get_default();
        if (scr) {
            gtk_style_context_add_provider_for_screen(
                scr, GTK_STYLE_PROVIDER(g_css), GTK_STYLE_PROVIDER_PRIORITY_USER);
        }
    }
    gtk_css_provider_load_from_data(g_css, theme_is_dark() ? SHOLUNA_CSS_DARK : SHOLUNA_CSS_LIGHT, -1, NULL);
    /* Update X11 titlebar hint on any realized Sholuna top-level windows */
    GList *wins = gtk_window_list_toplevels();
    for (GList *it = wins; it; it = it->next) {
        GtkWidget *w = GTK_WIDGET(it->data);
        if (gtk_widget_get_realized(w) &&
            gtk_style_context_has_class(gtk_widget_get_style_context(w), "sholuna-dark")) {
            theme_set_x11_variant(w, NULL);
        }
    }
    g_list_free(wins);
}

void theme_init(void) {
    if (g_css) return;
    theme_reload();
}

static gboolean on_ball_draw(GtkWidget *w, cairo_t *cr, gpointer data) {
    (void)data;
    int ww = gtk_widget_get_allocated_width(w);
    int wh = gtk_widget_get_allocated_height(w);
    double cx = ww * 0.5, cy = wh * 0.5, r = (ww < wh ? ww : wh) * 0.5 - 3.0;

    cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
    cairo_set_source_rgba(cr, 0, 0, 0, 0);
    cairo_paint(cr);
    cairo_set_operator(cr, CAIRO_OPERATOR_OVER);

    /* Soft shadow */
    cairo_arc(cr, cx, cy + 1.5, r + 1.5, 0, 2 * M_PI);
    cairo_set_source_rgba(cr, 0, 0, 0, 0.35);
    cairo_fill(cr);

    /* Gradient orb (Sholuna twilight-indigo to cyan) */
    cairo_pattern_t *pat = cairo_pattern_create_linear(cx - r, cy - r, cx + r, cy + r);
    if (g_ball_hover) {
        cairo_pattern_add_color_stop_rgb(pat, 0, 0.20, 0.74, 1.0);
        cairo_pattern_add_color_stop_rgb(pat, 0.55, 0.14, 0.42, 0.94);
        cairo_pattern_add_color_stop_rgb(pat, 1, 0.10, 0.22, 0.52);
    } else {
        cairo_pattern_add_color_stop_rgba(pat, 0, 0.17, 0.71, 0.97, 0.94);
        cairo_pattern_add_color_stop_rgba(pat, 0.55, 0.12, 0.36, 0.90, 0.94);
        cairo_pattern_add_color_stop_rgba(pat, 1, 0.09, 0.17, 0.43, 0.94);
    }
    cairo_arc(cr, cx, cy, r, 0, 2 * M_PI);
    cairo_set_source(cr, pat);
    cairo_fill_preserve(cr);
    cairo_pattern_destroy(pat);
    cairo_set_source_rgba(cr, 1, 1, 1, g_ball_hover ? 0.85 : 0.45);
    cairo_set_line_width(cr, 1.3);
    cairo_stroke(cr);

    /* Crisp crescent moon + 4-point star glyph */
    cairo_save(cr);
    cairo_translate(cr, cx, cy);
    cairo_set_source_rgb(cr, 1, 1, 1);
    cairo_arc(cr, -1.0, 0.5, 9.2, -1.15, 3.65);
    cairo_arc_negative(cr, 3.6, -2.5, 7.6, 2.72, -1.15);
    cairo_close_path(cr);
    cairo_fill(cr);

    cairo_move_to(cr, 6.4, -7.8);
    cairo_line_to(cr, 7.4, -4.9);
    cairo_line_to(cr, 10.3, -3.9);
    cairo_line_to(cr, 7.4, -2.9);
    cairo_line_to(cr, 6.4, 0.0);
    cairo_line_to(cr, 5.4, -2.9);
    cairo_line_to(cr, 2.5, -3.9);
    cairo_line_to(cr, 5.4, -4.9);
    cairo_close_path(cr);
    cairo_fill(cr);
    cairo_restore(cr);
    return TRUE;
}

static void ball_menu_snip(GtkMenuItem *m, gpointer d) { (void)m; (void)d; overlay_start(OVERLAY_SNIP); }
static void ball_menu_pin(GtkMenuItem *m, gpointer d) { (void)m; (void)d; pin_create_from_clipboard(); }
static void ball_menu_long(GtkMenuItem *m, gpointer d) { (void)m; (void)d; overlay_start(OVERLAY_LONG); }
static void ball_menu_rec(GtkMenuItem *m, gpointer d) { (void)m; (void)d; overlay_start(OVERLAY_RECORD); }
static void ball_menu_ocr(GtkMenuItem *m, gpointer d) { (void)m; (void)d; overlay_start(OVERLAY_OCR); }
static void ball_menu_tr(GtkMenuItem *m, gpointer d) { (void)m; (void)d; overlay_start(OVERLAY_TRANSLATE); }
static void ball_menu_dly(GtkMenuItem *m, gpointer d) { (void)m; (void)d; overlay_start_delayed(g_app.cfg.delay_sec); }
static void ball_menu_hide(GtkMenuItem *m, gpointer d) {
    (void)m; (void)d;
    g_app.cfg.show_float_ball = false;
    config_save(&g_app.cfg);
    float_ball_set_visible(false);
}

static gboolean on_ball_press(GtkWidget *w, GdkEventButton *ev, gpointer data) {
    (void)w; (void)data;
    if (ev->button == 3) {
        GtkWidget *menu = gtk_menu_new();
        theme_apply_dark_menu(menu);
        const struct { const char *lbl; GCallback cb; } defs[] = {
            {"截图", G_CALLBACK(ball_menu_snip)},
            {"贴图剪贴板", G_CALLBACK(ball_menu_pin)},
            {"长截图", G_CALLBACK(ball_menu_long)},
            {"录屏 GIF/MP4", G_CALLBACK(ball_menu_rec)},
            {"OCR 识字", G_CALLBACK(ball_menu_ocr)},
            {"AI 截图翻译", G_CALLBACK(ball_menu_tr)},
            {"延时截图", G_CALLBACK(ball_menu_dly)},
            {NULL, NULL},
            {"隐藏悬浮球", G_CALLBACK(ball_menu_hide)},
        };
        for (size_t i = 0; i < sizeof(defs) / sizeof(defs[0]); i++) {
            if (!defs[i].lbl) {
                gtk_menu_shell_append(GTK_MENU_SHELL(menu), gtk_separator_menu_item_new());
                continue;
            }
            GtkWidget *mi = gtk_menu_item_new_with_label(defs[i].lbl);
            g_signal_connect(mi, "activate", defs[i].cb, NULL);
            gtk_menu_shell_append(GTK_MENU_SHELL(menu), mi);
        }
        gtk_widget_show_all(menu);
        gtk_menu_popup_at_pointer(GTK_MENU(menu), (GdkEvent *)ev);
        return TRUE;
    }
    if (ev->button == 1) {
        g_ball_dragging = true;
        g_ball_moved = false;
        g_ball_rx = (int)ev->x_root;
        g_ball_ry = (int)ev->y_root;
        gtk_window_get_position(GTK_WINDOW(g_ball), &g_ball_wx, &g_ball_wy);
    }
    return TRUE;
}

static gboolean on_ball_motion(GtkWidget *w, GdkEventMotion *ev, gpointer data) {
    (void)w; (void)data;
    if (!g_ball_dragging) return FALSE;
    int dx = (int)ev->x_root - g_ball_rx;
    int dy = (int)ev->y_root - g_ball_ry;
    if (abs(dx) > 4 || abs(dy) > 4) g_ball_moved = true;
    if (g_ball_moved) gtk_window_move(GTK_WINDOW(g_ball), g_ball_wx + dx, g_ball_wy + dy);
    return TRUE;
}

static gboolean on_ball_release(GtkWidget *w, GdkEventButton *ev, gpointer data) {
    (void)w; (void)data;
    if (ev->button == 1) {
        bool click = !g_ball_moved;
        g_ball_dragging = false;
        g_ball_moved = false;
        if (click) overlay_start(OVERLAY_SNIP);
    }
    return TRUE;
}

static gboolean on_ball_enter(GtkWidget *w, GdkEventCrossing *ev, gpointer data) {
    (void)w; (void)ev; (void)data;
    g_ball_hover = true;
    gtk_widget_queue_draw(w);
    return FALSE;
}

static gboolean on_ball_leave(GtkWidget *w, GdkEventCrossing *ev, gpointer data) {
    (void)w; (void)ev; (void)data;
    g_ball_hover = false;
    gtk_widget_queue_draw(w);
    return FALSE;
}

void float_ball_set_visible(bool show) {
    if (!show) {
        if (g_ball) {
            GdkWindow *gw = gtk_widget_get_window(g_ball);
            if (gw) app_unregister_own_window(GDK_WINDOW_XID(gw));
            gtk_widget_destroy(g_ball);
            g_ball = NULL;
        }
        return;
    }
    if (g_ball) {
        gtk_widget_show_all(g_ball);
        return;
    }

    g_ball = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_title(GTK_WINDOW(g_ball), "Sholuna 悬浮球");
    gtk_window_set_decorated(GTK_WINDOW(g_ball), FALSE);
    gtk_window_set_keep_above(GTK_WINDOW(g_ball), TRUE);
    gtk_window_set_skip_taskbar_hint(GTK_WINDOW(g_ball), TRUE);
    gtk_window_set_skip_pager_hint(GTK_WINDOW(g_ball), TRUE);
    gtk_window_set_accept_focus(GTK_WINDOW(g_ball), FALSE);
    gtk_widget_set_app_paintable(g_ball, TRUE);
    GdkVisual *vis = gdk_screen_get_rgba_visual(gtk_widget_get_screen(g_ball));
    if (vis) gtk_widget_set_visual(g_ball, vis);

    GtkWidget *area = gtk_drawing_area_new();
    gtk_widget_set_size_request(area, 44, 44);
    gtk_widget_add_events(area, GDK_BUTTON_PRESS_MASK | GDK_BUTTON_RELEASE_MASK |
                          GDK_POINTER_MOTION_MASK | GDK_ENTER_NOTIFY_MASK | GDK_LEAVE_NOTIFY_MASK);
    gtk_container_add(GTK_CONTAINER(g_ball), area);

    g_signal_connect(area, "draw", G_CALLBACK(on_ball_draw), NULL);
    g_signal_connect(area, "button-press-event", G_CALLBACK(on_ball_press), NULL);
    g_signal_connect(area, "button-release-event", G_CALLBACK(on_ball_release), NULL);
    g_signal_connect(area, "motion-notify-event", G_CALLBACK(on_ball_motion), NULL);
    g_signal_connect(area, "enter-notify-event", G_CALLBACK(on_ball_enter), NULL);
    g_signal_connect(area, "leave-notify-event", G_CALLBACK(on_ball_leave), NULL);

    Display *dpy = capture_xdisplay();
    int sw = dpy ? DisplayWidth(dpy, DefaultScreen(dpy)) : 1920;
    int sh = dpy ? DisplayHeight(dpy, DefaultScreen(dpy)) : 1080;
    gtk_window_move(GTK_WINDOW(g_ball), sw - 74, sh - 180);
    gtk_widget_show_all(g_ball);
    GdkWindow *gw = gtk_widget_get_window(g_ball);
    if (gw) app_register_own_window(GDK_WINDOW_XID(gw));
}

void float_ball_toggle(void) {
    g_app.cfg.show_float_ball = !g_app.cfg.show_float_ball;
    config_save(&g_app.cfg);
    float_ball_set_visible(g_app.cfg.show_float_ball);
}

bool float_ball_is_visible(void) {
    return g_ball != NULL;
}

void float_ball_cleanup(void) {
    float_ball_set_visible(false);
}
