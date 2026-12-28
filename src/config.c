#include "sholuna.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

static char *trim_ws(char *s) {
    while (*s && isspace((unsigned char)*s)) s++;
    size_t n = strlen(s);
    while (n > 0 && isspace((unsigned char)s[n - 1])) s[--n] = '\0';
    return s;
}

static bool mkdir_p(const char *path) {
    char tmp[PATH_MAX];
    if (!path || !*path) return false;
    size_t len = strlen(path);
    if (len >= sizeof(tmp)) return false;
    memcpy(tmp, path, len + 1);
    while (len > 1 && tmp[len - 1] == '/') tmp[--len] = '\0';
    for (char *p = tmp + 1; *p; p++) {
        if (*p == '/') {
            *p = '\0';
            if (mkdir(tmp, 0755) != 0 && errno != EEXIST) return false;
            *p = '/';
        }
    }
    if (mkdir(tmp, 0755) != 0 && errno != EEXIST) return false;
    return true;
}

void config_get_paths(char *cfg_dir, size_t dir_sz, char *cfg_file, size_t file_sz) {
    const char *xdg = getenv("XDG_CONFIG_HOME");
    const char *home = getenv("HOME");
    if (!home) home = "/tmp";
    if (xdg && *xdg) {
        snprintf(cfg_dir, dir_sz, "%s/sholuna", xdg);
    } else {
        snprintf(cfg_dir, dir_sz, "%s/.config/sholuna", home);
    }
    snprintf(cfg_file, file_sz, "%s/config.ini", cfg_dir);
}

void config_get_runtime_dir(const char *sub, char *out, size_t sz) {
    const char *rt = getenv("XDG_RUNTIME_DIR");
    if (rt && *rt) {
        snprintf(out, sz, "%s/%s", rt, sub);
    } else {
        snprintf(out, sz, "/tmp/sholuna-%u-%s", (unsigned int)getuid(), sub);
    }
    mkdir_p(out);
}

void config_init_defaults(PixConfig *cfg) {
    memset(cfg, 0, sizeof(*cfg));
    const char *home = getenv("HOME");
    if (!home) home = "/tmp";
    snprintf(cfg->save_dir, sizeof(cfg->save_dir), "%s/Pictures/Sholuna", home);
    snprintf(cfg->save_format, sizeof(cfg->save_format), "png");
    snprintf(cfg->ui_theme, sizeof(cfg->ui_theme), "light");
    cfg->save_quality = 92;
    snprintf(cfg->filename_tpl, sizeof(cfg->filename_tpl), "Sholuna_%%Y%%m%%d_%%H%%M%%S");
    cfg->copy_mode = COPY_MODE_AUTO;
    cfg->png_level = 6;
    cfg->auto_save = true;
    cfg->upscale_2x = false;
    cfg->show_magnifier = true;
    cfg->show_notify = true;
    cfg->pin_dblclick_thumb = true;
    cfg->beautify_enabled = false;
    cfg->beautify_preset = BEAUTIFY_TRANSPARENT;
    cfg->beautify_radius = 12;
    cfg->beautify_shadow = 16;
    cfg->beautify_padding = 24;
    cfg->beautify_transparent = true;
    cfg->watermark_text[0] = '\0';
    cfg->hidden_tools_mask = 0;
    cfg->pin_auto_ocr = true;
    cfg->pin_shadow = true;
    snprintf(cfg->pin_border_hex, sizeof(cfg->pin_border_hex), "#21A6F2");
    cfg->pin_border_width = 1;
    cfg->show_float_ball = false;
    cfg->delay_sec = 3;
    cfg->rec_fps = 24;
    snprintf(cfg->rec_fmt, sizeof(cfg->rec_fmt), "gif");
    cfg->rec_keymouse_fx = true;
    cfg->rec_trim_preview = true;
    cfg->rec_sys_audio = false;
    cfg->rec_mic_audio = false;
    cfg->rec_webcam = false;
    cfg->rec_hw_accel = true;
    cfg->watch_thresh_pct = 1.5;
    cfg->watch_interval_ms = 500;
    cfg->rec_countdown = 0;
    cfg->rec_draw_mouse = true;
    snprintf(cfg->rec_sys_dev, sizeof(cfg->rec_sys_dev), "auto");
    snprintf(cfg->rec_mic_dev, sizeof(cfg->rec_mic_dev), "auto");
    cfg->scroll_interval_ms = 260;
    cfg->scroll_steps = 4;
    snprintf(cfg->ai_api_url, sizeof(cfg->ai_api_url), "http://127.0.0.1:11434/v1/chat/completions");
    snprintf(cfg->ai_model, sizeof(cfg->ai_model), "qwen2.5:7b");
    cfg->ai_api_key[0] = '\0';
    snprintf(cfg->ai_target_lang, sizeof(cfg->ai_target_lang), "简体中文");
    cfg->hotkeys_enabled = true;
    cfg->hk_disable_fullscreen = false;
    snprintf(cfg->hk_snip, sizeof(cfg->hk_snip), "Ctrl+1");
    snprintf(cfg->hk_delay, sizeof(cfg->hk_delay), "Alt+1");
    snprintf(cfg->hk_snip_copy, sizeof(cfg->hk_snip_copy), "Ctrl+Alt+1");
    snprintf(cfg->hk_pin, sizeof(cfg->hk_pin), "Ctrl+2");
    snprintf(cfg->hk_restore_pin, sizeof(cfg->hk_restore_pin), "Ctrl+3");
    snprintf(cfg->hk_close_pins, sizeof(cfg->hk_close_pins), "Alt+2");
    snprintf(cfg->hk_toggle_pins, sizeof(cfg->hk_toggle_pins), "Ctrl+Shift+2");
    snprintf(cfg->hk_ocr, sizeof(cfg->hk_ocr), "Ctrl+Alt+O");
    snprintf(cfg->hk_record, sizeof(cfg->hk_record), "Ctrl+Alt+G");
    snprintf(cfg->hk_translate, sizeof(cfg->hk_translate), "Ctrl+Alt+Q");
}

