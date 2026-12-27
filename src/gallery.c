#include "sholuna.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

typedef struct {
    GtkWidget *win;
    GtkWidget *flow;
    GtkWidget *search;
    GtkWidget *pin_list_box;
    char filter[128];
} GalleryState;

static GalleryState g_gal = {0};

static void gal_populate_history(void);
static void gal_populate_pins(void);

static void on_card_copy(GtkButton *b, gpointer d) {
    (void)b;
    const char *path = (const char *)d;
    if (clipboard_copy_smart_file(path)) sholuna_notify("Sholuna 已复制", path);
}

static void on_card_pin(GtkButton *b, gpointer d) {
    (void)b;
    pin_create_from_file((const char *)d);
    gal_populate_pins();
}

static void on_card_open(GtkButton *b, gpointer d) {
    (void)b;
    char *argv[] = { "xdg-open", (char *)d, NULL };
    g_spawn_async(NULL, argv, NULL, G_SPAWN_SEARCH_PATH | G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL,
                  NULL, NULL, NULL, NULL);
}

static void on_card_del(GtkButton *b, gpointer d) {
    (void)b;
    const char *path = (const char *)d;
    unlink(path);
    history_remove_path(path);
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

static void gal_populate_history(void) {
    if (!g_gal.flow) return;
    GList *ch = gtk_container_get_children(GTK_CONTAINER(g_gal.flow));
    for (GList *it = ch; it; it = it->next) gtk_widget_destroy(GTK_WIDGET(it->data));
    g_list_free(ch);

    for (int i = 0; i < g_app.history_count; i++) {
        HistoryItem *hi = &g_app.history[i];
        const char *base = strrchr(hi->path, '/'); base = base ? base + 1 : hi->path;
        if (!ci_contains(base, g_gal.filter)) continue;

        GtkWidget *card = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
        gtk_widget_set_size_request(card, 180, -1);
        gtk_container_set_border_width(GTK_CONTAINER(card), 6);
        gtk_style_context_add_class(gtk_widget_get_style_context(card), "sholuna-hud");

        GtkWidget *img = NULL;
        GdkPixbuf *pb = gdk_pixbuf_new_from_file_at_scale(hi->path, 168, 108, TRUE, NULL);
        if (pb) {
            img = gtk_image_new_from_pixbuf(pb);
            g_object_unref(pb);
        } else {
            img = gtk_label_new("(PDF/视频预览)");
            gtk_widget_set_size_request(img, 168, 108);
        }
        gtk_box_pack_start(GTK_BOX(card), img, FALSE, FALSE, 0);

        char sz[32], meta[160];
        format_size_human(hi->size_bytes, sz, sizeof(sz));
        snprintf(meta, sizeof(meta), "%.22s\n%d×%d · %s", base, hi->w, hi->h, sz);
        GtkWidget *ml = gtk_label_new(meta);
        gtk_label_set_line_wrap(GTK_LABEL(ml), TRUE);
        gtk_widget_set_halign(ml, GTK_ALIGN_START);
        gtk_box_pack_start(GTK_BOX(card), ml, FALSE, FALSE, 0);

        GtkWidget *hb = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 3);
        GtkWidget *bc = gtk_button_new_with_label("复制");
        GtkWidget *bp = gtk_button_new_with_label("贴图");
        GtkWidget *bo = gtk_button_new_with_label("开");
        GtkWidget *bd = gtk_button_new_with_label("删");
        g_signal_connect(bc, "clicked", G_CALLBACK(on_card_copy), hi->path);
        g_signal_connect(bp, "clicked", G_CALLBACK(on_card_pin), hi->path);
        g_signal_connect(bo, "clicked", G_CALLBACK(on_card_open), hi->path);
        g_signal_connect(bd, "clicked", G_CALLBACK(on_card_del), hi->path);
        gtk_box_pack_start(GTK_BOX(hb), bc, TRUE, TRUE, 0);
        gtk_box_pack_start(GTK_BOX(hb), bp, TRUE, TRUE, 0);
        gtk_box_pack_start(GTK_BOX(hb), bo, FALSE, FALSE, 0);
        gtk_box_pack_start(GTK_BOX(hb), bd, FALSE, FALSE, 0);
        gtk_box_pack_start(GTK_BOX(card), hb, FALSE, FALSE, 0);
        gtk_widget_set_valign(card, GTK_ALIGN_START);
        gtk_widget_set_halign(card, GTK_ALIGN_START);

        gtk_flow_box_insert(GTK_FLOW_BOX(g_gal.flow), card, -1);
    }
    gtk_widget_show_all(g_gal.flow);
}

