#include "sholuna.h"

#include <ctype.h>
#include <gdk/gdkx.h>
#include <malloc.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>

#define CB_INCR_CHUNK 262144
#define CB_MAX_INCR   8
#define CB_MAX_RAW_PNG (64u * 1024u * 1024u)

typedef enum {
    CB_KIND_NONE = 0,
    CB_KIND_SMART,
    CB_KIND_FILE,
    CB_KIND_IMAGE,
    CB_KIND_TEXT
} CbOwnerKind;

typedef struct {
    bool owns_clipboard;
    CbOwnerKind kind;
    uint8_t *png_bytes;
    size_t png_len;
    char *file_path;
    char *file_uri;
    char *plain_text;
    Time own_time;
} CbState;

typedef struct {
    bool active;
    Window req_win;
    Atom prop;
    Atom type;
    uint8_t *data;
    size_t len;
    size_t offset;
    int64_t last_ms;
} IncrTransfer;

static CbState g_cb = {0};
static IncrTransfer g_incrs[CB_MAX_INCR];
static Window g_cb_win = None;
static bool g_cb_filter_installed = false;

static Atom A_CLIPBOARD = None;
static Atom A_TARGETS = None;
static Atom A_TIMESTAMP = None;
static Atom A_MULTIPLE = None;
static Atom A_INCR = None;
static Atom A_IMAGE_PNG = None;
static Atom A_URI_LIST = None;
static Atom A_GNOME_FILES = None;
static Atom A_UTF8_STRING = None;
static Atom A_TEXT_PLAIN = None;
static Atom A_TEXT_PLAIN_UTF8 = None;
static Atom A_NET_WM_PID = None;
static Atom A_NET_ACTIVE_WINDOW = None;

static int cb_x11_error_handler(Display *dpy, XErrorEvent *ev) {
    (void)dpy; (void)ev;
    return 0;
}

static int64_t now_ms(void) {
    return g_get_monotonic_time() / 1000;
}

