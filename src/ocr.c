#include "sholuna.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

void ocr_words_init(OcrWordList *list) {
    memset(list, 0, sizeof(*list));
}

void ocr_words_free(OcrWordList *list) {
    if (!list) return;
    for (int i = 0; i < list->count; i++) free(list->words[i].text);
    free(list->words);
    memset(list, 0, sizeof(*list));
}

static void ocr_words_push(OcrWordList *list, OcrWord w) {
    if (list->count >= list->cap) {
        int ncap = list->cap ? list->cap * 2 : 64;
        OcrWord *nw = realloc(list->words, (size_t)ncap * sizeof(OcrWord));
        if (!nw) { free(w.text); return; }
        list->words = nw;
        list->cap = ncap;
    }
    list->words[list->count++] = w;
}

static cairo_surface_t *ocr_prepare_surface(cairo_surface_t *surf, double *out_scale, int *out_pad) {
    int sh = cairo_image_surface_get_height(surf);
    cairo_surface_t *work = NULL;
    double scale = 1.0;

    if (sh < 320) {
        cairo_surface_t *u2 = surface_upscale_2x_crisp(surf);
        if (u2) {
            /* 3x crisp scaling for small UI fonts boosts chi_sim LSTM accuracy sharply */
            int w3 = cairo_image_surface_get_width(surf) * 3;
            int h3 = sh * 3;
            work = cairo_image_surface_create(CAIRO_FORMAT_RGB24, w3, h3);
            cairo_t *cr = cairo_create(work);
            cairo_scale(cr, 1.5, 1.5);
            cairo_set_source_surface(cr, u2, 0, 0);
            cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_BEST);
            cairo_paint(cr);
            cairo_destroy(cr);
            cairo_surface_destroy(u2);
            scale = 3.0;
        }
    } else if (sh < 650) {
        work = surface_upscale_2x_crisp(surf);
        scale = 2.0;
    }

    cairo_surface_t *base = work ? work : surf;
    int bw = cairo_image_surface_get_width(base);
    int bh = cairo_image_surface_get_height(base);
    int pad = 24;

    cairo_surface_t *padded = cairo_image_surface_create(CAIRO_FORMAT_RGB24, bw + pad * 2, bh + pad * 2);
    cairo_t *cr = cairo_create(padded);
    cairo_surface_flush(base);
    const uint8_t *bd = cairo_image_surface_get_data(base);
    uint32_t bg = *(const uint32_t *)bd;
    double r = ((bg >> 16) & 0xFF) / 255.0;
    double g = ((bg >> 8) & 0xFF) / 255.0;
    double b = (bg & 0xFF) / 255.0;
    cairo_set_source_rgb(cr, r, g, b);
    cairo_paint(cr);
    cairo_set_source_surface(cr, base, pad, pad);
    cairo_paint(cr);
    cairo_destroy(cr);
    cairo_surface_flush(padded);

    if (work) cairo_surface_destroy(work);
    if (out_scale) *out_scale = scale;
    if (out_pad) *out_pad = pad;
    return padded;
}

static char *run_tesseract_to_stdout(cairo_surface_t *prep, bool tsv_mode) {
    char tmpl[] = "/tmp/sholuna-ocr-XXXXXX.png";
    int fd = mkstemps(tmpl, 4);
    if (fd < 0) return NULL;
    close(fd);

    bool ok = png_save_surface(prep, tmpl, 1, 300);
    if (!ok) { unlink(tmpl); return NULL; }

    char *argv_txt[] = {
        "/usr/bin/tesseract", tmpl, "stdout",
        "-l", "chi_sim+eng", "--oem", "1", "--psm", "3", "--dpi", "300",
        NULL
    };
    char *argv_tsv[] = {
        "/usr/bin/tesseract", tmpl, "stdout",
        "-l", "chi_sim+eng", "--oem", "1", "--psm", "6", "--dpi", "300", "tsv",
        NULL
    };

    gchar *stdout_buf = NULL, *stderr_buf = NULL;
    gint exit_status = 0;
    GError *err = NULL;
    gboolean spawned = g_spawn_sync(NULL, tsv_mode ? argv_tsv : argv_txt, NULL,
                                    G_SPAWN_DEFAULT, NULL, NULL,
                                    &stdout_buf, &stderr_buf, &exit_status, &err);
    unlink(tmpl);
    g_free(stderr_buf);
    if (err) g_error_free(err);
    if (!spawned || exit_status != 0 || !stdout_buf) {
        g_free(stdout_buf);
        return NULL;
    }
    char *res = strdup(stdout_buf);
    g_free(stdout_buf);
    return res;
}