bool config_ensure_dirs(const PixConfig *cfg) {
    char cfg_dir[PATH_MAX], cfg_file[PATH_MAX];
    config_get_paths(cfg_dir, sizeof(cfg_dir), cfg_file, sizeof(cfg_file));
    bool ok1 = mkdir_p(cfg_dir);
    bool ok2 = mkdir_p(cfg->save_dir);
    return ok1 && ok2;
}

static bool parse_bool(const char *v) {
    return (strcmp(v, "1") == 0 || strcasecmp(v, "true") == 0 || strcasecmp(v, "yes") == 0);
}

bool config_load(PixConfig *cfg) {
    config_init_defaults(cfg);
    char cfg_dir[PATH_MAX], cfg_file[PATH_MAX];
    config_get_paths(cfg_dir, sizeof(cfg_dir), cfg_file, sizeof(cfg_file));
    snprintf(g_app.config_path, sizeof(g_app.config_path), "%s", cfg_file);

    FILE *fp = fopen(cfg_file, "r");
    if (!fp) {
        config_ensure_dirs(cfg);
        return false;
    }

    char line[PATH_MAX + 512];
    while (fgets(line, sizeof(line), fp)) {
        char *s = trim_ws(line);
        if (!*s || *s == '#' || *s == ';' || *s == '[') continue;
        char *eq = strchr(s, '=');
        if (!eq) continue;
        *eq = '\0';
        char *k = trim_ws(s);
        char *v = trim_ws(eq + 1);

        if (strcmp(k, "save_dir") == 0 && *v) {
            snprintf(cfg->save_dir, sizeof(cfg->save_dir), "%s", v);
        } else if (strcmp(k, "save_format") == 0 && *v) {
            snprintf(cfg->save_format, sizeof(cfg->save_format), "%s", v);
        } else if (strcmp(k, "ui_theme") == 0 && *v) {
            snprintf(cfg->ui_theme, sizeof(cfg->ui_theme), "%s", (strcmp(v, "dark") == 0) ? "dark" : "light");
        } else if (strcmp(k, "save_quality") == 0) {
            int q = atoi(v);
            cfg->save_quality = q < 1 ? 1 : (q > 100 ? 100 : q);
        } else if (strcmp(k, "filename_tpl") == 0 && *v) {
            snprintf(cfg->filename_tpl, sizeof(cfg->filename_tpl), "%s", v);
        } else if (strcmp(k, "copy_mode") == 0) {
            int m = atoi(v);
            if (m >= COPY_MODE_AUTO && m <= COPY_MODE_IMAGE) cfg->copy_mode = (CopyMode)m;
        } else if (strcmp(k, "png_level") == 0) {
            int lv = atoi(v);
            cfg->png_level = lv < 0 ? 0 : (lv > 9 ? 9 : lv);
        } else if (strcmp(k, "auto_save") == 0) {
            cfg->auto_save = parse_bool(v);
        } else if (strcmp(k, "upscale_2x") == 0) {
            cfg->upscale_2x = parse_bool(v);
        } else if (strcmp(k, "show_magnifier") == 0) {
            cfg->show_magnifier = parse_bool(v);
        } else if (strcmp(k, "show_notify") == 0) {
            cfg->show_notify = parse_bool(v);
        } else if (strcmp(k, "pin_dblclick_thumb") == 0) {
            cfg->pin_dblclick_thumb = parse_bool(v);
        } else if (strcmp(k, "beautify_enabled") == 0) {
            cfg->beautify_enabled = parse_bool(v);
        } else if (strcmp(k, "beautify_preset") == 0) {
            int bp = atoi(v);
            if (bp >= 0 && bp < BEAUTIFY_PRESET_COUNT) cfg->beautify_preset = bp;
        } else if (strcmp(k, "beautify_radius") == 0) {
            int r = atoi(v);
            cfg->beautify_radius = r < 0 ? 0 : (r > 48 ? 48 : r);
        } else if (strcmp(k, "beautify_shadow") == 0) {
            int sh = atoi(v);
            cfg->beautify_shadow = sh < 0 ? 0 : (sh > 48 ? 48 : sh);
        } else if (strcmp(k, "beautify_padding") == 0) {
            int pd = atoi(v);
            cfg->beautify_padding = pd < 0 ? 0 : (pd > 96 ? 96 : pd);
        } else if (strcmp(k, "beautify_transparent") == 0) {
            cfg->beautify_transparent = parse_bool(v);
        } else if (strcmp(k, "watermark_text") == 0) {
            snprintf(cfg->watermark_text, sizeof(cfg->watermark_text), "%s", v);
        } else if (strcmp(k, "hidden_tools_mask") == 0) {
            cfg->hidden_tools_mask = (uint64_t)strtoull(v, NULL, 10);
        } else if (strcmp(k, "pin_auto_ocr") == 0) {
            cfg->pin_auto_ocr = parse_bool(v);
        } else if (strcmp(k, "pin_shadow") == 0) {
            cfg->pin_shadow = parse_bool(v);
        } else if (strcmp(k, "pin_border_hex") == 0 && *v) {
            snprintf(cfg->pin_border_hex, sizeof(cfg->pin_border_hex), "%s", v);
        } else if (strcmp(k, "pin_border_width") == 0) {
            int bw = atoi(v);
            cfg->pin_border_width = bw < 0 ? 0 : (bw > 6 ? 6 : bw);
        } else if (strcmp(k, "show_float_ball") == 0) {
            cfg->show_float_ball = parse_bool(v);
        } else if (strcmp(k, "delay_sec") == 0) {
            int ds = atoi(v);
            cfg->delay_sec = ds < 1 ? 1 : (ds > 15 ? 15 : ds);
        } else if (strcmp(k, "rec_fps") == 0) {
            int fps = atoi(v);
            if (fps == 15 || fps == 24 || fps == 30 || fps == 60) cfg->rec_fps = fps;
        } else if (strcmp(k, "rec_fmt") == 0 && *v) {
            snprintf(cfg->rec_fmt, sizeof(cfg->rec_fmt), "%s", v);
        } else if (strcmp(k, "rec_keymouse_fx") == 0) {
            cfg->rec_keymouse_fx = parse_bool(v);
        } else if (strcmp(k, "rec_trim_preview") == 0) {
            cfg->rec_trim_preview = parse_bool(v);
        } else if (strcmp(k, "rec_sys_audio") == 0) {
            cfg->rec_sys_audio = parse_bool(v);
        } else if (strcmp(k, "rec_mic_audio") == 0) {
            cfg->rec_mic_audio = parse_bool(v);
        } else if (strcmp(k, "rec_webcam") == 0) {
            cfg->rec_webcam = parse_bool(v);
        } else if (strcmp(k, "rec_hw_accel") == 0) {
            cfg->rec_hw_accel = parse_bool(v);
        } else if (strcmp(k, "watch_thresh_pct") == 0) {
            double wt = atof(v);
            cfg->watch_thresh_pct = wt < 0.1 ? 0.1 : (wt > 50.0 ? 50.0 : wt);
        } else if (strcmp(k, "watch_interval_ms") == 0) {
            int wi = atoi(v);
            cfg->watch_interval_ms = wi < 200 ? 200 : (wi > 5000 ? 5000 : wi);
        } else if (strcmp(k, "rec_countdown") == 0) {
            int cd = atoi(v);
            cfg->rec_countdown = (cd == 3 || cd == 5) ? cd : 0;
        } else if (strcmp(k, "rec_draw_mouse") == 0) {
            cfg->rec_draw_mouse = parse_bool(v);
        } else if (strcmp(k, "rec_sys_dev") == 0 && *v) {
            snprintf(cfg->rec_sys_dev, sizeof(cfg->rec_sys_dev), "%s", v);
        } else if (strcmp(k, "rec_mic_dev") == 0 && *v) {
            snprintf(cfg->rec_mic_dev, sizeof(cfg->rec_mic_dev), "%s", v);
        } else if (strcmp(k, "scroll_interval_ms") == 0) {
            int ms = atoi(v);
            cfg->scroll_interval_ms = ms < 100 ? 100 : (ms > 2000 ? 2000 : ms);
        } else if (strcmp(k, "scroll_steps") == 0) {
            int st = atoi(v);
            cfg->scroll_steps = st < 1 ? 1 : (st > 15 ? 15 : st);
        } else if (strcmp(k, "ai_api_url") == 0 && *v) {
            snprintf(cfg->ai_api_url, sizeof(cfg->ai_api_url), "%s", v);
        } else if (strcmp(k, "ai_model") == 0 && *v) {
            snprintf(cfg->ai_model, sizeof(cfg->ai_model), "%s", v);
        } else if (strcmp(k, "ai_api_key") == 0) {
            snprintf(cfg->ai_api_key, sizeof(cfg->ai_api_key), "%s", v);
        } else if (strcmp(k, "ai_target_lang") == 0 && *v) {
            snprintf(cfg->ai_target_lang, sizeof(cfg->ai_target_lang), "%s", v);
        } else if (strcmp(k, "hotkeys_enabled") == 0) {
            cfg->hotkeys_enabled = parse_bool(v);
        } else if (strcmp(k, "hk_disable_fullscreen") == 0) {
            cfg->hk_disable_fullscreen = parse_bool(v);
        } else if (strcmp(k, "hk_snip") == 0) {
            snprintf(cfg->hk_snip, sizeof(cfg->hk_snip), "%s", v);
        } else if (strcmp(k, "hk_delay") == 0) {
            snprintf(cfg->hk_delay, sizeof(cfg->hk_delay), "%s", v);
        } else if (strcmp(k, "hk_snip_copy") == 0) {
            snprintf(cfg->hk_snip_copy, sizeof(cfg->hk_snip_copy), "%s", v);
        } else if (strcmp(k, "hk_pin") == 0) {
            snprintf(cfg->hk_pin, sizeof(cfg->hk_pin), "%s", v);
        } else if (strcmp(k, "hk_restore_pin") == 0) {
            snprintf(cfg->hk_restore_pin, sizeof(cfg->hk_restore_pin), "%s", v);
        } else if (strcmp(k, "hk_close_pins") == 0) {
            snprintf(cfg->hk_close_pins, sizeof(cfg->hk_close_pins), "%s", v);
        } else if (strcmp(k, "hk_toggle_pins") == 0) {
            snprintf(cfg->hk_toggle_pins, sizeof(cfg->hk_toggle_pins), "%s", v);
        } else if (strcmp(k, "hk_ocr") == 0) {
            snprintf(cfg->hk_ocr, sizeof(cfg->hk_ocr), "%s", v);
        } else if (strcmp(k, "hk_record") == 0) {
            snprintf(cfg->hk_record, sizeof(cfg->hk_record), "%s", v);
        } else if (strcmp(k, "hk_translate") == 0) {
            snprintf(cfg->hk_translate, sizeof(cfg->hk_translate), "%s", v);
        }
    }
    fclose(fp);
    config_ensure_dirs(cfg);
    return true;
}

