#include "sholuna.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

typedef struct {
    GtkWidget *win;
    GtkWidget *flow;
    GtkWidget *search;
    GtkWidget *chk_star;
    GtkWidget *lbl_idx;
    GtkWidget *pin_list_box;
    GtkWidget *ws_entry;
    GtkWidget *ws_combo;
    char filter[128];
    bool only_starred;
    uint64_t gen;
    guint search_timer;
} GalleryState;

static GalleryState g_gal = {0};

static void gal_populate_history(void);
static void gal_populate_pins(void);
static void gal_populate_workspaces(void);

/* ---- Async thumbnail pipeline: 128-slot LRU cache + persistent 4-thread pool ---- */
typedef struct {
    char *path;
    int64_t mtime;
    GdkPixbuf *pb;
    uint64_t tick;
} ThumbEntry;

typedef struct {
    char path[PATH_MAX];
    int64_t mtime;
    uint64_t gen;
    GtkWidget *img;
    GdkPixbuf *pb;
} ThumbJob;

#define THUMB_CACHE_SLOTS 128

static ThumbEntry g_thumb_cache[THUMB_CACHE_SLOTS];
static uint64_t g_thumb_tick = 0;
static GMutex g_thumb_mu;
static bool g_thumb_mu_init = false;
static GThreadPool *g_thumb_pool = NULL;
static uint64_t g_gal_gen_seq = 0;

static void thumb_worker_fn(gpointer data, gpointer user_data);
static gboolean on_thumb_ready_idle(gpointer d);

static void thumb_cache_ensure(void) {
    if (g_thumb_mu_init) return;
    g_mutex_init(&g_thumb_mu);
    g_thumb_mu_init = true;
    GError *err = NULL;
    g_thumb_pool = g_thread_pool_new(thumb_worker_fn, NULL, 4, FALSE, &err);
    if (err) { g_error_free(err); g_thumb_pool = NULL; }
}

static GdkPixbuf *thumb_cache_lookup(const char *path, int64_t mtime) {
    thumb_cache_ensure();
    GdkPixbuf *out = NULL;
    g_mutex_lock(&g_thumb_mu);
    for (int i = 0; i < THUMB_CACHE_SLOTS; i++) {
        if (g_thumb_cache[i].pb && g_thumb_cache[i].mtime == mtime &&
            strcmp(g_thumb_cache[i].path, path) == 0) {
            g_thumb_cache[i].tick = ++g_thumb_tick;
            out = g_object_ref(g_thumb_cache[i].pb);
            break;
        }
    }
    g_mutex_unlock(&g_thumb_mu);
    return out;
}

static void thumb_cache_put(const char *path, int64_t mtime, GdkPixbuf *pb) {
    if (!pb) return;
    thumb_cache_ensure();
    g_mutex_lock(&g_thumb_mu);
    int slot = -1;
    for (int i = 0; i < THUMB_CACHE_SLOTS; i++) {
        if (g_thumb_cache[i].pb && g_thumb_cache[i].mtime == mtime &&
            strcmp(g_thumb_cache[i].path, path) == 0) { slot = i; break; }
    }
    if (slot < 0) {
        for (int i = 0; i < THUMB_CACHE_SLOTS; i++) {
            if (!g_thumb_cache[i].pb) { slot = i; break; }
        }
    }
    if (slot < 0) {
        slot = 0;
        for (int i = 1; i < THUMB_CACHE_SLOTS; i++)
            if (g_thumb_cache[i].tick < g_thumb_cache[slot].tick) slot = i;
    }
    if (g_thumb_cache[slot].pb) g_object_unref(g_thumb_cache[slot].pb);
    free(g_thumb_cache[slot].path);
    g_thumb_cache[slot].path = g_strdup(path);
    g_thumb_cache[slot].mtime = mtime;
    g_thumb_cache[slot].pb = g_object_ref(pb);
    g_thumb_cache[slot].tick = ++g_thumb_tick;
    g_mutex_unlock(&g_thumb_mu);
}