char *ocr_recognize_surface_sync(cairo_surface_t *surf) {
    if (!surf) return NULL;
    double scale = 1.0; int pad = 0;
    cairo_surface_t *prep = ocr_prepare_surface(surf, &scale, &pad);
    if (!prep) return NULL;
    char *res = run_tesseract_to_stdout(prep, false);
    cairo_surface_destroy(prep);
    if (!res) return NULL;
    size_t len = strlen(res);
    while (len > 0 && isspace((unsigned char)res[len - 1])) res[--len] = '\0';
    return res;
}

bool ocr_extract_words_sync(cairo_surface_t *surf, OcrWordList *out) {
    ocr_words_init(out);
    if (!surf) return false;
    double scale = 1.0; int pad = 0;
    cairo_surface_t *prep = ocr_prepare_surface(surf, &scale, &pad);
    if (!prep) return false;
    char *tsv = run_tesseract_to_stdout(prep, true);
    cairo_surface_destroy(prep);
    if (!tsv) return false;

    int sw = cairo_image_surface_get_width(surf);
    int sh = cairo_image_surface_get_height(surf);

    char *saveptr = NULL;
    char *line = strtok_r(tsv, "\n", &saveptr);
    if (line) line = strtok_r(NULL, "\n", &saveptr); /* skip header */
    while (line) {
        char *cols[12] = {0};
        int nc = 0;
        char *p = line;
        while (nc < 12) {
            cols[nc++] = p;
            char *tab = strchr(p, '\t');
            if (!tab) break;
            *tab = '\0';
            p = tab + 1;
        }
        if (nc >= 12 && atoi(cols[0]) == 5) {
            int par = atoi(cols[2]);
            int ln = atoi(cols[4]);
            int lx = atoi(cols[6]);
            int ty = atoi(cols[7]);
            int ww = atoi(cols[8]);
            int hh = atoi(cols[9]);
            float conf = (float)atof(cols[10]);
            char *txt = cols[11];
            while (*txt && isspace((unsigned char)*txt)) txt++;
            size_t tl = strlen(txt);
            while (tl > 0 && isspace((unsigned char)txt[tl - 1])) txt[--tl] = '\0';
            if (tl > 0 && conf >= 15.0f && ww > 0 && hh > 0) {
                OcrWord ow;
                ow.x = (int)((lx - pad) / scale);
                ow.y = (int)((ty - pad) / scale);
                ow.w = (int)(ww / scale + 0.5);
                ow.h = (int)(hh / scale + 0.5);
                if (ow.x < 0) ow.x = 0;
                if (ow.y < 0) ow.y = 0;
                if (ow.x + ow.w > sw) ow.w = sw - ow.x;
                if (ow.y + ow.h > sh) ow.h = sh - ow.y;
                if (ow.w > 0 && ow.h > 0) {
                    ow.par_id = par;
                    ow.line_id = ln;
                    ow.text = strdup(txt);
                    ocr_words_push(out, ow);
                }
            }
        }
        line = strtok_r(NULL, "\n", &saveptr);
    }
    free(tsv);
    return out->count > 0;
}