bool config_save(const PixConfig *cfg) {
    char cfg_dir[PATH_MAX], cfg_file[PATH_MAX];
    config_get_paths(cfg_dir, sizeof(cfg_dir), cfg_file, sizeof(cfg_file));
    if (!mkdir_p(cfg_dir)) return false;

    char tmp_path[PATH_MAX + 16];
    snprintf(tmp_path, sizeof(tmp_path), "%s.tmp", cfg_file);
    FILE *fp = fopen(tmp_path, "w");
    if (!fp) return false;

    fprintf(fp,
        "[General]\n"
        "save_dir=%s\n"
        "save_format=%s\n"
        "ui_theme=%s\n"
        "save_quality=%d\n"
        "filename_tpl=%s\n"
        "copy_mode=%d\n"
        "png_level=%d\n"
        "auto_save=%s\n"
        "upscale_2x=%s\n"
        "show_magnifier=%s\n"
        "show_notify=%s\n"
        "show_float_ball=%s\n"
        "delay_sec=%d\n"
        "hidden_tools_mask=%llu\n"
        "\n[Beautify]\n"
        "beautify_enabled=%s\n"
        "beautify_preset=%d\n"
        "beautify_radius=%d\n"
        "beautify_shadow=%d\n"
        "beautify_padding=%d\n"
        "beautify_transparent=%s\n"
        "watermark_text=%s\n"
        "\n[Pin]\n"
        "pin_dblclick_thumb=%s\n"
        "pin_auto_ocr=%s\n"
        "pin_shadow=%s\n"
        "pin_border_hex=%s\n"
        "pin_border_width=%d\n"
        "\n[Record]\n"
        "rec_fps=%d\n"
        "rec_fmt=%s\n"
        "rec_keymouse_fx=%s\n"
        "rec_trim_preview=%s\n"
        "rec_sys_audio=%s\n"
        "rec_mic_audio=%s\n"
        "rec_webcam=%s\n"
        "rec_countdown=%d\n"
        "rec_draw_mouse=%s\n"
        "rec_sys_dev=%s\n"
        "rec_mic_dev=%s\n"
        "rec_hw_accel=%s\n"
        "watch_thresh_pct=%.2f\n"
        "watch_interval_ms=%d\n"
        "\n[LongShot]\n"
        "scroll_interval_ms=%d\n"
        "scroll_steps=%d\n"
        "\n[AI]\n"
        "ai_api_url=%s\n"
        "ai_model=%s\n"
        "ai_api_key=%s\n"
        "ai_target_lang=%s\n"
        "\n[Hotkeys]\n"
        "hotkeys_enabled=%s\n"
        "hk_disable_fullscreen=%s\n"
        "hk_snip=%s\n"
        "hk_delay=%s\n"
        "hk_snip_copy=%s\n"
        "hk_pin=%s\n"
        "hk_restore_pin=%s\n"
        "hk_close_pins=%s\n"
        "hk_toggle_pins=%s\n"
        "hk_ocr=%s\n"
        "hk_record=%s\n"
        "hk_translate=%s\n",
        cfg->save_dir,
        cfg->save_format,
        cfg->ui_theme[0] ? cfg->ui_theme : "light",
        cfg->save_quality,
        cfg->filename_tpl,
        (int)cfg->copy_mode,
        cfg->png_level,
        cfg->auto_save ? "true" : "false",
        cfg->upscale_2x ? "true" : "false",
        cfg->show_magnifier ? "true" : "false",
        cfg->show_notify ? "true" : "false",
        cfg->show_float_ball ? "true" : "false",
        cfg->delay_sec,
        (unsigned long long)cfg->hidden_tools_mask,
        cfg->beautify_enabled ? "true" : "false",
        cfg->beautify_preset,
        cfg->beautify_radius,
        cfg->beautify_shadow,
        cfg->beautify_padding,
        cfg->beautify_transparent ? "true" : "false",
        cfg->watermark_text,
        cfg->pin_dblclick_thumb ? "true" : "false",
        cfg->pin_auto_ocr ? "true" : "false",
        cfg->pin_shadow ? "true" : "false",
        cfg->pin_border_hex,
        cfg->pin_border_width,
        cfg->rec_fps,
        cfg->rec_fmt,
        cfg->rec_keymouse_fx ? "true" : "false",
        cfg->rec_trim_preview ? "true" : "false",
        cfg->rec_sys_audio ? "true" : "false",
        cfg->rec_mic_audio ? "true" : "false",
        cfg->rec_webcam ? "true" : "false",
        cfg->rec_countdown,
        cfg->rec_draw_mouse ? "true" : "false",
        cfg->rec_sys_dev[0] ? cfg->rec_sys_dev : "auto",
        cfg->rec_mic_dev[0] ? cfg->rec_mic_dev : "auto",
        cfg->rec_hw_accel ? "true" : "false",
        cfg->watch_thresh_pct,
        cfg->watch_interval_ms,
        cfg->scroll_interval_ms,
        cfg->scroll_steps,
        cfg->ai_api_url,
        cfg->ai_model,
        cfg->ai_api_key,
        cfg->ai_target_lang,
        cfg->hotkeys_enabled ? "true" : "false",
        cfg->hk_disable_fullscreen ? "true" : "false",
        cfg->hk_snip,
        cfg->hk_delay,
        cfg->hk_snip_copy,
        cfg->hk_pin,
        cfg->hk_restore_pin,
        cfg->hk_close_pins,
        cfg->hk_toggle_pins,
        cfg->hk_ocr,
        cfg->hk_record,
        cfg->hk_translate);

    if (fflush(fp) != 0 || fclose(fp) != 0) {
        unlink(tmp_path);
        return false;
    }
    if (rename(tmp_path, cfg_file) != 0) {
        unlink(tmp_path);
        return false;
    }
    return true;
}

