#include "sholuna.h"

#include <ctype.h>
#include <math.h>
#include <pango/pangocairo.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

typedef struct {
    int x, y, w, h;
    char *text;
} OcrLine;

typedef struct {
    OcrLine *lines;
    int count;
} OcrLineList;

static void free_lines(OcrLineList *ll) {
    for (int i = 0; i < ll->count; i++) free(ll->lines[i].text);
    free(ll->lines);
    ll->lines = NULL; ll->count = 0;
}

static void group_words_into_lines(const OcrWordList *wl, OcrLineList *out) {
    memset(out, 0, sizeof(*out));
    if (wl->count == 0) return;
    out->lines = calloc((size_t)wl->count, sizeof(OcrLine));
    if (!out->lines) return;

    int cur_par = -1, cur_ln = -1, li = -1;
    for (int i = 0; i < wl->count; i++) {
        const OcrWord *w = &wl->words[i];
        if (li < 0 || w->par_id != cur_par || w->line_id != cur_ln) {
            li = out->count++;
            cur_par = w->par_id; cur_ln = w->line_id;
            out->lines[li].x = w->x;
            out->lines[li].y = w->y;
            out->lines[li].w = w->w;
            out->lines[li].h = w->h;
            out->lines[li].text = strdup(w->text);
        } else {
            int x2 = out->lines[li].x + out->lines[li].w;
            int y2 = out->lines[li].y + out->lines[li].h;
            if (w->x < out->lines[li].x) out->lines[li].x = w->x;
            if (w->y < out->lines[li].y) out->lines[li].y = w->y;
            if (w->x + w->w > x2) x2 = w->x + w->w;
            if (w->y + w->h > y2) y2 = w->y + w->h;
            out->lines[li].w = x2 - out->lines[li].x;
            out->lines[li].h = y2 - out->lines[li].y;

            const char *prev = out->lines[li].text;
            size_t pl = strlen(prev), nl = strlen(w->text);
            bool need_sp = (pl > 0 && (unsigned char)prev[pl - 1] < 128 &&
                            (unsigned char)w->text[0] < 128);
            char *joined = malloc(pl + nl + 2);
            if (joined) {
                memcpy(joined, prev, pl);
                size_t p = pl;
                if (need_sp) joined[p++] = ' ';
                memcpy(joined + p, w->text, nl + 1);
                free(out->lines[li].text);
                out->lines[li].text = joined;
            }
        }
    }
}

static void json_append_escaped(GString *gs, const char *s) {
    g_string_append_c(gs, '"');
    for (; *s; s++) {
        unsigned char c = (unsigned char)*s;
        if (c == '"') g_string_append(gs, "\\\"");
        else if (c == '\\') g_string_append(gs, "\\\\");
        else if (c == '\n') g_string_append(gs, "\\n");
        else if (c == '\r') g_string_append(gs, "\\r");
        else if (c == '\t') g_string_append(gs, "\\t");
        else if (c < 0x20) g_string_append_printf(gs, "\\u%04x", c);
        else g_string_append_c(gs, (char)c);
    }
    g_string_append_c(gs, '"');
}

/* Minimal JSON string extractor for choices[0].message.content */
static char *extract_openai_content(const char *json) {
    const char *p = strstr(json, "\"content\"");
    if (!p) return NULL;
    p = strchr(p + 9, ':');
    if (!p) return NULL;
    p++;
    while (*p && isspace((unsigned char)*p)) p++;
    if (*p != '"') return NULL;
    p++;

    GString *out = g_string_new("");
    while (*p && *p != '"') {
        if (*p == '\\' && p[1]) {
            p++;
            if (*p == 'n') g_string_append_c(out, '\n');
            else if (*p == 'r') {}
            else if (*p == 't') g_string_append_c(out, '\t');
            else if (*p == '"' || *p == '\\' || *p == '/') g_string_append_c(out, *p);
            else if (*p == 'u' && isxdigit((unsigned char)p[1]) && isxdigit((unsigned char)p[2]) &&
                     isxdigit((unsigned char)p[3]) && isxdigit((unsigned char)p[4])) {
                unsigned int cp = 0;
                sscanf(p + 1, "%4x", &cp);
                g_string_append_unichar(out, (gunichar)cp);
                p += 4;
            } else {
                g_string_append_c(out, *p);
            }
        } else {
            g_string_append_c(out, *p);
        }
        p++;
    }
    char *res = strdup(out->str);
    g_string_free(out, TRUE);
    return res;
}