static void on_pin_focus(GtkButton *b, gpointer d) {
    (void)b;
    pin_focus_by_id((uint64_t)(uintptr_t)d);
}
static void on_pin_close_one(GtkButton *b, gpointer d) {
    (void)b;
    pin_close_by_id((uint64_t)(uintptr_t)d);
    gal_populate_pins();
}
static void on_grp_toggle(GtkButton *b, gpointer d) {
    (void)b;
    pin_group_toggle((const char *)d);
}
static void on_gal_wb(GtkButton *b, gpointer d) { (void)b; (void)d; pin_create_whiteboard(800, 520); gal_populate_pins(); }
static void on_gal_merge(GtkButton *b, gpointer d) { (void)b; (void)d; pin_merge_visible(0); gal_populate_pins(); }
static void on_gal_thumb(GtkButton *b, gpointer d) { (void)b; pin_all_thumbnail(GPOINTER_TO_INT(d) != 0); gal_populate_pins(); }
static void on_gal_restore(GtkButton *b, gpointer d) { (void)b; (void)d; pin_restore_last(); gal_populate_pins(); }

static void free_gstr_closure(gpointer data, GClosure *closure) {
    (void)closure;
    g_free(data);
}

static void gal_populate_pins(void) {
    if (!g_gal.pin_list_box) return;
    GList *ch = gtk_container_get_children(GTK_CONTAINER(g_gal.pin_list_box));
    for (GList *it = ch; it; it = it->next) gtk_widget_destroy(GTK_WIDGET(it->data));
    g_list_free(ch);

    PinInfo infos[MAX_PINS];
    int n = pin_list_snapshot(infos, MAX_PINS);
    if (n == 0) {
        GtkWidget *empty = gtk_label_new("(当前无活跃贴图 — 可新建白板贴图或还原回收站)");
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
        g_signal_connect_data(bg, "clicked", G_CALLBACK(on_grp_toggle), g_strdup(infos[i].group),
                              free_gstr_closure, 0);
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

static void on_search_changed(GtkSearchEntry *se, gpointer d) {
    (void)d;
    snprintf(g_gal.filter, sizeof(g_gal.filter), "%s", gtk_entry_get_text(GTK_ENTRY(se)));
    gal_populate_history();
}

static void on_gal_refresh(GtkButton *b, gpointer d) {
    (void)b; (void)d;
    history_scan_existing();
    gal_populate_history();
    gal_populate_pins();
}

static void on_gal_destroy(GtkWidget *w, gpointer d) {
    (void)w; (void)d;
    memset(&g_gal, 0, sizeof(g_gal));
}

static gboolean on_gal_key(GtkWidget *w, GdkEventKey *ev, gpointer d) {
    (void)d;
    if (ev->keyval == GDK_KEY_Escape) { gtk_widget_destroy(w); return TRUE; }
    return FALSE;
}

static gboolean on_gal_delete(GtkWidget *w, GdkEvent *ev, gpointer d) {
    (void)ev; (void)d;
    gtk_widget_destroy(w);
    return TRUE;
}

void gallery_show_window(void) {
    if (g_gal.win) {
        gal_populate_history();
        gal_populate_pins();
        gtk_window_present(GTK_WINDOW(g_gal.win));
        return;
    }
    history_scan_existing();

    GtkWidget *win = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_title(GTK_WINDOW(win), "Sholuna 截图历史与贴图管理器");
    gtk_window_set_default_size(GTK_WINDOW(win), 860, 560);
    gtk_window_set_position(GTK_WINDOW(win), GTK_WIN_POS_CENTER);
    gtk_style_context_add_class(gtk_widget_get_style_context(win), "sholuna-dark");
    g_signal_connect(win, "destroy", G_CALLBACK(on_gal_destroy), NULL);
    g_signal_connect(win, "key-press-event", G_CALLBACK(on_gal_key), NULL);
    g_signal_connect(win, "delete-event", G_CALLBACK(on_gal_delete), NULL);
    g_gal.win = win;

    GtkWidget *nb = gtk_notebook_new();
    gtk_container_add(GTK_CONTAINER(win), nb);

    /* Tab 1: History Gallery */
    GtkWidget *t1 = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_container_set_border_width(GTK_CONTAINER(t1), 10);
    GtkWidget *top = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    g_gal.search = gtk_search_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(g_gal.search), "搜索文件名...");
    g_signal_connect(g_gal.search, "search-changed", G_CALLBACK(on_search_changed), NULL);
    GtkWidget *br = gtk_button_new_with_label("刷新");
    g_signal_connect(br, "clicked", G_CALLBACK(on_gal_refresh), NULL);
    gtk_box_pack_start(GTK_BOX(top), g_gal.search, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(top), br, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(t1), top, FALSE, FALSE, 0);

    GtkWidget *sc1 = gtk_scrolled_window_new(NULL, NULL);
    g_gal.flow = gtk_flow_box_new();
    gtk_flow_box_set_selection_mode(GTK_FLOW_BOX(g_gal.flow), GTK_SELECTION_NONE);
    gtk_flow_box_set_max_children_per_line(GTK_FLOW_BOX(g_gal.flow), 4);
    gtk_flow_box_set_homogeneous(GTK_FLOW_BOX(g_gal.flow), FALSE);
    gtk_widget_set_valign(g_gal.flow, GTK_ALIGN_START);
    gtk_widget_set_halign(g_gal.flow, GTK_ALIGN_START);
    gtk_flow_box_set_column_spacing(GTK_FLOW_BOX(g_gal.flow), 8);
    gtk_flow_box_set_row_spacing(GTK_FLOW_BOX(g_gal.flow), 8);
    gtk_container_add(GTK_CONTAINER(sc1), g_gal.flow);
    gtk_box_pack_start(GTK_BOX(t1), sc1, TRUE, TRUE, 0);
    gtk_notebook_append_page(GTK_NOTEBOOK(nb), t1, gtk_label_new("截图历史"));

    /* Tab 2: Active Pins & Groups */
    GtkWidget *t2 = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_container_set_border_width(GTK_CONTAINER(t2), 10);
    GtkWidget *bar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    GtkWidget *bw = gtk_button_new_with_label("+ 新建白板贴图");
    GtkWidget *bm = gtk_button_new_with_label("合并可见贴图");
    GtkWidget *bt = gtk_button_new_with_label("全部缩略图");
    GtkWidget *be = gtk_button_new_with_label("展开全部");
    GtkWidget *bre = gtk_button_new_with_label("还原回收站");
    g_signal_connect(bw, "clicked", G_CALLBACK(on_gal_wb), NULL);
    g_signal_connect(bm, "clicked", G_CALLBACK(on_gal_merge), NULL);
    g_signal_connect(bt, "clicked", G_CALLBACK(on_gal_thumb), GINT_TO_POINTER(1));
    g_signal_connect(be, "clicked", G_CALLBACK(on_gal_thumb), GINT_TO_POINTER(0));
    g_signal_connect(bre, "clicked", G_CALLBACK(on_gal_restore), NULL);
    gtk_box_pack_start(GTK_BOX(bar), bw, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(bar), bm, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(bar), bt, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(bar), be, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(bar), bre, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(t2), bar, FALSE, FALSE, 0);

    GtkWidget *sc2 = gtk_scrolled_window_new(NULL, NULL);
    g_gal.pin_list_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
    gtk_container_add(GTK_CONTAINER(sc2), g_gal.pin_list_box);
    gtk_box_pack_start(GTK_BOX(t2), sc2, TRUE, TRUE, 0);
    gtk_notebook_append_page(GTK_NOTEBOOK(nb), t2, gtk_label_new("贴图与分组"));

    gal_populate_history();
    gal_populate_pins();
    gtk_widget_show_all(win);
}
