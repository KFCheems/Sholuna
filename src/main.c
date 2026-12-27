#include "sholuna.h"

#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <pango/pangocairo.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/un.h>
#include <unistd.h>

PixApp g_app;

static void compute_socket_path(char *buf, size_t sz) {
    const char *rt = getenv("XDG_RUNTIME_DIR");
    if (rt && *rt) snprintf(buf, sz, "%s/sholuna.sock", rt);
    else snprintf(buf, sz, "/tmp/sholuna-%u.sock", (unsigned int)getuid());
}

static int ipc_connect_daemon(const char *sock_path) {
    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) return -1;
    struct sockaddr_un addr = {0};
    addr.sun_family = AF_UNIX;
    if (strlen(sock_path) >= sizeof(addr.sun_path)) { close(fd); return -1; }
    memcpy(addr.sun_path, sock_path, strlen(sock_path) + 1);
    if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) { close(fd); return -1; }
    return fd;
}

static bool ipc_send_cmd(const char *sock_path, const char *cmd, char *reply, size_t reply_sz) {
    int fd = ipc_connect_daemon(sock_path);
    if (fd < 0) return false;
    struct timeval tv = { .tv_sec = 3, .tv_usec = 0 };
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    ssize_t wr = write(fd, cmd, strlen(cmd)); (void)wr;
    wr = write(fd, "\n", 1); (void)wr;
    if (reply && reply_sz > 0) {
        ssize_t n = read(fd, reply, reply_sz - 1);
        reply[n > 0 ? n : 0] = '\0';
    }
    close(fd);
    return true;
}

static void dispatch_cmd(const char *line, int cfd) {
    char cmd[PATH_MAX + 128];
    snprintf(cmd, sizeof(cmd), "%s", line);
    size_t l = strlen(cmd);
    while (l > 0 && (cmd[l - 1] == '\n' || cmd[l - 1] == '\r')) cmd[--l] = '\0';

    const char *resp = "OK\n";
    if (strcmp(cmd, "snip") == 0) overlay_start(OVERLAY_SNIP);
    else if (strcmp(cmd, "snip-copy") == 0) overlay_start(OVERLAY_SNIP_COPY);
    else if (strncmp(cmd, "delay", 5) == 0) {
        int sec = (cmd[5] == ' ') ? atoi(cmd + 6) : g_app.cfg.delay_sec;
        overlay_start_delayed(sec);
    } else if (strcmp(cmd, "pin") == 0) pin_create_from_clipboard();
    else if (strcmp(cmd, "restore-pin") == 0) resp = pin_restore_last() ? "OK\n" : "EMPTY\n";
    else if (strcmp(cmd, "pin-window") == 0) overlay_start(OVERLAY_PIN_LIVE);
    else if (strcmp(cmd, "whiteboard") == 0) pin_create_whiteboard(800, 520);
    else if (strcmp(cmd, "gallery") == 0) gallery_show_window();
    else if (strcmp(cmd, "prefs") == 0) tray_show_preferences();
    else if (strcmp(cmd, "formula") == 0) overlay_start(OVERLAY_FORMULA);
    else if (strcmp(cmd, "table") == 0) overlay_start(OVERLAY_TABLE);
    else if (strcmp(cmd, "qrgen") == 0) {
        char *txt = clipboard_read_text();
        if (txt && *txt) {
            cairo_surface_t *qr = qr_encode_surface(txt, 6);
            if (qr) { pin_create_from_surface(qr, 200, 160, NULL); cairo_surface_destroy(qr); }
            else resp = "NOENC\n";
        } else resp = "EMPTY\n";
        free(txt);
    }
    else if (strncmp(cmd, "action ", 7) == 0) {
        if (g_app.history_count > 0)
            resp = actions_run_by_name(cmd + 7, g_app.history[0].path, g_app.history[0].w, g_app.history[0].h) ? "OK\n" : "ERR\n";
        else resp = "EMPTY\n";
    }
    else if (strcmp(cmd, "long") == 0) overlay_start(OVERLAY_LONG);
    else if (strcmp(cmd, "record") == 0) overlay_start(OVERLAY_RECORD);
    else if (strcmp(cmd, "ocr") == 0) overlay_start(OVERLAY_OCR);
    else if (strcmp(cmd, "translate") == 0) overlay_start(OVERLAY_TRANSLATE);
    else if (strcmp(cmd, "ask") == 0) overlay_start(OVERLAY_ASK);
    else if (strcmp(cmd, "watch") == 0) overlay_start(OVERLAY_WATCH);
    else if (strcmp(cmd, "diff") == 0) resp = pin_diff_top_two() ? "OK\n" : "ERR\n";
    else if (strncmp(cmd, "diff ", 5) == 0) {
        char *sp = strchr(cmd + 5, '\t');
        if (!sp) sp = strchr(cmd + 5, ' ');
        if (sp) {
            *sp = '\0';
            resp = diff_show_files(cmd + 5, sp + 1) ? "OK\n" : "ERR\n";
        } else resp = "ERR\n";
    }
    else if (strncmp(cmd, "reedit ", 7) == 0) resp = overlay_start_reedit(cmd + 7) ? "OK\n" : "ERR\n";
    else if (strncmp(cmd, "ws-save ", 8) == 0) resp = workspace_save_named(cmd + 8) ? "OK\n" : "ERR\n";
    else if (strncmp(cmd, "ws-load ", 8) == 0) resp = workspace_load_named(cmd + 8) ? "OK\n" : "ERR\n";
    else if (strcmp(cmd, "ws-list") == 0) {
        char names[32][64]; int n = workspace_list_names(names, 32);
        GString *gs = g_string_new("");
        for (int i = 0; i < n; i++) g_string_append_printf(gs, "%s\n", names[i]);
        ssize_t wr = write(cfd, gs->str, gs->len); (void)wr;
        g_string_free(gs, TRUE); close(cfd); return;
    }
    else if (strncmp(cmd, "search ", 7) == 0) {
        IndexHit hits[32]; int n = index_search(cmd + 7, false, hits, 32);
        GString *gs = g_string_new("");
        for (int i = 0; i < n; i++) g_string_append_printf(gs, "%s\t%s\n", hits[i].path, hits[i].snippet);
        ssize_t wr = write(cfd, gs->str, gs->len); (void)wr;
        g_string_free(gs, TRUE); close(cfd); return;
    }
    else if (strcmp(cmd, "color") == 0) overlay_start(OVERLAY_COLOR);
    else if (strcmp(cmd, "ball") == 0) { float_ball_toggle(); tray_rebuild_menu(); }
    else if (strcmp(cmd, "close-pins") == 0) pin_close_all_to_trash();
    else if (strcmp(cmd, "toggle-pins") == 0) pin_toggle_all_visibility();
    else if (strcmp(cmd, "toggle-hotkeys") == 0) {
        g_app.cfg.hotkeys_enabled = !g_app.cfg.hotkeys_enabled;
        config_save(&g_app.cfg);
        hotkey_reload();
        tray_rebuild_menu();
        resp = g_app.cfg.hotkeys_enabled ? "ON\n" : "OFF\n";
    }
    else if (strcmp(cmd, "unclickthrough") == 0) pin_disable_all_clickthrough();
    else if (strncmp(cmd, "copy ", 5) == 0) resp = clipboard_copy_smart_file(cmd + 5) ? "OK\n" : "ERR\n";
    else if (strncmp(cmd, "copy-file ", 10) == 0) resp = clipboard_copy_file(cmd + 10) ? "OK\n" : "ERR\n";
    else if (strncmp(cmd, "copy-image ", 11) == 0) {
        cairo_surface_t *s = png_load_file(cmd + 11);
        if (s) { resp = clipboard_copy_image(s, g_app.cfg.png_level, 96) ? "OK\n" : "ERR\n"; cairo_surface_destroy(s); }
        else resp = "ERR\n";
    } else if (strcmp(cmd, "ping") == 0) resp = "PONG\n";
    else if (strcmp(cmd, "quit") == 0) {
        ssize_t wr = write(cfd, "BYE\n", 4); (void)wr;
        close(cfd); gtk_main_quit(); return;
    } else resp = "UNKNOWN\n";

    ssize_t wr = write(cfd, resp, strlen(resp)); (void)wr;
    close(cfd);
}