static char *call_ai_translate(const char *src_text, char **out_err) {
    *out_err = NULL;
    char prompt[4096];
    snprintf(prompt, sizeof(prompt),
             "你是专业翻译。请将下面每一行文字逐行翻译为%s。"
             "严格保持行数与顺序一一对应，只输出译文，不要添加解释、编号或多余空行：\n%s",
             g_app.cfg.ai_target_lang, src_text);

    GString *body = g_string_new("{\"model\":");
    json_append_escaped(body, g_app.cfg.ai_model);
    g_string_append(body, ",\"temperature\":0.1,\"messages\":[{\"role\":\"user\",\"content\":");
    json_append_escaped(body, prompt);
    g_string_append(body, "}]}");

    char tmpl[] = "/tmp/sholuna-tr-XXXXXX.json";
    int fd = mkstemps(tmpl, 5);
    if (fd < 0) {
        g_string_free(body, TRUE);
        *out_err = strdup("无法创建临时请求文件");
        return NULL;
    }
    size_t off = 0;
    while (off < body->len) {
        ssize_t wr = write(fd, body->str + off, body->len - off);
        if (wr <= 0) break;
        off += (size_t)wr;
    }
    close(fd);
    g_string_free(body, TRUE);

    char auth_hdr[320] = {0};
    char *argv[16];
    int n = 0;
    argv[n++] = "/usr/bin/curl";
    argv[n++] = "-sS";
    argv[n++] = "--max-time";
    argv[n++] = "45";
    argv[n++] = "-X";
    argv[n++] = "POST";
    argv[n++] = "-H";
    argv[n++] = "Content-Type: application/json";
    if (g_app.cfg.ai_api_key[0]) {
        snprintf(auth_hdr, sizeof(auth_hdr), "Authorization: Bearer %s", g_app.cfg.ai_api_key);
        argv[n++] = "-H";
        argv[n++] = auth_hdr;
    }
    char data_arg[PATH_MAX + 4];
    snprintf(data_arg, sizeof(data_arg), "@%s", tmpl);
    argv[n++] = "--data-binary";
    argv[n++] = data_arg;
    argv[n++] = g_app.cfg.ai_api_url;
    argv[n] = NULL;

    gchar *out_buf = NULL, *err_buf = NULL;
    gint status = 0;
    GError *err = NULL;
    gboolean ok = g_spawn_sync(NULL, argv, NULL, G_SPAWN_DEFAULT, NULL, NULL,
                               &out_buf, &err_buf, &status, &err);
    unlink(tmpl);
    if (err) g_error_free(err);

    char *translated = NULL;
    if (ok && status == 0 && out_buf && *out_buf) {
        translated = extract_openai_content(out_buf);
        if (!translated) {
            *out_err = strdup("AI 接口返回格式无法解析（请检查设置中的模型/接口地址）");
        }
    } else {
        char msg[1024];
        snprintf(msg, sizeof(msg), "无法连接 AI 翻译接口 (%s)：%s",
                 g_app.cfg.ai_api_url, (err_buf && *err_buf) ? err_buf : "请确认服务已启动");
        *out_err = strdup(msg);
    }
    g_free(out_buf);
    g_free(err_buf);
    return translated;
}

typedef struct {
    GtkWidget *win;
    GtkTextBuffer *tr_buf;
    cairo_surface_t *surf;
    OcrLineList lines;
    int pin_x, pin_y;
} TrDialogCtx;

static int cmp_u8_tr(const void *a, const void *b) {
    return (int)(*(const uint8_t *)a) - (int)(*(const uint8_t *)b);
}

