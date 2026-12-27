#include "sholuna.h"

#include <ctype.h>
#include <gdk/gdkx.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <X11/Xlib.h>
#include <X11/keysym.h>

typedef struct {
    bool grabbed;
    KeyCode keycode;
    unsigned int mods;
} HotkeySlot;

static HotkeySlot g_slots[HK_COUNT];
static bool g_filter_installed = false;
static bool g_grab_error = false;
static const unsigned int LOCK_MASKS[4] = { 0, LockMask, Mod2Mask, LockMask | Mod2Mask };

static int grab_error_handler(Display *dpy, XErrorEvent *ev) {
    (void)dpy;
    if (ev && (ev->error_code == BadAccess || ev->error_code == BadValue ||
               ev->error_code == BadWindow)) {
        g_grab_error = true;
    }
    return 0;
}

const char *hotkey_get_spec(HotkeyAction act) {
    switch (act) {
        case HK_SNIP:        return g_app.cfg.hk_snip;
        case HK_DELAY:       return g_app.cfg.hk_delay;
        case HK_SNIP_COPY:   return g_app.cfg.hk_snip_copy;
        case HK_PIN:         return g_app.cfg.hk_pin;
        case HK_RESTORE_PIN: return g_app.cfg.hk_restore_pin;
        case HK_CLOSE_PINS:  return g_app.cfg.hk_close_pins;
        case HK_TOGGLE_PINS: return g_app.cfg.hk_toggle_pins;
        case HK_OCR:         return g_app.cfg.hk_ocr;
        case HK_RECORD:      return g_app.cfg.hk_record;
        case HK_TRANSLATE:   return g_app.cfg.hk_translate;
        default:             return "";
    }
}

static KeySym lookup_keysym(const char *tok) {
    if (!tok || !*tok) return NoSymbol;
    size_t n = strlen(tok);
    if (n == 1) {
        unsigned char c = (unsigned char)tok[0];
        if (c >= '0' && c <= '9') return XK_0 + (c - '0');
        if (c >= 'a' && c <= 'z') return XK_a + (c - 'a');
        if (c >= 'A' && c <= 'Z') return XK_a + (c - 'A');
        if (c == '`') return XK_grave;
        if (c == '-') return XK_minus;
        if (c == '=') return XK_equal;
        if (c == ',') return XK_comma;
        if (c == '.') return XK_period;
        if (c == '/') return XK_slash;
        if (c == ';') return XK_semicolon;
        if (c == '[') return XK_bracketleft;
        if (c == ']') return XK_bracketright;
        if (c == '\\') return XK_backslash;
    }
    if (strcasecmp(tok, "grave") == 0 || strcasecmp(tok, "backtick") == 0) return XK_grave;
    if (strcasecmp(tok, "minus") == 0) return XK_minus;
    if (strcasecmp(tok, "equal") == 0 || strcasecmp(tok, "plus") == 0) return XK_equal;
    if (strcasecmp(tok, "print") == 0 || strcasecmp(tok, "prtsc") == 0) return XK_Print;
    if (strcasecmp(tok, "space") == 0) return XK_space;
    if (strcasecmp(tok, "tab") == 0) return XK_Tab;
    if (strcasecmp(tok, "enter") == 0 || strcasecmp(tok, "return") == 0) return XK_Return;
    if (strcasecmp(tok, "esc") == 0 || strcasecmp(tok, "escape") == 0) return XK_Escape;
    if (strcasecmp(tok, "f") != 0 && (tok[0] == 'F' || tok[0] == 'f') && isdigit((unsigned char)tok[1])) {
        int fn = atoi(tok + 1);
        if (fn >= 1 && fn <= 12) return XK_F1 + (KeySym)(fn - 1);
    }
    return XStringToKeysym(tok);
}

static char *trim_tok(char *s) {
    while (*s && isspace((unsigned char)*s)) s++;
    size_t n = strlen(s);
    while (n > 0 && isspace((unsigned char)s[n - 1])) s[--n] = '\0';
    return s;
}