static void thumb_worker_fn(gpointer data, gpointer user_data) {
    (void)user_data;
    ThumbJob *job = (ThumbJob *)data;
    if (!job) return;
    g_mutex_lock(&g_thumb_mu);
    bool current = (job->gen == g_gal_gen_seq);
    g_mutex_unlock(&g_thumb_mu);
    if (!current) {
        g_object_unref(job->img);
        free(job);
        return;
    }
    GdkPixbuf *pb = gdk_pixbuf_new_from_file_at_scale(job->path, 180, 108, TRUE, NULL);
    if (pb) thumb_cache_put(job->path, job->mtime, pb);
    job->pb = pb;
    g_idle_add(on_thumb_ready_idle, job);
}

static gboolean on_thumb_ready_idle(gpointer d) {
    ThumbJob *job = (ThumbJob *)d;
    if (!job) return G_SOURCE_REMOVE;
    if (g_gal.win && job->gen == g_gal.gen && job->img && GTK_IS_IMAGE(job->img) &&
        gtk_widget_get_parent(job->img) != NULL) {
        if (job->pb) gtk_image_set_from_pixbuf(GTK_IMAGE(job->img), job->pb);
        else gtk_image_set_from_icon_name(GTK_IMAGE(job->img), "image-x-generic", GTK_ICON_SIZE_DIALOG);
    }
    if (job->pb) g_object_unref(job->pb);
    if (job->img) g_object_unref(job->img);
    free(job);
    return G_SOURCE_REMOVE;
}

static void free_gstr_closure(gpointer data, GClosure *closure) {
    (void)closure;
    g_free(data);
}

static void on_card_copy(GtkButton *b, gpointer d) {
    (void)b;
    if (clipboard_copy_smart_file((const char *)d)) sholuna_notify("Sholuna 已复制", (const char *)d);
}
static void on_card_pin(GtkButton *b, gpointer d) {
    (void)b; pin_create_from_file((const char *)d); gal_populate_pins();
}
static void on_card_reedit(GtkButton *b, gpointer d) {
    (void)b;
    char *p = strdup((const char *)d);
    if (g_gal.win) gtk_widget_destroy(g_gal.win);
    if (!overlay_start_reedit(p)) sholuna_notify("Sholuna 重新编辑", "未找到该图的 .slna 标注工程");
    free(p);
}
static void on_card_star(GtkButton *b, gpointer d) {
    (void)b;
    const char *path = (const char *)d;
    bool st = false; index_get_meta(path, &st, NULL, 0);
    index_set_star(path, !st);
    gal_populate_history();
}
static void on_card_tags(GtkButton *b, gpointer d) {
    (void)b;
    const char *path = (const char *)d;
    char cur[128] = ""; index_get_meta(path, NULL, cur, sizeof(cur));
    GtkWidget *dlg = gtk_dialog_new_with_buttons(
        "编辑标签", GTK_WINDOW(g_gal.win), GTK_DIALOG_MODAL,
        "取消", GTK_RESPONSE_CANCEL, "保存", GTK_RESPONSE_ACCEPT, NULL);
    theme_apply_dark_window(dlg);
    GtkWidget *ent = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(ent), "逗号或空格分隔，如 bug,UI,需求");
    gtk_entry_set_text(GTK_ENTRY(ent), cur);
    gtk_box_pack_start(GTK_BOX(gtk_dialog_get_content_area(GTK_DIALOG(dlg))), ent, FALSE, FALSE, 8);
    gtk_widget_show_all(dlg);
    if (gtk_dialog_run(GTK_DIALOG(dlg)) == GTK_RESPONSE_ACCEPT) {
        index_set_tags(path, gtk_entry_get_text(GTK_ENTRY(ent)));
        gal_populate_history();
    }
    gtk_widget_destroy(dlg);
}
static void on_card_open(GtkButton *b, gpointer d) {
    (void)b;
    char *argv[] = { "xdg-open", (char *)d, NULL };
    g_spawn_async(NULL, argv, NULL, G_SPAWN_SEARCH_PATH | G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL,
                  NULL, NULL, NULL, NULL);
}
static void on_card_del(GtkButton *b, gpointer d) {
    (void)b;
    unlink((const char *)d);
    history_remove_path((const char *)d);
    gal_populate_history();
}