static void sample_border_color(cairo_surface_t *s, int x, int y, int w, int h,
                                double *r, double *g, double *b) {
    int sw = cairo_image_surface_get_width(s);
    int sh = cairo_image_surface_get_height(s);
    const uint8_t *d = cairo_image_surface_get_data(s);
    int st = cairo_image_surface_get_stride(s);
    uint8_t rs[256], gs[256], bs[256];
    int cnt = 0;
    int y0 = y > 2 ? y - 2 : 0;
    int y1 = y + h + 1 < sh ? y + h + 1 : sh - 1;
    int step = w > 120 ? (w / 60) : 2;
    if (step < 1) step = 1;
    for (int xx = x; xx < x + w && xx < sw && cnt + 2 <= 256; xx += step) {
        uint32_t p0 = *(const uint32_t *)(d + (size_t)y0 * st + (size_t)xx * 4);
        uint32_t p1 = *(const uint32_t *)(d + (size_t)y1 * st + (size_t)xx * 4);
        rs[cnt] = (uint8_t)((p0 >> 16) & 0xFF); gs[cnt] = (uint8_t)((p0 >> 8) & 0xFF); bs[cnt] = (uint8_t)(p0 & 0xFF); cnt++;
        rs[cnt] = (uint8_t)((p1 >> 16) & 0xFF); gs[cnt] = (uint8_t)((p1 >> 8) & 0xFF); bs[cnt] = (uint8_t)(p1 & 0xFF); cnt++;
    }
    if (!cnt) { *r = *g = *b = 1.0; return; }
    qsort(rs, (size_t)cnt, 1, cmp_u8_tr);
    qsort(gs, (size_t)cnt, 1, cmp_u8_tr);
    qsort(bs, (size_t)cnt, 1, cmp_u8_tr);
    *r = rs[cnt / 2] / 255.0;
    *g = gs[cnt / 2] / 255.0;
    *b = bs[cnt / 2] / 255.0;
}

static void tr_inplace_pin_cb(GtkButton *btn, gpointer d) {
    (void)btn;
    TrDialogCtx *ctx = (TrDialogCtx *)d;
    GtkTextIter s, e;
    gtk_text_buffer_get_bounds(ctx->tr_buf, &s, &e);
    gchar *full = gtk_text_buffer_get_text(ctx->tr_buf, &s, &e, FALSE);
    if (!full || !*full) { g_free(full); return; }

    cairo_surface_t *out = surface_clone_rgb24(ctx->surf);
    cairo_t *cr = cairo_create(out);
    cairo_surface_flush(ctx->surf);

    char *sp = NULL;
    char *line = strtok_r(full, "\n", &sp);
    int idx = 0;
    while (line && idx < ctx->lines.count) {
        OcrLine *ol = &ctx->lines.lines[idx];
        double br, bg, bb;
        sample_border_color(ctx->surf, ol->x, ol->y, ol->w, ol->h, &br, &bg, &bb);
        /* Feathered median background patch (cleanly erases source line without sharp box seam) */
        cairo_set_source_rgba(cr, br, bg, bb, 0.96);
        cairo_rectangle(cr, ol->x - 3, ol->y - 2, ol->w + 6, ol->h + 4);
        cairo_fill(cr);

        double lum = 0.299 * br + 0.587 * bg + 0.114 * bb;
        cairo_set_source_rgb(cr, lum > 0.55 ? 0.08 : 0.96, lum > 0.55 ? 0.08 : 0.97, lum > 0.55 ? 0.12 : 0.99);

        PangoLayout *lo = pango_cairo_create_layout(cr);
        int max_w = ol->w > 24 ? ol->w + 16 : cairo_image_surface_get_width(ctx->surf) - ol->x;
        pango_layout_set_width(lo, max_w * PANGO_SCALE);
        pango_layout_set_wrap(lo, PANGO_WRAP_WORD_CHAR);
        pango_layout_set_text(lo, line, -1);

        int fs_lo = 8, fs_hi = (int)(ol->h * 0.85);
        if (fs_hi < 10) fs_hi = 10;
        if (fs_hi > 40) fs_hi = 40;
        int best_fs = fs_lo;
        char fdesc[64];
        while (fs_lo <= fs_hi) {
            int mid = (fs_lo + fs_hi) / 2;
            snprintf(fdesc, sizeof(fdesc), "Noto Sans CJK SC %d", mid);
            PangoFontDescription *fd = pango_font_description_from_string(fdesc);
            pango_layout_set_font_description(lo, fd);
            int tw = 0, th = 0; pango_layout_get_pixel_size(lo, &tw, &th);
            pango_font_description_free(fd);
            if (th <= ol->h + 4) { best_fs = mid; fs_lo = mid + 1; }
            else { fs_hi = mid - 1; }
        }
        snprintf(fdesc, sizeof(fdesc), "Noto Sans CJK SC %d", best_fs);
        PangoFontDescription *fd = pango_font_description_from_string(fdesc);
        pango_layout_set_font_description(lo, fd);
        cairo_move_to(cr, ol->x, ol->y + 1);
        pango_cairo_show_layout(cr, lo);
        pango_font_description_free(fd);
        g_object_unref(lo);

        line = strtok_r(NULL, "\n", &sp);
        idx++;
    }
    cairo_destroy(cr);
    g_free(full);

    pin_create_from_surface(out, ctx->pin_x, ctx->pin_y, NULL);
    cairo_surface_destroy(out);
    sholuna_notify("Sholuna AI 翻译", "已生成原位替换翻译贴图");
}