bool hotkey_parse_spec(const char *spec, unsigned int *out_mods, KeySym *out_sym) {
    if (!spec || !*spec || !out_mods || !out_sym) return false;
    char buf[128];
    snprintf(buf, sizeof(buf), "%s", spec);
    char *s = trim_tok(buf);
    if (!*s) return false;

    unsigned int mods = 0;
    char *parts[8];
    int count = 0;
    char *p = s;
    while (count < 8) {
        parts[count++] = p;
        char *plus = strchr(p, '+');
        if (!plus) break;
        *plus = '\0';
        p = plus + 1;
    }
    if (count <= 0) return false;

    for (int i = 0; i < count - 1; i++) {
        char *m = trim_tok(parts[i]);
        if (strcasecmp(m, "ctrl") == 0 || strcasecmp(m, "control") == 0 ||
            strcasecmp(m, "primary") == 0) {
            mods |= ControlMask;
        } else if (strcasecmp(m, "shift") == 0) {
            mods |= ShiftMask;
        } else if (strcasecmp(m, "alt") == 0 || strcasecmp(m, "mod1") == 0) {
            mods |= Mod1Mask;
        } else if (strcasecmp(m, "super") == 0 || strcasecmp(m, "meta") == 0 ||
                   strcasecmp(m, "win") == 0 || strcasecmp(m, "mod4") == 0) {
            mods |= Mod4Mask;
        } else {
            return false;
        }
    }

    char *key_tok = trim_tok(parts[count - 1]);
    KeySym sym = lookup_keysym(key_tok);
    if (sym == NoSymbol) return false;

    *out_mods = mods;
    *out_sym = sym;
    return true;
}

static gboolean hotkey_dispatch_idle(gpointer data) {
    HotkeyAction act = (HotkeyAction)GPOINTER_TO_INT(data);
    if (g_app.overlay_active) return G_SOURCE_REMOVE;
    switch (act) {
        case HK_SNIP:        overlay_start(OVERLAY_SNIP); break;
        case HK_DELAY:       overlay_start_delayed(g_app.cfg.delay_sec); break;
        case HK_SNIP_COPY:   overlay_start(OVERLAY_SNIP_COPY); break;
        case HK_PIN:         pin_create_from_clipboard(); break;
        case HK_RESTORE_PIN: pin_restore_last(); break;
        case HK_CLOSE_PINS:  pin_close_all_to_trash(); break;
        case HK_TOGGLE_PINS: pin_toggle_all_visibility(); break;
        case HK_OCR:         overlay_start(OVERLAY_OCR); break;
        case HK_RECORD:      overlay_start(OVERLAY_RECORD); break;
        case HK_TRANSLATE:   overlay_start(OVERLAY_TRANSLATE); break;
        default: break;
    }
    return G_SOURCE_REMOVE;
}

static bool active_window_is_fullscreen(void) {
    Display *dpy = GDK_DISPLAY_XDISPLAY(gdk_display_get_default());
    if (!dpy) return false;
    Atom a_active = XInternAtom(dpy, "_NET_ACTIVE_WINDOW", False);
    Atom a_state = XInternAtom(dpy, "_NET_WM_STATE", False);
    Atom a_fs = XInternAtom(dpy, "_NET_WM_STATE_FULLSCREEN", False);
    Atom actual = None; int fmt = 0; unsigned long nitems = 0, bytes = 0;
    unsigned char *prop = NULL;
    Window active = None;
    if (XGetWindowProperty(dpy, DefaultRootWindow(dpy), a_active, 0, 1, False,
                           AnyPropertyType, &actual, &fmt, &nitems, &bytes, &prop) == Success && prop) {
        if (nitems >= 1) active = *(Window *)prop;
        XFree(prop);
    }
    if (!active || app_is_own_window(active)) return false;
    prop = NULL; nitems = 0;
    bool fs = false;
    if (XGetWindowProperty(dpy, active, a_state, 0, 16, False, AnyPropertyType,
                           &actual, &fmt, &nitems, &bytes, &prop) == Success && prop) {
        Atom *atoms = (Atom *)prop;
        for (unsigned long i = 0; i < nitems; i++) {
            if (atoms[i] == a_fs) { fs = true; break; }
        }
        XFree(prop);
    }
    return fs;
}