static int cmp_history_desc(const void *a, const void *b) {
    const HistoryItem *ha = (const HistoryItem *)a;
    const HistoryItem *hb = (const HistoryItem *)b;
    if (hb->mtime > ha->mtime) return 1;
    if (hb->mtime < ha->mtime) return -1;
    return strcmp(hb->path, ha->path);
}

static bool has_ext_ci(const char *name, const char *ext) {
    size_t nl = strlen(name), el = strlen(ext);
    if (nl <= el) return false;
    return strcasecmp(name + nl - el, ext) == 0;
}

static bool read_png_dims_fast(const char *path, int *w, int *h) {
    FILE *fp = fopen(path, "rb");
    if (!fp) return false;
    uint8_t hdr[24];
    size_t n = fread(hdr, 1, sizeof(hdr), fp);
    fclose(fp);
    if (n < 24) return false;
    static const uint8_t sig[8] = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
    if (memcmp(hdr, sig, 8) != 0) return false;
    if (memcmp(hdr + 12, "IHDR", 4) != 0) return false;
    *w = (int)(((uint32_t)hdr[16] << 24) | ((uint32_t)hdr[17] << 16) |
               ((uint32_t)hdr[18] << 8) | hdr[19]);
    *h = (int)(((uint32_t)hdr[20] << 24) | ((uint32_t)hdr[21] << 16) |
               ((uint32_t)hdr[22] << 8) | hdr[23]);
    return (*w > 0 && *h > 0);
}