static void tr_copy_cb(GtkButton *b, gpointer d) {
    (void)b;
    TrDialogCtx *ctx = (TrDialogCtx *)d;
    GtkTextIter s, e;
    gtk_text_buffer_get_bounds(ctx->tr_buf, &s, &e);
    gchar *t = gtk_text_buffer_get_text(ctx->tr_buf, &s, &e, FALSE);
    if (t) { clipboard_copy_text(t); sholuna_notify("Sholuna AI 翻译", "已复制译文"); g_free(t); }
}

static void tr_destroy_cb(GtkWidget *w, gpointer d) {
    (void)w;
    TrDialogCtx *ctx = (TrDialogCtx *)d;
    if (ctx->surf) cairo_surface_destroy(ctx->surf);
    free_lines(&ctx->lines);
    free(ctx);
}

static void tr_close_cb(GtkButton *b, gpointer d) {
    (void)b;
    gtk_widget_destroy(((TrDialogCtx *)d)->win);
}

typedef struct {
    cairo_surface_t *surf;
    OcrLineList lines;
    char *src_text;
    char *tr_text;
    char *err_msg;
    int pin_x, pin_y;
} TrJob;

static gboolean tr_done_idle(gpointer data) {
    TrJob *job = (TrJob *)data;
    TrDialogCtx *ctx = calloc(1, sizeof(TrDialogCtx));
    ctx->surf = job->surf;
    ctx->lines = job->lines;
    ctx->pin_x = job->pin_x;
    ctx->pin_y = job->pin_y;

    GtkWidget *win = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_title(GTK_WINDOW(win), "Sholuna AI 截图翻译");
    gtk_window_set_default_size(GTK_WINDOW(win), 620, 420);
    gtk_window_set_keep_above(GTK_WINDOW(win), TRUE);
    gtk_window_set_position(GTK_WINDOW(win), GTK_WIN_POS_CENTER);
    gtk_style_context_add_class(gtk_widget_get_style_context(win), "sholuna-dark");
    ctx->win = win;

    GtkWidget *vbox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_container_set_border_width(GTK_CONTAINER(vbox), 12);

    GtkWidget *l1 = gtk_label_new("原文 (OCR 提取):");
    gtk_widget_set_halign(l1, GTK_ALIGN_START);
    gtk_box_pack_start(GTK_BOX(vbox), l1, FALSE, FALSE, 0);

    GtkWidget *sc1 = gtk_scrolled_window_new(NULL, NULL);
    GtkWidget *tv1 = gtk_text_view_new();
    gtk_text_view_set_editable(GTK_TEXT_VIEW(tv1), FALSE);
    gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(tv1), GTK_WRAP_WORD_CHAR);
    gtk_text_buffer_set_text(gtk_text_view_get_buffer(GTK_TEXT_VIEW(tv1)),
                             job->src_text ? job->src_text : "(未识别到文字)", -1);
    gtk_container_add(GTK_CONTAINER(sc1), tv1);
    gtk_box_pack_start(GTK_BOX(vbox), sc1, TRUE, TRUE, 0);

    GtkWidget *l2 = gtk_label_new("译文 (可编辑):");
    gtk_widget_set_halign(l2, GTK_ALIGN_START);
    gtk_box_pack_start(GTK_BOX(vbox), l2, FALSE, FALSE, 0);

    GtkWidget *sc2 = gtk_scrolled_window_new(NULL, NULL);
    GtkWidget *tv2 = gtk_text_view_new();
    gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(tv2), GTK_WRAP_WORD_CHAR);
    ctx->tr_buf = gtk_text_view_get_buffer(GTK_TEXT_VIEW(tv2));
    gtk_text_buffer_set_text(ctx->tr_buf,
                             job->tr_text ? job->tr_text : (job->err_msg ? job->err_msg : ""), -1);
    gtk_container_add(GTK_CONTAINER(sc2), tv2);
    gtk_box_pack_start(GTK_BOX(vbox), sc2, TRUE, TRUE, 0);

    GtkWidget *hbox = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    GtkWidget *b_pin = gtk_button_new_with_label("原位替换贴图");
    gtk_style_context_add_class(gtk_widget_get_style_context(b_pin), "sholuna-accent");
    GtkWidget *b_copy = gtk_button_new_with_label("复制译文");
    GtkWidget *b_close = gtk_button_new_with_label("关闭");

    gtk_widget_set_sensitive(b_pin, job->tr_text != NULL && ctx->lines.count > 0);
    g_signal_connect(b_pin, "clicked", G_CALLBACK(tr_inplace_pin_cb), ctx);
    g_signal_connect(b_copy, "clicked", G_CALLBACK(tr_copy_cb), ctx);
    g_signal_connect(b_close, "clicked", G_CALLBACK(tr_close_cb), ctx);
    g_signal_connect(win, "destroy", G_CALLBACK(tr_destroy_cb), ctx);

    gtk_box_pack_start(GTK_BOX(hbox), b_pin, FALSE, FALSE, 0);
    gtk_box_pack_end(GTK_BOX(hbox), b_close, FALSE, FALSE, 0);
    gtk_box_pack_end(GTK_BOX(hbox), b_copy, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(vbox), hbox, FALSE, FALSE, 0);

    gtk_container_add(GTK_CONTAINER(win), vbox);
    gtk_widget_show_all(win);

    free(job->src_text);
    free(job->tr_text);
    free(job->err_msg);
    free(job);
    return G_SOURCE_REMOVE;
}

