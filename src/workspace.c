#include "sholuna.h"

#include <ctype.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static void ws_root_dir(char *out, size_t sz) {
    const char *xdg = getenv("XDG_DATA_HOME");
    const char *home = getenv("HOME");
    if (xdg && *xdg) snprintf(out, sz, "%s/sholuna/workspaces", xdg);
    else if (home && *home) snprintf(out, sz, "%s/.local/share/sholuna/workspaces", home);
    else snprintf(out, sz, "/tmp/sholuna-workspaces");
    g_mkdir_with_parents(out, 0755);
}

static void ws_sanitize(const char *in, char *out, size_t sz) {
    size_t op = 0;
    for (const char *p = in; p && *p && op + 1 < sz; p++) {
        unsigned char c = (unsigned char)*p;
        if (isalnum(c) || c == '_' || c == '-' || c >= 0x80) out[op++] = (char)c;
        else out[op++] = '_';
    }
    out[op] = '\0';
    if (!op) snprintf(out, sz, "default");
}

bool workspace_save_named(const char *name) {
    if (!name || !*name) return false;
    char root[PATH_MAX - 320], safe[64], dir[PATH_MAX - 256], manifest[PATH_MAX];
    ws_root_dir(root, sizeof(root));
    ws_sanitize(name, safe, sizeof(safe));
    snprintf(dir, sizeof(dir), "%s/%s", root, safe);
    g_mkdir_with_parents(dir, 0755);

    /* Remove old pin files in this workspace */
    DIR *d = opendir(dir);
    if (d) {
        struct dirent *ent;
        while ((ent = readdir(d)) != NULL) {
            if (ent->d_name[0] == '.') continue;
            char fp[PATH_MAX];
            if (snprintf(fp, sizeof(fp), "%s/%s", dir, ent->d_name) < (int)sizeof(fp)) unlink(fp);
        }
        closedir(d);
    }

    snprintf(manifest, sizeof(manifest), "%s/manifest.ini", dir);
    FILE *fp = fopen(manifest, "w");
    if (!fp) return false;
    fprintf(fp, "name=%s\n", safe);
    int n = pin_export_workspace_items(dir, fp);
    fclose(fp);
    if (!g_app.headless_mode) {
        char msg[128]; snprintf(msg, sizeof(msg), "工作区「%s」已保存 (%d 张贴图)", safe, n);
        sholuna_notify("Sholuna 贴图工作区", msg);
    }
    return true;
}