static bool is_unreserved_uri_char(unsigned char c) {
    return (isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~' || c == '/');
}

char *uri_from_path(const char *filepath) {
    if (!filepath || !*filepath) return NULL;
    char absbuf[PATH_MAX];
    const char *src = filepath;
    if (filepath[0] != '/') {
        if (realpath(filepath, absbuf)) src = absbuf;
    }
    size_t slen = strlen(src);
    size_t cap = 8 + slen * 3 + 4;
    char *out = malloc(cap);
    if (!out) return NULL;
    memcpy(out, "file://", 7);
    size_t pos = 7;
    static const char hex[] = "0123456789ABCDEF";
    for (size_t i = 0; i < slen; i++) {
        unsigned char c = (unsigned char)src[i];
        if (is_unreserved_uri_char(c)) {
            out[pos++] = (char)c;
        } else {
            out[pos++] = '%';
            out[pos++] = hex[(c >> 4) & 0xF];
            out[pos++] = hex[c & 0xF];
        }
    }
    out[pos] = '\0';
    return out;
}

static int hex_val(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

char *path_from_uri(const char *uri) {
    if (!uri) return NULL;
    while (*uri && isspace((unsigned char)*uri)) uri++;
    if (strncmp(uri, "file://", 7) != 0) return NULL;
    const char *p = uri + 7;
    if (strncmp(p, "localhost/", 10) == 0) p += 9;
    size_t len = strlen(p);
    char *out = malloc(len + 1);
    if (!out) return NULL;
    size_t pos = 0;
    for (size_t i = 0; i < len; i++) {
        if (p[i] == '\r' || p[i] == '\n') break;
        if (p[i] == '%' && i + 2 < len) {
            int h1 = hex_val(p[i + 1]);
            int h2 = hex_val(p[i + 2]);
            if (h1 >= 0 && h2 >= 0) {
                out[pos++] = (char)((h1 << 4) | h2);
                i += 2;
                continue;
            }
        }
        out[pos++] = p[i];
    }
    out[pos] = '\0';
    return out;
}

bool clipboard_is_chat_app_name(const char *name) {
    if (!name || !*name) return false;
    static const char *const CHAT_SUBSTRS[] = {
        "wechat", "weixin", "wxwork", "wework", "xwechat",
        "linuxqq", "tim.exe", "feishu", "lark", "dingtalk",
        "wemeet", "kakaotalk"
    };
    for (size_t i = 0; i < sizeof(CHAT_SUBSTRS) / sizeof(CHAT_SUBSTRS[0]); i++) {
        if (strcasestr(name, CHAT_SUBSTRS[i]) != NULL) return true;
    }
    /* Match standalone "qq" segment (e.g. "QQ", "com.qq.im", "/qq", "qq.exe") without false hits */
    const char *p = name;
    while (*p) {
        if ((p[0] == 'q' || p[0] == 'Q') && (p[1] == 'q' || p[1] == 'Q')) {
            bool left_ok = (p == name) || !isalnum((unsigned char)p[-1]);
            bool right_ok = (p[2] == '\0') || !isalnum((unsigned char)p[2]);
            if (left_ok && right_ok) return true;
        }
        p++;
    }
    return false;
}

static void inspect_window_identity(Display *dpy, Window w, bool *found_identity, bool *is_chat) {
    *found_identity = false;
    *is_chat = false;
    if (!dpy || w == None) return;

    int (*old_h)(Display *, XErrorEvent *) = XSetErrorHandler(cb_x11_error_handler);

    XClassHint ch = {0};
    if (XGetClassHint(dpy, w, &ch) != 0) {
        if ((ch.res_name && ch.res_name[0]) || (ch.res_class && ch.res_class[0])) {
            *found_identity = true;
            if (clipboard_is_chat_app_name(ch.res_name) ||
                clipboard_is_chat_app_name(ch.res_class)) {
                *is_chat = true;
            }
        }
        if (ch.res_name) XFree(ch.res_name);
        if (ch.res_class) XFree(ch.res_class);
    }

    if (!*is_chat && A_NET_WM_PID != None) {
        Atom actual_type = None;
        int actual_fmt = 0;
        unsigned long nitems = 0, bytes_after = 0;
        unsigned char *prop = NULL;
        if (XGetWindowProperty(dpy, w, A_NET_WM_PID, 0, 1, False, XA_CARDINAL,
                               &actual_type, &actual_fmt, &nitems, &bytes_after,
                               &prop) == Success && prop && nitems >= 1 && actual_fmt == 32) {
            long pid = (long)(*(unsigned long *)prop);
            if (pid > 0) {
                *found_identity = true;
                char path[64], buf[513];
                snprintf(path, sizeof(path), "/proc/%ld/comm", pid);
                FILE *fp = fopen(path, "r");
                if (fp) {
                    size_t n = fread(buf, 1, 127, fp);
                    buf[n] = '\0';
                    fclose(fp);
                    if (clipboard_is_chat_app_name(buf)) *is_chat = true;
                }
                if (!*is_chat) {
                    snprintf(path, sizeof(path), "/proc/%ld/cmdline", pid);
                    fp = fopen(path, "r");
                    if (fp) {
                        size_t n = fread(buf, 1, 512, fp);
                        for (size_t i = 0; i < n; i++) {
                            if (buf[i] == '\0') buf[i] = ' ';
                        }
                        buf[n] = '\0';
                        fclose(fp);
                        if (clipboard_is_chat_app_name(buf)) *is_chat = true;
                    }
                }
            }
        }
        if (prop) XFree(prop);
    }

    XSync(dpy, False);
    XSetErrorHandler(old_h);
}

static bool is_chat_requestor(Display *dpy, Window requestor) {
    bool found = false, chat = false;
    inspect_window_identity(dpy, requestor, &found, &chat);
    if (found) return chat;

    if (A_NET_ACTIVE_WINDOW == None) return false;
    int (*old_h)(Display *, XErrorEvent *) = XSetErrorHandler(cb_x11_error_handler);
    Atom actual_type = None;
    int actual_fmt = 0;
    unsigned long nitems = 0, bytes_after = 0;
    unsigned char *prop = NULL;
    Window active = None;
    if (XGetWindowProperty(dpy, DefaultRootWindow(dpy), A_NET_ACTIVE_WINDOW, 0, 1, False,
                           XA_WINDOW, &actual_type, &actual_fmt, &nitems, &bytes_after,
                           &prop) == Success && prop && nitems >= 1 && actual_fmt == 32) {
        active = *(Window *)prop;
    }
    if (prop) XFree(prop);
    XSync(dpy, False);
    XSetErrorHandler(old_h);

    if (active != None) {
        inspect_window_identity(dpy, active, &found, &chat);
        return chat;
    }
    return false;
}

static void incr_free_slot(IncrTransfer *tr) {
    if (!tr) return;
    free(tr->data);
    memset(tr, 0, sizeof(*tr));
}

static void incr_clear_all(void) {
    for (int i = 0; i < CB_MAX_INCR; i++) incr_free_slot(&g_incrs[i]);
}

static void incr_reap_stale(void) {
    int64_t t = now_ms();
    for (int i = 0; i < CB_MAX_INCR; i++) {
        if (g_incrs[i].active && t - g_incrs[i].last_ms > 15000) {
            incr_free_slot(&g_incrs[i]);
        }
    }
}

static void cb_state_clear(void) {
    free(g_cb.png_bytes);  g_cb.png_bytes = NULL;  g_cb.png_len = 0;
    free(g_cb.file_path);  g_cb.file_path = NULL;
    free(g_cb.file_uri);   g_cb.file_uri = NULL;
    free(g_cb.plain_text); g_cb.plain_text = NULL;
    g_cb.kind = CB_KIND_NONE;
    malloc_trim(0);
}

static bool send_property_data(Display *dpy, Window req_win, Atom prop, Atom type,
                               const uint8_t *data, size_t len) {
    int (*old_h)(Display *, XErrorEvent *) = XSetErrorHandler(cb_x11_error_handler);
    bool ok = true;

    if (len <= CB_INCR_CHUNK) {
        XChangeProperty(dpy, req_win, prop, type, 8, PropModeReplace,
                        data, (int)len);
    } else {
        incr_reap_stale();
        int slot = -1;
        for (int i = 0; i < CB_MAX_INCR; i++) {
            if (g_incrs[i].active && g_incrs[i].req_win == req_win && g_incrs[i].prop == prop) {
                incr_free_slot(&g_incrs[i]);
                slot = i;
                break;
            }
        }
        if (slot < 0) {
            for (int i = 0; i < CB_MAX_INCR; i++) {
                if (!g_incrs[i].active) { slot = i; break; }
            }
        }
        if (slot < 0) {
            incr_free_slot(&g_incrs[0]);
            slot = 0;
        }
        uint8_t *copy = malloc(len);
        if (!copy) {
            ok = false;
        } else {
            memcpy(copy, data, len);
            g_incrs[slot].active = true;
            g_incrs[slot].req_win = req_win;
            g_incrs[slot].prop = prop;
            g_incrs[slot].type = type;
            g_incrs[slot].data = copy;
            g_incrs[slot].len = len;
            g_incrs[slot].offset = 0;
            g_incrs[slot].last_ms = now_ms();

            XSelectInput(dpy, req_win, PropertyChangeMask);
            unsigned long total = (unsigned long)len;
            XChangeProperty(dpy, req_win, prop, A_INCR, 32, PropModeReplace,
                            (const unsigned char *)&total, 1);
        }
    }

    XSync(dpy, False);
    XSetErrorHandler(old_h);
    return ok;
}

static bool serve_single_target(Display *dpy, Window req_win, Atom target, Atom prop,
                                bool chat, bool allow_png, bool allow_uri) {
    if (prop == None || target == None) return false;
    int (*old_h)(Display *, XErrorEvent *) = XSetErrorHandler(cb_x11_error_handler);
    bool handled = false;

    if (target == A_TARGETS) {
        Atom list[12];
        int n = 0;
        list[n++] = A_TARGETS;
        list[n++] = A_TIMESTAMP;
        list[n++] = A_MULTIPLE;
        if (g_cb.kind == CB_KIND_TEXT) {
            list[n++] = A_UTF8_STRING;
            list[n++] = A_TEXT_PLAIN_UTF8;
            list[n++] = A_TEXT_PLAIN;
            list[n++] = XA_STRING;
        } else {
            if (allow_png && g_cb.png_bytes && g_cb.png_len > 0) {
                list[n++] = A_IMAGE_PNG;
            }
            if (allow_uri && g_cb.file_uri) {
                list[n++] = A_URI_LIST;
                list[n++] = A_GNOME_FILES;
                list[n++] = A_UTF8_STRING;
                list[n++] = A_TEXT_PLAIN;
                list[n++] = XA_STRING;
            }
        }
        (void)chat;
        XChangeProperty(dpy, req_win, prop, XA_ATOM, 32, PropModeReplace,
                        (const unsigned char *)list, n);
        handled = true;
    } else if (target == A_TIMESTAMP) {
        unsigned long ts = (unsigned long)g_cb.own_time;
        XChangeProperty(dpy, req_win, prop, XA_INTEGER, 32, PropModeReplace,
                        (const unsigned char *)&ts, 1);
        handled = true;
    } else if (target == A_IMAGE_PNG) {
        if (allow_png && g_cb.png_bytes && g_cb.png_len > 0) {
            handled = send_property_data(dpy, req_win, prop, A_IMAGE_PNG,
                                         g_cb.png_bytes, g_cb.png_len);
        }
    } else if (target == A_URI_LIST) {
        if (allow_uri && g_cb.file_uri) {
            size_t len = strlen(g_cb.file_uri);
            char *buf = malloc(len + 3);
            if (buf) {
                memcpy(buf, g_cb.file_uri, len);
                buf[len] = '\r';
                buf[len + 1] = '\n';
                buf[len + 2] = '\0';
                XChangeProperty(dpy, req_win, prop, A_URI_LIST, 8, PropModeReplace,
                                (const unsigned char *)buf, (int)(len + 2));
                free(buf);
                handled = true;
            }
        }
    } else if (target == A_GNOME_FILES) {
        if (allow_uri && g_cb.file_uri) {
            size_t len = strlen(g_cb.file_uri);
            char *buf = malloc(len + 8);
            if (buf) {
                memcpy(buf, "copy\n", 5);
                memcpy(buf + 5, g_cb.file_uri, len);
                buf[5 + len] = '\0';
                XChangeProperty(dpy, req_win, prop, A_GNOME_FILES, 8, PropModeReplace,
                                (const unsigned char *)buf, (int)(5 + len));
                free(buf);
                handled = true;
            }
        }
    } else if (target == A_UTF8_STRING || target == A_TEXT_PLAIN ||
               target == A_TEXT_PLAIN_UTF8 || target == XA_STRING) {
        const char *txt = NULL;
        if (g_cb.kind == CB_KIND_TEXT) txt = g_cb.plain_text;
        else if (allow_uri) txt = g_cb.file_path;
        if (txt) {
            Atom ret_type = (target == XA_STRING) ? XA_STRING :
                            (target == A_UTF8_STRING ? A_UTF8_STRING : target);
            handled = send_property_data(dpy, req_win, prop, ret_type,
                                         (const uint8_t *)txt, strlen(txt));
        }
    }

    XSync(dpy, False);
    XSetErrorHandler(old_h);
    return handled;
}

static GdkFilterReturn cb_x11_filter(GdkXEvent *xevent, GdkEvent *event, gpointer data) {
    (void)event; (void)data;
    if (g_cb_win == None) return GDK_FILTER_CONTINUE;
    XEvent *xev = (XEvent *)xevent;
    Display *dpy = xev->xany.display;

    if (xev->type == PropertyNotify && xev->xproperty.state == PropertyDelete) {
        for (int i = 0; i < CB_MAX_INCR; i++) {
            IncrTransfer *tr = &g_incrs[i];
            if (!tr->active) continue;
            if (tr->req_win != xev->xproperty.window || tr->prop != xev->xproperty.atom) continue;

            int (*old_h)(Display *, XErrorEvent *) = XSetErrorHandler(cb_x11_error_handler);
            if (tr->offset < tr->len) {
                size_t rem = tr->len - tr->offset;
                size_t chunk = rem > CB_INCR_CHUNK ? CB_INCR_CHUNK : rem;
                XChangeProperty(dpy, tr->req_win, tr->prop, tr->type, 8, PropModeReplace,
                                tr->data + tr->offset, (int)chunk);
                tr->offset += chunk;
                tr->last_ms = now_ms();
            } else {
                XChangeProperty(dpy, tr->req_win, tr->prop, tr->type, 8, PropModeReplace,
                                NULL, 0);
                incr_free_slot(tr);
            }
            XSync(dpy, False);
            XSetErrorHandler(old_h);
            return GDK_FILTER_REMOVE;
        }
        return GDK_FILTER_CONTINUE;
    }

    if (xev->type == SelectionClear &&
        xev->xselectionclear.window == g_cb_win &&
        xev->xselectionclear.selection == A_CLIPBOARD) {
        g_cb.owns_clipboard = false;
        incr_clear_all();
        cb_state_clear();
        return GDK_FILTER_REMOVE;
    }

    if (xev->type == SelectionRequest &&
        xev->xselectionrequest.owner == g_cb_win &&
        xev->xselectionrequest.selection == A_CLIPBOARD) {
        XSelectionRequestEvent *req = &xev->xselectionrequest;
        XSelectionEvent reply = {0};
        reply.type = SelectionNotify;
        reply.display = dpy;
        reply.requestor = req->requestor;
        reply.selection = req->selection;
        reply.target = req->target;
        reply.time = req->time;
        reply.property = None;

        if (g_cb.owns_clipboard && g_cb.kind != CB_KIND_NONE) {
            Atom prop = (req->property != None) ? req->property : req->target;
            bool chat = (g_cb.kind == CB_KIND_SMART) && is_chat_requestor(dpy, req->requestor);
            bool allow_png = (g_cb.kind == CB_KIND_IMAGE) || (g_cb.kind == CB_KIND_SMART && !chat);
            bool allow_uri = (g_cb.kind == CB_KIND_FILE) || (g_cb.kind == CB_KIND_SMART);

            if (req->target == A_MULTIPLE && req->property != None) {
                int (*old_h)(Display *, XErrorEvent *) = XSetErrorHandler(cb_x11_error_handler);
                Atom actual_type = None;
                int actual_fmt = 0;
                unsigned long nitems = 0, bytes_after = 0;
                unsigned char *raw = NULL;
                if (XGetWindowProperty(dpy, req->requestor, req->property, 0, 256, False,
                                       AnyPropertyType, &actual_type, &actual_fmt,
                                       &nitems, &bytes_after, &raw) == Success &&
                    raw && actual_fmt == 32 && nitems >= 2) {
                    Atom *pairs = (Atom *)raw;
                    bool changed = false;
                    for (unsigned long i = 0; i + 1 < nitems; i += 2) {
                        if (!serve_single_target(dpy, req->requestor, pairs[i], pairs[i + 1],
                                                 chat, allow_png, allow_uri)) {
                            pairs[i + 1] = None;
                            changed = true;
                        }
                    }
                    if (changed) {
                        XChangeProperty(dpy, req->requestor, req->property, actual_type, 32,
                                        PropModeReplace, (const unsigned char *)pairs, (int)nitems);
                    }
                    reply.property = req->property;
                }
                if (raw) XFree(raw);
                XSync(dpy, False);
                XSetErrorHandler(old_h);
            } else if (serve_single_target(dpy, req->requestor, req->target, prop,
                                           chat, allow_png, allow_uri)) {
                reply.property = prop;
            }
        }

        int (*old_h)(Display *, XErrorEvent *) = XSetErrorHandler(cb_x11_error_handler);
        XSendEvent(dpy, req->requestor, False, 0, (XEvent *)&reply);
        XSync(dpy, False);
        XSetErrorHandler(old_h);
        return GDK_FILTER_REMOVE;
    }

    return GDK_FILTER_CONTINUE;
}

static bool cb_ensure_x11_ready(void) {
    if (g_cb_win != None) return true;
    GdkDisplay *gdpy = gdk_display_get_default();
    if (!gdpy) return false;
    Display *dpy = GDK_DISPLAY_XDISPLAY(gdpy);
    if (!dpy) return false;

    A_CLIPBOARD       = XInternAtom(dpy, "CLIPBOARD", False);
    A_TARGETS         = XInternAtom(dpy, "TARGETS", False);
    A_TIMESTAMP       = XInternAtom(dpy, "TIMESTAMP", False);
    A_MULTIPLE        = XInternAtom(dpy, "MULTIPLE", False);
    A_INCR            = XInternAtom(dpy, "INCR", False);
    A_IMAGE_PNG       = XInternAtom(dpy, "image/png", False);
    A_URI_LIST        = XInternAtom(dpy, "text/uri-list", False);
    A_GNOME_FILES     = XInternAtom(dpy, "x-special/gnome-copied-files", False);
    A_UTF8_STRING     = XInternAtom(dpy, "UTF8_STRING", False);
    A_TEXT_PLAIN      = XInternAtom(dpy, "text/plain", False);
    A_TEXT_PLAIN_UTF8 = XInternAtom(dpy, "text/plain;charset=utf-8", False);
    A_NET_WM_PID      = XInternAtom(dpy, "_NET_WM_PID", False);
    A_NET_ACTIVE_WINDOW = XInternAtom(dpy, "_NET_ACTIVE_WINDOW", False);

    g_cb_win = XCreateSimpleWindow(dpy, DefaultRootWindow(dpy), -10, -10, 1, 1, 0, 0, 0);
    if (g_cb_win == None) return false;
    if (!g_cb_filter_installed) {
        gdk_window_add_filter(NULL, cb_x11_filter, NULL);
        g_cb_filter_installed = true;
    }
    return true;
}

static bool cb_claim_ownership(void) {
    if (!cb_ensure_x11_ready()) return false;
    Display *dpy = GDK_DISPLAY_XDISPLAY(gdk_display_get_default());
    incr_clear_all();
    XSetSelectionOwner(dpy, A_CLIPBOARD, g_cb_win, CurrentTime);
    XFlush(dpy);
    g_cb.owns_clipboard = (XGetSelectionOwner(dpy, A_CLIPBOARD) == g_cb_win);
    g_cb.own_time = CurrentTime;
    return g_cb.owns_clipboard;
}

void clipboard_init(void) {
    memset(&g_cb, 0, sizeof(g_cb));
    memset(g_incrs, 0, sizeof(g_incrs));
    cb_ensure_x11_ready();
}

void clipboard_cleanup(void) {
    incr_clear_all();
    cb_state_clear();
    g_cb.owns_clipboard = false;
    GdkDisplay *gdpy = gdk_display_get_default();
    Display *dpy = gdpy ? GDK_DISPLAY_XDISPLAY(gdpy) : NULL;
    if (g_cb_filter_installed) {
        gdk_window_remove_filter(NULL, cb_x11_filter, NULL);
        g_cb_filter_installed = false;
    }
    if (dpy && g_cb_win != None) {
        XDestroyWindow(dpy, g_cb_win);
        XFlush(dpy);
        g_cb_win = None;
    }
    malloc_trim(0);
}

static bool has_png_ext_ci(const char *p) {
    if (!p) return false;
    size_t l = strlen(p);
    return (l > 4 && strcasecmp(p + l - 4, ".png") == 0);
}

static uint8_t *read_file_bytes(const char *path, size_t *out_len) {
    *out_len = 0;
    struct stat st;
    if (stat(path, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size <= 0 ||
        (size_t)st.st_size > CB_MAX_RAW_PNG) {
        return NULL;
    }
    FILE *fp = fopen(path, "rb");
    if (!fp) return NULL;
    size_t sz = (size_t)st.st_size;
    uint8_t *buf = malloc(sz);
    if (!buf) { fclose(fp); return NULL; }
    size_t nr = fread(buf, 1, sz, fp);
    fclose(fp);
    if (nr != sz) { free(buf); return NULL; }
    *out_len = sz;
    return buf;
}

bool clipboard_copy_smart(cairo_surface_t *surf, const char *filepath, int png_level, int dpi) {
    if (!surf || !filepath || !*filepath) return false;
    char *uri = uri_from_path(filepath);
    if (!uri) return false;

    size_t len = 0;
    uint8_t *bytes = read_file_bytes(filepath, &len);
    if (!bytes) bytes = png_encode_memory(surf, png_level, dpi, &len);
    if (!bytes || len == 0) {
        free(uri);
        free(bytes);
        return false;
    }

    char absbuf[PATH_MAX];
    const char *ap = realpath(filepath, absbuf) ? absbuf : filepath;

    cb_state_clear();
    g_cb.kind = CB_KIND_SMART;
    g_cb.png_bytes = bytes;
    g_cb.png_len = len;
    g_cb.file_path = strdup(ap);
    g_cb.file_uri = uri;
    return cb_claim_ownership();
}

bool clipboard_copy_smart_file(const char *filepath) {
    if (!filepath || !*filepath) return false;
    char *uri = uri_from_path(filepath);
    if (!uri) return false;

    char absbuf[PATH_MAX];
    const char *ap = realpath(filepath, absbuf) ? absbuf : filepath;

    size_t len = 0;
    uint8_t *bytes = has_png_ext_ci(ap) ? read_file_bytes(ap, &len) : NULL;

    cb_state_clear();
    g_cb.file_path = strdup(ap);
    g_cb.file_uri = uri;
    if (bytes && len > 0) {
        g_cb.png_bytes = bytes;
        g_cb.png_len = len;
        g_cb.kind = CB_KIND_SMART;
    } else {
        free(bytes);
        g_cb.kind = CB_KIND_FILE;
    }
    return cb_claim_ownership();
}

bool clipboard_copy_file(const char *filepath) {
    if (!filepath || !*filepath) return false;
    char *uri = uri_from_path(filepath);
    if (!uri) return false;

    char absbuf[PATH_MAX];
    const char *ap = realpath(filepath, absbuf) ? absbuf : filepath;

    cb_state_clear();
    g_cb.kind = CB_KIND_FILE;
    g_cb.file_path = strdup(ap);
    g_cb.file_uri = uri;
    return cb_claim_ownership();
}

bool clipboard_copy_image(cairo_surface_t *surf, int png_level, int dpi) {
    if (!surf) return false;
    size_t len = 0;
    uint8_t *bytes = png_encode_memory(surf, png_level, dpi, &len);
    if (!bytes || len == 0) {
        free(bytes);
        return false;
    }

    cb_state_clear();
    g_cb.kind = CB_KIND_IMAGE;
    g_cb.png_bytes = bytes;
    g_cb.png_len = len;
    return cb_claim_ownership();
}

void clipboard_copy_text(const char *text) {
    if (!text) return;
    cb_state_clear();
    g_cb.kind = CB_KIND_TEXT;
    g_cb.plain_text = strdup(text);
    cb_claim_ownership();
}

bool clipboard_set_smart_with_bytes(const char *filepath, uint8_t *png_bytes, size_t png_len) {
    if (!filepath || !*filepath || !png_bytes || png_len == 0) {
        free(png_bytes);
        return false;
    }
    char *uri = uri_from_path(filepath);
    if (!uri) { free(png_bytes); return false; }
    char absbuf[PATH_MAX];
    const char *ap = realpath(filepath, absbuf) ? absbuf : filepath;
    cb_state_clear();
    g_cb.kind = CB_KIND_SMART;
    g_cb.png_bytes = png_bytes;
    g_cb.png_len = png_len;
    g_cb.file_path = strdup(ap);
    g_cb.file_uri = uri;
    return cb_claim_ownership();
}

static bool write_bytes_atomic(const char *path, const uint8_t *bytes, size_t len) {
    char tmp_path[PATH_MAX + 16];
    snprintf(tmp_path, sizeof(tmp_path), "%s.tmp", path);
    FILE *fp = fopen(tmp_path, "wb");
    if (!fp) return false;
    bool ok = (fwrite(bytes, 1, len, fp) == len && fflush(fp) == 0);
    if (fclose(fp) != 0) ok = false;
    if (!ok || rename(tmp_path, path) != 0) { unlink(tmp_path); return false; }
    return true;
}

bool clipboard_export_surface(cairo_surface_t *surf, CopyMode mode, bool upscale_2x,
                              char *out_path, size_t out_sz) {
    if (!surf) return false;
    config_ensure_dirs(&g_app.cfg);

    cairo_surface_t *owned_work = NULL;
    cairo_surface_t *work = surf;
    int dpi = 96;
    if (upscale_2x) {
        owned_work = surface_upscale_2x_crisp(surf);
        dpi = 192;
        if (owned_work) work = owned_work;
    }

    int w = cairo_image_surface_get_width(work);
    int h = cairo_image_surface_get_height(work);
    char saved[PATH_MAX] = {0};
    int64_t fsize = 0;

    bool need_file = (mode != COPY_MODE_IMAGE || g_app.cfg.auto_save || (out_path && out_sz > 0));
    bool need_bytes = (!g_app.headless_mode && mode != COPY_MODE_FILE);
    uint8_t *png_bytes = NULL;
    size_t png_len = 0;

    if (need_file || need_bytes) {
        png_bytes = png_encode_memory(work, g_app.cfg.png_level, dpi, &png_len);
        if (!png_bytes || png_len == 0) {
            free(png_bytes);
            if (owned_work) cairo_surface_destroy(owned_work);
            sholuna_notify("Sholuna 保存失败", "PNG 内存编码失败");
            return false;
        }
    }

    if (need_file) {
        make_screenshot_path(saved, sizeof(saved), g_app.cfg.save_dir, "Sholuna", "png");
        if (!write_bytes_atomic(saved, png_bytes, png_len)) {
            free(png_bytes);
            if (owned_work) cairo_surface_destroy(owned_work);
            sholuna_notify("Sholuna 保存失败", "无法写入 PNG 文件，请检查保存目录权限");
            return false;
        }
        fsize = (int64_t)png_len;
        history_add(saved, w, h, fsize);
        if (out_path && out_sz > 0) snprintf(out_path, out_sz, "%s", saved);
    }

    bool ok = true;
    if (!g_app.headless_mode) {
        if (mode == COPY_MODE_AUTO) {
            ok = clipboard_set_smart_with_bytes(saved, png_bytes, png_len);
            png_bytes = NULL;
        } else if (mode == COPY_MODE_FILE) {
            ok = clipboard_copy_file(saved);
        } else {
            cb_state_clear();
            g_cb.kind = CB_KIND_IMAGE;
            g_cb.png_bytes = png_bytes;
            g_cb.png_len = png_len;
            png_bytes = NULL;
            ok = cb_claim_ownership();
        }
    }
    free(png_bytes);

    if (ok && !g_app.headless_mode) {
        char sz_str[32], msg[256];
        if (fsize > 0) format_size_human(fsize, sz_str, sizeof(sz_str));
        else snprintf(sz_str, sizeof(sz_str), "内存");
        const char *tag = upscale_2x ? " [2×超清]" : "";
        if (mode == COPY_MODE_AUTO) {
            snprintf(msg, sizeof(msg), "已复制%s (%d×%d, %s) — 自动适配聊天防压缩/网页直贴",
                     tag, w, h, sz_str);
            sholuna_notify("Sholuna 已无损复制", msg);
        } else if (mode == COPY_MODE_FILE) {
            snprintf(msg, sizeof(msg), "已复制无损原图文件%s (%d×%d, %s)", tag, w, h, sz_str);
            sholuna_notify("Sholuna 文件复制", msg);
        } else {
            snprintf(msg, sizeof(msg), "已复制无损 PNG 图像%s (%d×%d, %s)", tag, w, h, sz_str);
            sholuna_notify("Sholuna PNG 复制", msg);
        }
    }

    if (owned_work) cairo_surface_destroy(owned_work);
    return ok;
}

static bool path_is_image_file(const char *p) {
    if (!p || !*p) return false;
    struct stat st;
    if (stat(p, &st) != 0 || !S_ISREG(st.st_mode)) return false;
    size_t l = strlen(p);
    const char *exts[] = {".png", ".jpg", ".jpeg", ".webp", ".bmp", ".gif", ".tif", ".tiff"};
    for (size_t i = 0; i < sizeof(exts) / sizeof(exts[0]); i++) {
        size_t el = strlen(exts[i]);
        if (l > el && strcasecmp(p + l - el, exts[i]) == 0) return true;
    }
    return false;
}

static cairo_surface_t *surface_from_png_memory(const uint8_t *bytes, size_t len) {
    if (!bytes || len == 0) return NULL;
    GdkPixbufLoader *ld = gdk_pixbuf_loader_new_with_type("png", NULL);
    if (!ld) return NULL;
    gboolean ok = gdk_pixbuf_loader_write(ld, bytes, len, NULL);
    gdk_pixbuf_loader_close(ld, NULL);
    if (!ok) { g_object_unref(ld); return NULL; }
    GdkPixbuf *pb = gdk_pixbuf_loader_get_pixbuf(ld);
    if (!pb) { g_object_unref(ld); return NULL; }
    int w = gdk_pixbuf_get_width(pb), h = gdk_pixbuf_get_height(pb);
    cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_RGB24, w, h);
    cairo_t *cr = cairo_create(s);
    cairo_set_source_rgb(cr, 1, 1, 1);
    cairo_paint(cr);
    gdk_cairo_set_source_pixbuf(cr, pb, 0, 0);
    cairo_paint(cr);
    cairo_destroy(cr);
    g_object_unref(ld);
    cairo_surface_flush(s);
    return s;
}

cairo_surface_t *clipboard_read_image(void) {
    /* Never block waiting on our own X11 selection owner */
    if (g_cb.owns_clipboard) {
        if (g_cb.file_path && path_is_image_file(g_cb.file_path)) {
            cairo_surface_t *s = png_load_file(g_cb.file_path);
            if (s) return s;
        }
        if (g_cb.png_bytes && g_cb.png_len > 0) {
            return surface_from_png_memory(g_cb.png_bytes, g_cb.png_len);
        }
        return NULL;
    }

    GtkClipboard *cb = gtk_clipboard_get(GDK_SELECTION_CLIPBOARD);
    GdkPixbuf *pb = gtk_clipboard_wait_for_image(cb);
    if (pb) {
        int w = gdk_pixbuf_get_width(pb);
        int h = gdk_pixbuf_get_height(pb);
        cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_RGB24, w, h);
        cairo_t *cr = cairo_create(s);
        cairo_set_source_rgb(cr, 1, 1, 1);
        cairo_paint(cr);
        gdk_cairo_set_source_pixbuf(cr, pb, 0, 0);
        cairo_paint(cr);
        cairo_destroy(cr);
        g_object_unref(pb);
        cairo_surface_flush(s);
        return s;
    }

    gchar **uris = gtk_clipboard_wait_for_uris(cb);
    if (uris) {
        cairo_surface_t *s = NULL;
        for (int i = 0; uris[i]; i++) {
            char *p = path_from_uri(uris[i]);
            if (p && path_is_image_file(p)) {
                s = png_load_file(p);
                free(p);
                if (s) break;
            } else {
                free(p);
            }
        }
        g_strfreev(uris);
        if (s) return s;
    }

    return NULL;
}

char *clipboard_read_text(void) {
    if (g_cb.owns_clipboard) {
        return g_cb.plain_text ? strdup(g_cb.plain_text) : NULL;
    }
    GtkClipboard *cb = gtk_clipboard_get(GDK_SELECTION_CLIPBOARD);
    gchar *txt = gtk_clipboard_wait_for_text(cb);
    if (!txt || !*txt) {
        g_free(txt);
        return NULL;
    }
    char *dup = strdup(txt);
    g_free(txt);
    return dup;
}