void history_add(const char *path, int w, int h, int64_t size_bytes) {
    if (!path || !*path) return;
    struct stat st;
    int64_t mtime = 0;
    if (stat(path, &st) == 0) {
        mtime = (int64_t)st.st_mtime;
        if (size_bytes <= 0) size_bytes = (int64_t)st.st_size;
    }
    if (w <= 0 || h <= 0) read_png_dims_fast(path, &w, &h);

    for (int i = 0; i < g_app.history_count; i++) {
        if (strcmp(g_app.history[i].path, path) == 0) {
            memmove(&g_app.history[i], &g_app.history[i + 1],
                    (size_t)(g_app.history_count - i - 1) * sizeof(HistoryItem));
            g_app.history_count--;
            break;
        }
    }

    if (g_app.history_count >= MAX_HISTORY) g_app.history_count = MAX_HISTORY - 1;
    memmove(&g_app.history[1], &g_app.history[0],
            (size_t)g_app.history_count * sizeof(HistoryItem));
    snprintf(g_app.history[0].path, sizeof(g_app.history[0].path), "%s", path);
    g_app.history[0].w = w;
    g_app.history[0].h = h;
    g_app.history[0].size_bytes = size_bytes;
    g_app.history[0].mtime = mtime;
    g_app.history_count++;

    if (!g_app.headless_mode) {
        index_enqueue_async(path);
        tray_rebuild_menu();
    }
}

