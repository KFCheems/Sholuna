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

static void theme_set_x11_dark_variant(GtkWidget *w, gpointer data) {
    (void)data;
    GdkWindow *gw = gtk_widget_get_window(w);
    if (!gw) return;
    Display *dpy = gdk_x11_display_get_xdisplay(gdk_window_get_display(gw));
    Window xid = GDK_WINDOW_XID(gw);
    if (!dpy || !xid) return;
    Atom prop = XInternAtom(dpy, "_GTK_THEME_VARIANT", False);
    Atom utf8 = XInternAtom(dpy, "UTF8_STRING", False);
    const char *val = "dark";
    XChangeProperty(dpy, xid, prop, utf8, 8, PropModeReplace, (const unsigned char *)val, 4);
    static const char *KDE_DARK_SCHEME = "/usr/share/color-schemes/BreezeDark.colors";
    if (access(KDE_DARK_SCHEME, R_OK) == 0) {
        Atom kde_prop = XInternAtom(dpy, "_KDE_NET_WM_COLOR_SCHEME", False);
        XChangeProperty(dpy, xid, kde_prop, utf8, 8, PropModeReplace,
                        (const unsigned char *)KDE_DARK_SCHEME, (int)strlen(KDE_DARK_SCHEME));
    }
}

void theme_apply_dark_window(GtkWidget *win) {
    if (!win) return;
    theme_init();
    gtk_style_context_add_class(gtk_widget_get_style_context(win), "sholuna-dark");
    if (gtk_widget_get_realized(win)) theme_set_x11_dark_variant(win, NULL);
    g_signal_connect(win, "realize", G_CALLBACK(theme_set_x11_dark_variant), NULL);
}

void theme_apply_dark_menu(GtkWidget *menu) {
    if (!menu) return;
    theme_init();
    gtk_style_context_add_class(gtk_widget_get_style_context(menu), "sholuna-menu");
}

