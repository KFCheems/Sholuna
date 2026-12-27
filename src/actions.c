#include "sholuna.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static CustomAction g_actions[MAX_ACTIONS];
static int g_action_count = 0;

static void actions_path(char *out, size_t sz) {
    char cfg_dir[PATH_MAX - 32], cfg_file[PATH_MAX];
    config_get_paths(cfg_dir, sizeof(cfg_dir), cfg_file, sizeof(cfg_file));
    snprintf(out, sz, "%s/actions.ini", cfg_dir);
}

static char *act_trim(char *s) {
    while (*s && isspace((unsigned char)*s)) s++;
    size_t n = strlen(s);
    while (n > 0 && isspace((unsigned char)s[n - 1])) s[--n] = '\0';
    return s;
}

static void actions_load_defaults(void) {
    g_action_count = 0;
    snprintf(g_actions[g_action_count].name, sizeof(g_actions[0].name), "复制文件路径");
    snprintf(g_actions[g_action_count].cmd, sizeof(g_actions[0].cmd), "printf '%%s' {file} | xclip -selection clipboard 2>/dev/null || true");
    g_action_count++;
    snprintf(g_actions[g_action_count].name, sizeof(g_actions[0].name), "文件管理器打开");
    snprintf(g_actions[g_action_count].cmd, sizeof(g_actions[0].cmd), "xdg-open {dir}");
    g_action_count++;
}

void actions_load(void) {
    char path[PATH_MAX];
    actions_path(path, sizeof(path));
    FILE *fp = fopen(path, "r");
    if (!fp) {
        actions_load_defaults();
        return;
    }
    g_action_count = 0;
    char line[768];
    while (fgets(line, sizeof(line), fp) && g_action_count < MAX_ACTIONS) {
        char *s = act_trim(line);
        if (!*s || *s == '#' || *s == ';' || *s == '[') continue;
        char *eq = strchr(s, '=');
        if (!eq) continue;
        *eq = '\0';
        char *k = act_trim(s);
        char *v = act_trim(eq + 1);
        if (!*k || !*v) continue;
        snprintf(g_actions[g_action_count].name, sizeof(g_actions[0].name), "%s", k);
        snprintf(g_actions[g_action_count].cmd, sizeof(g_actions[0].cmd), "%s", v);
        g_action_count++;
    }
    fclose(fp);
    if (g_action_count == 0) actions_load_defaults();
}

bool actions_save(void) {
    config_ensure_dirs(&g_app.cfg);
    char path[PATH_MAX], tmp[PATH_MAX + 16];
    actions_path(path, sizeof(path));
    snprintf(tmp, sizeof(tmp), "%s.tmp", path);
    FILE *fp = fopen(tmp, "w");
    if (!fp) return false;
    fprintf(fp, "# Sholuna 自定义动作 (占位符: {file}, {dir}, {w}, {h})\n");
    for (int i = 0; i < g_action_count; i++) {
        if (!g_actions[i].name[0] || !g_actions[i].cmd[0]) continue;
        fprintf(fp, "%s=%s\n", g_actions[i].name, g_actions[i].cmd);
    }
    if (fflush(fp) != 0 || fclose(fp) != 0) { unlink(tmp); return false; }
    if (rename(tmp, path) != 0) { unlink(tmp); return false; }
    return true;
}

int actions_count(void) {
    return g_action_count;
}

const CustomAction *actions_get(int idx) {
    if (idx < 0 || idx >= g_action_count) return NULL;
    return &g_actions[idx];
}

static void append_shell_quoted(GString *gs, const char *s) {
    g_string_append_c(gs, '\'');
    for (; *s; s++) {
        if (*s == '\'') g_string_append(gs, "'\\''");
        else g_string_append_c(gs, *s);
    }
    g_string_append_c(gs, '\'');
}

bool actions_run_on_file(int idx, const char *filepath, int w, int h) {
    const CustomAction *act = actions_get(idx);
    if (!act || !filepath || !*filepath) return false;

    char dir[PATH_MAX];
    snprintf(dir, sizeof(dir), "%s", filepath);
    char *sl = strrchr(dir, '/');
    if (sl) { if (sl == dir) sl[1] = '\0'; else *sl = '\0'; }
    else snprintf(dir, sizeof(dir), ".");

    GString *cmd = g_string_new("");
    const char *p = act->cmd;
    while (*p) {
        if (strncmp(p, "{file}", 6) == 0) { append_shell_quoted(cmd, filepath); p += 6; }
        else if (strncmp(p, "{dir}", 5) == 0) { append_shell_quoted(cmd, dir); p += 5; }
        else if (strncmp(p, "{w}", 3) == 0) { g_string_append_printf(cmd, "%d", w); p += 3; }
        else if (strncmp(p, "{h}", 3) == 0) { g_string_append_printf(cmd, "%d", h); p += 3; }
        else { g_string_append_c(cmd, *p); p++; }
    }

    char *argv[] = {"/bin/sh", "-c", cmd->str, NULL};
    GError *err = NULL;
    gboolean ok = g_spawn_async(NULL, argv, NULL,
                                G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL,
                                NULL, NULL, NULL, &err);
    if (err) g_error_free(err);
    g_string_free(cmd, TRUE);
    if (ok) {
        char msg[128];
        snprintf(msg, sizeof(msg), "已触发动作：%s", act->name);
        sholuna_notify("Sholuna 动作", msg);
    }
    return ok ? true : false;
}