void history_remove_path(const char *path) {
    if (!path || !*path) return;
    if (!g_app.headless_mode) index_remove(path);
    for (int i = 0; i < g_app.history_count; i++) {
        if (strcmp(g_app.history[i].path, path) == 0) {
            memmove(&g_app.history[i], &g_app.history[i + 1],
                    (size_t)(g_app.history_count - i - 1) * sizeof(HistoryItem));
            g_app.history_count--;
            if (!g_app.headless_mode) tray_rebuild_menu();
            return;
        }
    }
}

void history_scan_existing(void) {
    g_app.history_count = 0;
    DIR *d = opendir(g_app.cfg.save_dir);
    if (!d) return;

    HistoryItem tmp[256];
    int n = 0;
    struct dirent *ent;
    while ((ent = readdir(d)) != NULL && n < 256) {
        if (ent->d_name[0] == '.') continue;
        bool match = has_ext_ci(ent->d_name, ".png") || has_ext_ci(ent->d_name, ".jpg") ||
                     has_ext_ci(ent->d_name, ".jpeg") || has_ext_ci(ent->d_name, ".webp") ||
                     has_ext_ci(ent->d_name, ".avif") || has_ext_ci(ent->d_name, ".bmp") ||
                     has_ext_ci(ent->d_name, ".gif") || has_ext_ci(ent->d_name, ".apng") ||
                     has_ext_ci(ent->d_name, ".pdf") || has_ext_ci(ent->d_name, ".mp4");
        if (!match) continue;
        char full[PATH_MAX];
        int r = snprintf(full, sizeof(full), "%s/%s", g_app.cfg.save_dir, ent->d_name);
        if (r <= 0 || r >= (int)sizeof(full)) continue;
        struct stat st;
        if (stat(full, &st) != 0 || !S_ISREG(st.st_mode)) continue;
        int w = 0, h = 0;
        if (has_ext_ci(ent->d_name, ".png")) read_png_dims_fast(full, &w, &h);
        snprintf(tmp[n].path, sizeof(tmp[n].path), "%s", full);
        tmp[n].w = w;
        tmp[n].h = h;
        tmp[n].size_bytes = (int64_t)st.st_size;
        tmp[n].mtime = (int64_t)st.st_mtime;
        n++;
    }
    closedir(d);

    qsort(tmp, (size_t)n, sizeof(HistoryItem), cmp_history_desc);
    int keep = n < MAX_HISTORY ? n : MAX_HISTORY;
    memcpy(g_app.history, tmp, (size_t)keep * sizeof(HistoryItem));
    g_app.history_count = keep;
}

