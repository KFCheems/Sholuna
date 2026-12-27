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
static void on_color(GtkMenuItem *m, gpointer d) { (void)m;(void)d; overlay_start(OVERLAY_COLOR); }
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
static void on_hist_copy_file(GtkMenuItem *m, gpointer d) {
    (void)m;
    if (clipboard_copy_file((const char *)d)) sholuna_notify("Sholuna 防压缩复制", "已复制历史原图文件 — 微信/QQ 粘贴不糊");
}
static void on_hist_copy_img(GtkMenuItem *m, gpointer d) {
    (void)m; cairo_surface_t *s = png_load_file((const char *)d);
    if (s) { clipboard_copy_image(s, g_app.cfg.png_level, 96); cairo_surface_destroy(s); sholuna_notify("Sholuna 无损复制", "已复制历史无损 PNG 图像"); }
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
    if (!g_ind) return;
    GtkWidget *menu = gtk_menu_new();
    add_hk_menu_item(menu, "截图", g_app.cfg.hk_snip, G_CALLBACK(on_snip));
    add_hk_menu_item(menu, "截屏并直接复制", g_app.cfg.hk_snip_copy, G_CALLBACK(on_snip_copy));
    add_hk_menu_item(menu, "延时截图 (3秒)", g_app.cfg.hk_delay, G_CALLBACK(on_delay3));
    add_hk_menu_item(menu, "延时截图 (5秒)", NULL, G_CALLBACK(on_delay5));
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), gtk_separator_menu_item_new());
    add_hk_menu_item(menu, "贴图剪贴板", g_app.cfg.hk_pin, G_CALLBACK(on_pin_cb));
    add_hk_menu_item(menu, "还原上次关闭贴图", g_app.cfg.hk_restore_pin, G_CALLBACK(on_restore_pin));
    add_hk_menu_item(menu, "关闭全部贴图", g_app.cfg.hk_close_pins, G_CALLBACK(on_close_pins));
    add_hk_menu_item(menu, "动态窗口贴图 (5 FPS)", NULL, G_CALLBACK(on_live_pin));
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), gtk_separator_menu_item_new());
    add_hk_menu_item(menu, "长截图", "Shift+Print", G_CALLBACK(on_long));
    add_hk_menu_item(menu, "录屏 GIF/MP4", g_app.cfg.hk_record, G_CALLBACK(on_rec));
    add_hk_menu_item(menu, "区域 OCR 识字", g_app.cfg.hk_ocr, G_CALLBACK(on_ocr));
    add_hk_menu_item(menu, "AI 截图翻译", g_app.cfg.hk_translate, G_CALLBACK(on_tr));
    add_hk_menu_item(menu, "取色器", NULL, G_CALLBACK(on_color));
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), gtk_separator_menu_item_new());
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
        "无损文件模式 [微信/QQ防压缩]",
        "无损 PNG 图像",
        "双模式 (文件 + PNG)"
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
            GtkWidget *a_file = gtk_menu_item_new_with_label("防压缩复制文件 (微信/QQ)");
            GtkWidget *a_img = gtk_menu_item_new_with_label("复制无损 PNG 图像");
            g_signal_connect(a_pin, "activate", G_CALLBACK(on_hist_pin), hi->path);
            g_signal_connect(a_file, "activate", G_CALLBACK(on_hist_copy_file), hi->path);
            g_signal_connect(a_img, "activate", G_CALLBACK(on_hist_copy_img), hi->path);
            gtk_menu_shell_append(GTK_MENU_SHELL(isub), a_pin);
            gtk_menu_shell_append(GTK_MENU_SHELL(isub), a_file);
            gtk_menu_shell_append(GTK_MENU_SHELL(isub), a_img);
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
    app_indicator_set_menu(g_ind, GTK_MENU(menu));
    if (g_menu) gtk_widget_destroy(g_menu);
    g_menu = menu;
}