static char *merge_ocr_lines(const char *src) {
    if (!src) return strdup("");
    size_t len = strlen(src);
    char *out = malloc(len + 1);
    if (!out) return strdup(src);
    size_t p = 0;
    for (size_t i = 0; i < len; i++) {
        if (src[i] == '\n') {
            if (i + 1 < len && src[i + 1] == '\n') {
                out[p++] = '\n'; out[p++] = '\n';
                while (i + 1 < len && src[i + 1] == '\n') i++;
            } else if (p > 0 && (unsigned char)out[p - 1] < 128 &&
                       i + 1 < len && (unsigned char)src[i + 1] < 128) {
                out[p++] = ' ';
            }
        } else {
            out[p++] = src[i];
        }
    }
    out[p] = '\0';
    return out;
}

typedef struct {
    GtkWidget *win;
    GtkTextBuffer *buf;
    char *raw_text;
    cairo_surface_t *src_surf;
} OcrDialogCtx;

static void ocr_copy_cb(GtkButton *b, gpointer data) {
    (void)b;
    OcrDialogCtx *ctx = (OcrDialogCtx *)data;
    GtkTextIter s, e;
    gtk_text_buffer_get_bounds(ctx->buf, &s, &e);
    gchar *t = gtk_text_buffer_get_text(ctx->buf, &s, &e, FALSE);
    if (t) {
        clipboard_copy_text(t);
        sholuna_notify("Sholuna OCR", "已复制识别文字到剪贴板");
        g_free(t);
    }
}

static void ocr_pin_cb(GtkButton *b, gpointer data) {
    (void)b;
    OcrDialogCtx *ctx = (OcrDialogCtx *)data;
    GtkTextIter s, e;
    gtk_text_buffer_get_bounds(ctx->buf, &s, &e);
    gchar *t = gtk_text_buffer_get_text(ctx->buf, &s, &e, FALSE);
    if (t && *t) pin_create_from_text(t);
    g_free(t);
}

static void ocr_tr_cb(GtkButton *b, gpointer data) {
    (void)b;
    OcrDialogCtx *ctx = (OcrDialogCtx *)data;
    if (ctx->src_surf) translate_run_on_surface(ctx->src_surf, 160, 140);
}

static void ocr_merge_toggled(GtkToggleButton *tb, gpointer data) {
    OcrDialogCtx *ctx = (OcrDialogCtx *)data;
    if (gtk_toggle_button_get_active(tb)) {
        char *m = merge_ocr_lines(ctx->raw_text);
        gtk_text_buffer_set_text(ctx->buf, m, -1);
        free(m);
    } else {
        gtk_text_buffer_set_text(ctx->buf, ctx->raw_text, -1);
    }
}

static void ocr_close_cb(GtkButton *b, gpointer data) {
    (void)b;
    gtk_widget_destroy(((OcrDialogCtx *)data)->win);
}

static void ocr_destroy_cb(GtkWidget *w, gpointer data) {
    (void)w;
    OcrDialogCtx *ctx = (OcrDialogCtx *)data;
    if (ctx->src_surf) cairo_surface_destroy(ctx->src_surf);
    free(ctx->raw_text);
    free(ctx);
}

typedef struct {
    cairo_surface_t *surf;
    char *text;
} OcrJob;