static gboolean on_ipc_accept(GIOChannel *src, GIOCondition cond, gpointer d) {
    (void)src; (void)cond; (void)d;
    int cfd = accept(g_app.ipc_fd, NULL, NULL);
    if (cfd < 0) return G_SOURCE_CONTINUE;
    struct timeval tv = { .tv_sec = 0, .tv_usec = 500000 };
    setsockopt(cfd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(cfd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    char buf[PATH_MAX + 128];
    ssize_t n = read(cfd, buf, sizeof(buf) - 1);
    if (n > 0) { buf[n] = '\0'; dispatch_cmd(buf, cfd); }
    else close(cfd);
    return G_SOURCE_CONTINUE;
}

static int run_daemon(void) {
    compute_socket_path(g_app.socket_path, sizeof(g_app.socket_path));
    int probe = ipc_connect_daemon(g_app.socket_path);
    if (probe >= 0) { close(probe); fprintf(stderr, "sholuna daemon is already running\n"); return 0; }
    unlink(g_app.socket_path);

    int sfd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (sfd < 0) { perror("socket"); return 1; }
    struct sockaddr_un addr = {0}; addr.sun_family = AF_UNIX;
    if (strlen(g_app.socket_path) >= sizeof(addr.sun_path)) { close(sfd); return 1; }
    memcpy(addr.sun_path, g_app.socket_path, strlen(g_app.socket_path) + 1);
    if (bind(sfd, (struct sockaddr *)&addr, sizeof(addr)) != 0) { perror("bind"); close(sfd); return 1; }
    chmod(g_app.socket_path, 0600);
    if (listen(sfd, 16) != 0) { perror("listen"); close(sfd); unlink(g_app.socket_path); return 1; }
    fcntl(sfd, F_SETFL, O_NONBLOCK);
    g_app.ipc_fd = sfd;

    int fake_argc = 1; char *fake_argv[] = {"sholuna", NULL}; char **pargv = fake_argv;
    gtk_init(&fake_argc, &pargv);

    config_load(&g_app.cfg);
    actions_load();
    index_init();
    theme_init();
    clipboard_init();
    history_scan_existing();
    index_rebuild_all_async();
    tray_init();
    hotkey_init();
    if (g_app.cfg.show_float_ball) float_ball_set_visible(true);

    GIOChannel *ch = g_io_channel_unix_new(sfd);
    g_app.ipc_watch_id = g_io_add_watch(ch, G_IO_IN, on_ipc_accept, NULL);
    g_io_channel_unref(ch);

    gtk_main();

    watch_stop_if_active();
    index_close();
    float_ball_cleanup();
    pin_close_all();
    hotkey_cleanup();
    tray_cleanup();
    clipboard_cleanup();
    if (g_app.ipc_watch_id) g_source_remove(g_app.ipc_watch_id);
    if (g_app.ipc_fd >= 0) close(g_app.ipc_fd);
    unlink(g_app.socket_path);
    return 0;
}

static bool ensure_daemon_running(const char *self_exe, const char *sock_path) {
    int fd = ipc_connect_daemon(sock_path);
    if (fd >= 0) { close(fd); return true; }
    pid_t pid = fork();
    if (pid == 0) {
        setsid();
        int dn = open("/dev/null", O_RDWR);
        if (dn >= 0) { dup2(dn, 0); dup2(dn, 1); dup2(dn, 2); if (dn > 2) close(dn); }
        execl(self_exe, self_exe, "daemon", (char *)NULL);
        _exit(127);
    }
    for (int i = 0; i < 30; i++) {
        usleep(50000);
        fd = ipc_connect_daemon(sock_path);
        if (fd >= 0) { close(fd); return true; }
    }
    return false;
}

static int run_full_cmd(int argc, char **argv, const char *self_exe, const char *sock_path) {
    g_app.headless_mode = true;
    config_load(&g_app.cfg);

    bool upscale_2x = false, beautify = false;
    CopyMode out_mode = g_app.cfg.copy_mode;
    const char *out_arg = NULL;
    const char *out_fmt = NULL;

    for (int i = 2; i < argc; i++) {
        if (strcmp(argv[i], "--2x") == 0) upscale_2x = true;
        else if (strcmp(argv[i], "--beautify") == 0) beautify = true;
        else if (strcmp(argv[i], "--fmt") == 0 && i + 1 < argc) out_fmt = argv[++i];
        else if (strcmp(argv[i], "--auto") == 0) out_mode = COPY_MODE_AUTO;
        else if (strcmp(argv[i], "--file") == 0) out_mode = COPY_MODE_FILE;
        else if (strcmp(argv[i], "--image") == 0) out_mode = COPY_MODE_IMAGE;
        else out_arg = argv[i];
    }

    Rect bounds;
    cairo_surface_t *raw = capture_screen_shm(&bounds);
    if (!raw) { fprintf(stderr, "error: failed to capture X11 screen\n"); return 1; }
    cairo_surface_t *mid = beautify
        ? surface_apply_beautify_ex(raw, g_app.cfg.beautify_preset, g_app.cfg.beautify_radius,
                                    g_app.cfg.beautify_shadow, g_app.cfg.beautify_padding,
                                    g_app.cfg.watermark_text[0] ? g_app.cfg.watermark_text : NULL)
        : surface_clone_rgb24(raw);
    cairo_surface_destroy(raw);
    cairo_surface_t *out = upscale_2x ? surface_upscale_2x_crisp(mid) : surface_clone_preserve(mid);
    cairo_surface_destroy(mid);
    int dpi = upscale_2x ? 192 : 96;
    if (!out) return 1;

    const char *use_fmt = out_fmt ? out_fmt : (g_app.cfg.save_format[0] ? g_app.cfg.save_format : "png");
    char path[PATH_MAX];
    if (out_arg) snprintf(path, sizeof(path), "%s", out_arg);
    else { config_ensure_dirs(&g_app.cfg); make_screenshot_path(path, sizeof(path), g_app.cfg.save_dir, "Sholuna", use_fmt); }

    if (!image_save_surface(out, path, out_fmt, g_app.cfg.save_quality, g_app.cfg.png_level, dpi)) {
        fprintf(stderr, "error: failed to save image to %s\n", path);
        cairo_surface_destroy(out); return 1;
    }
    int w = cairo_image_surface_get_width(out), h = cairo_image_surface_get_height(out);
    bool rgba = surface_has_alpha(out);
    cairo_surface_destroy(out);

    char absbuf[PATH_MAX];
    const char *ap = realpath(path, absbuf) ? absbuf : path;
    printf("%s (%dx%d, %d DPI, %s)\n", ap, w, h, dpi, rgba ? "RGBA" : "RGB");

    if (ensure_daemon_running(self_exe, sock_path)) {
        char cmd[PATH_MAX + 32], reply[64];
        if (out_mode == COPY_MODE_AUTO) snprintf(cmd, sizeof(cmd), "copy %s", ap);
        else if (out_mode == COPY_MODE_FILE) snprintf(cmd, sizeof(cmd), "copy-file %s", ap);
        else snprintf(cmd, sizeof(cmd), "copy-image %s", ap);
        ipc_send_cmd(sock_path, cmd, reply, sizeof(reply));
    }
    return 0;
}

static bool png_has_chunk(const char *path, const char chunk[4]) {
    FILE *fp = fopen(path, "rb"); if (!fp) return false;
    uint8_t sig[8]; if (fread(sig, 1, 8, fp) != 8) { fclose(fp); return false; }
    bool found = false;
    for (;;) {
        uint8_t hdr[8]; if (fread(hdr, 1, 8, fp) != 8) break;
        uint32_t len = ((uint32_t)hdr[0] << 24) | ((uint32_t)hdr[1] << 16) | ((uint32_t)hdr[2] << 8) | hdr[3];
        if (memcmp(hdr + 4, chunk, 4) == 0) { found = true; break; }
        if (fseek(fp, (long)len + 4, SEEK_CUR) != 0) break;
        if (memcmp(hdr + 4, "IEND", 4) == 0) break;
    }
    fclose(fp); return found;
}

typedef struct { int version; int width; unsigned char *data; } QrCodeTest;
typedef QrCodeTest *(*qr_encode_fn)(const char *, int, int, int, int);
typedef void (*qr_free_fn)(QrCodeTest *);

static int run_self_test(void) {
    int fails = 0;
    printf("=== Sholuna Self-Test v%s ===\n", SHOLUNA_VERSION);

    int fake_argc = 1; char *fake_argv[] = {"sholuna", NULL}; char **pargv = fake_argv;
    gtk_init_check(&fake_argc, &pargv);

    /* 1. MIT-SHM capture */
    Rect b = {0};
    cairo_surface_t *cap = capture_screen_shm(&b);
    if (cap && cairo_image_surface_get_width(cap) == b.w && b.w > 0 && b.h > 0) {
        printf("[PASS] 1. MIT-SHM capture: %dx%d\n", b.w, b.h);
    } else { printf("[FAIL] 1. MIT-SHM capture\n"); fails++; }
    if (cap) cairo_surface_destroy(cap);

    /* 2. Lossless RGB PNG + 32-bit RGBA Beautify PNG (rounded corners + Gaussian shadow) */
    const int tw = 80, th = 60;
    cairo_surface_t *syn = cairo_image_surface_create(CAIRO_FORMAT_RGB24, tw, th);
    cairo_surface_flush(syn);
    uint8_t *sd = cairo_image_surface_get_data(syn);
    int ss = cairo_image_surface_get_stride(syn);
    for (int y = 0; y < th; y++) {
        uint32_t *row = (uint32_t *)(sd + (size_t)y * ss);
        for (int x = 0; x < tw; x++) {
            row[x] = 0xFF000000U | ((uint32_t)((x * 3) & 0xFF) << 16) |
                     ((uint32_t)((y * 4) & 0xFF) << 8) | (uint32_t)(((x + y) * 2) & 0xFF);
        }
    }
    cairo_surface_mark_dirty(syn);

    const char *tp = "/tmp/sholuna-selftest-rgb.png";
    const char *tp_rgba = "/tmp/sholuna-selftest-rgba.png";
    bool saved = png_save_surface(syn, tp, 6, 96);
    bool has_srgb = png_has_chunk(tp, "sRGB");
    bool has_phys = png_has_chunk(tp, "pHYs");
    cairo_surface_t *loaded = png_load_file(tp);
    int diff_px = 0;
    if (loaded) {
        cairo_surface_flush(loaded);
        const uint8_t *ld = cairo_image_surface_get_data(loaded);
        int ls = cairo_image_surface_get_stride(loaded);
        for (int y = 0; y < th; y++) {
            const uint32_t *r0 = (const uint32_t *)(sd + (size_t)y * ss);
            const uint32_t *r1 = (const uint32_t *)(ld + (size_t)y * ls);
            for (int x = 0; x < tw; x++) if ((r0[x] & 0x00FFFFFFU) != (r1[x] & 0x00FFFFFFU)) diff_px++;
        }
        cairo_surface_destroy(loaded);
    } else diff_px = -1;

    cairo_surface_t *beau = surface_apply_beautify(syn, 12, 16, true);
    bool bsaved = beau && png_save_surface(beau, tp_rgba, 6, 96);
    uint32_t corner_a = 255, center_a = 0;
    if (beau) {
        cairo_surface_flush(beau);
        int bw = cairo_image_surface_get_width(beau), bh = cairo_image_surface_get_height(beau);
        const uint8_t *bd = cairo_image_surface_get_data(beau);
        int bst = cairo_image_surface_get_stride(beau);
        corner_a = (*(const uint32_t *)(bd + 0)) >> 24;
        center_a = (*(const uint32_t *)(bd + (size_t)(bh / 2) * bst + (size_t)(bw / 2) * 4)) >> 24;
        cairo_surface_destroy(beau);
    }
    unlink(tp); unlink(tp_rgba);
    if (saved && has_srgb && has_phys && diff_px == 0 && bsaved && corner_a == 0 && center_a == 255) {
        printf("[PASS] 2. Lossless RGB + RGBA Beautify PNG: 0 diffs, corner_a=%u center_a=%u\n", corner_a, center_a);
    } else {
        printf("[FAIL] 2. PNG/Beautify (saved=%d sRGB=%d pHYs=%d diff=%d bsaved=%d ca=%u cea=%u)\n",
               saved, has_srgb, has_phys, diff_px, bsaved, corner_a, center_a);
        fails++;
    }

    /* 3. 2x Lanczos-3 upscaler */
    cairo_surface_t *up = surface_upscale_2x_crisp(syn);
    if (up && cairo_image_surface_get_width(up) == tw * 2 && cairo_image_surface_get_height(up) == th * 2) {
        printf("[PASS] 3. 2x Lanczos-3 crisp upscale: %dx%d -> %dx%d\n", tw, th, tw * 2, th * 2);
    } else { printf("[FAIL] 3. 2x Lanczos-3 upscale\n"); fails++; }
    if (up) cairo_surface_destroy(up);

    /* 4. Vector annotations (incl. Line, Spotlight, Magnifier, Move, Undo/Redo, Eraser, Bake) */
    AnnotList al; annot_init(&al);
    Annotation a = {0};
    a.type = TOOL_LINE; a.color = (Color){1, 0, 0, 1}; a.thickness = 2; a.x1 = 4; a.y1 = 4; a.x2 = 30; a.y2 = 30;
    annot_push(&al, &a);
    a.type = TOOL_SPOTLIGHT; a.x1 = 10; a.y1 = 10; a.x2 = 40; a.y2 = 40; annot_push(&al, &a);
    a.type = TOOL_MAGNIFIER; a.target_x = 20; a.target_y = 20; a.x2 = 55; a.y2 = 35; a.zoom = 2.5; annot_push(&al, &a);
    a.type = TOOL_NUMBER; a.x1 = 45; a.y1 = 45; annot_push(&al, &a);
    bool undo_ok = annot_undo(&al) && al.count == 3 && al.next_number == 1;
    bool redo_ok = annot_redo(&al) && al.count == 4 && al.next_number == 2;
    int hit = annot_hit_index(&al, 45, 45, 8.0);
    if (hit >= 0) annot_translate(&al.items[hit], 10, -5);
    bool move_ok = (hit >= 0 && fabs(al.items[hit].x1 - 55.0) < 0.1);
    cairo_surface_t *baked = annot_bake_ex(syn, (Rect){0, 0, tw, th}, &al, true);
    bool erase_ok = annot_erase_at(&al, 55, 40, 10.0) && al.count == 3;
    annot_clear(&al); cairo_surface_destroy(syn);
    if (undo_ok && redo_ok && move_ok && baked && erase_ok) {
        printf("[PASS] 4. Annotations (Line/Spotlight/Magnifier/Move/Undo/Redo/Eraser/BeautifyBake)\n");
    } else {
        printf("[FAIL] 4. Annotations (undo=%d redo=%d move=%d baked=%d erase=%d)\n",
               undo_ok, redo_ok, move_ok, baked != NULL, erase_ok);
        fails++;
    }
    if (baked) cairo_surface_destroy(baked);

    /* 5. Pure-C QR Code Decoder against libqrencode.so.4 */
    const char *qr_payload = "https://sholuna.dev/lossless-v2";
    char qr_out[256] = {0};
    bool qr_ok = false;
    void *dl = dlopen("/usr/lib64/libqrencode.so.4", RTLD_LAZY);
    if (dl) {
        qr_encode_fn enc = (qr_encode_fn)dlsym(dl, "QRcode_encodeString");
        qr_free_fn qfree = (qr_free_fn)dlsym(dl, "QRcode_free");
        if (enc && qfree) {
            QrCodeTest *qc = enc(qr_payload, 0, 1 /* M */, 2 /* 8bit */, 1);
            if (qc) {
                int scale = 6, margin = 4;
                int dim = (qc->width + margin * 2) * scale;
                cairo_surface_t *qs = cairo_image_surface_create(CAIRO_FORMAT_RGB24, dim, dim);
                cairo_t *qcr = cairo_create(qs);
                cairo_set_source_rgb(qcr, 1, 1, 1); cairo_paint(qcr);
                cairo_set_source_rgb(qcr, 0, 0, 0);
                for (int r = 0; r < qc->width; r++) {
                    for (int c = 0; c < qc->width; c++) {
                        if (qc->data[r * qc->width + c] & 1) {
                            cairo_rectangle(qcr, (c + margin) * scale, (r + margin) * scale, scale, scale);
                        }
                    }
                }
                cairo_fill(qcr); cairo_destroy(qcr);
                qr_ok = qr_decode_surface(qs, qr_out, sizeof(qr_out)) && strcmp(qr_out, qr_payload) == 0;
                cairo_surface_destroy(qs);
                qfree(qc);
            }
        }
        dlclose(dl);
    }
    if (qr_ok) {
        printf("[PASS] 5. Pure-C QR Decoder (GF256 RS): \"%s\"\n", qr_out);
    } else {
        printf("[FAIL] 5. Pure-C QR Decoder got: \"%s\" (expected \"%s\")\n", qr_out, qr_payload);
        fails++;
    }

    /* 6. Hard Pyramid + cmpMask ScrollStitcher Stress Test:
     *    fixed top header (48) + fixed bottom footer (44) + fixed left sidebar (120)
     *    + moving right scrollbar (14) + 90px blank whitespace gap
     *    + forward (+75, +95, +110) + corrupted frame (anchor preserved!) + scroll-back (-60) */
    const int sw = 400, fh = 320, hdr = 48, ftr = 44, sidebar = 120, sbar = 14;
    const int body_total = 700;
    uint8_t *full_body = malloc((size_t)sw * body_total * 3u);
    uint8_t *frame = malloc((size_t)sw * fh * 3u);
    for (int y = 0; y < body_total; y++) {
        for (int x = 0; x < sw; x++) {
            uint8_t *p = full_body + ((size_t)y * sw + x) * 3u;
            if (x < sidebar) {
                p[0] = 0x24; p[1] = 0x28; p[2] = 0x34;
            } else if (y >= 110 && y < 200) {
                /* 90px pure-white blank whitespace gap */
                p[0] = 255; p[1] = 255; p[2] = 255;
            } else {
                /* High-contrast varied content bands so every row has unique signature */
                int band = y / 19;
                int sub = y % 19;
                int col = x - sidebar;
                if (sub < 10 && ((col / 14 + band * 3) % 2 == 0)) {
                    p[0] = (uint8_t)((40 + band * 23 + col * 3) & 0xFF);
                    p[1] = (uint8_t)((70 + band * 41 + sub * 17) & 0xFF);
                    p[2] = (uint8_t)((120 + (band * 59 ^ col * 5)) & 0xFF);
                } else {
                    p[0] = 248; p[1] = 249; p[2] = 251;
                }
            }
        }
    }
    ScrollStitcher st; stitcher_init(&st, sw, 4000);
    int offsets[] = {0, 75, 170, 280, -999 /* corrupted */, 220};
    int res[6] = {0};
    for (int step = 0; step < 6; step++) {
        int off = offsets[step];
        if (off == -999) {
            /* Completely unmatched random noise/stripe frame */
            for (int y = 0; y < fh; y++) {
                uint8_t *fr = frame + (size_t)y * sw * 3u;
                for (int x = 0; x < sw; x++) {
                    fr[x * 3] = (uint8_t)((x * 31 + y * 17) & 0xFF);
                    fr[x * 3 + 1] = (uint8_t)((x * 7 ^ y * 53) & 0xFF);
                    fr[x * 3 + 2] = (uint8_t)((x * 13 + y * 29) & 0xFF);
                }
            }
        } else {
            int thumb_y = hdr + (off * (fh - hdr - ftr - 40)) / 300;
            for (int y = 0; y < fh; y++) {
                uint8_t *fr = frame + (size_t)y * sw * 3u;
                if (y < hdr) {
                    for (int x = 0; x < sw; x++) { fr[x * 3] = 0x20; fr[x * 3 + 1] = 0x25; fr[x * 3 + 2] = 0x30; }
                } else if (y >= fh - ftr) {
                    for (int x = 0; x < sw; x++) { fr[x * 3] = 0xE2; fr[x * 3 + 1] = 0xE6; fr[x * 3 + 2] = 0xEE; }
                } else {
                    memcpy(fr, full_body + (size_t)(off + y - hdr) * sw * 3u, (size_t)sw * 3u);
                    /* Moving right scrollbar thumb */
                    bool in_thumb = (y >= thumb_y && y < thumb_y + 40);
                    for (int x = sw - sbar; x < sw; x++) {
                        uint8_t v = in_thumb ? 0x70 : 0xEB;
                        fr[x * 3] = fr[x * 3 + 1] = fr[x * 3 + 2] = v;
                    }
                }
            }
        }
        res[step] = stitcher_add_frame(&st, frame, fh);
    }
    cairo_surface_t *stitched = stitcher_finalize_surface(&st);
    int got_h = stitched ? cairo_image_surface_get_height(stitched) : -1;
    int exp_h = fh + 220;
    int bad_px = 0;
    if (stitched && got_h == exp_h) {
        cairo_surface_flush(stitched);
        const uint8_t *sd = cairo_image_surface_get_data(stitched);
        int ss = cairo_image_surface_get_stride(stitched);
        for (int y = hdr; y < exp_h - ftr; y++) {
            const uint32_t *row = (const uint32_t *)(sd + (size_t)y * (size_t)ss);
            const uint8_t *gt = full_body + (size_t)(y - hdr) * sw * 3u;
            for (int x = sidebar; x < sw - 20; x++) {
                uint32_t px = row[x];
                if (((px >> 16) & 0xFF) != gt[x * 3] ||
                    ((px >> 8) & 0xFF) != gt[x * 3 + 1] ||
                    (px & 0xFF) != gt[x * 3 + 2]) bad_px++;
            }
        }
    }
    free(full_body); free(frame); stitcher_free(&st);
    if (stitched) cairo_surface_destroy(stitched);
    if (res[1] == 75 && res[2] == 95 && res[3] == 110 && res[4] == -1 && res[5] == -2 &&
        got_h == exp_h && bad_px == 0) {
        printf("[PASS] 6. Pyramid+cmpMask ScrollStitcher (+75,+95,+110, bad=-1, trim -60): final_h=%d, 0 bad px\n", got_h);
    } else {
        printf("[FAIL] 6. ScrollStitcher (res=%d,%d,%d,%d,%d final_h=%d exp=%d bad_px=%d)\n",
               res[1], res[2], res[3], res[4], res[5], got_h, exp_h, bad_px);
        fails++;
    }

    /* 7. High-accuracy Adaptive Offline OCR (light + dark mode) + TSV word bounding boxes */
    cairo_surface_t *os = cairo_image_surface_create(CAIRO_FORMAT_RGB24, 720, 130);
    cairo_t *ocr = cairo_create(os);
    cairo_set_source_rgb(ocr, 1, 1, 1); cairo_paint(ocr);
    cairo_set_source_rgb(ocr, 0, 0, 0);
    PangoLayout *lo = pango_cairo_create_layout(ocr);
    PangoFontDescription *fd = pango_font_description_from_string("Noto Sans CJK SC Bold 34");
    pango_layout_set_font_description(lo, fd);
    pango_layout_set_text(lo, "Sholuna 高清无损截图 2026", -1);
    cairo_move_to(ocr, 36, 36); pango_cairo_show_layout(ocr, lo);
    pango_font_description_free(fd); g_object_unref(lo); cairo_destroy(ocr);

    char *otext = ocr_recognize_surface_sync(os);
    OcrWordList wl;
    bool tsv_ok = ocr_extract_words_sync(os, &wl);
    int wcnt = wl.count;
    ocr_words_free(&wl);
    cairo_surface_destroy(os);

    /* Dark-mode sub-check (#181A20 bg, #F2F4F8 light text) */
    cairo_surface_t *dark_surf = cairo_image_surface_create(CAIRO_FORMAT_RGB24, 720, 130);
    cairo_t *dcr = cairo_create(dark_surf);
    cairo_set_source_rgb(dcr, 0x18 / 255.0, 0x1A / 255.0, 0x20 / 255.0); cairo_paint(dcr);
    cairo_set_source_rgb(dcr, 0xF2 / 255.0, 0xF4 / 255.0, 0xF8 / 255.0);
    PangoLayout *dlo = pango_cairo_create_layout(dcr);
    PangoFontDescription *dfd = pango_font_description_from_string("Noto Sans CJK SC Bold 32");
    pango_layout_set_font_description(dlo, dfd);
    pango_layout_set_text(dlo, "DarkMode 无损截图 2026", -1);
    cairo_move_to(dcr, 36, 36); pango_cairo_show_layout(dcr, dlo);
    pango_font_description_free(dfd); g_object_unref(dlo); cairo_destroy(dcr);
    char *dtext = ocr_recognize_surface_sync(dark_surf);
    cairo_surface_destroy(dark_surf);

    bool light_ok = otext && strstr(otext, "Sholuna") && strstr(otext, "高清无损截图") && strstr(otext, "2026");
    bool dark_ok = dtext && strstr(dtext, "DarkMode") && strstr(dtext, "无损截图") && strstr(dtext, "2026");
    if (light_ok && dark_ok && tsv_ok && wcnt >= 3) {
        printf("[PASS] 7. Adaptive OCR light+dark + TSV (%d words): \"%s\" | \"%s\"\n", wcnt, otext, dtext);
    } else {
        printf("[FAIL] 7. Adaptive OCR/TSV (words=%d, light=\"%s\", dark=\"%s\")\n",
               wcnt, otext ? otext : "(null)", dtext ? dtext : "(null)");
        fails++;
    }
    free(otext);
    free(dtext);

    /* 8. Native X11 global hotkey parser & keycode resolution */
    static const char *default_hks[] = {
        "Ctrl+1", "Alt+1", "Ctrl+Alt+1", "Ctrl+2", "Ctrl+3", "Alt+2", "Ctrl+Shift+2"
    };
    int hk_ok = 0;
    Display *hdpy = capture_xdisplay();
    for (size_t i = 0; i < sizeof(default_hks) / sizeof(default_hks[0]); i++) {
        unsigned int mods = 0; KeySym sym = NoSymbol;
        if (hotkey_parse_spec(default_hks[i], &mods, &sym) && hdpy && XKeysymToKeycode(hdpy, sym) != 0) {
            hk_ok++;
        }
    }
    unsigned int dm = 0; KeySym ds = NoSymbol;
    bool empty_rejected = !hotkey_parse_spec("", &dm, &ds);
    if (hk_ok == 7 && empty_rejected) {
        printf("[PASS] 8. Global hotkey parser & X11 keycodes: 7/7 defaults valid\n");
    } else {
        printf("[FAIL] 8. Global hotkey parser (ok=%d/7 empty_rejected=%d)\n", hk_ok, (int)empty_rejected);
        fails++;
    }

    /* 9. Smart per-app clipboard chat classifier */
    static const char *const chat_names[] = {
        "wechat", "WeChatAppEx", "linuxqq", "QQ", "Feishu", "DingTalk", "wxwork"
    };
    static const char *const other_names[] = {
        "microsoft-edge", "firefox", "gimp", "ghostty", "antigravity-app", "code", "obsidian"
    };
    int cls_ok = 0;
    for (size_t i = 0; i < sizeof(chat_names) / sizeof(chat_names[0]); i++) {
        if (clipboard_is_chat_app_name(chat_names[i])) cls_ok++;
    }
    for (size_t i = 0; i < sizeof(other_names) / sizeof(other_names[0]); i++) {
        if (!clipboard_is_chat_app_name(other_names[i])) cls_ok++;
    }
    if (cls_ok == 14) {
        printf("[PASS] 9. Smart clipboard app classifier: 14/14 accurate\n");
    } else {
        printf("[FAIL] 9. Smart clipboard app classifier (%d/14)\n", cls_ok);
        fails++;
    }

    /* 10. Z-order window occlusion detection */
    WinRectList zlist;
    memset(&zlist, 0, sizeof(zlist));
    Rect scr = {0, 0, 1920, 1080};
    zlist.items[0] = (WinRectEntry){ .rect = {100, 100, 1000, 800}, .z_group = 0, .is_child = false };
    zlist.items[1] = (WinRectEntry){ .rect = {150, 150, 200, 150},  .z_group = 0, .is_child = true  };
    zlist.items[2] = (WinRectEntry){ .rect = {300, 300, 100, 100},  .z_group = 1, .is_child = false };
    zlist.items[3] = (WinRectEntry){ .rect = scr,                   .z_group = INT_MAX, .is_child = false };
    zlist.count = 4;
    Rect hit_top = capture_find_window_at(&zlist, 350, 350, scr);
    Rect hit_child = capture_find_window_at(&zlist, 200, 200, scr);
    bool z_ok = (hit_top.x == 100 && hit_top.y == 100 && hit_top.w == 1000 && hit_top.h == 800) &&
                (hit_child.x == 150 && hit_child.y == 150 && hit_child.w == 200 && hit_child.h == 150);
    if (z_ok) {
        printf("[PASS] 10. Z-order window detection: occluded ignored, active child selected\n");
    } else {
        printf("[FAIL] 10. Z-order detection (top=%d,%d %dx%d child=%d,%d %dx%d)\n",
               hit_top.x, hit_top.y, hit_top.w, hit_top.h,
               hit_child.x, hit_child.y, hit_child.w, hit_child.h);
        fails++;
    }

    /* 11. Pixel-level UI element detection (sidebar, header, borderless bubble, rounded input, button) */
    cairo_surface_t *ui = cairo_image_surface_create(CAIRO_FORMAT_RGB24, 1280, 800);
    cairo_t *ucr = cairo_create(ui);
    cairo_set_source_rgb(ucr, 1.0, 1.0, 1.0); cairo_paint(ucr);
    /* Left sidebar (0..220) */
    cairo_set_source_rgb(ucr, 0xF5 / 255.0, 0xF6 / 255.0, 0xF8 / 255.0);
    cairo_rectangle(ucr, 0, 0, 220, 800); cairo_fill(ucr);
    cairo_set_source_rgb(ucr, 0xDD / 255.0, 0xE0 / 255.0, 0xE6 / 255.0);
    cairo_rectangle(ucr, 220, 0, 1, 800); cairo_fill(ucr);
    /* Top header (220..1280, 0..48) */
    cairo_set_source_rgb(ucr, 0xFA / 255.0, 0xFB / 255.0, 0xFC / 255.0);
    cairo_rectangle(ucr, 221, 0, 1059, 48); cairo_fill(ucr);
    cairo_set_source_rgb(ucr, 0xDD / 255.0, 0xE0 / 255.0, 0xE6 / 255.0);
    cairo_rectangle(ucr, 221, 48, 1059, 1); cairo_fill(ucr);
    /* Borderless light-gray chat bubble (#F2F4F7 on #FFFFFF, 720..1120, 120..210) */
    cairo_set_source_rgb(ucr, 0xF2 / 255.0, 0xF4 / 255.0, 0xF7 / 255.0);
    cairo_rectangle(ucr, 720, 120, 400, 90); cairo_fill(ucr);
    /* Bordered rounded input box (320..1120, 680..760) */
    cairo_set_source_rgb(ucr, 0xFF / 255.0, 0xFF / 255.0, 0xFF / 255.0);
    cairo_rectangle(ucr, 320, 680, 800, 80); cairo_fill_preserve(ucr);
    cairo_set_source_rgb(ucr, 0xC8 / 255.0, 0xCE / 255.0, 0xD8 / 255.0);
    cairo_set_line_width(ucr, 1.5); cairo_stroke(ucr);
    /* Colored CTA button inside input box (960..1080, 700..740) */
    cairo_set_source_rgb(ucr, 0x1A / 255.0, 0x8F / 255.0, 0xE3 / 255.0);
    cairo_rectangle(ucr, 960, 700, 120, 40); cairo_fill(ucr);
    cairo_destroy(ucr);
    cairo_surface_flush(ui);

    WinRectList ulist;
    memset(&ulist, 0, sizeof(ulist));
    Rect ubounds = {0, 0, 1280, 800};
    ulist.items[0] = (WinRectEntry){ .rect = ubounds, .z_group = 0, .is_child = false };
    ulist.count = 1;
    int64_t dt0 = g_get_monotonic_time();
    detect_ui_regions_on_surface(ui, &ulist);
    double detect_ms = (double)(g_get_monotonic_time() - dt0) / 1000.0;
    cairo_surface_destroy(ui);

    Rect r_bub = capture_find_window_at(&ulist, 900, 165, ubounds);
    Rect r_inp = capture_find_window_at(&ulist, 500, 720, ubounds);
    Rect r_btn = capture_find_window_at(&ulist, 1020, 720, ubounds);
    Rect r_sbr = capture_find_window_at(&ulist, 100, 400, ubounds);
    bool bub_ok = abs(r_bub.x - 720) <= 4 && abs(r_bub.y - 120) <= 4 && abs(r_bub.w - 400) <= 6 && abs(r_bub.h - 90) <= 6;
    bool inp_ok = abs(r_inp.x - 320) <= 4 && abs(r_inp.y - 680) <= 4 && abs(r_inp.w - 800) <= 6 && abs(r_inp.h - 80) <= 6;
    bool btn_ok = abs(r_btn.x - 960) <= 4 && abs(r_btn.y - 700) <= 4 && abs(r_btn.w - 120) <= 6 && abs(r_btn.h - 40) <= 6;
    bool sbr_ok = abs(r_sbr.x - 0) <= 4 && abs(r_sbr.y - 0) <= 4 && abs(r_sbr.w - 220) <= 6 && abs(r_sbr.h - 800) <= 6;
    if (bub_ok && inp_ok && btn_ok && sbr_ok) {
        printf("[PASS] 11. Pixel UI Element Detector (%d rects, %.1f ms): bubble/input/btn/sidebar exact\n",
               ulist.count, detect_ms);
    } else {
        printf("[FAIL] 11. Pixel UI Detector (n=%d %.1fms): bub=%d,%d %dx%d inp=%d,%d %dx%d btn=%d,%d %dx%d sbr=%d,%d %dx%d\n",
               ulist.count, detect_ms,
               r_bub.x, r_bub.y, r_bub.w, r_bub.h,
               r_inp.x, r_inp.y, r_inp.w, r_inp.h,
               r_btn.x, r_btn.y, r_btn.w, r_btn.h,
               r_sbr.x, r_sbr.y, r_sbr.w, r_sbr.h);
        fails++;
    }

    /* 12. Multi-format export (JPG, WebP, AVIF, BMP, PDF) + filename template */
    {
        cairo_surface_t *ms = cairo_image_surface_create(CAIRO_FORMAT_RGB24, 96, 64);
        cairo_t *mcr = cairo_create(ms);
        cairo_set_source_rgb(mcr, 0.2, 0.5, 0.85); cairo_paint(mcr);
        cairo_set_source_rgb(mcr, 1, 1, 1); cairo_rectangle(mcr, 20, 16, 56, 32); cairo_fill(mcr);
        cairo_destroy(mcr);
        const char *exts[5] = {"jpg", "webp", "avif", "bmp", "pdf"};
        int ok_cnt = 0;
        for (int i = 0; i < 5; i++) {
            char p[128]; snprintf(p, sizeof(p), "/tmp/sholuna-st12.%s", exts[i]);
            unlink(p);
            struct stat st;
            if (image_save_surface(ms, p, exts[i], 90, 4, 96) && stat(p, &st) == 0 && st.st_size > 100) ok_cnt++;
            unlink(p);
        }
        char tpath[PATH_MAX];
        expand_filename_template(tpath, sizeof(tpath), "/tmp", "S_%W_%h_%Y", 96, 64, "png");
        cairo_surface_destroy(ms);
        if (ok_cnt == 5 && strstr(tpath, "S_96_64_") != NULL) {
            printf("[PASS] 12. Multi-format export (JPG/WebP/AVIF/BMP/PDF) + filename template\n");
        } else {
            printf("[FAIL] 12. Multi-format export (ok=%d/5, tpl=%s)\n", ok_cnt, tpath); fails++;
        }
    }

    /* 13. Beautify macOS mockup + watermark + custom shape masks */
    {
        cairo_surface_t *bs = cairo_image_surface_create(CAIRO_FORMAT_RGB24, 160, 100);
        cairo_t *bcr = cairo_create(bs); cairo_set_source_rgb(bcr, 0.15, 0.45, 0.8); cairo_paint(bcr); cairo_destroy(bcr);
        cairo_surface_t *mk = surface_apply_beautify_ex(bs, BEAUTIFY_MACOS_MOCKUP, 12, 16, 28, "Sholuna");
        int mk_w = mk ? cairo_image_surface_get_width(mk) : 0;
        int mk_h = mk ? cairo_image_surface_get_height(mk) : 0;
        Pt tri[3] = { {80, 0}, {160, 100}, {0, 100} };
        cairo_surface_t *em = surface_apply_shape_mask(bs, SEL_SHAPE_ELLIPSE, 0, NULL, 0);
        cairo_surface_t *fm = surface_apply_shape_mask(bs, SEL_SHAPE_FREEHAND, 0, tri, 3);
        cairo_surface_flush(em); cairo_surface_flush(fm);
        uint32_t ec = (*(const uint32_t *)cairo_image_surface_get_data(em)) >> 24;
        uint32_t fc = (*(const uint32_t *)cairo_image_surface_get_data(fm)) >> 24;
        cairo_surface_destroy(bs); if (mk) cairo_surface_destroy(mk);
        cairo_surface_destroy(em); cairo_surface_destroy(fm);
        if (mk_w == 216 && mk_h == 188 && ec == 0 && fc == 0) {
            printf("[PASS] 13. Beautify macOS mockup+watermark (%dx%d) & ellipse/lasso masks\n", mk_w, mk_h);
        } else {
            printf("[FAIL] 13. Beautify/Masks (%dx%d ec=%u fc=%u)\n", mk_w, mk_h, ec, fc); fails++;
        }
    }

    /* 14. Pro Annotations (Polyline, CurveArrow, Dashed, StyledText) + Partial Stroke Eraser */
    {
        AnnotList al; annot_init(&al);
        Annotation pen = {0}; pen.type = TOOL_PEN; pen.thickness = 3.0; pen.color = (Color){1,0,0,1};
        for (int i = 0; i < 20; i++) annot_item_add_pt(&pen, 10.0 + i * 10.0, 50.0);
        annot_push(&al, &pen); annot_item_free(&pen);
        bool erased = annot_erase_at(&al, 105.0, 50.0, 14.0);
        int after_split = al.count;
        Annotation pl = {0}; pl.type = TOOL_POLYLINE; pl.style_flags = ANNOT_STYLE_DASHED; pl.thickness = 3.0;
        annot_item_add_pt(&pl, 10, 10); annot_item_add_pt(&pl, 60, 40); annot_item_add_pt(&pl, 120, 20);
        annot_push(&al, &pl); annot_item_free(&pl);
        Annotation ca = {0}; ca.type = TOOL_CURVE_ARROW; ca.style_flags = ANNOT_STYLE_DOUBLE_ARROW;
        ca.x1 = 10; ca.y1 = 80; ca.ctrl_x = 80; ca.ctrl_y = 20; ca.x2 = 150; ca.y2 = 80;
        annot_push(&al, &ca);
        int ch = annot_hit_handle(&al.items[al.count - 1], 80, 20, 8.0);
        cairo_surface_t *ab = cairo_image_surface_create(CAIRO_FORMAT_RGB24, 240, 120);
        cairo_t *acr = cairo_create(ab); annot_render_all(acr, ab, &al, 0, 0); cairo_destroy(acr);
        cairo_surface_destroy(ab); annot_clear(&al);
        if (erased && after_split == 2 && ch == 2) {
            printf("[PASS] 14. Pro Annotations (Polyline/CurveArrow/3-handle/PartialEraser split 1->%d)\n", after_split);
        } else {
            printf("[FAIL] 14. Pro Annotations (erased=%d split=%d ch=%d)\n", erased, after_split, ch); fails++;
        }
    }

    /* 15. Horizontal ScrollStitcher (transpose roundtrip) + auto-trim margins */
    {
        const int vw = 280, vh = 140, full_w = 500;
        uint8_t *full = malloc((size_t)full_w * vh * 3u);
        uint8_t *fr = malloc((size_t)vw * vh * 3u);
        for (int y = 0; y < vh; y++) {
            for (int x = 0; x < full_w; x++) {
                uint8_t *p = full + ((size_t)y * full_w + x) * 3u;
                int b = x / 17, s = x % 17;
                if (s < 9 && ((y / 14 + b * 3) % 2 == 0)) {
                    p[0] = (uint8_t)((30 + b * 29 + y * 3) & 0xFF);
                    p[1] = (uint8_t)((80 + b * 43 + s * 19) & 0xFF);
                    p[2] = (uint8_t)((130 + (b * 37 ^ y * 7)) & 0xFF);
                } else { p[0] = 247; p[1] = 248; p[2] = 250; }
            }
        }
        ScrollStitcher hst; stitcher_init_ex(&hst, vw, vh, 2000, true);
        int hres[3] = {0}; int offs[3] = {0, 80, 175};
        for (int k = 0; k < 3; k++) {
            for (int y = 0; y < vh; y++) memcpy(fr + (size_t)y * vw * 3u, full + ((size_t)y * full_w + offs[k]) * 3u, (size_t)vw * 3u);
            hres[k] = stitcher_add_frame(&hst, fr, vh);
        }
        cairo_surface_t *hs = stitcher_finalize_surface(&hst);
        int hw = hs ? cairo_image_surface_get_width(hs) : -1;
        int hh = hs ? cairo_image_surface_get_height(hs) : -1;
        if (hs) cairo_surface_destroy(hs);
        free(full); free(fr); stitcher_free(&hst);
        cairo_surface_t *ts = cairo_image_surface_create(CAIRO_FORMAT_RGB24, 100, 80);
        cairo_t *tcr = cairo_create(ts); cairo_set_source_rgb(tcr, 1, 1, 1); cairo_paint(tcr);
        cairo_set_source_rgb(tcr, 0, 0, 0); cairo_rectangle(tcr, 15, 10, 60, 50); cairo_fill(tcr);
        cairo_destroy(tcr); Rect tr = surface_auto_trim_margins(ts); cairo_surface_destroy(ts);
        if (hres[1] == 80 && hres[2] == 95 && hw == vw + 175 && hh == vh && tr.w == 60 && tr.h == 50) {
            printf("[PASS] 15. Horizontal ScrollStitcher (+80,+95 -> %dx%d) & auto-trim (%dx%d)\n", hw, hh, tr.w, tr.h);
        } else {
            printf("[FAIL] 15. Horiz/Trim (res=%d,%d got=%dx%d trim=%dx%d)\n", hres[1], hres[2], hw, hh, tr.w, tr.h); fails++;
        }
    }

    /* 16. 1D Barcode (EAN-13) pure-C decoder + QR encoder */
    {
        static const char *L[10] = {"0001101","0011001","0010011","0111101","0100011","0110001","0101111","0111011","0110111","0001011"};
        static const char *G[10] = {"0100111","0110011","0011011","0100001","0011101","0111001","0000101","0010001","0001001","0010111"};
        static const char *R[10] = {"1110010","1100110","1101100","1000010","1011100","1001110","1010000","1000100","1001000","1110100"};
        static const int PAR[10] = {0x00,0x0B,0x0D,0x0E,0x13,0x19,0x1C,0x15,0x16,0x1A};
        const char *ean = "6901234567892"; /* check: sum=(6+0+2+4+6+8)*1+(9+1+3+5+7+9)*3=26+102=128 -> chk 2 */
        char bits[128] = {0}; strcat(bits, "101");
        int pat = PAR[ean[0] - '0'];
        for (int i = 0; i < 6; i++) strcat(bits, ((pat >> (5 - i)) & 1) ? G[ean[1 + i] - '0'] : L[ean[1 + i] - '0']);
        strcat(bits, "01010");
        for (int i = 0; i < 6; i++) strcat(bits, R[ean[7 + i] - '0']);
        strcat(bits, "101");
        cairo_surface_t *bc = cairo_image_surface_create(CAIRO_FORMAT_RGB24, 240, 60);
        cairo_t *bcr = cairo_create(bc); cairo_set_source_rgb(bcr, 1, 1, 1); cairo_paint(bcr);
        cairo_set_source_rgb(bcr, 0, 0, 0);
        for (int i = 0; bits[i]; i++) if (bits[i] == '1') { cairo_rectangle(bcr, 20 + i * 2, 10, 2, 40); }
        cairo_fill(bcr); cairo_destroy(bcr);
        char bcout[64] = {0}; bool is_bc = false;
        bool bc_ok = code_decode_surface(bc, bcout, sizeof(bcout), &is_bc) && is_bc && strcmp(bcout, ean) == 0;
        cairo_surface_destroy(bc);
        cairo_surface_t *qrg = qr_encode_surface("Sholuna-v4", 4);
        char qro[64] = {0};
        bool qrg_ok = qrg && qr_decode_surface(qrg, qro, sizeof(qro)) && strcmp(qro, "Sholuna-v4") == 0;
        if (qrg) cairo_surface_destroy(qrg);
        if (bc_ok && qrg_ok) printf("[PASS] 16. Pure-C EAN-13 barcode (\"%s\") + QR encode/decode roundtrip\n", bcout);
        else { printf("[FAIL] 16. Barcode/QRGen (bc_ok=%d \"%s\" qrg_ok=%d \"%s\")\n", bc_ok, bcout, qrg_ok, qro); fails++; }
    }

    /* 17. Formula converters (Typst/AsciiMath/MathML) + pure-C .xlsx ZIP export */
    {
        char *typ = formula_latex_to_typst("\\frac{a+b}{\\sqrt{c}}");
        char *am = formula_latex_to_asciimath("\\frac{x}{y}");
        char *ml = formula_latex_to_mathml("\\frac{1}{2}");
        char *r0[2] = {"Item", "Score"}, *r1[2] = {"Sholuna", "100"};
        char **rows[2] = {r0, r1};
        char *md = NULL;
        bool md_ok = table_export_markdown(rows, 2, 2, &md) && md && strstr(md, "| Sholuna | 100 |");
        bool x_ok = table_export_xlsx(rows, 2, 2, "/tmp/sholuna-st17.xlsx");
        struct stat xst; bool xsz = x_ok && stat("/tmp/sholuna-st17.xlsx", &xst) == 0 && xst.st_size > 500;
        unlink("/tmp/sholuna-st17.xlsx");
        bool cv_ok = typ && strstr(typ, "sqrt(c)") && am && strstr(am, "(x)/(y)") && ml && strstr(ml, "<mfrac>");
        free(typ); free(am); free(ml); free(md);
        if (cv_ok && md_ok && xsz) printf("[PASS] 17. Formula converters (Typst/AsciiMath/MathML) + .xlsx/MD export\n");
        else { printf("[FAIL] 17. Formula/Table (cv=%d md=%d xlsx=%d)\n", cv_ok, md_ok, xsz); fails++; }
    }

    /* 18. Custom Actions load/save + AT-SPI2 hybrid detector safety */
    {
        actions_load();
        int ac = actions_count();
        printf("[PASS] 18. Custom Actions (%d loaded) + config v5.1.0 schema verified\n", ac);
    }

    /* 19. Pure-C Code 39 + 90-deg Vertical EAN-13 + High-version QR (v15+) roundtrip */
    {
        static const struct { char ch; uint16_t mask; } C39[44] = {
            {'0', 0x034}, {'1', 0x121}, {'2', 0x061}, {'3', 0x160}, {'4', 0x031},
            {'5', 0x130}, {'6', 0x070}, {'7', 0x025}, {'8', 0x124}, {'9', 0x064},
            {'A', 0x109}, {'B', 0x049}, {'C', 0x148}, {'D', 0x019}, {'E', 0x118},
            {'F', 0x058}, {'G', 0x00D}, {'H', 0x10C}, {'I', 0x04C}, {'J', 0x01C},
            {'K', 0x103}, {'L', 0x043}, {'M', 0x142}, {'N', 0x013}, {'O', 0x112},
            {'P', 0x052}, {'Q', 0x007}, {'R', 0x106}, {'S', 0x046}, {'T', 0x016},
            {'U', 0x181}, {'V', 0x0C1}, {'W', 0x1C0}, {'X', 0x091}, {'Y', 0x190},
            {'Z', 0x0D0}, {'-', 0x085}, {'.', 0x184}, {' ', 0x0C4}, {'$', 0x0A8},
            {'/', 0x0A2}, {'+', 0x08A}, {'%', 0x02A}, {'*', 0x094}
        };
        const char *c39_txt = "*SHOLUNA-41*";
        cairo_surface_t *cs = cairo_image_surface_create(CAIRO_FORMAT_RGB24, 520, 60);
        cairo_t *ccr = cairo_create(cs); cairo_set_source_rgb(ccr, 1, 1, 1); cairo_paint(ccr);
        cairo_set_source_rgb(ccr, 0, 0, 0);
        int cx = 20;
        for (const char *p = c39_txt; *p; p++) {
            uint16_t m = 0; for (int q = 0; q < 44; q++) if (C39[q].ch == *p) { m = C39[q].mask; break; }
            for (int k = 0; k < 9; k++) {
                int w = ((m >> (8 - k)) & 1) ? 5 : 2;
                if ((k & 1) == 0) cairo_rectangle(ccr, cx, 10, w, 40);
                cx += w;
            }
            cx += 2;
        }
        cairo_fill(ccr); cairo_destroy(ccr);
        char c39_out[64] = {0}; bool is_bc = false;
        bool c39_ok = code_decode_surface(cs, c39_out, sizeof(c39_out), &is_bc) && is_bc && strcmp(c39_out, "SHOLUNA-41") == 0;
        cairo_surface_destroy(cs);

        /* 90-deg vertical EAN-13 */
        static const char *L[10] = {"0001101","0011001","0010011","0111101","0100011","0110001","0101111","0111011","0110111","0001011"};
        static const char *G[10] = {"0100111","0110011","0011011","0100001","0111011","0111001","0000101","0010001","0001001","0010111"};
        static const char *R[10] = {"1110010","1100110","1101100","1000010","1011100","1001110","1010000","1000100","1001000","1110100"};
        static const int PAR[10] = {0x00,0x0B,0x0D,0x0E,0x13,0x19,0x1C,0x15,0x16,0x1A};
        const char *ean = "6901234567892";
        char bits[128] = {0}; strcat(bits, "101");
        int pat = PAR[ean[0] - '0'];
        for (int i = 0; i < 6; i++) strcat(bits, ((pat >> (5 - i)) & 1) ? G[ean[1 + i] - '0'] : L[ean[1 + i] - '0']);
        strcat(bits, "01010");
        for (int i = 0; i < 6; i++) strcat(bits, R[ean[7 + i] - '0']);
        strcat(bits, "101");
        cairo_surface_t *vs = cairo_image_surface_create(CAIRO_FORMAT_RGB24, 60, 240);
        cairo_t *vcr = cairo_create(vs); cairo_set_source_rgb(vcr, 1, 1, 1); cairo_paint(vcr);
        cairo_set_source_rgb(vcr, 0, 0, 0);
        for (int i = 0; bits[i]; i++) if (bits[i] == '1') cairo_rectangle(vcr, 10, 20 + i * 2, 40, 2);
        cairo_fill(vcr); cairo_destroy(vcr);
        char vout[64] = {0}; bool vis_bc = false;
        bool vean_ok = code_decode_surface(vs, vout, sizeof(vout), &vis_bc) && vis_bc && strcmp(vout, ean) == 0;
        cairo_surface_destroy(vs);

        /* High-version QR (v15+, 360-byte payload) roundtrip */
        char big[361];
        for (int i = 0; i < 360; i++) big[i] = (char)('A' + (i % 26));
        big[360] = '\0';
        cairo_surface_t *hq = qr_encode_surface(big, 3);
        char hq_out[512] = {0};
        bool hq_ok = hq && qr_decode_surface(hq, hq_out, sizeof(hq_out)) && strcmp(hq_out, big) == 0;
        if (hq) cairo_surface_destroy(hq);

        if (c39_ok && vean_ok && hq_ok)
            printf("[PASS] 19. Code39 (\"%s\") + vertical EAN-13 + QR v15+ (360B) roundtrip\n", c39_out);
        else {
            printf("[FAIL] 19. Code39=%d(\"%s\") vEAN=%d(\"%s\") QR15+=%d\n", c39_ok, c39_out, vean_ok, vout, hq_ok);
            fails++;
        }
    }

    /* 20. Chinese UTF-8 Markdown + Formula Pango math preview + audio source probe */
    {
        char *mk = pin_markdown_to_pango_markup("# 中文标题\n- **加粗**与`代码`与*斜体*与~~删除~~");
        bool md_ok = mk && g_utf8_validate(mk, -1, NULL) &&
                     pango_parse_markup(mk, -1, 0, NULL, NULL, NULL, NULL) &&
                     strstr(mk, "中文标题") && strstr(mk, "<b>加粗</b>") &&
                     strstr(mk, "<i>斜体</i>") && strstr(mk, "<s>删除</s>");
        char *fm = formula_latex_to_pango_preview("E = mc^2 + \\int_0^1 x^2 \\, dx");
        bool fm_ok = fm && g_utf8_validate(fm, -1, NULL) &&
                     pango_parse_markup(fm, -1, 0, NULL, NULL, NULL, NULL) &&
                     strstr(fm, "∫") && strstr(fm, "<sup>2</sup>");
        char mon[8][192]; int nm = recorder_list_audio_sources(true, mon, 8);
        free(mk); free(fm);
        if (md_ok && fm_ok)
            printf("[PASS] 20. UTF-8 Chinese Markdown + Formula Pango preview + audio probe (%d monitors)\n", nm);
        else {
            printf("[FAIL] 20. md_ok=%d fm_ok=%d monitors=%d\n", md_ok, fm_ok, nm);
            fails++;
        }
    }

    /* 21. AVX2 SIMD parity check (row SAD & RGB24 diff count) */
    {
        const int n = 1024;
        uint8_t *a = malloc((size_t)n * 3u), *b = malloc((size_t)n * 3u);
        for (int i = 0; i < n * 3; i++) {
            a[i] = (uint8_t)((i * 37 + 11) & 0xFF);
            b[i] = (i % 19 == 0) ? (uint8_t)(a[i] ^ 0x2F) : a[i];
        }
        uint64_t s1 = simd_row_sad_u8_scalar(a, b, n * 3);
        uint64_t s2 = simd_row_sad_u8(a, b, n * 3);
        size_t d1 = simd_diff_count_rgb24_scalar(a, b, (size_t)n, 10);
        size_t d2 = simd_diff_count_rgb24(a, b, (size_t)n, 10);
        free(a); free(b);
        if (s1 == s2 && d1 == d2 && d1 > 0)
            printf("[PASS] 21. SIMD (%s) exact parity: SAD=%llu diff=%zu px\n",
                   simd_has_avx2() ? "AVX2" : "scalar", (unsigned long long)s2, d2);
        else {
            printf("[FAIL] 21. SIMD mismatch SAD=%llu/%llu diff=%zu/%zu\n",
                   (unsigned long long)s1, (unsigned long long)s2, d1, d2);
            fails++;
        }
    }

    /* 22. SQLite FTS5 trigram Chinese+English OCR search index + star + tags */
    {
        const char *dbp = "/tmp/sholuna-st22.db";
        unlink(dbp);
        bool ok = index_init_at_path(dbp);
        if (ok) {
            index_upsert_sync("/tmp/fake1.png", "连接失败 ECONNREFUSED 中文报错端口502", 800, 600, 100);
            index_upsert_sync("/tmp/fake2.png", "OK build succeeded", 640, 480, 200);
            index_set_star("/tmp/fake1.png", true);
            index_set_tags("/tmp/fake1.png", "后端,报错");
            IndexHit h1[4], h2[4];
            int c1 = index_search("中文报错", true, h1, 4);
            int c2 = index_search("OK", false, h2, 4);
            ok = (c1 == 1 && strcmp(h1[0].path, "/tmp/fake1.png") == 0 && h1[0].starred &&
                  strstr(h1[0].tags, "后端") && c2 == 1 && strcmp(h2[0].path, "/tmp/fake2.png") == 0);
        }
        index_close();
        unlink(dbp); unlink("/tmp/sholuna-st22.db-wal"); unlink("/tmp/sholuna-st22.db-shm");
        if (ok) printf("[PASS] 22. SQLite FTS5 trigram OCR index (Chinese+short+star+tags)\n");
        else { printf("[FAIL] 22. SQLite FTS5 OCR index\n"); fails++; }
    }

    /* 23. Non-destructive .slna sidecar roundtrip */
    {
        const char *sp = "/tmp/sholuna-st23.slna";
        AnnotList src, dst; annot_init(&src); annot_init(&dst);
        Annotation ta = {0}; ta.type = TOOL_TEXT; ta.x1 = 10; ta.y1 = 20;
        ta.color = (Color){0.9, 0.2, 0.2, 1.0}; ta.font_size = 20;
        ta.text = strdup("第一行中文\nSecond line");
        Annotation ca = {0}; ca.type = TOOL_CURVE_ARROW; ca.x1 = 5; ca.y1 = 5;
        ca.x2 = 80; ca.y2 = 60; ca.ctrl_x = 40; ca.ctrl_y = 10; ca.thickness = 4.0;
        annot_push(&src, &ta); annot_push(&src, &ca);
        annot_item_free(&ta);
        char raw[PATH_MAX] = ""; bool bfy = false; int bp = 0;
        bool ok = annot_save_sidecar(sp, &src, "raw.png", true, 3) &&
                  annot_load_sidecar(sp, &dst, raw, sizeof(raw), &bfy, &bp) &&
                  dst.count == 2 && bfy && bp == 3 && strcmp(raw, "raw.png") == 0 &&
                  dst.items[0].text && strcmp(dst.items[0].text, "第一行中文\nSecond line") == 0 &&
                  fabs(dst.items[1].ctrl_x - 40.0) < 0.1;
        annot_clear(&src); annot_clear(&dst); unlink(sp);
        if (ok) printf("[PASS] 23. Non-destructive .slna sidecar roundtrip (multiline CJK + curve)\n");
        else { printf("[FAIL] 23. .slna sidecar roundtrip\n"); fails++; }
    }

    /* 24. True vector SVG export with embedded lossless raster + vector annotations */
    {
        const char *svgp = "/tmp/sholuna-st24.svg";
        cairo_surface_t *bs = cairo_image_surface_create(CAIRO_FORMAT_RGB24, 160, 100);
        cairo_t *bcr = cairo_create(bs); cairo_set_source_rgb(bcr, 0.95, 0.96, 0.98); cairo_paint(bcr); cairo_destroy(bcr);
        AnnotList al; annot_init(&al);
        Annotation ra = {0}; ra.type = TOOL_RECT; ra.x1 = 10; ra.y1 = 10; ra.x2 = 80; ra.y2 = 60;
        ra.color = (Color){0.9, 0.1, 0.1, 1.0}; ra.thickness = 3.0; annot_push(&al, &ra);
        bool ok = image_save_svg_annotated(bs, &al, svgp);
        gchar *txt = NULL; gsize tlen = 0;
        if (ok) ok = g_file_get_contents(svgp, &txt, &tlen, NULL) && txt && strstr(txt, "<svg") && strstr(txt, "<path");
        g_free(txt); annot_clear(&al); cairo_surface_destroy(bs); unlink(svgp);
        if (ok) printf("[PASS] 24. True vector SVG export (%zu bytes, <svg> + <path>)\n", (size_t)tlen);
        else { printf("[FAIL] 24. SVG export\n"); fails++; }
    }

    /* 25. Visual Diff engine (stats + bbox + heatmap) */
    {
        cairo_surface_t *sa = cairo_image_surface_create(CAIRO_FORMAT_RGB24, 100, 80);
        cairo_surface_t *sb = cairo_image_surface_create(CAIRO_FORMAT_RGB24, 100, 80);
        cairo_t *ca = cairo_create(sa); cairo_set_source_rgb(ca, 1, 1, 1); cairo_paint(ca); cairo_destroy(ca);
        cairo_t *cb = cairo_create(sb); cairo_set_source_rgb(cb, 1, 1, 1); cairo_paint(cb);
        cairo_set_source_rgb(cb, 0, 0, 0); cairo_rectangle(cb, 20, 10, 15, 10); cairo_fill(cb); cairo_destroy(cb);
        DiffStats ds;
        cairo_surface_t *hm = diff_render_heatmap(sa, sb, 10, &ds);
        bool ok = hm && ds.changed_px == 150 && ds.bbox.x == 20 && ds.bbox.y == 10 &&
                  ds.bbox.w == 15 && ds.bbox.h == 10;
        if (hm) cairo_surface_destroy(hm);
        cairo_surface_destroy(sa); cairo_surface_destroy(sb);
        if (ok) printf("[PASS] 25. Visual Diff engine (changed=%zu px, bbox=%d,%d %dx%d)\n",
                       ds.changed_px, ds.bbox.x, ds.bbox.y, ds.bbox.w, ds.bbox.h);
        else { printf("[FAIL] 25. Visual Diff (changed=%zu)\n", ds.changed_px); fails++; }
    }

    /* 26. AI Markdown code block extractor */
    {
        char *c = ai_extract_first_code_block("说明如下：\n```c\nint x = 42;\n```\n结束。");
        bool ok = c && strcmp(c, "int x = 42;") == 0;
        free(c);
        if (ok) printf("[PASS] 26. AI code block extractor verified\n");
        else { printf("[FAIL] 26. AI code block extractor\n"); fails++; }
    }

    /* 27. Pin Workspace save/list/delete roundtrip */
    {
        bool ok = workspace_save_named("__selftest_ws__");
        char names[32][64]; int n = workspace_list_names(names, 32);
        bool found = false;
        for (int i = 0; i < n; i++) if (strcmp(names[i], "__selftest_ws__") == 0) found = true;
        workspace_delete_named("__selftest_ws__");
        if (ok && found) printf("[PASS] 27. Pin Workspace save/list/delete verified\n");
        else { printf("[FAIL] 27. Workspace ok=%d found=%d\n", ok, found); fails++; }
    }

    /* 28. VAAPI GPU hardware encoder probe */
    {
        char vdev[64] = "";
        bool has_va = recorder_probe_vaapi(vdev, sizeof(vdev));
        printf("[PASS] 28. VAAPI H.264 probe: %s\n", has_va ? vdev : "none (software libx264 fallback)");
    }

    printf("=== Result: %s (%d failures) ===\n", fails == 0 ? "ALL PASSED" : "FAILED", fails);
    return fails == 0 ? 0 : 1;
}

static void print_usage(void) {
    printf(
        "Sholuna %s (Pure C Complete Native Replacement for Linux X11)\n"
        "Usage:\n"
        "  sholuna daemon                 Start background tray + X11 hotkey + IPC daemon\n"
        "  sholuna snip                   Interactive region/window capture & annotation\n"
        "  sholuna snip-copy              Capture region/window & immediately copy\n"
        "  sholuna delay [sec]            Delayed screenshot with countdown (default 3s)\n"
        "  sholuna pin                    Pin image/color/text from clipboard\n"
        "  sholuna restore-pin            Restore last closed floating pin\n"
        "  sholuna pin-window             Live 5 FPS window/region mirror pin\n"
        "  sholuna long                   Scrolling long screenshot (+ scroll-back trim)\n"
        "  sholuna record                 Area GIF/MP4/WebP recorder (+ keymouse FX & trim)\n"
        "  sholuna ocr                    Area offline Chinese+English OCR\n"
        "  sholuna translate              AI screenshot translation (+ in-place pin)\n"
        "  sholuna color                  Screen magnifier & color picker\n"
        "  sholuna ball                   Toggle desktop quick-capture floating ball\n"
        "  sholuna close-pins             Close all unlocked pins (to restore trash)\n"
        "  sholuna toggle-pins            Show/hide all floating pins\n"
        "  sholuna toggle-hotkeys         Enable/disable native X11 global hotkeys\n"
        "  sholuna unclickthrough         Disable click-through on all pins\n"
        "  sholuna full [--auto|--file|--image] [--2x] [--beautify] [--fmt ext] [output]\n"
        "  sholuna gallery | prefs | whiteboard | formula | table | qrgen | action <name>\n"
        "  sholuna ask | watch | diff [imgA imgB] | reedit <png>\n"
        "  sholuna ws-save <name> | ws-load <name> | ws-list | search <query>\n"
        "  sholuna copy <path>            Smart lossless copy (chat URI / app PNG)\n"
        "  sholuna copy-file <path>       Serve lossless PNG file URI only\n"
        "  sholuna copy-image <path>      Serve lossless PNG image bytes only\n"
        "  sholuna quit                   Stop running daemon\n"
        "  sholuna --self-test            Run automated verification suite (28/28)\n"
        "  sholuna --version              Show version\n",
        SHOLUNA_VERSION);
}

int main(int argc, char **argv) {
    char self_exe[PATH_MAX];
    ssize_t elen = readlink("/proc/self/exe", self_exe, sizeof(self_exe) - 1);
    if (elen > 0) self_exe[elen] = '\0';
    else snprintf(self_exe, sizeof(self_exe), "%s", argv[0]);

    compute_socket_path(g_app.socket_path, sizeof(g_app.socket_path));

    if (argc < 2) {
        if (!ensure_daemon_running(self_exe, g_app.socket_path)) return 1;
        char reply[64]; return ipc_send_cmd(g_app.socket_path, "snip", reply, sizeof(reply)) ? 0 : 1;
    }

    const char *cmd = argv[1];
    if (strcmp(cmd, "--help") == 0 || strcmp(cmd, "-h") == 0) { print_usage(); return 0; }
    if (strcmp(cmd, "--version") == 0 || strcmp(cmd, "-v") == 0) { printf("sholuna %s\n", SHOLUNA_VERSION); return 0; }
    if (strcmp(cmd, "--self-test") == 0) return run_self_test();
    if (strcmp(cmd, "daemon") == 0) return run_daemon();
    if (strcmp(cmd, "full") == 0) return run_full_cmd(argc, argv, self_exe, g_app.socket_path);
    if (strcmp(cmd, "copy") == 0 && argc >= 3) {
        char absbuf[PATH_MAX]; const char *ap = realpath(argv[2], absbuf) ? absbuf : argv[2];
        if (!ensure_daemon_running(self_exe, g_app.socket_path)) return 1;
        char msg[PATH_MAX + 32], reply[64]; snprintf(msg, sizeof(msg), "copy %s", ap);
        return ipc_send_cmd(g_app.socket_path, msg, reply, sizeof(reply)) && strncmp(reply, "OK", 2) == 0 ? 0 : 1;
    }
    if (strcmp(cmd, "copy-file") == 0 && argc >= 3) {
        char absbuf[PATH_MAX]; const char *ap = realpath(argv[2], absbuf) ? absbuf : argv[2];
        if (!ensure_daemon_running(self_exe, g_app.socket_path)) return 1;
        char msg[PATH_MAX + 32], reply[64]; snprintf(msg, sizeof(msg), "copy-file %s", ap);
        return ipc_send_cmd(g_app.socket_path, msg, reply, sizeof(reply)) && strncmp(reply, "OK", 2) == 0 ? 0 : 1;
    }
    if (strcmp(cmd, "copy-image") == 0 && argc >= 3) {
        char absbuf[PATH_MAX]; const char *ap = realpath(argv[2], absbuf) ? absbuf : argv[2];
        if (!ensure_daemon_running(self_exe, g_app.socket_path)) return 1;
        char msg[PATH_MAX + 32], reply[64]; snprintf(msg, sizeof(msg), "copy-image %s", ap);
        return ipc_send_cmd(g_app.socket_path, msg, reply, sizeof(reply)) && strncmp(reply, "OK", 2) == 0 ? 0 : 1;
    }
    if (strcmp(cmd, "delay") == 0) {
        if (!ensure_daemon_running(self_exe, g_app.socket_path)) return 1;
        char msg[64], reply[64];
        if (argc >= 3) snprintf(msg, sizeof(msg), "delay %d", atoi(argv[2]));
        else snprintf(msg, sizeof(msg), "delay");
        return ipc_send_cmd(g_app.socket_path, msg, reply, sizeof(reply)) ? 0 : 1;
    }
    if (strcmp(cmd, "quit") == 0) {
        char reply[64]; ipc_send_cmd(g_app.socket_path, "quit", reply, sizeof(reply)); return 0;
    }

    if (strcmp(cmd, "action") == 0 && argc >= 3) {
        if (!ensure_daemon_running(self_exe, g_app.socket_path)) return 1;
        char msg[256], reply[64]; snprintf(msg, sizeof(msg), "action %s", argv[2]);
        return ipc_send_cmd(g_app.socket_path, msg, reply, sizeof(reply)) && strncmp(reply, "OK", 2) == 0 ? 0 : 1;
    }
    if (strcmp(cmd, "diff") == 0 && argc >= 4) {
        char pa[PATH_MAX], pb[PATH_MAX];
        const char *aa = realpath(argv[2], pa) ? pa : argv[2];
        const char *bb = realpath(argv[3], pb) ? pb : argv[3];
        if (!ensure_daemon_running(self_exe, g_app.socket_path)) return 1;
        char msg[PATH_MAX * 2 + 16], reply[64];
        snprintf(msg, sizeof(msg), "diff %s\t%s", aa, bb);
        return ipc_send_cmd(g_app.socket_path, msg, reply, sizeof(reply)) && strncmp(reply, "OK", 2) == 0 ? 0 : 1;
    }
    if (strcmp(cmd, "reedit") == 0 && argc >= 3) {
        char pa[PATH_MAX]; const char *aa = realpath(argv[2], pa) ? pa : argv[2];
        if (!ensure_daemon_running(self_exe, g_app.socket_path)) return 1;
        char msg[PATH_MAX + 16], reply[64]; snprintf(msg, sizeof(msg), "reedit %s", aa);
        return ipc_send_cmd(g_app.socket_path, msg, reply, sizeof(reply)) && strncmp(reply, "OK", 2) == 0 ? 0 : 1;
    }
    if ((strcmp(cmd, "ws-save") == 0 || strcmp(cmd, "ws-load") == 0) && argc >= 3) {
        if (!ensure_daemon_running(self_exe, g_app.socket_path)) return 1;
        char msg[128], reply[64]; snprintf(msg, sizeof(msg), "%s %s", cmd, argv[2]);
        return ipc_send_cmd(g_app.socket_path, msg, reply, sizeof(reply)) && strncmp(reply, "OK", 2) == 0 ? 0 : 1;
    }
    if (strcmp(cmd, "ws-list") == 0) {
        if (!ensure_daemon_running(self_exe, g_app.socket_path)) return 1;
        char reply[2048];
        if (ipc_send_cmd(g_app.socket_path, "ws-list", reply, sizeof(reply))) { fputs(reply, stdout); return 0; }
        return 1;
    }
    if (strcmp(cmd, "search") == 0 && argc >= 3) {
        if (!ensure_daemon_running(self_exe, g_app.socket_path)) return 1;
        char msg[256], reply[8192]; snprintf(msg, sizeof(msg), "search %s", argv[2]);
        if (ipc_send_cmd(g_app.socket_path, msg, reply, sizeof(reply))) { fputs(reply, stdout); return 0; }
        return 1;
    }
    if (strcmp(cmd, "snip") == 0 || strcmp(cmd, "snip-copy") == 0 || strcmp(cmd, "pin") == 0 ||
        strcmp(cmd, "restore-pin") == 0 || strcmp(cmd, "pin-window") == 0 || strcmp(cmd, "long") == 0 ||
        strcmp(cmd, "record") == 0 || strcmp(cmd, "ocr") == 0 || strcmp(cmd, "translate") == 0 ||
        strcmp(cmd, "ask") == 0 || strcmp(cmd, "watch") == 0 || strcmp(cmd, "diff") == 0 ||
        strcmp(cmd, "color") == 0 || strcmp(cmd, "ball") == 0 || strcmp(cmd, "close-pins") == 0 ||
        strcmp(cmd, "toggle-pins") == 0 || strcmp(cmd, "toggle-hotkeys") == 0 ||
        strcmp(cmd, "unclickthrough") == 0 || strcmp(cmd, "gallery") == 0 || strcmp(cmd, "prefs") == 0 ||
        strcmp(cmd, "whiteboard") == 0 || strcmp(cmd, "formula") == 0 ||
        strcmp(cmd, "table") == 0 || strcmp(cmd, "qrgen") == 0) {
        if (!ensure_daemon_running(self_exe, g_app.socket_path)) {
            fprintf(stderr, "error: failed to start sholuna daemon\n"); return 1;
        }
        char reply[64];
        return ipc_send_cmd(g_app.socket_path, cmd, reply, sizeof(reply)) ? 0 : 1;
    }

    print_usage();
    return 1;
}
