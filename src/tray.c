#include "sholuna.h"

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wdeprecated-declarations"
#include <libayatana-appindicator/app-indicator.h>
#pragma GCC diagnostic pop

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static AppIndicator *g_ind = NULL;
static GtkWidget *g_menu = NULL;

static void on_snip(GtkMenuItem *m, gpointer d) { (void)m;(void)d; overlay_start(OVERLAY_SNIP); }
static void on_snip_copy(GtkMenuItem *m, gpointer d) { (void)m;(void)d; overlay_start(OVERLAY_SNIP_COPY); }
static void on_delay3(GtkMenuItem *m, gpointer d) { (void)m;(void)d; overlay_start_delayed(3); }
static void on_delay5(GtkMenuItem *m, gpointer d) { (void)m;(void)d; overlay_start_delayed(5); }
static void on_pin_cb(GtkMenuItem *m, gpointer d) { (void)m;(void)d; pin_create_from_clipboard(); }
static void on_restore_pin(GtkMenuItem *m, gpointer d) { (void)m;(void)d; pin_restore_last(); }
static void on_close_pins(GtkMenuItem *m, gpointer d) { (void)m;(void)d; pin_close_all_to_trash(); }
static void on_live_pin(GtkMenuItem *m, gpointer d) { (void)m;(void)d; overlay_start(OVERLAY_PIN_LIVE); }
static void on_long(GtkMenuItem *m, gpointer d) { (void)m;(void)d; overlay_start(OVERLAY_LONG); }
static void on_rec(GtkMenuItem *m, gpointer d) { (void)m;(void)d; overlay_start(OVERLAY_RECORD); }
static void on_ocr(GtkMenuItem *m, gpointer d) { (void)m;(void)d; overlay_start(OVERLAY_OCR); }
static void on_tr(GtkMenuItem *m, gpointer d) { (void)m;(void)d; overlay_start(OVERLAY_TRANSLATE); }
static void on_ask(GtkMenuItem *m, gpointer d) { (void)m;(void)d; overlay_start(OVERLAY_ASK); }
static void on_watch(GtkMenuItem *m, gpointer d) { (void)m;(void)d; overlay_start(OVERLAY_WATCH); }
static void on_diff_pins(GtkMenuItem *m, gpointer d) { (void)m;(void)d; pin_diff_top_two(); }
static void on_ws_load_mi(GtkMenuItem *m, gpointer d) { (void)m; workspace_load_named((const char *)d); }
static void on_ws_save_def(GtkMenuItem *m, gpointer d) { (void)m;(void)d; workspace_save_named("default"); }
static void free_ws_closure(gpointer data, GClosure *closure) { (void)closure; g_free(data); }
static void on_color(GtkMenuItem *m, gpointer d) { (void)m;(void)d; overlay_start(OVERLAY_COLOR); }
static void on_formula(GtkMenuItem *m, gpointer d) { (void)m;(void)d; overlay_start(OVERLAY_FORMULA); }
static void on_table(GtkMenuItem *m, gpointer d) { (void)m;(void)d; overlay_start(OVERLAY_TABLE); }
static void on_gallery(GtkMenuItem *m, gpointer d) { (void)m;(void)d; gallery_show_window(); }
static void on_whiteboard(GtkMenuItem *m, gpointer d) { (void)m;(void)d; pin_create_whiteboard(800, 520); }
static void on_qrgen(GtkMenuItem *m, gpointer d) {
    (void)m; (void)d;
    char *txt = clipboard_read_text();
    if (!txt || !*txt) { free(txt); sholuna_notify("Sholuna 二维码生成", "请先复制文本到剪贴板"); return; }
    cairo_surface_t *qr = qr_encode_surface(txt, 6);
    free(txt);
    if (qr) { pin_create_from_surface(qr, 200, 160, NULL); cairo_surface_destroy(qr); }
    else sholuna_notify("Sholuna 二维码生成", "未找到 libqrencode.so.4");
}
static void on_all_thumb(GtkMenuItem *m, gpointer d) { (void)m; pin_all_thumbnail(GPOINTER_TO_INT(d) != 0); }
static void on_merge_pins(GtkMenuItem *m, gpointer d) { (void)m; pin_merge_visible(GPOINTER_TO_INT(d)); }
static void on_toggle_pins(GtkMenuItem *m, gpointer d) { (void)m;(void)d; pin_toggle_all_visibility(); }
static void on_unclick(GtkMenuItem *m, gpointer d) { (void)m;(void)d; pin_disable_all_clickthrough(); }
static void on_prefs(GtkMenuItem *m, gpointer d) { (void)m;(void)d; tray_show_preferences(); }
static void on_quit(GtkMenuItem *m, gpointer d) { (void)m;(void)d; gtk_main_quit(); }

static void on_hotkeys_toggled(GtkCheckMenuItem *mi, gpointer d) {
    (void)d;
    bool on = gtk_check_menu_item_get_active(mi);
    if (g_app.cfg.hotkeys_enabled != on) {
        g_app.cfg.hotkeys_enabled = on;
        config_save(&g_app.cfg);
        hotkey_reload();
    }
}

static void on_ball_toggled(GtkCheckMenuItem *mi, gpointer d) {
    (void)d;
    bool on = gtk_check_menu_item_get_active(mi);
    if (g_app.cfg.show_float_ball != on) {
        g_app.cfg.show_float_ball = on;
        config_save(&g_app.cfg);
    }
    float_ball_set_visible(on);
}

static void on_open_dir(GtkMenuItem *m, gpointer d) {
    (void)m;(void)d;
    config_ensure_dirs(&g_app.cfg);
    char *argv[] = {"xdg-open", g_app.cfg.save_dir, NULL};
    g_spawn_async(NULL, argv, NULL, G_SPAWN_SEARCH_PATH | G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL,
                  NULL, NULL, NULL, NULL);
}

static void on_copy_mode_toggled(GtkCheckMenuItem *mi, gpointer d) {
    if (!gtk_check_menu_item_get_active(mi)) return;
    CopyMode mode = (CopyMode)GPOINTER_TO_INT(d);
    if (g_app.cfg.copy_mode != mode) { g_app.cfg.copy_mode = mode; config_save(&g_app.cfg); }
}

static void on_hist_pin(GtkMenuItem *m, gpointer d) { (void)m; pin_create_from_file((const char *)d); }
static void on_hist_copy(GtkMenuItem *m, gpointer d) {
    (void)m;
    if (clipboard_copy_smart_file((const char *)d)) {
        sholuna_notify("Sholuna 已复制原图", "自动适配聊天防压缩 / 网页直贴");
    }
}

static void add_hk_menu_item(GtkWidget *menu, const char *name, const char *hk, GCallback cb) {
    char lbl[160];
    if (hk && *hk) snprintf(lbl, sizeof(lbl), "%s (%s)", name, hk);
    else snprintf(lbl, sizeof(lbl), "%s", name);
    GtkWidget *mi = gtk_menu_item_new_with_label(lbl);
    g_signal_connect(mi, "activate", cb, NULL);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), mi);
}