static bool ci_contains(const char *hay, const char *ndl) {
    if (!ndl || !*ndl) return true;
    size_t nl = strlen(ndl);
    for (; *hay; hay++) {
        if (strncasecmp(hay, ndl, nl) == 0) return true;
    }
    return false;
}

static void add_history_card(const char *path, int w, int h, int64_t sz_bytes,
                             bool starred, const char *tags, const char *snippet) {
    const char *base = strrchr(path, '/'); base = base ? base + 1 : path;
    GtkWidget *card = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
    gtk_widget_set_size_request(card, 192, -1);
    gtk_container_set_border_width(GTK_CONTAINER(card), 6);
    gtk_style_context_add_class(gtk_widget_get_style_context(card), "sholuna-card");

    int64_t mtime = 0;
    struct stat st_file;
    if (stat(path, &st_file) == 0) mtime = (int64_t)st_file.st_mtime;

    GtkWidget *img = NULL;
    GdkPixbuf *pb = thumb_cache_lookup(path, mtime);
    if (pb) {
        img = gtk_image_new_from_pixbuf(pb);
        g_object_unref(pb);
    } else {
        img = gtk_image_new();
        gtk_widget_set_size_request(img, 180, 108);
        thumb_cache_ensure();
        if (g_thumb_pool) {
            ThumbJob *job = calloc(1, sizeof(ThumbJob));
            if (job) {
                snprintf(job->path, sizeof(job->path), "%s", path);
                job->mtime = mtime;
                job->gen = g_gal.gen;
                job->img = g_object_ref(img);
                g_thread_pool_push(g_thumb_pool, job, NULL);
            }
        }
    }
    gtk_box_pack_start(GTK_BOX(card), img, FALSE, FALSE, 0);

    char sz[32] = "", meta[220];
    if (sz_bytes > 0) format_size_human(sz_bytes, sz, sizeof(sz));
    GtkWidget *nl = gtk_label_new(base);
    gtk_label_set_ellipsize(GTK_LABEL(nl), PANGO_ELLIPSIZE_MIDDLE);
    gtk_label_set_max_width_chars(GTK_LABEL(nl), 28);
    gtk_widget_set_halign(nl, GTK_ALIGN_START);
    gtk_box_pack_start(GTK_BOX(card), nl, FALSE, FALSE, 0);

    snprintf(meta, sizeof(meta), "%d×%d%s%s%s%s",
             w, h, sz[0] ? " · " : "", sz,
             (tags && *tags) ? " · 🏷 " : "", (tags && *tags) ? tags : "");
    GtkWidget *ml = gtk_label_new(meta);
    gtk_label_set_line_wrap(GTK_LABEL(ml), TRUE);
    gtk_widget_set_halign(ml, GTK_ALIGN_START);
    gtk_style_context_add_class(gtk_widget_get_style_context(ml), "sholuna-dim");
    gtk_box_pack_start(GTK_BOX(card), ml, FALSE, FALSE, 0);

    if (snippet && *snippet && g_gal.filter[0]) {
        char sline[320];
        snprintf(sline, sizeof(sline), "OCR: %s", snippet);
        GtkWidget *sl = gtk_label_new(sline);
        gtk_label_set_line_wrap(GTK_LABEL(sl), TRUE);
        gtk_label_set_max_width_chars(GTK_LABEL(sl), 24);
        gtk_widget_set_halign(sl, GTK_ALIGN_START);
        gtk_style_context_add_class(gtk_widget_get_style_context(sl), "sholuna-dim");
        gtk_box_pack_start(GTK_BOX(card), sl, FALSE, FALSE, 0);
    }

    GtkWidget *hb = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 2);
    GtkWidget *bc = gtk_button_new_with_label("复制");
    GtkWidget *bp = gtk_button_new_with_label("贴图");
    GtkWidget *bs = gtk_button_new_with_label(starred ? "★" : "☆");
    GtkWidget *bt = gtk_button_new_with_label("标");
    GtkWidget *bo = gtk_button_new_with_label("开");
    GtkWidget *bd = gtk_button_new_with_label("删");
    g_signal_connect_data(bc, "clicked", G_CALLBACK(on_card_copy), g_strdup(path), free_gstr_closure, 0);
    g_signal_connect_data(bp, "clicked", G_CALLBACK(on_card_pin), g_strdup(path), free_gstr_closure, 0);
    g_signal_connect_data(bs, "clicked", G_CALLBACK(on_card_star), g_strdup(path), free_gstr_closure, 0);
    g_signal_connect_data(bt, "clicked", G_CALLBACK(on_card_tags), g_strdup(path), free_gstr_closure, 0);
    g_signal_connect_data(bo, "clicked", G_CALLBACK(on_card_open), g_strdup(path), free_gstr_closure, 0);
    g_signal_connect_data(bd, "clicked", G_CALLBACK(on_card_del), g_strdup(path), free_gstr_closure, 0);
    gtk_box_pack_start(GTK_BOX(hb), bc, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(hb), bp, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(hb), bs, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(hb), bt, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(hb), bo, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(hb), bd, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(card), hb, FALSE, FALSE, 0);

    if (annot_has_project_for_image(path)) {
        GtkWidget *bre = gtk_button_new_with_label("↻ 重新编辑矢量标注 (.slna)");
        gtk_style_context_add_class(gtk_widget_get_style_context(bre), "sholuna-accent");
        g_signal_connect_data(bre, "clicked", G_CALLBACK(on_card_reedit), g_strdup(path), free_gstr_closure, 0);
        gtk_box_pack_start(GTK_BOX(card), bre, FALSE, FALSE, 0);
    }

    gtk_widget_set_valign(card, GTK_ALIGN_START);
    gtk_widget_set_halign(card, GTK_ALIGN_START);
    gtk_flow_box_insert(GTK_FLOW_BOX(g_gal.flow), card, -1);
}