bool actions_run_by_name(const char *name, const char *filepath, int w, int h) {
    if (!name || !*name) return false;
    for (int i = 0; i < g_action_count; i++) {
        if (strcmp(g_actions[i].name, name) == 0) {
            return actions_run_on_file(i, filepath, w, h);
        }
    }
    return false;
}

typedef struct {
    GtkWidget *e_name[MAX_ACTIONS];
    GtkWidget *e_cmd[MAX_ACTIONS];
    GtkWidget *list_box;
    int rows;
} ActEdCtx;

static void act_add_row(ActEdCtx *ctx, const char *name, const char *cmd) {
    if (ctx->rows >= MAX_ACTIONS) return;
    int i = ctx->rows++;
    GtkWidget *hb = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    ctx->e_name[i] = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(ctx->e_name[i]), "动作名称");
    gtk_entry_set_width_chars(GTK_ENTRY(ctx->e_name[i]), 14);
    if (name) gtk_entry_set_text(GTK_ENTRY(ctx->e_name[i]), name);
    ctx->e_cmd[i] = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(ctx->e_cmd[i]), "命令（支持 {file} {dir} {w} {h}）");
    if (cmd) gtk_entry_set_text(GTK_ENTRY(ctx->e_cmd[i]), cmd);
    gtk_box_pack_start(GTK_BOX(hb), ctx->e_name[i], FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(hb), ctx->e_cmd[i], TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(ctx->list_box), hb, FALSE, FALSE, 0);
    gtk_widget_show_all(hb);
}

static void on_act_add_cb(GtkButton *b, gpointer d) {
    (void)b;
    act_add_row((ActEdCtx *)d, "", "");
}

void actions_show_editor(GtkWindow *parent) {
    ActEdCtx ctx = {0};
    GtkWidget *dlg = gtk_dialog_new_with_buttons(
        "Sholuna 自定义动作编辑器", parent, GTK_DIALOG_MODAL,
        "取消", GTK_RESPONSE_CANCEL, "保存动作", GTK_RESPONSE_ACCEPT, NULL);
    gtk_window_set_default_size(GTK_WINDOW(dlg), 620, 380);
    gtk_style_context_add_class(gtk_widget_get_style_context(dlg), "sholuna-dark");

    GtkWidget *ca = gtk_dialog_get_content_area(GTK_DIALOG(dlg));
    GtkWidget *vb = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_container_set_border_width(GTK_CONTAINER(vb), 12);
    GtkWidget *tip = gtk_label_new("占位符：{file} 截图路径 · {dir} 所在目录 · {w}/{h} 像素尺寸（留空行保存时会删除）");
    gtk_widget_set_halign(tip, GTK_ALIGN_START);
    gtk_style_context_add_class(gtk_widget_get_style_context(tip), "sholuna-dim");
    gtk_box_pack_start(GTK_BOX(vb), tip, FALSE, FALSE, 0);

    GtkWidget *sc = gtk_scrolled_window_new(NULL, NULL);
    ctx.list_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    gtk_container_add(GTK_CONTAINER(sc), ctx.list_box);
    gtk_box_pack_start(GTK_BOX(vb), sc, TRUE, TRUE, 0);

    for (int i = 0; i < g_action_count; i++) act_add_row(&ctx, g_actions[i].name, g_actions[i].cmd);
    if (ctx.rows == 0) act_add_row(&ctx, "", "");

    GtkWidget *btn_add = gtk_button_new_with_label("+ 新增动作");
    gtk_widget_set_halign(btn_add, GTK_ALIGN_START);
    g_signal_connect(btn_add, "clicked", G_CALLBACK(on_act_add_cb), &ctx);
    gtk_box_pack_start(GTK_BOX(vb), btn_add, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(ca), vb, TRUE, TRUE, 0);

    gtk_widget_show_all(dlg);
    if (gtk_dialog_run(GTK_DIALOG(dlg)) == GTK_RESPONSE_ACCEPT) {
        g_action_count = 0;
        for (int i = 0; i < ctx.rows && g_action_count < MAX_ACTIONS; i++) {
            const char *nm = gtk_entry_get_text(GTK_ENTRY(ctx.e_name[i]));
            const char *cm = gtk_entry_get_text(GTK_ENTRY(ctx.e_cmd[i]));
            if (nm && *nm && cm && *cm) {
                snprintf(g_actions[g_action_count].name, sizeof(g_actions[0].name), "%s", nm);
                snprintf(g_actions[g_action_count].cmd, sizeof(g_actions[0].cmd), "%s", cm);
                g_action_count++;
            }
        }
        actions_save();
        tray_rebuild_menu();
        sholuna_notify("Sholuna 动作", "自定义动作已保存");
    }
    gtk_widget_destroy(dlg);
}