typedef struct {
    GtkWidget *dlg, *e_dir, *c_mode, *s_png, *k_auto, *k_not, *k_ball, *s_delay;
    GtkWidget *k_2x, *k_mag, *k_beautify, *s_rad, *s_shd, *k_trans;
    GtkWidget *k_thumb, *k_pocr, *k_pshd;
    GtkWidget *c_rfmt, *c_rfps, *k_fx, *k_trim, *s_siv;
    GtkWidget *e_url, *e_model, *e_key, *e_lang;
    GtkWidget *k_hk_en, *e_hk[HK_COUNT];
} PrefsUi;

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

void tray_show_preferences(void) {
    PrefsUi ui = {0};
    GtkWidget *dlg = gtk_dialog_new_with_buttons(
        "Sholuna 2.1 偏好设置", NULL, GTK_DIALOG_MODAL,
        "取消", GTK_RESPONSE_CANCEL, "保存设置", GTK_RESPONSE_ACCEPT, NULL);
    gtk_window_set_default_size(GTK_WINDOW(dlg), 700, 500);
    gtk_style_context_add_class(gtk_widget_get_style_context(dlg), "sholuna-dark");
    ui.dlg = dlg;

    GtkWidget *content = gtk_dialog_get_content_area(GTK_DIALOG(dlg));
    GtkWidget *hbox = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    GtkWidget *sidebar = gtk_stack_sidebar_new();
    GtkWidget *stack = gtk_stack_new();
    gtk_stack_set_transition_type(GTK_STACK(stack), GTK_STACK_TRANSITION_TYPE_CROSSFADE);
    gtk_stack_sidebar_set_stack(GTK_STACK_SIDEBAR(sidebar), GTK_STACK(stack));
    gtk_widget_set_size_request(sidebar, 156, -1);
    gtk_box_pack_start(GTK_BOX(hbox), sidebar, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(hbox), stack, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(content), hbox, TRUE, TRUE, 0);

    /* Tab 1: 常规 */
    GtkWidget *p1 = make_page("常规与防压缩复制");
    GtkWidget *dbox = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
    ui.e_dir = gtk_entry_new(); gtk_entry_set_text(GTK_ENTRY(ui.e_dir), g_app.cfg.save_dir);
    GtkWidget *btn_br = gtk_button_new_with_label("浏览");
    g_signal_connect(btn_br, "clicked", G_CALLBACK(prefs_browse_cb), &ui);
    gtk_box_pack_start(GTK_BOX(dbox), ui.e_dir, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(dbox), btn_br, FALSE, FALSE, 0);
    add_row(p1, "默认保存目录:", dbox);

    ui.c_mode = gtk_combo_box_text_new();
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(ui.c_mode), "无损文件模式 [微信/QQ防压缩]");
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(ui.c_mode), "无损 PNG 图像");
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(ui.c_mode), "双模式 (文件 + PNG)");
    gtk_combo_box_set_active(GTK_COMBO_BOX(ui.c_mode), (gint)g_app.cfg.copy_mode);
    add_row(p1, "默认复制模式:", ui.c_mode);

    ui.s_png = gtk_spin_button_new_with_range(0, 9, 1);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(ui.s_png), g_app.cfg.png_level);
    add_row(p1, "PNG 无损压缩 (0-9):", ui.s_png);

    ui.s_delay = gtk_spin_button_new_with_range(1, 15, 1);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(ui.s_delay), g_app.cfg.delay_sec);
    add_row(p1, "默认延时秒数:", ui.s_delay);

    ui.k_auto = gtk_check_button_new_with_label("截图后自动保存无损 PNG 文件");
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(ui.k_auto), g_app.cfg.auto_save);
    gtk_box_pack_start(GTK_BOX(p1), ui.k_auto, FALSE, FALSE, 0);

    ui.k_not = gtk_check_button_new_with_label("显示桌面通知");
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(ui.k_not), g_app.cfg.show_notify);
    gtk_box_pack_start(GTK_BOX(p1), ui.k_not, FALSE, FALSE, 0);

    ui.k_ball = gtk_check_button_new_with_label("显示桌面快捷悬浮球");
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(ui.k_ball), g_app.cfg.show_float_ball);
    gtk_box_pack_start(GTK_BOX(p1), ui.k_ball, FALSE, FALSE, 0);
    gtk_stack_add_titled(GTK_STACK(stack), p1, "gen", "常规");

    /* Tab 2: 截图与美化 */
    GtkWidget *p2 = make_page("截图与圆角阴影美化");
    ui.k_2x = gtk_check_button_new_with_label("默认启用 2× 超清放大 (Lanczos-3 + 锐化, 192 DPI)");
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(ui.k_2x), g_app.cfg.upscale_2x);
    gtk_box_pack_start(GTK_BOX(p2), ui.k_2x, FALSE, FALSE, 0);

    ui.k_mag = gtk_check_button_new_with_label("显示 11×11 像素放大镜与取色器");
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(ui.k_mag), g_app.cfg.show_magnifier);
    gtk_box_pack_start(GTK_BOX(p2), ui.k_mag, FALSE, FALSE, 0);

    ui.k_beautify = gtk_check_button_new_with_label("默认开启圆角阴影美化 (B 键可随时切换)");
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(ui.k_beautify), g_app.cfg.beautify_enabled);
    gtk_box_pack_start(GTK_BOX(p2), ui.k_beautify, FALSE, FALSE, 0);

    ui.s_rad = gtk_spin_button_new_with_range(0, 48, 1);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(ui.s_rad), g_app.cfg.beautify_radius);
    add_row(p2, "圆角半径 (px):", ui.s_rad);

    ui.s_shd = gtk_spin_button_new_with_range(0, 48, 1);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(ui.s_shd), g_app.cfg.beautify_shadow);
    add_row(p2, "阴影模糊 (px):", ui.s_shd);

    ui.k_trans = gtk_check_button_new_with_label("美化导出使用透明 RGBA 背景 (关闭则使用渐变衬底)");
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(ui.k_trans), g_app.cfg.beautify_transparent);
    gtk_box_pack_start(GTK_BOX(p2), ui.k_trans, FALSE, FALSE, 0);
    gtk_stack_add_titled(GTK_STACK(stack), p2, "cap", "截图与美化");

    /* Tab 3: 贴图 */
    GtkWidget *p3 = make_page("贴图与直接划词");
    ui.k_pocr = gtk_check_button_new_with_label("贴图后自动后台 OCR (支持鼠标直接划词复制文字)");
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(ui.k_pocr), g_app.cfg.pin_auto_ocr);
    gtk_box_pack_start(GTK_BOX(p3), ui.k_pocr, FALSE, FALSE, 0);

    ui.k_pshd = gtk_check_button_new_with_label("贴图显示圆角柔和阴影");
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(ui.k_pshd), g_app.cfg.pin_shadow);
    gtk_box_pack_start(GTK_BOX(p3), ui.k_pshd, FALSE, FALSE, 0);

    ui.k_thumb = gtk_check_button_new_with_label("双击贴图切换缩略图模式");
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(ui.k_thumb), g_app.cfg.pin_dblclick_thumb);
    gtk_box_pack_start(GTK_BOX(p3), ui.k_thumb, FALSE, FALSE, 0);

    GtkWidget *tip3 = gtk_label_new("提示：按住 Alt 拖动可强制移动贴图窗口；Shift+拖动可拖出无损 PNG 文件到微信/QQ。");
    gtk_label_set_line_wrap(GTK_LABEL(tip3), TRUE);
    gtk_widget_set_halign(tip3, GTK_ALIGN_START);
    gtk_style_context_add_class(gtk_widget_get_style_context(tip3), "sholuna-dim");
    gtk_box_pack_start(GTK_BOX(p3), tip3, FALSE, FALSE, 6);
    gtk_stack_add_titled(GTK_STACK(stack), p3, "pin", "贴图");

    /* Tab 4: 长截图与录屏 */
    GtkWidget *p4 = make_page("长截图与录屏");
    ui.c_rfmt = gtk_combo_box_text_new();
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(ui.c_rfmt), "gif");
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(ui.c_rfmt), "mp4");
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(ui.c_rfmt), "mp4rgb");
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(ui.c_rfmt), "webp");
    int af = 0;
    if (strcmp(g_app.cfg.rec_fmt, "mp4") == 0) af = 1;
    else if (strcmp(g_app.cfg.rec_fmt, "mp4rgb") == 0) af = 2;
    else if (strcmp(g_app.cfg.rec_fmt, "webp") == 0) af = 3;
    gtk_combo_box_set_active(GTK_COMBO_BOX(ui.c_rfmt), af);
    add_row(p4, "默认录屏格式:", ui.c_rfmt);

    ui.c_rfps = gtk_combo_box_text_new();
    const char *fopts[] = {"15", "24", "30", "60"}; int afp = 1;
    for (int i = 0; i < 4; i++) {
        gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(ui.c_rfps), fopts[i]);
        if (g_app.cfg.rec_fps == atoi(fopts[i])) afp = i;
    }
    gtk_combo_box_set_active(GTK_COMBO_BOX(ui.c_rfps), afp);
    add_row(p4, "默认录屏帧率:", ui.c_rfps);

    ui.k_fx = gtk_check_button_new_with_label("录屏时显示键盘按键与鼠标点击波纹特效 (XInput2)");
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(ui.k_fx), g_app.cfg.rec_keymouse_fx);
    gtk_box_pack_start(GTK_BOX(p4), ui.k_fx, FALSE, FALSE, 0);

    ui.k_trim = gtk_check_button_new_with_label("录屏结束后弹出预览与头尾剪裁窗口");
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(ui.k_trim), g_app.cfg.rec_trim_preview);
    gtk_box_pack_start(GTK_BOX(p4), ui.k_trim, FALSE, FALSE, 0);

    ui.s_siv = gtk_spin_button_new_with_range(100, 2000, 20);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(ui.s_siv), g_app.cfg.scroll_interval_ms);
    add_row(p4, "长截图滚动间隔 (ms):", ui.s_siv);
    gtk_stack_add_titled(GTK_STACK(stack), p4, "rec", "长截图与录屏");

    /* Tab 5: OCR 与 AI 翻译 */
    GtkWidget *p5 = make_page("OCR 与 AI 截图翻译");
    ui.e_url = gtk_entry_new(); gtk_entry_set_text(GTK_ENTRY(ui.e_url), g_app.cfg.ai_api_url);
    add_row(p5, "OpenAI 兼容接口:", ui.e_url);
    ui.e_model = gtk_entry_new(); gtk_entry_set_text(GTK_ENTRY(ui.e_model), g_app.cfg.ai_model);
    add_row(p5, "模型名称:", ui.e_model);
    ui.e_key = gtk_entry_new(); gtk_entry_set_visibility(GTK_ENTRY(ui.e_key), FALSE);
    gtk_entry_set_text(GTK_ENTRY(ui.e_key), g_app.cfg.ai_api_key);
    add_row(p5, "API Key (本地可留空):", ui.e_key);
    ui.e_lang = gtk_entry_new(); gtk_entry_set_text(GTK_ENTRY(ui.e_lang), g_app.cfg.ai_target_lang);
    add_row(p5, "目标翻译语言:", ui.e_lang);
    GtkWidget *tip5 = gtk_label_new("支持任意 OpenAI 兼容接口（如本地 Ollama / llama.cpp 或云端 API）。");
    gtk_label_set_line_wrap(GTK_LABEL(tip5), TRUE);
    gtk_widget_set_halign(tip5, GTK_ALIGN_START);
    gtk_style_context_add_class(gtk_widget_get_style_context(tip5), "sholuna-dim");
    gtk_box_pack_start(GTK_BOX(p5), tip5, FALSE, FALSE, 6);
    gtk_stack_add_titled(GTK_STACK(stack), p5, "ai", "OCR 与 AI 翻译");

    /* Tab 6: 快捷键 */
    GtkWidget *p6 = make_page("全局快捷键 (原生 X11 XGrabKey)");
    ui.k_hk_en = gtk_check_button_new_with_label("启用全局快捷键（留空表示不绑定）");
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(ui.k_hk_en), g_app.cfg.hotkeys_enabled);
    gtk_box_pack_start(GTK_BOX(p6), ui.k_hk_en, FALSE, FALSE, 0);

    GtkWidget *grid = gtk_grid_new();
    gtk_grid_set_row_spacing(GTK_GRID(grid), 4);
    gtk_grid_set_column_spacing(GTK_GRID(grid), 8);
    for (int i = 0; i < HK_COUNT; i++) {
        GtkWidget *lbl = gtk_label_new(HK_LABELS[i]);
        gtk_widget_set_halign(lbl, GTK_ALIGN_START);
        ui.e_hk[i] = gtk_entry_new();
        gtk_entry_set_width_chars(GTK_ENTRY(ui.e_hk[i]), 16);
        gtk_entry_set_text(GTK_ENTRY(ui.e_hk[i]), cfg_hk_ptr(&g_app.cfg, i));
        bool ok = hotkey_is_grabbed((HotkeyAction)i);
        const char *spec = cfg_hk_ptr(&g_app.cfg, i);
        GtkWidget *st = gtk_label_new((spec && *spec) ? (ok ? "✓" : "⚠") : "—");
        int col = (i >= 5) ? 3 : 0;
        int row = i % 5;
        gtk_grid_attach(GTK_GRID(grid), lbl, col, row, 1, 1);
        gtk_grid_attach(GTK_GRID(grid), ui.e_hk[i], col + 1, row, 1, 1);
        gtk_grid_attach(GTK_GRID(grid), st, col + 2, row, 1, 1);
    }
    gtk_box_pack_start(GTK_BOX(p6), grid, FALSE, FALSE, 2);

    GtkWidget *btn_reset = gtk_button_new_with_label("恢复默认 (Ctrl+1/2/3)");
    gtk_widget_set_halign(btn_reset, GTK_ALIGN_START);
    g_signal_connect(btn_reset, "clicked", G_CALLBACK(prefs_reset_hks_cb), &ui);
    gtk_box_pack_start(GTK_BOX(p6), btn_reset, FALSE, FALSE, 2);

    const char *keys_txt =
        "截图内：Shift+1 矩形/椭圆  Shift+2 直线  Shift+3 箭头  Shift+4 序号  Shift+5 画笔  Shift+6 荧光\n"
        "Shift+7 马赛克/模糊  Shift+8 文字  Shift+9 橡皮  Shift+0 聚光灯  Shift+= 放大镜  Space 隐藏工具栏\n"
        "L 长截图  G 录屏  Shift+C OCR  Ctrl+T 贴图  Ctrl+Shift+S 快存  Ctrl+Shift+Z 清空标注  R 上次区域\n"
        "贴图内：1/2 旋转  3/4 翻转  5 灰度  6 反色  7/8 亮度  0 重置  R 缩略图  L 锁定  H 隐标注  Y 阴影  V 隐其他  Tab 切换  Ctrl+D 销毁";
    GtkWidget *kl = gtk_label_new(keys_txt);
    gtk_label_set_line_wrap(GTK_LABEL(kl), TRUE);
    gtk_widget_set_halign(kl, GTK_ALIGN_START);
    gtk_style_context_add_class(gtk_widget_get_style_context(kl), "sholuna-dim");
    gtk_box_pack_start(GTK_BOX(p6), kl, FALSE, FALSE, 4);
    gtk_stack_add_titled(GTK_STACK(stack), p6, "keys", "快捷键");

    gtk_widget_show_all(dlg);
    if (gtk_dialog_run(GTK_DIALOG(dlg)) == GTK_RESPONSE_ACCEPT) {
        const char *nd = gtk_entry_get_text(GTK_ENTRY(ui.e_dir));
        if (nd && *nd) snprintf(g_app.cfg.save_dir, sizeof(g_app.cfg.save_dir), "%s", nd);
        g_app.cfg.copy_mode = (CopyMode)gtk_combo_box_get_active(GTK_COMBO_BOX(ui.c_mode));
        g_app.cfg.png_level = gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(ui.s_png));
        g_app.cfg.delay_sec = gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(ui.s_delay));
        g_app.cfg.auto_save = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(ui.k_auto));
        g_app.cfg.show_notify = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(ui.k_not));
        g_app.cfg.show_float_ball = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(ui.k_ball));
        g_app.cfg.upscale_2x = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(ui.k_2x));
        g_app.cfg.show_magnifier = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(ui.k_mag));
        g_app.cfg.beautify_enabled = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(ui.k_beautify));
        g_app.cfg.beautify_radius = gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(ui.s_rad));
        g_app.cfg.beautify_shadow = gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(ui.s_shd));
        g_app.cfg.beautify_transparent = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(ui.k_trans));
        g_app.cfg.pin_auto_ocr = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(ui.k_pocr));
        g_app.cfg.pin_shadow = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(ui.k_pshd));
        g_app.cfg.pin_dblclick_thumb = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(ui.k_thumb));
        gchar *rf = gtk_combo_box_text_get_active_text(GTK_COMBO_BOX_TEXT(ui.c_rfmt));
        if (rf) { snprintf(g_app.cfg.rec_fmt, sizeof(g_app.cfg.rec_fmt), "%s", rf); g_free(rf); }
        gchar *fp = gtk_combo_box_text_get_active_text(GTK_COMBO_BOX_TEXT(ui.c_rfps));
        if (fp) { g_app.cfg.rec_fps = atoi(fp); g_free(fp); }
        g_app.cfg.rec_keymouse_fx = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(ui.k_fx));
        g_app.cfg.rec_trim_preview = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(ui.k_trim));
        g_app.cfg.scroll_interval_ms = gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(ui.s_siv));
        snprintf(g_app.cfg.ai_api_url, sizeof(g_app.cfg.ai_api_url), "%s", gtk_entry_get_text(GTK_ENTRY(ui.e_url)));
        snprintf(g_app.cfg.ai_model, sizeof(g_app.cfg.ai_model), "%s", gtk_entry_get_text(GTK_ENTRY(ui.e_model)));
        snprintf(g_app.cfg.ai_api_key, sizeof(g_app.cfg.ai_api_key), "%s", gtk_entry_get_text(GTK_ENTRY(ui.e_key)));
        snprintf(g_app.cfg.ai_target_lang, sizeof(g_app.cfg.ai_target_lang), "%s", gtk_entry_get_text(GTK_ENTRY(ui.e_lang)));
        g_app.cfg.hotkeys_enabled = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(ui.k_hk_en));
        for (int i = 0; i < HK_COUNT; i++) {
            snprintf(cfg_hk_ptr(&g_app.cfg, i), 64, "%s", gtk_entry_get_text(GTK_ENTRY(ui.e_hk[i])));
        }

        config_ensure_dirs(&g_app.cfg);
        config_save(&g_app.cfg);
        hotkey_reload();
        float_ball_set_visible(g_app.cfg.show_float_ball);
        history_scan_existing();
        tray_rebuild_menu();
        sholuna_notify("Sholuna 2.1", "偏好设置与全局快捷键已保存");
    }
    gtk_widget_destroy(dlg);
}

void tray_init(void) {
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wdeprecated-declarations"
    g_ind = app_indicator_new("sholuna", "sholuna", APP_INDICATOR_CATEGORY_APPLICATION_STATUS);
#pragma GCC diagnostic pop
    app_indicator_set_status(g_ind, APP_INDICATOR_STATUS_ACTIVE);
    app_indicator_set_title(g_ind, "Sholuna 2.1 高清无损截图贴图");
    tray_rebuild_menu();
}

void tray_cleanup(void) {
    if (g_menu) { gtk_widget_destroy(g_menu); g_menu = NULL; }
    if (g_ind) { g_object_unref(g_ind); g_ind = NULL; }
}