static void gal_populate_history(void) {
    if (!g_gal.flow) return;
    thumb_cache_ensure();
    g_mutex_lock(&g_thumb_mu);
    g_gal.gen = ++g_gal_gen_seq;   /* invalidate in-flight thumbnail jobs from the previous list */
    g_mutex_unlock(&g_thumb_mu);
    GList *ch = gtk_container_get_children(GTK_CONTAINER(g_gal.flow));
    for (GList *it = ch; it; it = it->next) gtk_widget_destroy(GTK_WIDGET(it->data));
    g_list_free(ch);

    if (g_gal.lbl_idx) {
        int tot = 0, idxd = 0; index_stats(&tot, &idxd);
        char ib[64]; snprintf(ib, sizeof(ib), "OCR索引 %d/%d", idxd, tot);
        gtk_label_set_text(GTK_LABEL(g_gal.lbl_idx), ib);
    }

    if (g_gal.filter[0] || g_gal.only_starred) {
        IndexHit hits[64];
        int nh = index_search(g_gal.filter, g_gal.only_starred, hits, 64);
        for (int i = 0; i < nh; i++) {
            add_history_card(hits[i].path, hits[i].w, hits[i].h, 0,
                             hits[i].starred, hits[i].tags, hits[i].snippet);
        }
        /* Also include filename matches from memory if not yet OCR-indexed */
        if (!g_gal.only_starred) {
            for (int i = 0; i < g_app.history_count; i++) {
                HistoryItem *hi = &g_app.history[i];
                const char *base = strrchr(hi->path, '/'); base = base ? base + 1 : hi->path;
                if (!ci_contains(base, g_gal.filter)) continue;
                bool dup = false;
                for (int k = 0; k < nh; k++) if (strcmp(hits[k].path, hi->path) == 0) { dup = true; break; }
                if (!dup) {
                    bool st = false; char tg[128] = "";
                    index_get_meta(hi->path, &st, tg, sizeof(tg));
                    add_history_card(hi->path, hi->w, hi->h, hi->size_bytes, st, tg, "");
                }
            }
        }
    } else {
        for (int i = 0; i < g_app.history_count; i++) {
            HistoryItem *hi = &g_app.history[i];
            bool st = false; char tg[128] = "";
            index_get_meta(hi->path, &st, tg, sizeof(tg));
            add_history_card(hi->path, hi->w, hi->h, hi->size_bytes, st, tg, "");
        }
    }
    gtk_widget_show_all(g_gal.flow);
}

