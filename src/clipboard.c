#include "sholuna.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

typedef enum {
    CB_INFO_URI_LIST = 1,
    CB_INFO_GNOME_FILES = 2,
    CB_INFO_PNG = 3,
    CB_INFO_TEXT = 4
} CbTargetInfo;

typedef struct {
    uint8_t *png_bytes;
    size_t png_len;
    char *file_path;
    char *file_uri;
    char *plain_text;
    guint generation;
} CbState;

static CbState g_cb = {0};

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
    /* Handle optional localhost */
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

static void cb_state_clear(void) {
    free(g_cb.png_bytes); g_cb.png_bytes = NULL; g_cb.png_len = 0;
    free(g_cb.file_path); g_cb.file_path = NULL;
    free(g_cb.file_uri);  g_cb.file_uri = NULL;
    free(g_cb.plain_text); g_cb.plain_text = NULL;
}

static void cb_get_func(GtkClipboard *clipboard, GtkSelectionData *sel,
                        guint info, gpointer user_data) {
    (void)clipboard;
    (void)user_data;
    switch (info) {
        case CB_INFO_URI_LIST:
            if (g_cb.file_uri) {
                size_t len = strlen(g_cb.file_uri);
                char *buf = malloc(len + 3);
                if (buf) {
                    memcpy(buf, g_cb.file_uri, len);
                    buf[len] = '\r';
                    buf[len + 1] = '\n';
                    buf[len + 2] = '\0';
                    gtk_selection_data_set(sel, gdk_atom_intern("text/uri-list", FALSE),
                                           8, (const guchar *)buf, (gint)(len + 2));
                    free(buf);
                }
            }
            break;
        case CB_INFO_GNOME_FILES:
            if (g_cb.file_uri) {
                size_t len = strlen(g_cb.file_uri);
                char *buf = malloc(len + 8);
                if (buf) {
                    memcpy(buf, "copy\n", 5);
                    memcpy(buf + 5, g_cb.file_uri, len);
                    buf[5 + len] = '\0';
                    gtk_selection_data_set(sel, gdk_atom_intern("x-special/gnome-copied-files", FALSE),
                                           8, (const guchar *)buf, (gint)(5 + len));
                    free(buf);
                }
            }
            break;
        case CB_INFO_PNG:
            if (g_cb.png_bytes && g_cb.png_len > 0) {
                gtk_selection_data_set(sel, gdk_atom_intern("image/png", FALSE),
                                       8, (const guchar *)g_cb.png_bytes, (gint)g_cb.png_len);
            }
            break;
        case CB_INFO_TEXT:
            if (g_cb.plain_text) {
                gtk_selection_data_set_text(sel, g_cb.plain_text, -1);
            } else if (g_cb.file_path) {
                gtk_selection_data_set_text(sel, g_cb.file_path, -1);
            }
            break;
        default:
            break;
    }
}

static void cb_clear_func(GtkClipboard *clipboard, gpointer user_data) {
    (void)clipboard;
    guint gen = GPOINTER_TO_UINT(user_data);
    if (gen == g_cb.generation) {
        cb_state_clear();
    }
}

void clipboard_init(void) {
    memset(&g_cb, 0, sizeof(g_cb));
}

void clipboard_cleanup(void) {
    cb_state_clear();
}

bool clipboard_copy_file(const char *filepath) {
    if (!filepath || !*filepath) return false;
    char *uri = uri_from_path(filepath);
    if (!uri) return false;

    char absbuf[PATH_MAX];
    const char *ap = realpath(filepath, absbuf) ? absbuf : filepath;

    g_cb.generation++;
    cb_state_clear();
    g_cb.file_path = strdup(ap);
    g_cb.file_uri = uri;

    /* CRITICAL: Intentionally omit image/png so WeChat/QQ/Feishu paste the
     * lossless original PNG file instead of compressing a clipboard bitmap to JPEG. */
    static const GtkTargetEntry targets[] = {
        { "text/uri-list",                0, CB_INFO_URI_LIST },
        { "x-special/gnome-copied-files", 0, CB_INFO_GNOME_FILES },
        { "UTF8_STRING",                  0, CB_INFO_TEXT },
        { "text/plain",                   0, CB_INFO_TEXT },
        { "STRING",                       0, CB_INFO_TEXT },
    };

    GtkClipboard *cb = gtk_clipboard_get(GDK_SELECTION_CLIPBOARD);
    gboolean ok = gtk_clipboard_set_with_data(cb, targets,
                                              (gint)(sizeof(targets) / sizeof(targets[0])),
                                              cb_get_func, cb_clear_func,
                                              GUINT_TO_POINTER(g_cb.generation));
    if (ok) {
        gtk_clipboard_set_can_store(cb, targets,
                                    (gint)(sizeof(targets) / sizeof(targets[0])));
    }
    return ok ? true : false;
}

bool clipboard_copy_image(cairo_surface_t *surf, int png_level, int dpi) {
    if (!surf) return false;
    size_t len = 0;
    uint8_t *bytes = png_encode_memory(surf, png_level, dpi, &len);
    if (!bytes || len == 0) {
        free(bytes);
        return false;
    }

    g_cb.generation++;
    cb_state_clear();
    g_cb.png_bytes = bytes;
    g_cb.png_len = len;

    static const GtkTargetEntry targets[] = {
        { "image/png", 0, CB_INFO_PNG },
    };

    GtkClipboard *cb = gtk_clipboard_get(GDK_SELECTION_CLIPBOARD);
    gboolean ok = gtk_clipboard_set_with_data(cb, targets, 1,
                                              cb_get_func, cb_clear_func,
                                              GUINT_TO_POINTER(g_cb.generation));
    if (ok) {
        gtk_clipboard_set_can_store(cb, targets, 1);
    }
    return ok ? true : false;
}