void sholuna_notify(const char *title, const char *body) {
    if (!g_app.cfg.show_notify || g_app.headless_mode) return;
    char *argv[] = {
        "notify-send", "-a", "Sholuna", "-i", "sholuna",
        "-t", "2600", "--", (char *)title, (char *)body, NULL
    };
    g_spawn_async(NULL, argv, NULL,
                  G_SPAWN_SEARCH_PATH | G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL,
                  NULL, NULL, NULL, NULL);
}

void app_register_own_window(Window w) {
    if (!w) return;
    for (int i = 0; i < g_app.own_win_count; i++) {
        if (g_app.own_windows[i] == w) return;
    }
    if (g_app.own_win_count < (int)(sizeof(g_app.own_windows) / sizeof(g_app.own_windows[0]))) {
        g_app.own_windows[g_app.own_win_count++] = w;
    }
}

void app_unregister_own_window(Window w) {
    for (int i = 0; i < g_app.own_win_count; i++) {
        if (g_app.own_windows[i] == w) {
            g_app.own_windows[i] = g_app.own_windows[--g_app.own_win_count];
            return;
        }
    }
}

bool app_is_own_window(Window w) {
    for (int i = 0; i < g_app.own_win_count; i++) {
        if (g_app.own_windows[i] == w) return true;
    }
    return false;
}