static void on_pin_focus(GtkButton *b, gpointer d) { (void)b; pin_focus_by_id((uint64_t)(uintptr_t)d); }
static void on_pin_close_one(GtkButton *b, gpointer d) { (void)b; pin_close_by_id((uint64_t)(uintptr_t)d); gal_populate_pins(); }
static void on_grp_toggle(GtkButton *b, gpointer d) { (void)b; pin_group_toggle((const char *)d); }
static void on_gal_wb(GtkButton *b, gpointer d) { (void)b; (void)d; pin_create_whiteboard(800, 520); gal_populate_pins(); }
static void on_gal_merge(GtkButton *b, gpointer d) { (void)b; (void)d; pin_merge_visible(0); gal_populate_pins(); }
static void on_gal_diff(GtkButton *b, gpointer d) { (void)b; (void)d; pin_diff_top_two(); }
static void on_gal_thumb(GtkButton *b, gpointer d) { (void)b; pin_all_thumbnail(GPOINTER_TO_INT(d) != 0); gal_populate_pins(); }
static void on_gal_restore(GtkButton *b, gpointer d) { (void)b; (void)d; pin_restore_last(); gal_populate_pins(); }

static void gal_populate_workspaces(void) {
    if (!g_gal.ws_combo) return;
    gtk_combo_box_text_remove_all(GTK_COMBO_BOX_TEXT(g_gal.ws_combo));
    char names[32][64];
    int n = workspace_list_names(names, 32);
    for (int i = 0; i < n; i++) gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(g_gal.ws_combo), names[i]);
    if (n > 0) gtk_combo_box_set_active(GTK_COMBO_BOX(g_gal.ws_combo), 0);
}
static void on_ws_save(GtkButton *b, gpointer d) {
    (void)b; (void)d;
    const char *nm = gtk_entry_get_text(GTK_ENTRY(g_gal.ws_entry));
    if (!nm || !*nm) nm = "default";
    workspace_save_named(nm);
    gal_populate_workspaces();
}
static void on_ws_load(GtkButton *b, gpointer d) {
    (void)b; (void)d;
    gchar *nm = gtk_combo_box_text_get_active_text(GTK_COMBO_BOX_TEXT(g_gal.ws_combo));
    if (nm) { workspace_load_named(nm); g_free(nm); gal_populate_pins(); }
}