void tray_rebuild_menu(void) {
    if (!g_ind || !g_menu) return;
    GList *children = gtk_container_get_children(GTK_CONTAINER(g_menu));
    for (GList *it = children; it != NULL; it = it->next) {
        gtk_widget_destroy(GTK_WIDGET(it->data));
    }
    g_list_free(children);
    GtkWidget *menu = g_menu;
    add_hk_menu_item(menu, "截图", g_app.cfg.hk_snip, G_CALLBACK(on_snip));
    add_hk_menu_item(menu, "截屏并直接复制", g_app.cfg.hk_snip_copy, G_CALLBACK(on_snip_copy));
    add_hk_menu_item(menu, "延时截图 (3秒)", g_app.cfg.hk_delay, G_CALLBACK(on_delay3));
    add_hk_menu_item(menu, "延时截图 (5秒)", NULL, G_CALLBACK(on_delay5));
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), gtk_separator_menu_item_new());
    add_hk_menu_item(menu, "贴图剪贴板", g_app.cfg.hk_pin, G_CALLBACK(on_pin_cb));
    add_hk_menu_item(menu, "还原上次关闭贴图", g_app.cfg.hk_restore_pin, G_CALLBACK(on_restore_pin));
    add_hk_menu_item(menu, "关闭全部贴图", g_app.cfg.hk_close_pins, G_CALLBACK(on_close_pins));
    add_hk_menu_item(menu, "动态窗口贴图 (5 FPS)", NULL, G_CALLBACK(on_live_pin));
    add_hk_menu_item(menu, "新建白板贴图", NULL, G_CALLBACK(on_whiteboard));
    add_hk_menu_item(menu, "剪贴板文本生成二维码贴图", NULL, G_CALLBACK(on_qrgen));
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), gtk_separator_menu_item_new());
    add_hk_menu_item(menu, "长截图 (纵/横)", "Shift+Print", G_CALLBACK(on_long));
    add_hk_menu_item(menu, "录屏 GIF/MP4/WebP/APNG", g_app.cfg.hk_record, G_CALLBACK(on_rec));
    add_hk_menu_item(menu, "区域 OCR 识字", g_app.cfg.hk_ocr, G_CALLBACK(on_ocr));
    add_hk_menu_item(menu, "公式识别 (LaTeX/Typst)", NULL, G_CALLBACK(on_formula));
    add_hk_menu_item(menu, "表格识别 (Excel/MD)", NULL, G_CALLBACK(on_table));
    add_hk_menu_item(menu, "AI 截图翻译", g_app.cfg.hk_translate, G_CALLBACK(on_tr));
    add_hk_menu_item(menu, "AI 视觉副驾 (问截图)", NULL, G_CALLBACK(on_ask));
    add_hk_menu_item(menu, "区域变动监控 (Watch)", NULL, G_CALLBACK(on_watch));
    add_hk_menu_item(menu, "双贴图视觉对比 (Diff)", NULL, G_CALLBACK(on_diff_pins));
    add_hk_menu_item(menu, "取色器", NULL, G_CALLBACK(on_color));
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), gtk_separator_menu_item_new());
    add_hk_menu_item(menu, "历史与贴图管理器...", NULL, G_CALLBACK(on_gallery));
    GtkWidget *grp_root = gtk_menu_item_new_with_label("贴图分组与批操作");
    GtkWidget *grp_sub = gtk_menu_new();
    GtkWidget *gt1 = gtk_menu_item_new_with_label("全部转为缩略图");
    GtkWidget *gt2 = gtk_menu_item_new_with_label("展开全部缩略图");
    GtkWidget *gm1 = gtk_menu_item_new_with_label("横向合并全部可见贴图");
    GtkWidget *gm2 = gtk_menu_item_new_with_label("纵向合并全部可见贴图");
    g_signal_connect(gt1, "activate", G_CALLBACK(on_all_thumb), GINT_TO_POINTER(1));
    g_signal_connect(gt2, "activate", G_CALLBACK(on_all_thumb), GINT_TO_POINTER(0));
    g_signal_connect(gm1, "activate", G_CALLBACK(on_merge_pins), GINT_TO_POINTER(0));
    g_signal_connect(gm2, "activate", G_CALLBACK(on_merge_pins), GINT_TO_POINTER(1));
    gtk_menu_shell_append(GTK_MENU_SHELL(grp_sub), gt1);
    gtk_menu_shell_append(GTK_MENU_SHELL(grp_sub), gt2);
    gtk_menu_shell_append(GTK_MENU_SHELL(grp_sub), gm1);
    gtk_menu_shell_append(GTK_MENU_SHELL(grp_sub), gm2);
    gtk_menu_item_set_submenu(GTK_MENU_ITEM(grp_root), grp_sub);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), grp_root);

    GtkWidget *ws_root = gtk_menu_item_new_with_label("贴图工作区");
    GtkWidget *ws_sub = gtk_menu_new();
    GtkWidget *ws_sv = gtk_menu_item_new_with_label("保存当前布局为 default");
    g_signal_connect(ws_sv, "activate", G_CALLBACK(on_ws_save_def), NULL);
    gtk_menu_shell_append(GTK_MENU_SHELL(ws_sub), ws_sv);
    char ws_names[16][64]; int wsn = workspace_list_names(ws_names, 16);
    if (wsn > 0) gtk_menu_shell_append(GTK_MENU_SHELL(ws_sub), gtk_separator_menu_item_new());
    for (int i = 0; i < wsn; i++) {
        char lbl[96]; snprintf(lbl, sizeof(lbl), "恢复：%.63s", ws_names[i]);
        GtkWidget *wi = gtk_menu_item_new_with_label(lbl);
        g_signal_connect_data(wi, "activate", G_CALLBACK(on_ws_load_mi), g_strdup(ws_names[i]), free_ws_closure, 0);
        gtk_menu_shell_append(GTK_MENU_SHELL(ws_sub), wi);
    }
    gtk_menu_item_set_submenu(GTK_MENU_ITEM(ws_root), ws_sub);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), ws_root);
    add_hk_menu_item(menu, "显示/隐藏全部贴图", g_app.cfg.hk_toggle_pins, G_CALLBACK(on_toggle_pins));
    add_hk_menu_item(menu, "取消全部鼠标穿透", NULL, G_CALLBACK(on_unclick));

    GtkWidget *chk_hk = gtk_check_menu_item_new_with_label("启用全局快捷键");
    gtk_check_menu_item_set_active(GTK_CHECK_MENU_ITEM(chk_hk), g_app.cfg.hotkeys_enabled);
    g_signal_connect(chk_hk, "toggled", G_CALLBACK(on_hotkeys_toggled), NULL);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), chk_hk);

    GtkWidget *chk_ball = gtk_check_menu_item_new_with_label("桌面悬浮球");
    gtk_check_menu_item_set_active(GTK_CHECK_MENU_ITEM(chk_ball), g_app.cfg.show_float_ball);
    g_signal_connect(chk_ball, "toggled", G_CALLBACK(on_ball_toggled), NULL);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), chk_ball);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), gtk_separator_menu_item_new());

    GtkWidget *mode_root = gtk_menu_item_new_with_label("默认复制模式");
    GtkWidget *mode_sub = gtk_menu_new();
    GSList *grp = NULL;
    const char *mode_labels[3] = {
        "智能无损 [推荐：聊天防压缩 / 网页直贴]",
        "仅无损文件模式",
        "仅无损 PNG 图像"
    };
    for (int i = 0; i < 3; i++) {
        GtkWidget *ri = gtk_radio_menu_item_new_with_label(grp, mode_labels[i]);
        grp = gtk_radio_menu_item_get_group(GTK_RADIO_MENU_ITEM(ri));
        if ((int)g_app.cfg.copy_mode == i) gtk_check_menu_item_set_active(GTK_CHECK_MENU_ITEM(ri), TRUE);
        g_signal_connect(ri, "toggled", G_CALLBACK(on_copy_mode_toggled), GINT_TO_POINTER(i));
        gtk_menu_shell_append(GTK_MENU_SHELL(mode_sub), ri);
    }
    gtk_menu_item_set_submenu(GTK_MENU_ITEM(mode_root), mode_sub);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), mode_root);

    GtkWidget *hist_root = gtk_menu_item_new_with_label("截图历史");
    GtkWidget *hist_sub = gtk_menu_new();
    int show_n = g_app.history_count < 20 ? g_app.history_count : 20;
    if (show_n == 0) {
        GtkWidget *empty = gtk_menu_item_new_with_label("(暂无截图记录)");
        gtk_widget_set_sensitive(empty, FALSE);
        gtk_menu_shell_append(GTK_MENU_SHELL(hist_sub), empty);
    } else {
        for (int i = 0; i < show_n; i++) {
            HistoryItem *hi = &g_app.history[i];
            const char *base = strrchr(hi->path, '/'); base = base ? base + 1 : hi->path;
            char sz[32], lbl[256]; format_size_human(hi->size_bytes, sz, sizeof(sz));
            snprintf(lbl, sizeof(lbl), "%s (%d×%d, %s)", base, hi->w, hi->h, sz);
            GtkWidget *item = gtk_menu_item_new_with_label(lbl);
            GtkWidget *isub = gtk_menu_new();
            GtkWidget *a_pin = gtk_menu_item_new_with_label("贴图到屏幕");
            GtkWidget *a_copy = gtk_menu_item_new_with_label("复制原图");
            g_signal_connect(a_pin, "activate", G_CALLBACK(on_hist_pin), hi->path);
            g_signal_connect(a_copy, "activate", G_CALLBACK(on_hist_copy), hi->path);
            gtk_menu_shell_append(GTK_MENU_SHELL(isub), a_pin);
            gtk_menu_shell_append(GTK_MENU_SHELL(isub), a_copy);
            gtk_menu_item_set_submenu(GTK_MENU_ITEM(item), isub);
            gtk_menu_shell_append(GTK_MENU_SHELL(hist_sub), item);
        }
    }
    gtk_menu_item_set_submenu(GTK_MENU_ITEM(hist_root), hist_sub);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), hist_root);

    gtk_menu_shell_append(GTK_MENU_SHELL(menu), gtk_separator_menu_item_new());
    GtkWidget *mi_dir = gtk_menu_item_new_with_label("打开截图目录");
    GtkWidget *mi_prefs = gtk_menu_item_new_with_label("偏好设置...");
    GtkWidget *mi_quit = gtk_menu_item_new_with_label("退出 Sholuna");
    g_signal_connect(mi_dir, "activate", G_CALLBACK(on_open_dir), NULL);
    g_signal_connect(mi_prefs, "activate", G_CALLBACK(on_prefs), NULL);
    g_signal_connect(mi_quit, "activate", G_CALLBACK(on_quit), NULL);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), mi_dir);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), mi_prefs);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), gtk_separator_menu_item_new());
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), mi_quit);

    gtk_widget_show_all(menu);
}