bool clipboard_copy_both(cairo_surface_t *surf, const char *filepath, int png_level, int dpi) {
    if (!surf || !filepath || !*filepath) return false;
    char *uri = uri_from_path(filepath);
    size_t len = 0;
    uint8_t *bytes = png_encode_memory(surf, png_level, dpi, &len);
    if (!uri || !bytes || len == 0) {
        free(uri);
        free(bytes);
        return false;
    }

    char absbuf[PATH_MAX];
    const char *ap = realpath(filepath, absbuf) ? absbuf : filepath;

    g_cb.generation++;
    cb_state_clear();
    g_cb.png_bytes = bytes;
    g_cb.png_len = len;
    g_cb.file_path = strdup(ap);
    g_cb.file_uri = uri;

    static const GtkTargetEntry targets[] = {
        { "text/uri-list",                0, CB_INFO_URI_LIST },
        { "x-special/gnome-copied-files", 0, CB_INFO_GNOME_FILES },
        { "image/png",                    0, CB_INFO_PNG },
        { "UTF8_STRING",                  0, CB_INFO_TEXT },
        { "text/plain",                   0, CB_INFO_TEXT },
    };

    GtkClipboard *cb = gtk_clipboard_get(GDK_SELECTION_CLIPBOARD);
    gboolean ok = gtk_clipboard_set_with_data(cb, targets,
                                              (gint)(sizeof(targets) / sizeof(targets[0])),
                                              cb_get_func, cb_clear_func,
                                              GUINT_TO_POINTER(g_cb.generation));
    if (ok) {
        gtk_clipboard_set_can_store(cb, targets,
                                    (gint)(sizeof(targets) / sizeof(targets[0])));
    }
    return ok ? true : false;
}

void clipboard_copy_text(const char *text) {
    if (!text) return;
    g_cb.generation++;
    cb_state_clear();
    g_cb.plain_text = strdup(text);

    GtkClipboard *cb = gtk_clipboard_get(GDK_SELECTION_CLIPBOARD);
    gtk_clipboard_set_text(cb, text, -1);
    gtk_clipboard_store(cb);
}

bool clipboard_export_surface(cairo_surface_t *surf, CopyMode mode, bool upscale_2x,
                              char *out_path, size_t out_sz) {
    if (!surf) return false;
    config_ensure_dirs(&g_app.cfg);

    cairo_surface_t *work = NULL;
    int dpi = 96;
    if (upscale_2x) {
        work = surface_upscale_2x_crisp(surf);
        dpi = 192;
        if (!work) work = surface_clone_preserve(surf);
    } else {
        work = surface_clone_preserve(surf);
    }
    if (!work) return false;

    int w = cairo_image_surface_get_width(work);
    int h = cairo_image_surface_get_height(work);
    char saved[PATH_MAX] = {0};
    int64_t fsize = 0;

    bool need_file = (mode != COPY_MODE_IMAGE || g_app.cfg.auto_save || (out_path && out_sz > 0));
    if (need_file) {
        make_screenshot_path(saved, sizeof(saved), g_app.cfg.save_dir, "Sholuna", "png");
        if (!png_save_surface(work, saved, g_app.cfg.png_level, dpi)) {
            cairo_surface_destroy(work);
            sholuna_notify("Sholuna 保存失败", "无法写入 PNG 文件，请检查保存目录权限");
            return false;
        }
        struct stat st;
        if (stat(saved, &st) == 0) fsize = (int64_t)st.st_size;
        history_add(saved, w, h, fsize);
        if (out_path && out_sz > 0) snprintf(out_path, out_sz, "%s", saved);
    }

    bool ok = true;
    if (!g_app.headless_mode) {
        if (mode == COPY_MODE_FILE) {
            ok = clipboard_copy_file(saved);
        } else if (mode == COPY_MODE_IMAGE) {
            ok = clipboard_copy_image(work, g_app.cfg.png_level, dpi);
        } else {
            ok = clipboard_copy_both(work, saved, g_app.cfg.png_level, dpi);
        }
    }

    if (ok && !g_app.headless_mode) {
        char sz_str[32], msg[256];
        if (fsize > 0) {
            format_size_human(fsize, sz_str, sizeof(sz_str));
        } else {
            snprintf(sz_str, sizeof(sz_str), "内存");
        }
        const char *tag = upscale_2x ? " [2×超清]" : "";
        if (mode == COPY_MODE_FILE) {
            snprintf(msg, sizeof(msg), "已复制无损原图文件%s (%d×%d, %s) — 微信/QQ 粘贴不压缩",
                     tag, w, h, sz_str);
            sholuna_notify("Sholuna 防压缩复制", msg);
        } else if (mode == COPY_MODE_IMAGE) {
            snprintf(msg, sizeof(msg), "已复制无损 PNG 图像%s (%d×%d, %s)", tag, w, h, sz_str);
            sholuna_notify("Sholuna 无损复制", msg);
        } else {
            snprintf(msg, sizeof(msg), "已双模式复制%s (%d×%d, %s)", tag, w, h, sz_str);
            sholuna_notify("Sholuna 双模式复制", msg);
        }
    }

    cairo_surface_destroy(work);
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

cairo_surface_t *clipboard_read_image(void) {
    GtkClipboard *cb = gtk_clipboard_get(GDK_SELECTION_CLIPBOARD);

    /* 1. Try text/uri-list first if we ourselves just copied a lossless file */
    if (g_cb.file_path && path_is_image_file(g_cb.file_path)) {
        cairo_surface_t *s = png_load_file(g_cb.file_path);
        if (s) return s;
    }

    /* 2. Check external clipboard image/png / GdkPixbuf */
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

    /* 3. Fall back to external text/uri-list pointing to an image file */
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