static void gal_populate_pins(void) {
    if (!g_gal.pin_list_box) return;
    GList *ch = gtk_container_get_children(GTK_CONTAINER(g_gal.pin_list_box));
    for (GList *it = ch; it; it = it->next) gtk_widget_destroy(GTK_WIDGET(it->data));
    g_list_free(ch);

    PinInfo infos[MAX_PINS];
    int n = pin_list_snapshot(infos, MAX_PINS);
    if (n == 0) {
        GtkWidget *empty = gtk_label_new("(当前无活跃贴图 — 可新建白板贴图、还原回收站或恢复工作区)");
        gtk_box_pack_start(GTK_BOX(g_gal.pin_list_box), empty, FALSE, FALSE, 16);
        gtk_widget_show_all(g_gal.pin_list_box);
        return;
    }
    for (int i = 0; i < n; i++) {
        GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
        gtk_container_set_border_width(GTK_CONTAINER(row), 6);
        char lbl[160];
        snprintf(lbl, sizeof(lbl), "[%s]  贴图 #%llu  (%d × %d)%s%s%s",
                 infos[i].group, (unsigned long long)infos[i].id, infos[i].w, infos[i].h,
                 infos[i].locked ? " 🔒" : "",
                 infos[i].is_live ? " LIVE" : "",
                 infos[i].is_anim ? " GIF" : "");
        GtkWidget *l = gtk_label_new(lbl);
        gtk_widget_set_halign(l, GTK_ALIGN_START);
        GtkWidget *bg = gtk_button_new_with_label("切换此组显隐");
        GtkWidget *bf = gtk_button_new_with_label("定位");
        GtkWidget *bc = gtk_button_new_with_label("关闭");
        g_signal_connect_data(bg, "clicked", G_CALLBACK(on_grp_toggle), g_strdup(infos[i].group), free_gstr_closure, 0);
        g_signal_connect(bf, "clicked", G_CALLBACK(on_pin_focus), (gpointer)(uintptr_t)infos[i].id);
        g_signal_connect(bc, "clicked", G_CALLBACK(on_pin_close_one), (gpointer)(uintptr_t)infos[i].id);
        gtk_box_pack_start(GTK_BOX(row), l, TRUE, TRUE, 0);
        gtk_box_pack_start(GTK_BOX(row), bg, FALSE, FALSE, 0);
        gtk_box_pack_start(GTK_BOX(row), bf, FALSE, FALSE, 0);
        gtk_box_pack_start(GTK_BOX(row), bc, FALSE, FALSE, 0);
        gtk_box_pack_start(GTK_BOX(g_gal.pin_list_box), row, FALSE, FALSE, 0);
    }
    gtk_widget_show_all(g_gal.pin_list_box);
}

static gboolean on_search_debounce_cb(gpointer d) {
    (void)d;
    g_gal.search_timer = 0;
    gal_populate_history();
    return G_SOURCE_REMOVE;
}

static void on_search_changed(GtkSearchEntry *se, gpointer d) {
    (void)d;
    snprintf(g_gal.filter, sizeof(g_gal.filter), "%s", gtk_entry_get_text(GTK_ENTRY(se)));
    if (g_gal.search_timer) { g_source_remove(g_gal.search_timer); g_gal.search_timer = 0; }
    g_gal.search_timer = g_timeout_add(80, on_search_debounce_cb, NULL);
}
static void on_star_filter(GtkToggleButton *tb, gpointer d) {
    (void)d; g_gal.only_starred = gtk_toggle_button_get_active(tb); gal_populate_history();
}
static void on_gal_reindex(GtkButton *b, gpointer d) {
    (void)b; (void)d; index_rebuild_all_async();
    sholuna_notify("Sholuna OCR 索引", "已在后台异步重建全部截图全文索引");
    gal_populate_history();
}
static void on_gal_refresh(GtkButton *b, gpointer d) {
    (void)b; (void)d; history_scan_existing(); gal_populate_history(); gal_populate_pins(); gal_populate_workspaces();
}
static void on_gal_destroy(GtkWidget *w, gpointer d) {
    (void)w; (void)d;
    if (g_gal.search_timer) { g_source_remove(g_gal.search_timer); g_gal.search_timer = 0; }
    thumb_cache_ensure();
    g_mutex_lock(&g_thumb_mu);
    g_gal_gen_seq++;   /* abandon every in-flight thumbnail decode */
    g_mutex_unlock(&g_thumb_mu);
    memset(&g_gal, 0, sizeof(g_gal));
}
static gboolean on_gal_key(GtkWidget *w, GdkEventKey *ev, gpointer d) {
    (void)d; if (ev->keyval == GDK_KEY_Escape) { gtk_widget_destroy(w); return TRUE; } return FALSE;
}
static gboolean on_gal_delete(GtkWidget *w, GdkEvent *ev, gpointer d) {
    (void)ev; (void)d; gtk_widget_destroy(w); return TRUE;
}