bool workspace_load_named(const char *name) {
    if (!name || !*name) return false;
    char root[PATH_MAX - 320], safe[64], dir[PATH_MAX - 256], manifest[PATH_MAX];
    ws_root_dir(root, sizeof(root));
    ws_sanitize(name, safe, sizeof(safe));
    snprintf(dir, sizeof(dir), "%s/%s", root, safe);
    snprintf(manifest, sizeof(manifest), "%s/manifest.ini", dir);
    FILE *fp = fopen(manifest, "r");
    if (!fp) return false;

    char line[PATH_MAX + 256];
    PinWsMeta m = {0};
    m.zoom = 1.0; m.opacity = 1.0; m.has_shadow = true;
    snprintf(m.group, sizeof(m.group), "默认");
    char img[PATH_MAX] = {0}, slna[PATH_MAX] = {0};
    bool in_pin = false;
    int loaded = 0;

    while (fgets(line, sizeof(line), fp)) {
        size_t l = strlen(line);
        while (l > 0 && (line[l - 1] == '\n' || line[l - 1] == '\r')) line[--l] = '\0';
        if (strncmp(line, "[pin_", 5) == 0) {
            if (in_pin && img[0]) {
                pin_create_from_workspace_entry(img, slna[0] ? slna : NULL, &m);
                loaded++;
            }
            in_pin = true; img[0] = '\0'; slna[0] = '\0';
            memset(&m, 0, sizeof(m));
            m.zoom = 1.0; m.opacity = 1.0; m.has_shadow = true;
            snprintf(m.group, sizeof(m.group), "默认");
            continue;
        }
        char *eq = strchr(line, '=');
        if (!eq) continue;
        *eq = '\0'; const char *k = line, *v = eq + 1;
        if (strcmp(k, "img") == 0) snprintf(img, sizeof(img), "%s/%.200s", dir, v);
        else if (strcmp(k, "slna") == 0 && *v) snprintf(slna, sizeof(slna), "%s/%.200s", dir, v);
        else if (strcmp(k, "x") == 0) m.x = atoi(v);
        else if (strcmp(k, "y") == 0) m.y = atoi(v);
        else if (strcmp(k, "zoom") == 0) m.zoom = atof(v);
        else if (strcmp(k, "opacity") == 0) m.opacity = atof(v);
        else if (strcmp(k, "rot") == 0) m.rot_deg = atoi(v);
        else if (strcmp(k, "flip_h") == 0) m.flip_h = atoi(v) != 0;
        else if (strcmp(k, "flip_v") == 0) m.flip_v = atoi(v) != 0;
        else if (strcmp(k, "shadow") == 0) m.has_shadow = atoi(v) != 0;
        else if (strcmp(k, "locked") == 0) m.locked = atoi(v) != 0;
        else if (strcmp(k, "thumb") == 0) m.thumb_mode = atoi(v) != 0;
        else if (strcmp(k, "gray") == 0) m.grayscale = atoi(v) != 0;
        else if (strcmp(k, "invert") == 0) m.invert = atoi(v) != 0;
        else if (strcmp(k, "bright") == 0) m.brightness = atoi(v);
        else if (strcmp(k, "group") == 0 && *v) snprintf(m.group, sizeof(m.group), "%s", v);
    }
    if (in_pin && img[0]) {
        pin_create_from_workspace_entry(img, slna[0] ? slna : NULL, &m);
        loaded++;
    }
    fclose(fp);
    if (!g_app.headless_mode) {
        char msg[128]; snprintf(msg, sizeof(msg), "工作区「%s」已恢复 (%d 张贴图)", safe, loaded);
        sholuna_notify("Sholuna 贴图工作区", msg);
    }
    return true;
}

int workspace_list_names(char out[][64], int max_n) {
    if (!out || max_n <= 0) return 0;
    char root[PATH_MAX - 300]; ws_root_dir(root, sizeof(root));
    DIR *d = opendir(root);
    if (!d) return 0;
    int n = 0; struct dirent *ent;
    while ((ent = readdir(d)) != NULL && n < max_n) {
        if (ent->d_name[0] == '.') continue;
        char mf[PATH_MAX];
        if (snprintf(mf, sizeof(mf), "%s/%s/manifest.ini", root, ent->d_name) >= (int)sizeof(mf)) continue;
        struct stat st;
        if (stat(mf, &st) == 0 && S_ISREG(st.st_mode)) {
            snprintf(out[n++], 64, "%.63s", ent->d_name);
        }
    }
    closedir(d);
    return n;
}

bool workspace_delete_named(const char *name) {
    if (!name || !*name) return false;
    char root[PATH_MAX - 128], safe[64], dir[PATH_MAX];
    ws_root_dir(root, sizeof(root));
    ws_sanitize(name, safe, sizeof(safe));
    snprintf(dir, sizeof(dir), "%s/%s", root, safe);
    DIR *d = opendir(dir);
    if (!d) return false;
    struct dirent *ent;
    while ((ent = readdir(d)) != NULL) {
        if (ent->d_name[0] == '.') continue;
        char fp[PATH_MAX];
        if (snprintf(fp, sizeof(fp), "%s/%s", dir, ent->d_name) < (int)sizeof(fp)) unlink(fp);
    }
    closedir(d);
    return rmdir(dir) == 0;
}