static GdkFilterReturn hotkey_x11_filter(GdkXEvent *xevent, GdkEvent *event, gpointer data) {
    (void)event; (void)data;
    if (!g_app.cfg.hotkeys_enabled) return GDK_FILTER_CONTINUE;
    XEvent *xev = (XEvent *)xevent;
    if (xev->type != KeyPress) return GDK_FILTER_CONTINUE;

    unsigned int st = xev->xkey.state & (ControlMask | ShiftMask | Mod1Mask | Mod4Mask);
    for (int i = 0; i < HK_COUNT; i++) {
        if (g_slots[i].grabbed && g_slots[i].keycode == xev->xkey.keycode &&
            g_slots[i].mods == st) {
            if (g_app.cfg.hk_disable_fullscreen && active_window_is_fullscreen()) {
                return GDK_FILTER_CONTINUE;
            }
            if (!g_app.overlay_active) {
                g_timeout_add(30, hotkey_dispatch_idle, GINT_TO_POINTER(i));
            }
            return GDK_FILTER_REMOVE;
        }
    }
    return GDK_FILTER_CONTINUE;
}

static void ungrab_all(Display *dpy) {
    if (!dpy) return;
    Window root = DefaultRootWindow(dpy);
    int (*old_h)(Display *, XErrorEvent *) = XSetErrorHandler(grab_error_handler);
    for (int i = 0; i < HK_COUNT; i++) {
        if (!g_slots[i].grabbed) continue;
        for (int j = 0; j < 4; j++) {
            XUngrabKey(dpy, g_slots[i].keycode, g_slots[i].mods | LOCK_MASKS[j], root);
        }
        g_slots[i].grabbed = false;
        g_slots[i].keycode = 0;
        g_slots[i].mods = 0;
    }
    XSync(dpy, False);
    XSetErrorHandler(old_h);
}

bool hotkey_is_grabbed(HotkeyAction act) {
    if (act < 0 || act >= HK_COUNT) return false;
    return g_slots[act].grabbed;
}

void hotkey_reload(void) {
    Display *dpy = GDK_DISPLAY_XDISPLAY(gdk_display_get_default());
    if (!dpy) return;
    ungrab_all(dpy);
    if (!g_app.cfg.hotkeys_enabled) {
        fprintf(stderr, "hotkey: global shortcuts disabled\n");
        return;
    }

    Window root = DefaultRootWindow(dpy);
    int (*old_h)(Display *, XErrorEvent *) = XSetErrorHandler(grab_error_handler);
    int ok = 0, total = 0;

    for (int i = 0; i < HK_COUNT; i++) {
        const char *spec = hotkey_get_spec((HotkeyAction)i);
        if (!spec || !*spec) continue;
        total++;
        unsigned int mods = 0;
        KeySym sym = NoSymbol;
        if (!hotkey_parse_spec(spec, &mods, &sym)) {
            fprintf(stderr, "hotkey: invalid spec '%s'\n", spec);
            continue;
        }
        KeyCode kc = XKeysymToKeycode(dpy, sym);
        if (kc == 0) {
            fprintf(stderr, "hotkey: no keycode for '%s'\n", spec);
            continue;
        }
        g_grab_error = false;
        for (int j = 0; j < 4; j++) {
            XGrabKey(dpy, kc, mods | LOCK_MASKS[j], root, False, GrabModeAsync, GrabModeAsync);
        }
        XSync(dpy, False);
        if (g_grab_error) {
            for (int j = 0; j < 4; j++) {
                XUngrabKey(dpy, kc, mods | LOCK_MASKS[j], root);
            }
            XSync(dpy, False);
            fprintf(stderr, "hotkey: failed to grab %s (occupied)\n", spec);
        } else {
            g_slots[i].grabbed = true;
            g_slots[i].keycode = kc;
            g_slots[i].mods = mods;
            ok++;
        }
    }
    XSetErrorHandler(old_h);
    fprintf(stderr, "hotkey: grabbed %d/%d global shortcuts\n", ok, total);
}

void hotkey_init(void) {
    memset(g_slots, 0, sizeof(g_slots));
    if (!g_filter_installed) {
        gdk_window_add_filter(NULL, hotkey_x11_filter, NULL);
        g_filter_installed = true;
    }
    hotkey_reload();
}

void hotkey_cleanup(void) {
    Display *dpy = GDK_DISPLAY_XDISPLAY(gdk_display_get_default());
    ungrab_all(dpy);
    if (g_filter_installed) {
        gdk_window_remove_filter(NULL, hotkey_x11_filter, NULL);
        g_filter_installed = false;
    }
}