void theme_init(void) {
    if (g_css) return;
    static const char *SHOLUNA_CSS =
        /* ── Base surfaces ── */
        ".sholuna-dark, .sholuna-dark window, .sholuna-dark dialog {"
        "  background-image: none;"
        "  background-color: #1B1F2A;"
        "  color: #F1F5F9;"
        "  font-family: 'Noto Sans CJK SC', sans-serif;"
        "}"
        ".sholuna-dark headerbar, .sholuna-dark .dialog-action-area {"
        "  background-image: none;"
        "  background-color: #14171F;"
        "  border-top: 1px solid rgba(255,255,255,0.08);"
        "  padding: 6px 10px;"
        "}"
        ".sholuna-hud, .sholuna-hud window {"
        "  background-image: none;"
        "  background-color: rgba(20, 23, 31, 0.96);"
        "  color: #F1F5F9;"
        "  border: 1px solid rgba(255,255,255,0.14);"
        "  border-radius: 10px;"
        "  padding: 5px 8px;"
        "}"
        ".sholuna-hud label, .sholuna-dark label {"
        "  color: #E2E8F0;"
        "  text-shadow: none;"
        "}"
        /* ── Cards & semantic text ── */
        ".sholuna-card {"
        "  background-image: none;"
        "  background-color: #212634;"
        "  border: 1px solid rgba(255,255,255,0.08);"
        "  border-radius: 10px;"
        "  padding: 12px 14px;"
        "}"
        ".sholuna-card-title {"
        "  color: #94A3B8;"
        "  font-size: 11px;"
        "  font-weight: bold;"
        "  margin-bottom: 4px;"
        "}"
        ".sholuna-section-title {"
        "  color: #1D9BF0;"
        "  font-size: 15px;"
        "  font-weight: bold;"
        "  margin-bottom: 4px;"
        "}"
        ".sholuna-dark label.sholuna-dim, .sholuna-hud label.sholuna-dim, .sholuna-dim {"
        "  color: #94A3B8;"
        "  font-size: 11px;"
        "}"
        ".sholuna-dark label.sholuna-ok, .sholuna-ok {"
        "  color: #22C55E;"
        "  font-weight: bold;"
        "}"
        ".sholuna-dark label.sholuna-warn, .sholuna-warn {"
        "  color: #F59E0B;"
        "  font-weight: bold;"
        "}"
        ".sholuna-mono {"
        "  font-family: 'Noto Sans Mono CJK SC', monospace;"
        "  font-weight: bold;"
        "}"
        /* ── Buttons (explicit specificity beats Breeze & default dark rule) ── */
        ".sholuna-hud button, .sholuna-dark button {"
        "  background-image: none;"
        "  background-color: #262C3D;"
        "  color: #F1F5F9;"
        "  text-shadow: none;"
        "  box-shadow: none;"
        "  border: 1px solid rgba(255,255,255,0.12);"
        "  border-radius: 6px;"
        "  padding: 4px 10px;"
        "  font-size: 12px;"
        "  font-weight: 500;"
        "  min-height: 22px;"
        "}"
        ".sholuna-hud button label, .sholuna-dark button label {"
        "  color: #F1F5F9;"
        "  text-shadow: none;"
        "}"
        ".sholuna-hud button:hover, .sholuna-dark button:hover {"
        "  background-image: none;"
        "  background-color: #323B52;"
        "  border-color: rgba(29,155,240,0.65);"
        "}"
        ".sholuna-hud button:active, .sholuna-dark button:active {"
        "  background-image: none;"
        "  background-color: #1580CC;"
        "  border-color: #33ACFA;"
        "}"
        ".sholuna-dark button:disabled, .sholuna-hud button:disabled {"
        "  background-image: none;"
        "  background-color: #1C202B;"
        "  border-color: rgba(255,255,255,0.06);"
        "  color: #525B70;"
        "  opacity: 0.72;"
        "}"
        ".sholuna-dark button:disabled label, .sholuna-hud button:disabled label {"
        "  color: #525B70;"
        "}"
        ".sholuna-dark button.sholuna-accent, .sholuna-hud button.sholuna-accent,"
        ".sholuna-dark button.sholuna-accent:checked, .sholuna-hud button.sholuna-accent:checked {"
        "  background-image: none;"
        "  background-color: #1D9BF0;"
        "  color: #FFFFFF;"
        "  border-color: #33ACFA;"
        "  font-weight: bold;"
        "}"
        ".sholuna-dark button.sholuna-accent label, .sholuna-hud button.sholuna-accent label {"
        "  color: #FFFFFF;"
        "  font-weight: bold;"
        "}"
        ".sholuna-dark button.sholuna-accent:hover, .sholuna-hud button.sholuna-accent:hover {"
        "  background-image: none;"
        "  background-color: #33ACFA;"
        "  border-color: #60C2FF;"
        "}"
        ".sholuna-dark button.sholuna-accent:active, .sholuna-hud button.sholuna-accent:active {"
        "  background-image: none;"
        "  background-color: #1580CC;"
        "}"
        ".sholuna-dark button.sholuna-danger, .sholuna-hud button.sholuna-danger {"
        "  background-image: none;"
        "  background-color: #C9333E;"
        "  color: #FFFFFF;"
        "  border-color: #E04550;"
        "  font-weight: bold;"
        "}"
        ".sholuna-dark button.sholuna-danger label, .sholuna-hud button.sholuna-danger label {"
        "  color: #FFFFFF;"
        "  font-weight: bold;"
        "}"
        ".sholuna-dark button.sholuna-danger:hover, .sholuna-hud button.sholuna-danger:hover {"
        "  background-image: none;"
        "  background-color: #E04550;"
        "  border-color: #FF6B74;"
        "}"
        ".sholuna-dark button.sholuna-active, .sholuna-hud button.sholuna-active,"
        ".sholuna-dark togglebutton:checked, .sholuna-hud togglebutton:checked {"
        "  background-image: none;"
        "  background-color: rgba(29, 155, 240, 0.28);"
        "  color: #FFFFFF;"
        "  border-color: #1D9BF0;"
        "  font-weight: bold;"
        "}"
        ".sholuna-dark button.sholuna-active label, .sholuna-hud button.sholuna-active label,"
        ".sholuna-dark togglebutton:checked label, .sholuna-hud togglebutton:checked label {"
        "  color: #FFFFFF;"
        "}"
        /* ── Entries, textviews, spinbuttons & comboboxes ── */
        ".sholuna-dark entry, .sholuna-hud entry, .sholuna-dark textview text,"
        ".sholuna-dark spinbutton, .sholuna-hud spinbutton,"
        ".sholuna-dark combobox button.combo, .sholuna-hud combobox button.combo {"
        "  background-image: none;"
        "  background-color: #14171F;"
        "  color: #F1F5F9;"
        "  caret-color: #33ACFA;"
        "  border: 1px solid rgba(255,255,255,0.14);"
        "  border-radius: 6px;"
        "  padding: 4px 8px;"
        "}"
        ".sholuna-dark entry:focus, .sholuna-hud entry:focus,"
        ".sholuna-dark spinbutton:focus, .sholuna-hud spinbutton:focus {"
        "  border-color: #1D9BF0;"
        "  box-shadow: 0 0 0 1px rgba(29,155,240,0.35);"
        "}"
        ".sholuna-dark spinbutton entry, .sholuna-hud spinbutton entry {"
        "  background-color: transparent;"
        "  border: none;"
        "  box-shadow: none;"
        "  padding: 0 4px;"
        "}"
        ".sholuna-dark spinbutton button, .sholuna-hud spinbutton button {"
        "  background-color: #262C3D;"
        "  border: none;"
        "  border-left: 1px solid rgba(255,255,255,0.08);"
        "  border-radius: 0;"
        "  padding: 2px 6px;"
        "}"
        /* ── Checkbuttons (eliminates Breeze Light white boxes) ── */
        ".sholuna-dark checkbutton, .sholuna-hud checkbutton {"
        "  color: #E2E8F0;"
        "  padding: 2px 0;"
        "}"
        ".sholuna-dark checkbutton check, .sholuna-hud checkbutton check {"
        "  background-image: none;"
        "  background-color: #14171F;"
        "  border: 1.5px solid rgba(255,255,255,0.30);"
        "  border-radius: 4px;"
        "  min-width: 15px;"
        "  min-height: 15px;"
        "  margin-right: 4px;"
        "  color: #FFFFFF;"
        "  -gtk-icon-shadow: none;"
        "}"
        ".sholuna-dark checkbutton:hover check, .sholuna-hud checkbutton:hover check {"
        "  border-color: #33ACFA;"
        "}"
        ".sholuna-dark checkbutton check:checked, .sholuna-hud checkbutton check:checked {"
        "  background-image: none;"
        "  background-color: #1D9BF0;"
        "  border-color: #33ACFA;"
        "  color: #FFFFFF;"
        "}"
        ".sholuna-dark checkbutton:disabled, .sholuna-hud checkbutton:disabled {"
        "  color: #525B70;"
        "}"
        ".sholuna-dark checkbutton:disabled check, .sholuna-hud checkbutton:disabled check {"
        "  background-color: #1C202B;"
        "  border-color: rgba(255,255,255,0.12);"
        "}"
        /* ── Popup Menus (dark root + submenus) ── */
        ".sholuna-dark menu, .sholuna-hud menu, menu.sholuna-menu {"
        "  background-image: none;"
        "  background-color: #1B1F2A;"
        "  color: #E2E8F0;"
        "  border: 1px solid rgba(255,255,255,0.14);"
        "  border-radius: 8px;"
        "  padding: 5px;"
        "}"
        ".sholuna-dark menu menuitem, .sholuna-hud menu menuitem, menu.sholuna-menu menuitem {"
        "  background-image: none;"
        "  background-color: transparent;"
        "  color: #E2E8F0;"
        "  padding: 5px 12px;"
        "  border-radius: 5px;"
        "}"
        ".sholuna-dark menu menuitem label, .sholuna-hud menu menuitem label, menu.sholuna-menu menuitem label {"
        "  color: #E2E8F0;"
        "}"
        ".sholuna-dark menu menuitem:hover, .sholuna-hud menu menuitem:hover, menu.sholuna-menu menuitem:hover {"
        "  background-image: none;"
        "  background-color: #1D9BF0;"
        "  color: #FFFFFF;"
        "}"
        ".sholuna-dark menu menuitem:hover label, .sholuna-hud menu menuitem:hover label, menu.sholuna-menu menuitem:hover label {"
        "  color: #FFFFFF;"
        "}"
        ".sholuna-dark menu separator, .sholuna-hud menu separator, menu.sholuna-menu separator {"
        "  background-color: rgba(255,255,255,0.10);"
        "  margin: 4px 6px;"
        "  min-height: 1px;"
        "}"
        /* ── StackSidebar (kills Breeze Light white unselected rows!) ── */
        ".sholuna-dark stacksidebar, .sholuna-dark stacksidebar viewport,"
        ".sholuna-dark stacksidebar list, .sholuna-dark list {"
        "  background-image: none;"
        "  background-color: #14171F;"
        "  border: none;"
        "}"
        ".sholuna-dark stacksidebar list {"
        "  border-right: 1px solid rgba(255,255,255,0.08);"
        "  padding: 6px 0;"
        "}"
        ".sholuna-dark stacksidebar row {"
        "  background-image: none;"
        "  background-color: transparent;"
        "  box-shadow: none;"
        "  border: 1px solid transparent;"
        "  padding: 10px 14px;"
        "  border-radius: 7px;"
        "  margin: 2px 8px;"
        "}"
        ".sholuna-dark stacksidebar row label {"
        "  color: #94A3B8;"
        "  font-weight: 500;"
        "}"
        ".sholuna-dark stacksidebar row:hover {"
        "  background-image: none;"
        "  background-color: rgba(255,255,255,0.06);"
        "}"
        ".sholuna-dark stacksidebar row:hover label {"
        "  color: #E2E8F0;"
        "}"
        ".sholuna-dark stacksidebar row:selected {"
        "  background-image: none;"
        "  background-color: rgba(29, 155, 240, 0.20);"
        "  border-color: rgba(29, 155, 240, 0.45);"
        "}"
        ".sholuna-dark stacksidebar row:selected label {"
        "  color: #FFFFFF;"
        "  font-weight: bold;"
        "}"
        /* ── Notebook ── */
        ".sholuna-dark notebook header {"
        "  background-image: none;"
        "  background-color: #14171F;"
        "  border-bottom: 1px solid rgba(255,255,255,0.10);"
        "}"
        ".sholuna-dark notebook tab {"
        "  background-image: none;"
        "  background-color: transparent;"
        "  color: #94A3B8;"
        "  padding: 7px 14px;"
        "  border: none;"
        "  box-shadow: none;"
        "}"
        ".sholuna-dark notebook tab label { color: #94A3B8; }"
        ".sholuna-dark notebook tab:checked {"
        "  background-image: none;"
        "  background-color: rgba(29, 155, 240, 0.16);"
        "  color: #FFFFFF;"
        "  border-bottom: 2px solid #1D9BF0;"
        "}"
        ".sholuna-dark notebook tab:checked label { color: #FFFFFF; font-weight: bold; }"
        ".sholuna-dark notebook > stack {"
        "  background-image: none;"
        "  background-color: #1B1F2A;"
        "}"
        /* ── Scales, scrollbars, separators, treeviews, flowbox ── */
        ".sholuna-dark scale trough, .sholuna-hud scale trough {"
        "  background-color: #2B3245;"
        "  border-radius: 4px;"
        "  min-height: 5px;"
        "}"
        ".sholuna-dark scale highlight, .sholuna-hud scale highlight {"
        "  background-color: #1D9BF0;"
        "  border-radius: 4px;"
        "}"
        ".sholuna-dark scale slider, .sholuna-hud scale slider {"
        "  background-image: none;"
        "  background-color: #F1F5F9;"
        "  border: 2px solid #1D9BF0;"
        "  border-radius: 99px;"
        "  min-width: 14px;"
        "  min-height: 14px;"
        "  margin: -5px;"
        "}"
        ".sholuna-dark scrollbar, .sholuna-dark scrollbar trough {"
        "  background-color: transparent;"
        "  border: none;"
        "}"
        ".sholuna-dark scrollbar slider {"
        "  background-color: rgba(148,163,184,0.32);"
        "  border-radius: 99px;"
        "  min-width: 6px;"
        "  min-height: 6px;"
        "}"
        ".sholuna-dark scrollbar slider:hover {"
        "  background-color: rgba(148,163,184,0.55);"
        "}"
        ".sholuna-dark separator, .sholuna-hud separator {"
        "  background-color: rgba(255,255,255,0.12);"
        "  min-width: 1px;"
        "  min-height: 1px;"
        "}"
        ".sholuna-dark treeview, .sholuna-dark treeview view {"
        "  background-color: #14171F;"
        "  color: #E2E8F0;"
        "}"
        ".sholuna-dark treeview header button {"
        "  background-image: none;"
        "  background-color: #212634;"
        "  color: #94A3B8;"
        "  border-radius: 0;"
        "  border-bottom: 1px solid rgba(255,255,255,0.10);"
        "}"
        ".sholuna-dark scrolledwindow {"
        "  background-color: transparent;"
        "}"
        ".sholuna-dark flowboxchild {"
        "  padding: 0;"
        "  background: transparent;"
        "}";

    g_css = gtk_css_provider_new();
    gtk_css_provider_load_from_data(g_css, SHOLUNA_CSS, -1, NULL);
    GdkScreen *scr = gdk_screen_get_default();
    if (scr) {
        gtk_style_context_add_provider_for_screen(
            scr, GTK_STYLE_PROVIDER(g_css), GTK_STYLE_PROVIDER_PRIORITY_USER);
    }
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