typedef struct {
    GtkWidget *dlg, *e_dir, *c_fmt, *s_qual, *e_tpl, *c_theme, *c_mode, *s_png, *k_auto, *k_not, *k_ball, *s_delay;
    GtkWidget *k_2x, *k_mag, *k_beautify, *c_bpreset, *s_rad, *s_shd, *s_bpad, *e_wm, *k_trans;
    GtkWidget *k_thumb, *k_pocr, *k_pshd, *e_phex, *s_pwid;
    GtkWidget *c_rfmt, *c_rfps, *k_fx, *k_trim, *k_sysa, *k_mica, *k_cam, *k_mouse, *k_hw, *c_cd, *c_sysd, *c_micd, *s_siv;
    GtkWidget *e_url, *e_model, *e_key, *e_lang;
    GtkWidget *k_hk_en, *k_hk_fs, *e_hk[HK_COUNT];
    uint64_t pending_hidden_mask;
} PrefsUi;

typedef struct { GtkWidget *chks[32]; int ids[32]; int n; } ToolCustCtx;
static void tool_cust_reset_cb(GtkButton *b, gpointer d) {
    (void)b; ToolCustCtx *ctx = d;
    for (int i = 0; i < ctx->n; i++) gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(ctx->chks[i]), TRUE);
}
static void prefs_tools_cb(GtkButton *b, gpointer d) {
    (void)b; PrefsUi *ui = d;
    const OverlayToolOption *opts = NULL;
    int n = overlay_get_customizable_tools(&opts);
    if (n > 32) n = 32;
    GtkWidget *dwin = gtk_dialog_new_with_buttons(
        "自定义截图工具栏按钮", GTK_WINDOW(ui->dlg), GTK_DIALOG_MODAL,
        "取消", GTK_RESPONSE_CANCEL, "确定", GTK_RESPONSE_ACCEPT, NULL);
    theme_apply_dark_window(dwin);
    GtkWidget *okb = gtk_dialog_get_widget_for_response(GTK_DIALOG(dwin), GTK_RESPONSE_ACCEPT);
    if (okb) gtk_style_context_add_class(gtk_widget_get_style_context(okb), "sholuna-accent");
    GtkWidget *ca = gtk_dialog_get_content_area(GTK_DIALOG(dwin));
    gtk_container_set_border_width(GTK_CONTAINER(ca), 12);
    GtkWidget *g = gtk_grid_new();
    gtk_grid_set_row_spacing(GTK_GRID(g), 6);
    gtk_grid_set_column_spacing(GTK_GRID(g), 14);
    ToolCustCtx ctx = {0}; ctx.n = n;
    for (int i = 0; i < n; i++) {
        ctx.ids[i] = opts[i].bit_id;
        ctx.chks[i] = gtk_check_button_new_with_label(opts[i].label);
        bool vis = !(ui->pending_hidden_mask & (1ULL << (unsigned)opts[i].bit_id));
        gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(ctx.chks[i]), vis);
        gtk_grid_attach(GTK_GRID(g), ctx.chks[i], i % 4, i / 4, 1, 1);
    }
    gtk_box_pack_start(GTK_BOX(ca), g, TRUE, TRUE, 6);
    GtkWidget *br = gtk_button_new_with_label("全部显示");
    gtk_widget_set_halign(br, GTK_ALIGN_START);
    g_signal_connect(br, "clicked", G_CALLBACK(tool_cust_reset_cb), &ctx);
    gtk_box_pack_start(GTK_BOX(ca), br, FALSE, FALSE, 4);
    gtk_widget_show_all(dwin);
    if (gtk_dialog_run(GTK_DIALOG(dwin)) == GTK_RESPONSE_ACCEPT) {
        uint64_t mask = ui->pending_hidden_mask;
        for (int i = 0; i < n; i++) {
            uint64_t bit = 1ULL << (unsigned)ctx.ids[i];
            if (gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(ctx.chks[i]))) mask &= ~bit;
            else mask |= bit;
        }
        ui->pending_hidden_mask = mask;
    }
    gtk_widget_destroy(dwin);
}

static void prefs_actions_cb(GtkButton *b, gpointer d) {
    (void)b; PrefsUi *ui = d;
    actions_show_editor(GTK_WINDOW(ui->dlg));
}