static gboolean ocr_done_idle(gpointer data) {
    OcrJob *job = (OcrJob *)data;
    char *txt = job->text ? job->text : strdup("");
    cairo_surface_t *surf = job->surf;
    free(job);

    if (*txt) {
        clipboard_copy_text(txt);
        sholuna_notify("Sholuna OCR 完成", "已自动复制识别文字到剪贴板");
    } else {
        sholuna_notify("Sholuna OCR", "未识别到文字");
    }

    OcrDialogCtx *ctx = calloc(1, sizeof(OcrDialogCtx));
    ctx->raw_text = txt;
    ctx->src_surf = surf;

    GtkWidget *win = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_title(GTK_WINDOW(win), "Sholuna OCR 识别结果");
    gtk_window_set_default_size(GTK_WINDOW(win), 560, 340);
    gtk_window_set_keep_above(GTK_WINDOW(win), TRUE);
    gtk_window_set_position(GTK_WINDOW(win), GTK_WIN_POS_CENTER);
    gtk_style_context_add_class(gtk_widget_get_style_context(win), "sholuna-dark");
    ctx->win = win;

    GtkWidget *vbox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_container_set_border_width(GTK_CONTAINER(vbox), 12);

    GtkWidget *sc = gtk_scrolled_window_new(NULL, NULL);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(sc), GTK_POLICY_AUTOMATIC, GTK_POLICY_AUTOMATIC);
    GtkWidget *tv = gtk_text_view_new();
    gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(tv), GTK_WRAP_WORD_CHAR);
    ctx->buf = gtk_text_view_get_buffer(GTK_TEXT_VIEW(tv));
    gtk_text_buffer_set_text(ctx->buf, *txt ? txt : "(未识别到文字)", -1);
    gtk_container_add(GTK_CONTAINER(sc), tv);
    gtk_box_pack_start(GTK_BOX(vbox), sc, TRUE, TRUE, 0);

    GtkWidget *hbox = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    GtkWidget *chk = gtk_check_button_new_with_label("智能合并换行");
    GtkWidget *b_tr = gtk_button_new_with_label("AI 翻译");
    GtkWidget *b_copy = gtk_button_new_with_label("复制全部");
    gtk_style_context_add_class(gtk_widget_get_style_context(b_copy), "sholuna-accent");
    GtkWidget *b_pin = gtk_button_new_with_label("贴图文字");
    GtkWidget *b_close = gtk_button_new_with_label("关闭");

    g_signal_connect(chk, "toggled", G_CALLBACK(ocr_merge_toggled), ctx);
    g_signal_connect(b_tr, "clicked", G_CALLBACK(ocr_tr_cb), ctx);
    g_signal_connect(b_copy, "clicked", G_CALLBACK(ocr_copy_cb), ctx);
    g_signal_connect(b_pin, "clicked", G_CALLBACK(ocr_pin_cb), ctx);
    g_signal_connect(b_close, "clicked", G_CALLBACK(ocr_close_cb), ctx);
    g_signal_connect(win, "destroy", G_CALLBACK(ocr_destroy_cb), ctx);

    gtk_box_pack_start(GTK_BOX(hbox), chk, FALSE, FALSE, 0);
    gtk_box_pack_end(GTK_BOX(hbox), b_close, FALSE, FALSE, 0);
    gtk_box_pack_end(GTK_BOX(hbox), b_pin, FALSE, FALSE, 0);
    gtk_box_pack_end(GTK_BOX(hbox), b_tr, FALSE, FALSE, 0);
    gtk_box_pack_end(GTK_BOX(hbox), b_copy, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(vbox), hbox, FALSE, FALSE, 0);

    gtk_container_add(GTK_CONTAINER(win), vbox);
    gtk_widget_show_all(win);
    return G_SOURCE_REMOVE;
}

static gpointer ocr_thread_fn(gpointer data) {
    OcrJob *job = (OcrJob *)data;
    job->text = ocr_recognize_surface_sync(job->surf);
    g_idle_add(ocr_done_idle, job);
    return NULL;
}

void ocr_run_on_surface(cairo_surface_t *surf) {
    if (!surf) return;
    OcrJob *job = calloc(1, sizeof(OcrJob));
    if (!job) return;
    job->surf = surface_clone_rgb24(surf);
    if (!job->surf) { free(job); return; }
    sholuna_notify("Sholuna OCR", "正在离线高精度识别中英文文字...");
    GThread *th = g_thread_new("sholuna-ocr", ocr_thread_fn, job);
    g_thread_unref(th);
}