void gallery_show_window(void) {
    if (g_gal.win) {
        gal_populate_history(); gal_populate_pins(); gal_populate_workspaces();
        gtk_window_present(GTK_WINDOW(g_gal.win)); return;
    }
    history_scan_existing();

    GtkWidget *win = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_title(GTK_WINDOW(win), "Sholuna 截图历史与贴图管理器");
    gtk_window_set_default_size(GTK_WINDOW(win), 880, 580);
    gtk_window_set_position(GTK_WINDOW(win), GTK_WIN_POS_CENTER);
    theme_apply_dark_window(win);
    g_signal_connect(win, "destroy", G_CALLBACK(on_gal_destroy), NULL);
    g_signal_connect(win, "key-press-event", G_CALLBACK(on_gal_key), NULL);
    g_signal_connect(win, "delete-event", G_CALLBACK(on_gal_delete), NULL);
    g_gal.win = win;

    GtkWidget *nb = gtk_notebook_new();
    gtk_container_add(GTK_CONTAINER(win), nb);

    /* Tab 1: FTS5 Full-Text History Gallery */
    GtkWidget *t1 = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_container_set_border_width(GTK_CONTAINER(t1), 10);
    GtkWidget *top = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    g_gal.search = gtk_search_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(g_gal.search), "搜文件名 / 标签 / 图中任意 OCR 文字 (SQLite FTS5)...");
    g_signal_connect(g_gal.search, "search-changed", G_CALLBACK(on_search_changed), NULL);
    g_gal.chk_star = gtk_toggle_button_new_with_label("★ 收藏");
    g_signal_connect(g_gal.chk_star, "toggled", G_CALLBACK(on_star_filter), NULL);
    GtkWidget *bix = gtk_button_new_with_label("重建索引");
    g_signal_connect(bix, "clicked", G_CALLBACK(on_gal_reindex), NULL);
    GtkWidget *br = gtk_button_new_with_label("刷新");
    g_signal_connect(br, "clicked", G_CALLBACK(on_gal_refresh), NULL);
    g_gal.lbl_idx = gtk_label_new("");
    gtk_style_context_add_class(gtk_widget_get_style_context(g_gal.lbl_idx), "sholuna-dim");
    gtk_box_pack_start(GTK_BOX(top), g_gal.search, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(top), g_gal.chk_star, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(top), bix, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(top), br, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(top), g_gal.lbl_idx, FALSE, FALSE, 2);
    gtk_box_pack_start(GTK_BOX(t1), top, FALSE, FALSE, 0);

    GtkWidget *sc1 = gtk_scrolled_window_new(NULL, NULL);
    g_gal.flow = gtk_flow_box_new();
    gtk_flow_box_set_selection_mode(GTK_FLOW_BOX(g_gal.flow), GTK_SELECTION_NONE);
    gtk_flow_box_set_max_children_per_line(GTK_FLOW_BOX(g_gal.flow), 4);
    gtk_flow_box_set_homogeneous(GTK_FLOW_BOX(g_gal.flow), FALSE);
    gtk_widget_set_valign(g_gal.flow, GTK_ALIGN_START);
    gtk_widget_set_halign(g_gal.flow, GTK_ALIGN_FILL);
    gtk_flow_box_set_column_spacing(GTK_FLOW_BOX(g_gal.flow), 8);
    gtk_flow_box_set_row_spacing(GTK_FLOW_BOX(g_gal.flow), 8);
    gtk_container_add(GTK_CONTAINER(sc1), g_gal.flow);
    gtk_box_pack_start(GTK_BOX(t1), sc1, TRUE, TRUE, 0);
    gtk_notebook_append_page(GTK_NOTEBOOK(nb), t1, gtk_label_new("截图历史 (FTS5)"));

    /* Tab 2: Active Pins, Diff & Workspaces */
    GtkWidget *t2 = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_container_set_border_width(GTK_CONTAINER(t2), 10);
    GtkWidget *bar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    GtkWidget *bw = gtk_button_new_with_label("+ 新建白板");
    GtkWidget *bm = gtk_button_new_with_label("合并可见");
    GtkWidget *bdf = gtk_button_new_with_label("视觉Diff对比");
    GtkWidget *bt = gtk_button_new_with_label("全部缩略图");
    GtkWidget *be = gtk_button_new_with_label("展开全部");
    GtkWidget *bre = gtk_button_new_with_label("还原回收站");
    g_signal_connect(bw, "clicked", G_CALLBACK(on_gal_wb), NULL);
    g_signal_connect(bm, "clicked", G_CALLBACK(on_gal_merge), NULL);
    g_signal_connect(bdf, "clicked", G_CALLBACK(on_gal_diff), NULL);
    g_signal_connect(bt, "clicked", G_CALLBACK(on_gal_thumb), GINT_TO_POINTER(1));
    g_signal_connect(be, "clicked", G_CALLBACK(on_gal_thumb), GINT_TO_POINTER(0));
    g_signal_connect(bre, "clicked", G_CALLBACK(on_gal_restore), NULL);
    GtkWidget *bar_card = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    gtk_style_context_add_class(gtk_widget_get_style_context(bar_card), "sholuna-card");
    GtkWidget *bar_title = gtk_label_new("活跃贴图操作");
    gtk_widget_set_halign(bar_title, GTK_ALIGN_START);
    gtk_style_context_add_class(gtk_widget_get_style_context(bar_title), "sholuna-card-title");
    gtk_box_pack_start(GTK_BOX(bar_card), bar_title, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(bar), bw, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(bar), bm, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(bar), bdf, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(bar), bt, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(bar), be, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(bar), bre, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(bar_card), bar, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(t2), bar_card, FALSE, FALSE, 0);

    GtkWidget *ws_card = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    gtk_style_context_add_class(gtk_widget_get_style_context(ws_card), "sholuna-card");
    GtkWidget *ws_title = gtk_label_new("贴图工作区 (保存 / 恢复)");
    gtk_widget_set_halign(ws_title, GTK_ALIGN_START);
    gtk_style_context_add_class(gtk_widget_get_style_context(ws_title), "sholuna-card-title");
    gtk_box_pack_start(GTK_BOX(ws_card), ws_title, FALSE, FALSE, 0);
    GtkWidget *wbar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    g_gal.ws_entry = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(g_gal.ws_entry), "工作区名称 (如 ui-review)");
    GtkWidget *bws = gtk_button_new_with_label("保存工作区");
    gtk_style_context_add_class(gtk_widget_get_style_context(bws), "sholuna-accent");
    g_gal.ws_combo = gtk_combo_box_text_new();
    GtkWidget *bwl = gtk_button_new_with_label("恢复工作区");
    g_signal_connect(bws, "clicked", G_CALLBACK(on_ws_save), NULL);
    g_signal_connect(bwl, "clicked", G_CALLBACK(on_ws_load), NULL);
    gtk_box_pack_start(GTK_BOX(wbar), g_gal.ws_entry, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(wbar), bws, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(wbar), g_gal.ws_combo, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(wbar), bwl, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(ws_card), wbar, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(t2), ws_card, FALSE, FALSE, 0);

    GtkWidget *sc2 = gtk_scrolled_window_new(NULL, NULL);
    g_gal.pin_list_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
    gtk_container_add(GTK_CONTAINER(sc2), g_gal.pin_list_box);
    gtk_box_pack_start(GTK_BOX(t2), sc2, TRUE, TRUE, 0);
    gtk_notebook_append_page(GTK_NOTEBOOK(nb), t2, gtk_label_new("贴图 / Diff / 工作区"));

    gal_populate_history();
    gal_populate_pins();
    gal_populate_workspaces();
    gtk_widget_show_all(win);
}