static const char *HK_LABELS[HK_COUNT] = {
    "截图:", "延时截图:", "截屏并直接复制:", "贴图剪贴板:", "还原关闭贴图:",
    "关闭全部贴图:", "显示/隐藏贴图:", "区域 OCR:", "区域录屏:", "AI 截图翻译:"
};
static const char *HK_DEFAULTS[HK_COUNT] = {
    "Ctrl+1", "Alt+1", "Ctrl+Alt+1", "Ctrl+2", "Ctrl+3",
    "Alt+2", "Ctrl+Shift+2", "Ctrl+Alt+O", "Ctrl+Alt+G", "Ctrl+Alt+Q"
};

static char *cfg_hk_ptr(PixConfig *c, int i) {
    switch (i) {
        case HK_SNIP:        return c->hk_snip;
        case HK_DELAY:       return c->hk_delay;
        case HK_SNIP_COPY:   return c->hk_snip_copy;
        case HK_PIN:         return c->hk_pin;
        case HK_RESTORE_PIN: return c->hk_restore_pin;
        case HK_CLOSE_PINS:  return c->hk_close_pins;
        case HK_TOGGLE_PINS: return c->hk_toggle_pins;
        case HK_OCR:         return c->hk_ocr;
        case HK_RECORD:      return c->hk_record;
        case HK_TRANSLATE:   return c->hk_translate;
        default:             return c->hk_snip;
    }
}

static void prefs_reset_hks_cb(GtkButton *b, gpointer d) {
    (void)b; PrefsUi *ui = (PrefsUi *)d;
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(ui->k_hk_en), TRUE);
    for (int i = 0; i < HK_COUNT; i++) {
        gtk_entry_set_text(GTK_ENTRY(ui->e_hk[i]), HK_DEFAULTS[i]);
    }
}

static void prefs_browse_cb(GtkButton *b, gpointer d) {
    (void)b; PrefsUi *ui = (PrefsUi *)d;
    GtkWidget *fc = gtk_file_chooser_dialog_new(
        "选择截图保存目录", GTK_WINDOW(ui->dlg), GTK_FILE_CHOOSER_ACTION_SELECT_FOLDER,
        "取消", GTK_RESPONSE_CANCEL, "选择", GTK_RESPONSE_ACCEPT, NULL);
    gtk_file_chooser_set_current_folder(GTK_FILE_CHOOSER(fc), gtk_entry_get_text(GTK_ENTRY(ui->e_dir)));
    if (gtk_dialog_run(GTK_DIALOG(fc)) == GTK_RESPONSE_ACCEPT) {
        char *f = gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(fc));
        if (f) { gtk_entry_set_text(GTK_ENTRY(ui->e_dir), f); g_free(f); }
    }
    gtk_widget_destroy(fc);
}

static GtkWidget *make_page(const char *title) {
    GtkWidget *vb = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
    gtk_container_set_border_width(GTK_CONTAINER(vb), 18);
    GtkWidget *hdr = gtk_label_new(title);
    gtk_widget_set_halign(hdr, GTK_ALIGN_START);
    gtk_style_context_add_class(gtk_widget_get_style_context(hdr), "sholuna-section-title");
    gtk_box_pack_start(GTK_BOX(vb), hdr, FALSE, FALSE, 2);
    return vb;
}

static GtkWidget *add_row(GtkWidget *page, const char *lbl, GtkWidget *ctrl) {
    GtkWidget *hb = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
    GtkWidget *l = gtk_label_new(lbl);
    gtk_widget_set_halign(l, GTK_ALIGN_START);
    gtk_widget_set_size_request(l, 150, -1);
    gtk_box_pack_start(GTK_BOX(hb), l, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(hb), ctrl, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(page), hb, FALSE, FALSE, 0);
    return hb;
}

static GtkWidget *make_card(GtkWidget *parent, const char *subtitle) {
    GtkWidget *card = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_style_context_add_class(gtk_widget_get_style_context(card), "sholuna-card");
    if (subtitle && *subtitle) {
        GtkWidget *sl = gtk_label_new(subtitle);
        gtk_widget_set_halign(sl, GTK_ALIGN_START);
        gtk_style_context_add_class(gtk_widget_get_style_context(sl), "sholuna-card-title");
        gtk_box_pack_start(GTK_BOX(card), sl, FALSE, FALSE, 0);
    }
    gtk_box_pack_start(GTK_BOX(parent), card, FALSE, FALSE, 0);
    return card;
}