static gpointer tr_thread_fn(gpointer data) {
    TrJob *job = (TrJob *)data;
    OcrWordList wl;
    ocr_extract_words_sync(job->surf, &wl);
    group_words_into_lines(&wl, &job->lines);
    ocr_words_free(&wl);

    if (job->lines.count == 0) {
        job->src_text = strdup("");
        job->err_msg = strdup("未在选区中识别到可翻译文字。");
    } else {
        GString *gs = g_string_new("");
        for (int i = 0; i < job->lines.count; i++) {
            if (i > 0) g_string_append_c(gs, '\n');
            g_string_append(gs, job->lines.lines[i].text);
        }
        job->src_text = strdup(gs->str);
        g_string_free(gs, TRUE);
        job->tr_text = call_ai_translate(job->src_text, &job->err_msg);
    }
    g_idle_add(tr_done_idle, job);
    return NULL;
}

void translate_run_on_surface(cairo_surface_t *surf, int pin_x, int pin_y) {
    if (!surf) return;
    TrJob *job = calloc(1, sizeof(TrJob));
    if (!job) return;
    job->surf = surface_clone_rgb24(surf);
    job->pin_x = pin_x;
    job->pin_y = pin_y;
    sholuna_notify("Sholuna AI 翻译", "正在提取文字并调用翻译接口...");
    GThread *th = g_thread_new("sholuna-tr", tr_thread_fn, job);
    g_thread_unref(th);
}