void tray_show_preferences(void) {
    PrefsUi ui = {0};
    GtkWidget *dlg = gtk_dialog_new_with_buttons(
        "Sholuna 5.2 偏好设置", NULL, GTK_DIALOG_MODAL,
        "取消", GTK_RESPONSE_CANCEL, "保存设置", GTK_RESPONSE_ACCEPT, NULL);
    gtk_window_set_default_size(GTK_WINDOW(dlg), 840, 620);
    theme_apply_dark_window(dlg);
    GtkWidget *save_btn = gtk_dialog_get_widget_for_response(GTK_DIALOG(dlg), GTK_RESPONSE_ACCEPT);
    if (save_btn) gtk_style_context_add_class(gtk_widget_get_style_context(save_btn), "sholuna-accent");
    ui.dlg = dlg;
    ui.pending_hidden_mask = g_app.cfg.hidden_tools_mask;

    GtkWidget *content = gtk_dialog_get_content_area(GTK_DIALOG(dlg));
    GtkWidget *hbox = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    GtkWidget *sidebar = gtk_stack_sidebar_new();
    GtkWidget *stack = gtk_stack_new();
    gtk_stack_set_transition_type(GTK_STACK(stack), GTK_STACK_TRANSITION_TYPE_SLIDE_UP_DOWN);
    gtk_stack_set_transition_duration(GTK_STACK(stack), 200);
    gtk_stack_sidebar_set_stack(GTK_STACK_SIDEBAR(sidebar), GTK_STACK(stack));
    gtk_widget_set_size_request(sidebar, 176, -1);
    gtk_box_pack_start(GTK_BOX(hbox), sidebar, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(hbox), stack, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(content), hbox, TRUE, TRUE, 0);

    /* Tab 1: 常规 */
    GtkWidget *p1 = make_page("常规与防压缩复制");
    GtkWidget *c1a = make_card(p1, "文件保存");
    GtkWidget *dbox = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    ui.e_dir = gtk_entry_new(); gtk_entry_set_text(GTK_ENTRY(ui.e_dir), g_app.cfg.save_dir);
    GtkWidget *btn_br = gtk_button_new_with_label("浏览...");
    g_signal_connect(btn_br, "clicked", G_CALLBACK(prefs_browse_cb), &ui);
    gtk_box_pack_start(GTK_BOX(dbox), ui.e_dir, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(dbox), btn_br, FALSE, FALSE, 0);
    add_row(c1a, "默认保存目录:", dbox);

    ui.c_fmt = gtk_combo_box_text_new();
    static const char *SFMTS[6] = {"png", "jpg", "webp", "avif", "bmp", "pdf"};
    int sfi = 0;
    for (int i = 0; i < 6; i++) {
        gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(ui.c_fmt), SFMTS[i]);
        if (strcasecmp(g_app.cfg.save_format, SFMTS[i]) == 0) sfi = i;
    }
    gtk_combo_box_set_active(GTK_COMBO_BOX(ui.c_fmt), sfi);
    add_row(c1a, "默认保存格式:", ui.c_fmt);

    ui.s_qual = gtk_spin_button_new_with_range(1, 100, 1);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(ui.s_qual), g_app.cfg.save_quality);
    add_row(c1a, "有损格式质量 (1-100):", ui.s_qual);

    ui.e_tpl = gtk_entry_new();
    gtk_entry_set_text(GTK_ENTRY(ui.e_tpl), g_app.cfg.filename_tpl);
    add_row(c1a, "命名模板 (%Y%m%d %W %h):", ui.e_tpl);

    ui.s_png = gtk_spin_button_new_with_range(0, 9, 1);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(ui.s_png), g_app.cfg.png_level);
    add_row(c1a, "PNG 无损压缩 (0-9):", ui.s_png);

    GtkWidget *c1b = make_card(p1, "剪贴板与外观");
    ui.c_theme = gtk_combo_box_text_new();
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(ui.c_theme), "浅色 · 月光琉璃 (推荐)");
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(ui.c_theme), "深色 · 暗夜磨砂");
    gtk_combo_box_set_active(GTK_COMBO_BOX(ui.c_theme), theme_is_dark() ? 1 : 0);
    add_row(c1b, "外观主题:", ui.c_theme);

    ui.c_mode = gtk_combo_box_text_new();
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(ui.c_mode), "智能无损 [推荐：聊天防压缩 / 网页直贴]");
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(ui.c_mode), "仅无损文件模式");
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(ui.c_mode), "仅无损 PNG 图像");
    gtk_combo_box_set_active(GTK_COMBO_BOX(ui.c_mode), (gint)g_app.cfg.copy_mode);
    add_row(c1b, "默认复制模式:", ui.c_mode);

    ui.s_delay = gtk_spin_button_new_with_range(1, 15, 1);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(ui.s_delay), g_app.cfg.delay_sec);
    add_row(c1b, "默认延时秒数:", ui.s_delay);

    ui.k_auto = gtk_check_button_new_with_label("截图后自动保存无损 PNG 文件");
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(ui.k_auto), g_app.cfg.auto_save);
    gtk_box_pack_start(GTK_BOX(c1b), ui.k_auto, FALSE, FALSE, 0);

    ui.k_not = gtk_check_button_new_with_label("显示桌面通知");
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(ui.k_not), g_app.cfg.show_notify);
    gtk_box_pack_start(GTK_BOX(c1b), ui.k_not, FALSE, FALSE, 0);

    ui.k_ball = gtk_check_button_new_with_label("显示桌面快捷悬浮球");
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(ui.k_ball), g_app.cfg.show_float_ball);
    gtk_box_pack_start(GTK_BOX(c1b), ui.k_ball, FALSE, FALSE, 0);
    gtk_stack_add_titled(GTK_STACK(stack), p1, "gen", "常规");

    /* Tab 2: 截图与美化 */
    GtkWidget *p2 = make_page("截图与圆角阴影美化");
    GtkWidget *c2a = make_card(p2, "捕获与工具栏");
    ui.k_2x = gtk_check_button_new_with_label("默认启用 2× 超清放大 (Lanczos-3 + 锐化, 192 DPI)");
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(ui.k_2x), g_app.cfg.upscale_2x);
    gtk_box_pack_start(GTK_BOX(c2a), ui.k_2x, FALSE, FALSE, 0);

    ui.k_mag = gtk_check_button_new_with_label("显示 13×13 像素放大镜与取色器");
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(ui.k_mag), g_app.cfg.show_magnifier);
    gtk_box_pack_start(GTK_BOX(c2a), ui.k_mag, FALSE, FALSE, 0);

    GtkWidget *btn_tc = gtk_button_new_with_label("自定义工具栏显示按钮...");
    gtk_widget_set_halign(btn_tc, GTK_ALIGN_START);
    g_signal_connect(btn_tc, "clicked", G_CALLBACK(prefs_tools_cb), &ui);
    gtk_box_pack_start(GTK_BOX(c2a), btn_tc, FALSE, FALSE, 2);

    GtkWidget *c2b = make_card(p2, "圆角阴影与套壳美化");
    ui.k_beautify = gtk_check_button_new_with_label("默认开启圆角阴影美化 (B 键可随时切换)");
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(ui.k_beautify), g_app.cfg.beautify_enabled);
    gtk_box_pack_start(GTK_BOX(c2b), ui.k_beautify, FALSE, FALSE, 0);

    ui.c_bpreset = gtk_combo_box_text_new();
    for (int i = 0; i < BEAUTIFY_PRESET_COUNT; i++)
        gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(ui.c_bpreset), beautify_preset_name(i));
    gtk_combo_box_set_active(GTK_COMBO_BOX(ui.c_bpreset), g_app.cfg.beautify_preset);
    add_row(c2b, "美化/套壳预设 (Shift+B):", ui.c_bpreset);

    ui.s_rad = gtk_spin_button_new_with_range(0, 48, 1);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(ui.s_rad), g_app.cfg.beautify_radius);
    add_row(c2b, "圆角半径 (px):", ui.s_rad);

    ui.s_shd = gtk_spin_button_new_with_range(0, 48, 1);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(ui.s_shd), g_app.cfg.beautify_shadow);
    add_row(c2b, "阴影模糊 (px):", ui.s_shd);

    ui.s_bpad = gtk_spin_button_new_with_range(0, 96, 2);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(ui.s_bpad), g_app.cfg.beautify_padding);
    add_row(c2b, "背景内边距 (px):", ui.s_bpad);

    ui.e_wm = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(ui.e_wm), "留空无水印，如 @Sholuna");
    gtk_entry_set_text(GTK_ENTRY(ui.e_wm), g_app.cfg.watermark_text);
    add_row(c2b, "水印文字:", ui.e_wm);

    ui.k_trans = gtk_check_button_new_with_label("透明预设下导出 RGBA 背景");
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(ui.k_trans), g_app.cfg.beautify_transparent);
    gtk_box_pack_start(GTK_BOX(c2b), ui.k_trans, FALSE, FALSE, 0);
    gtk_stack_add_titled(GTK_STACK(stack), p2, "cap", "截图与美化");

    /* Tab 3: 贴图 */
    GtkWidget *p3 = make_page("贴图与直接划词");
    GtkWidget *c3a = make_card(p3, "交互与后台 OCR");
    ui.k_pocr = gtk_check_button_new_with_label("贴图后自动后台 OCR (支持鼠标直接划词与 Ctrl+F 搜索)");
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(ui.k_pocr), g_app.cfg.pin_auto_ocr);
    gtk_box_pack_start(GTK_BOX(c3a), ui.k_pocr, FALSE, FALSE, 0);

    ui.k_pshd = gtk_check_button_new_with_label("贴图显示圆角柔和阴影");
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(ui.k_pshd), g_app.cfg.pin_shadow);
    gtk_box_pack_start(GTK_BOX(c3a), ui.k_pshd, FALSE, FALSE, 0);

    ui.k_thumb = gtk_check_button_new_with_label("双击贴图切换缩略图模式");
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(ui.k_thumb), g_app.cfg.pin_dblclick_thumb);
    gtk_box_pack_start(GTK_BOX(c3a), ui.k_thumb, FALSE, FALSE, 0);

    GtkWidget *c3b = make_card(p3, "高亮边框样式");
    ui.e_phex = gtk_entry_new(); gtk_entry_set_text(GTK_ENTRY(ui.e_phex), g_app.cfg.pin_border_hex);
    add_row(c3b, "贴图高亮边框色:", ui.e_phex);
    ui.s_pwid = gtk_spin_button_new_with_range(0, 6, 1);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(ui.s_pwid), g_app.cfg.pin_border_width);
    add_row(c3b, "贴图边框粗细 (px):", ui.s_pwid);

    GtkWidget *tip3 = gtk_label_new("提示：靠近屏幕边缘或其他贴图 8px 自动磁吸（按住 Alt 临时旁路）；Shift+拖动可拖出无损 PNG。");
    gtk_label_set_line_wrap(GTK_LABEL(tip3), TRUE);
    gtk_widget_set_halign(tip3, GTK_ALIGN_START);
    gtk_style_context_add_class(gtk_widget_get_style_context(tip3), "sholuna-dim");
    gtk_box_pack_start(GTK_BOX(p3), tip3, FALSE, FALSE, 4);
    gtk_stack_add_titled(GTK_STACK(stack), p3, "pin", "贴图");

    /* Tab 4: 长截图与录屏 (scrolled cleanly) */
    GtkWidget *p4_sc = gtk_scrolled_window_new(NULL, NULL);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(p4_sc), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    GtkWidget *p4 = make_page("长截图与录屏");
    gtk_container_add(GTK_CONTAINER(p4_sc), p4);

    GtkWidget *c4a = make_card(p4, "录屏格式与 VAAPI 硬件加速");
    ui.c_rfmt = gtk_combo_box_text_new();
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(ui.c_rfmt), "gif");
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(ui.c_rfmt), "mp4");
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(ui.c_rfmt), "mp4rgb");
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(ui.c_rfmt), "webp");
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(ui.c_rfmt), "apng");
    int af = 0;
    if (strcmp(g_app.cfg.rec_fmt, "mp4") == 0) af = 1;
    else if (strcmp(g_app.cfg.rec_fmt, "mp4rgb") == 0) af = 2;
    else if (strcmp(g_app.cfg.rec_fmt, "webp") == 0) af = 3;
    else if (strcmp(g_app.cfg.rec_fmt, "apng") == 0) af = 4;
    gtk_combo_box_set_active(GTK_COMBO_BOX(ui.c_rfmt), af);
    add_row(c4a, "默认录屏格式:", ui.c_rfmt);

    ui.c_rfps = gtk_combo_box_text_new();
    const char *fopts[] = {"15", "24", "30", "60"}; int afp = 1;
    for (int i = 0; i < 4; i++) {
        gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(ui.c_rfps), fopts[i]);
        if (g_app.cfg.rec_fps == atoi(fopts[i])) afp = i;
    }
    gtk_combo_box_set_active(GTK_COMBO_BOX(ui.c_rfps), afp);
    add_row(c4a, "默认录屏帧率:", ui.c_rfps);

    ui.c_cd = gtk_combo_box_text_new();
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(ui.c_cd), "无 (0s)");
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(ui.c_cd), "3 秒");
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(ui.c_cd), "5 秒");
    gtk_combo_box_set_active(GTK_COMBO_BOX(ui.c_cd),
                             g_app.cfg.rec_countdown == 3 ? 1 : (g_app.cfg.rec_countdown == 5 ? 2 : 0));
    add_row(c4a, "录屏前倒计时:", ui.c_cd);

    ui.k_hw = gtk_check_button_new_with_label("启用 VAAPI GPU 硬件加速编码 (H.264 MP4)");
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(ui.k_hw), g_app.cfg.rec_hw_accel);
    {
        char vdev[64] = "";
        if (recorder_probe_vaapi(vdev, sizeof(vdev))) {
            char tip[128]; snprintf(tip, sizeof(tip), "已探测到可用硬件编码器：%s", vdev);
            gtk_widget_set_tooltip_text(ui.k_hw, tip);
        } else {
            gtk_widget_set_tooltip_text(ui.k_hw, "未检测到可用 VAAPI 编码器，自动回退 libx264");
        }
    }
    gtk_box_pack_start(GTK_BOX(c4a), ui.k_hw, FALSE, FALSE, 0);

    ui.k_fx = gtk_check_button_new_with_label("录屏时显示键盘按键与鼠标点击波纹特效 (XInput2)");
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(ui.k_fx), g_app.cfg.rec_keymouse_fx);
    gtk_box_pack_start(GTK_BOX(c4a), ui.k_fx, FALSE, FALSE, 0);
    ui.k_mouse = gtk_check_button_new_with_label("录屏时录制鼠标指针");
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(ui.k_mouse), g_app.cfg.rec_draw_mouse);
    gtk_box_pack_start(GTK_BOX(c4a), ui.k_mouse, FALSE, FALSE, 0);
    ui.k_trim = gtk_check_button_new_with_label("录屏结束后弹出预览、裁剪与导出窗口");
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(ui.k_trim), g_app.cfg.rec_trim_preview);
    gtk_box_pack_start(GTK_BOX(c4a), ui.k_trim, FALSE, FALSE, 0);

    GtkWidget *c4b = make_card(p4, "音频与画中画");
    ui.k_sysa = gtk_check_button_new_with_label("默认录制系统音频 (PipeWire/PulseAudio Monitor)");
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(ui.k_sysa), g_app.cfg.rec_sys_audio);
    gtk_box_pack_start(GTK_BOX(c4b), ui.k_sysa, FALSE, FALSE, 0);
    ui.k_mica = gtk_check_button_new_with_label("默认录制麦克风音频");
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(ui.k_mica), g_app.cfg.rec_mic_audio);
    gtk_box_pack_start(GTK_BOX(c4b), ui.k_mica, FALSE, FALSE, 0);
    ui.k_cam = gtk_check_button_new_with_label("默认叠加摄像头画中画 (需 /dev/video*)");
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(ui.k_cam), g_app.cfg.rec_webcam);
    gtk_box_pack_start(GTK_BOX(c4b), ui.k_cam, FALSE, FALSE, 0);

    char sys_devs[16][192], mic_devs[16][192];
    int n_sys = recorder_list_audio_sources(true, sys_devs, 16);
    int n_mic = recorder_list_audio_sources(false, mic_devs, 16);
    ui.c_sysd = gtk_combo_box_text_new();
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(ui.c_sysd), "auto");
    int sel_s = 0;
    for (int i = 0; i < n_sys; i++) {
        gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(ui.c_sysd), sys_devs[i]);
        if (strcmp(g_app.cfg.rec_sys_dev, sys_devs[i]) == 0) sel_s = i + 1;
    }
    gtk_combo_box_set_active(GTK_COMBO_BOX(ui.c_sysd), sel_s);
    add_row(c4b, "系统音频源:", ui.c_sysd);

    ui.c_micd = gtk_combo_box_text_new();
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(ui.c_micd), "auto");
    int sel_m = 0;
    for (int i = 0; i < n_mic; i++) {
        gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(ui.c_micd), mic_devs[i]);
        if (strcmp(g_app.cfg.rec_mic_dev, mic_devs[i]) == 0) sel_m = i + 1;
    }
    gtk_combo_box_set_active(GTK_COMBO_BOX(ui.c_micd), sel_m);
    add_row(c4b, "麦克风源:", ui.c_micd);

    GtkWidget *c4c = make_card(p4, "长截图");
    ui.s_siv = gtk_spin_button_new_with_range(100, 2000, 20);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(ui.s_siv), g_app.cfg.scroll_interval_ms);
    add_row(c4c, "长截图滚动间隔 (ms):", ui.s_siv);
    gtk_stack_add_titled(GTK_STACK(stack), p4_sc, "rec", "长截图与录屏");

    /* Tab 5: OCR 与 AI 翻译 */
    GtkWidget *p5 = make_page("OCR 与 AI 视觉能力");
    GtkWidget *c5 = make_card(p5, "多模态视觉模型接口 (Ask AI / 翻译 / 公式 / 表格 / AI脱敏)");
    ui.e_url = gtk_entry_new(); gtk_entry_set_text(GTK_ENTRY(ui.e_url), g_app.cfg.ai_api_url);
    add_row(c5, "OpenAI 兼容接口:", ui.e_url);
    ui.e_model = gtk_entry_new(); gtk_entry_set_text(GTK_ENTRY(ui.e_model), g_app.cfg.ai_model);
    add_row(c5, "模型名称:", ui.e_model);
    ui.e_key = gtk_entry_new(); gtk_entry_set_visibility(GTK_ENTRY(ui.e_key), FALSE);
    gtk_entry_set_text(GTK_ENTRY(ui.e_key), g_app.cfg.ai_api_key);
    add_row(c5, "API Key (本地可留空):", ui.e_key);
    ui.e_lang = gtk_entry_new(); gtk_entry_set_text(GTK_ENTRY(ui.e_lang), g_app.cfg.ai_target_lang);
    add_row(c5, "目标翻译语言:", ui.e_lang);
    GtkWidget *tip5 = gtk_label_new("支持任意 OpenAI 兼容接口（如本地 Ollama / llama.cpp 或云端 API）。");
    gtk_label_set_line_wrap(GTK_LABEL(tip5), TRUE);
    gtk_widget_set_halign(tip5, GTK_ALIGN_START);
    gtk_style_context_add_class(gtk_widget_get_style_context(tip5), "sholuna-dim");
    gtk_box_pack_start(GTK_BOX(c5), tip5, FALSE, FALSE, 2);
    gtk_stack_add_titled(GTK_STACK(stack), p5, "ai", "OCR 与 AI 翻译");

    /* Tab 6: 快捷键 */
    GtkWidget *p6 = make_page("全局快捷键");
    GtkWidget *c6a = make_card(p6, "全局快捷键 (原生 X11 XGrabKey)");
    ui.k_hk_en = gtk_check_button_new_with_label("启用全局快捷键（留空表示不绑定）");
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(ui.k_hk_en), g_app.cfg.hotkeys_enabled);
    gtk_box_pack_start(GTK_BOX(c6a), ui.k_hk_en, FALSE, FALSE, 0);
    ui.k_hk_fs = gtk_check_button_new_with_label("全屏应用/游戏激活时自动禁用全局快捷键");
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(ui.k_hk_fs), g_app.cfg.hk_disable_fullscreen);
    gtk_box_pack_start(GTK_BOX(c6a), ui.k_hk_fs, FALSE, FALSE, 0);

    GtkWidget *grid = gtk_grid_new();
    gtk_grid_set_row_spacing(GTK_GRID(grid), 6);
    gtk_grid_set_column_spacing(GTK_GRID(grid), 8);
    for (int i = 0; i < HK_COUNT; i++) {
        GtkWidget *lbl = gtk_label_new(HK_LABELS[i]);
        gtk_widget_set_halign(lbl, GTK_ALIGN_START);
        ui.e_hk[i] = gtk_entry_new();
        gtk_entry_set_width_chars(GTK_ENTRY(ui.e_hk[i]), 15);
        gtk_entry_set_text(GTK_ENTRY(ui.e_hk[i]), cfg_hk_ptr(&g_app.cfg, i));
        bool ok = hotkey_is_grabbed((HotkeyAction)i);
        const char *spec = cfg_hk_ptr(&g_app.cfg, i);
        bool has_spec = (spec && *spec);
        GtkWidget *st = gtk_label_new(has_spec ? (ok ? "✓" : "⚠") : "—");
        gtk_style_context_add_class(gtk_widget_get_style_context(st),
                                    has_spec ? (ok ? "sholuna-ok" : "sholuna-warn") : "sholuna-dim");
        int col = (i >= 5) ? 3 : 0;
        int row = i % 5;
        gtk_grid_attach(GTK_GRID(grid), lbl, col, row, 1, 1);
        gtk_grid_attach(GTK_GRID(grid), ui.e_hk[i], col + 1, row, 1, 1);
        gtk_grid_attach(GTK_GRID(grid), st, col + 2, row, 1, 1);
    }
    gtk_box_pack_start(GTK_BOX(c6a), grid, FALSE, FALSE, 2);

    GtkWidget *btn_reset = gtk_button_new_with_label("恢复默认 (Ctrl+1/2/3)");
    gtk_widget_set_halign(btn_reset, GTK_ALIGN_START);
    g_signal_connect(btn_reset, "clicked", G_CALLBACK(prefs_reset_hks_cb), &ui);
    gtk_box_pack_start(GTK_BOX(c6a), btn_reset, FALSE, FALSE, 2);

    GtkWidget *c6b = make_card(p6, "常用内置快捷键速查");
    const char *keys_txt =
        "截图内：Shift+1 矩形/椭圆 · Shift+2 直线 · Shift+3 箭头 · Shift+4 序号 · Shift+5 画笔 · Shift+6 荧光\n"
        "Shift+7 马赛克/模糊 · Shift+8 文字 · Shift+9 橡皮 · Shift+0 聚光灯 · Shift+= 放大镜 · Space 隐工具栏\n"
        "Ctrl+K AI 副驾 · D 像素测距 · Ctrl+Q AI 翻译 · Shift+C OCR · L 长截图 · G 录屏 · Shift+A 自定义动作\n"
        "Ctrl+T 贴图 · Ctrl+Shift+S 快存(.slna) · Ctrl+Shift+Z 清空标注 · R 上次区域\n"
        "贴图内：Ctrl+F 搜字 · K 裁剪 · 1/2 旋转 · 3/4 翻转 · 5 灰度 · 6 反色 · 7/8 亮度 · 0 重置 · L 锁 · Ctrl+D 销毁";
    GtkWidget *kl = gtk_label_new(keys_txt);
    gtk_label_set_line_wrap(GTK_LABEL(kl), TRUE);
    gtk_widget_set_halign(kl, GTK_ALIGN_START);
    gtk_style_context_add_class(gtk_widget_get_style_context(kl), "sholuna-dim");
    gtk_box_pack_start(GTK_BOX(c6b), kl, FALSE, FALSE, 0);
    gtk_stack_add_titled(GTK_STACK(stack), p6, "keys", "快捷键");

    /* Tab 7: 自定义动作 */
    GtkWidget *p7 = make_page("自定义动作与脚本");
    GtkWidget *c7 = make_card(p7, "自动化扩展");
    GtkWidget *tip7 = gtk_label_new("配置右键菜单 / 浮层「更多」 / CLI (sholuna action <名称>) 触发的自定义 Shell 命令，支持 {file} {dir} {w} {h} 占位符。");
    gtk_label_set_line_wrap(GTK_LABEL(tip7), TRUE);
    gtk_widget_set_halign(tip7, GTK_ALIGN_START);
    gtk_box_pack_start(GTK_BOX(c7), tip7, FALSE, FALSE, 4);
    GtkWidget *btn_act = gtk_button_new_with_label("打开自定义动作编辑器...");
    gtk_style_context_add_class(gtk_widget_get_style_context(btn_act), "sholuna-accent");
    gtk_widget_set_halign(btn_act, GTK_ALIGN_START);
    g_signal_connect(btn_act, "clicked", G_CALLBACK(prefs_actions_cb), &ui);
    gtk_box_pack_start(GTK_BOX(c7), btn_act, FALSE, FALSE, 4);
    gtk_stack_add_titled(GTK_STACK(stack), p7, "acts", "自定义动作");

    gtk_widget_show_all(dlg);
    if (gtk_dialog_run(GTK_DIALOG(dlg)) == GTK_RESPONSE_ACCEPT) {
        const char *nd = gtk_entry_get_text(GTK_ENTRY(ui.e_dir));
        if (nd && *nd) snprintf(g_app.cfg.save_dir, sizeof(g_app.cfg.save_dir), "%s", nd);
        gchar *sf = gtk_combo_box_text_get_active_text(GTK_COMBO_BOX_TEXT(ui.c_fmt));
        if (sf) { snprintf(g_app.cfg.save_format, sizeof(g_app.cfg.save_format), "%s", sf); g_free(sf); }
        g_app.cfg.save_quality = gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(ui.s_qual));
        snprintf(g_app.cfg.filename_tpl, sizeof(g_app.cfg.filename_tpl), "%s", gtk_entry_get_text(GTK_ENTRY(ui.e_tpl)));
        snprintf(g_app.cfg.ui_theme, sizeof(g_app.cfg.ui_theme), "%s",
                 gtk_combo_box_get_active(GTK_COMBO_BOX(ui.c_theme)) == 1 ? "dark" : "light");
        g_app.cfg.copy_mode = (CopyMode)gtk_combo_box_get_active(GTK_COMBO_BOX(ui.c_mode));
        g_app.cfg.png_level = gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(ui.s_png));
        g_app.cfg.delay_sec = gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(ui.s_delay));
        g_app.cfg.auto_save = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(ui.k_auto));
        g_app.cfg.show_notify = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(ui.k_not));
        g_app.cfg.show_float_ball = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(ui.k_ball));
        g_app.cfg.upscale_2x = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(ui.k_2x));
        g_app.cfg.show_magnifier = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(ui.k_mag));
        g_app.cfg.beautify_enabled = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(ui.k_beautify));
        g_app.cfg.beautify_preset = gtk_combo_box_get_active(GTK_COMBO_BOX(ui.c_bpreset));
        g_app.cfg.beautify_radius = gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(ui.s_rad));
        g_app.cfg.beautify_shadow = gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(ui.s_shd));
        g_app.cfg.beautify_padding = gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(ui.s_bpad));
        snprintf(g_app.cfg.watermark_text, sizeof(g_app.cfg.watermark_text), "%s", gtk_entry_get_text(GTK_ENTRY(ui.e_wm)));
        g_app.cfg.beautify_transparent = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(ui.k_trans));
        g_app.cfg.hidden_tools_mask = ui.pending_hidden_mask;
        g_app.cfg.pin_auto_ocr = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(ui.k_pocr));
        g_app.cfg.pin_shadow = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(ui.k_pshd));
        g_app.cfg.pin_dblclick_thumb = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(ui.k_thumb));
        snprintf(g_app.cfg.pin_border_hex, sizeof(g_app.cfg.pin_border_hex), "%s", gtk_entry_get_text(GTK_ENTRY(ui.e_phex)));
        g_app.cfg.pin_border_width = gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(ui.s_pwid));
        gchar *rf = gtk_combo_box_text_get_active_text(GTK_COMBO_BOX_TEXT(ui.c_rfmt));
        if (rf) { snprintf(g_app.cfg.rec_fmt, sizeof(g_app.cfg.rec_fmt), "%s", rf); g_free(rf); }
        gchar *fp = gtk_combo_box_text_get_active_text(GTK_COMBO_BOX_TEXT(ui.c_rfps));
        if (fp) { g_app.cfg.rec_fps = atoi(fp); g_free(fp); }
        g_app.cfg.rec_keymouse_fx = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(ui.k_fx));
        g_app.cfg.rec_trim_preview = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(ui.k_trim));
        g_app.cfg.rec_sys_audio = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(ui.k_sysa));
        g_app.cfg.rec_mic_audio = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(ui.k_mica));
        g_app.cfg.rec_webcam = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(ui.k_cam));
        g_app.cfg.rec_draw_mouse = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(ui.k_mouse));
        g_app.cfg.rec_hw_accel = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(ui.k_hw));
        int cdi = gtk_combo_box_get_active(GTK_COMBO_BOX(ui.c_cd));
        g_app.cfg.rec_countdown = (cdi == 1) ? 3 : ((cdi == 2) ? 5 : 0);
        gchar *sd = gtk_combo_box_text_get_active_text(GTK_COMBO_BOX_TEXT(ui.c_sysd));
        if (sd) { snprintf(g_app.cfg.rec_sys_dev, sizeof(g_app.cfg.rec_sys_dev), "%s", sd); g_free(sd); }
        gchar *md = gtk_combo_box_text_get_active_text(GTK_COMBO_BOX_TEXT(ui.c_micd));
        if (md) { snprintf(g_app.cfg.rec_mic_dev, sizeof(g_app.cfg.rec_mic_dev), "%s", md); g_free(md); }
        g_app.cfg.scroll_interval_ms = gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(ui.s_siv));
        snprintf(g_app.cfg.ai_api_url, sizeof(g_app.cfg.ai_api_url), "%s", gtk_entry_get_text(GTK_ENTRY(ui.e_url)));
        snprintf(g_app.cfg.ai_model, sizeof(g_app.cfg.ai_model), "%s", gtk_entry_get_text(GTK_ENTRY(ui.e_model)));
        snprintf(g_app.cfg.ai_api_key, sizeof(g_app.cfg.ai_api_key), "%s", gtk_entry_get_text(GTK_ENTRY(ui.e_key)));
        snprintf(g_app.cfg.ai_target_lang, sizeof(g_app.cfg.ai_target_lang), "%s", gtk_entry_get_text(GTK_ENTRY(ui.e_lang)));
        g_app.cfg.hotkeys_enabled = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(ui.k_hk_en));
        g_app.cfg.hk_disable_fullscreen = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(ui.k_hk_fs));
        for (int i = 0; i < HK_COUNT; i++) {
            snprintf(cfg_hk_ptr(&g_app.cfg, i), 64, "%s", gtk_entry_get_text(GTK_ENTRY(ui.e_hk[i])));
        }

        config_ensure_dirs(&g_app.cfg);
        config_save(&g_app.cfg);
        theme_reload();
        hotkey_reload();
        float_ball_set_visible(g_app.cfg.show_float_ball);
        history_scan_existing();
        tray_rebuild_menu();
        sholuna_notify("Sholuna 5.2", "偏好设置、外观主题与快捷键已保存");
    }
    gtk_widget_destroy(dlg);
}

void tray_init(void) {
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wdeprecated-declarations"
    g_ind = app_indicator_new("sholuna", "sholuna", APP_INDICATOR_CATEGORY_APPLICATION_STATUS);
#pragma GCC diagnostic pop
    app_indicator_set_status(g_ind, APP_INDICATOR_STATUS_ACTIVE);
    app_indicator_set_title(g_ind, "Sholuna 5.2 高清无损截图贴图");
    g_menu = gtk_menu_new();
    g_object_ref_sink(g_menu);
    app_indicator_set_menu(g_ind, GTK_MENU(g_menu));
    tray_rebuild_menu();
}

void tray_cleanup(void) {
    if (g_ind) { g_object_unref(g_ind); g_ind = NULL; }
    if (g_menu) { g_object_unref(g_menu); g_menu = NULL; }
}
