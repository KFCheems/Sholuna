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
    else if (strcmp(cmd, "long") == 0) overlay_start(OVERLAY_LONG);
    else if (strcmp(cmd, "record") == 0) overlay_start(OVERLAY_RECORD);
    else if (strcmp(cmd, "ocr") == 0) overlay_start(OVERLAY_OCR);
    else if (strcmp(cmd, "translate") == 0) overlay_start(OVERLAY_TRANSLATE);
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
    theme_init();
    clipboard_init();
    history_scan_existing();
    tray_init();
    hotkey_init();
    if (g_app.cfg.show_float_ball) float_ball_set_visible(true);

    GIOChannel *ch = g_io_channel_unix_new(sfd);
    g_app.ipc_watch_id = g_io_add_watch(ch, G_IO_IN, on_ipc_accept, NULL);
    g_io_channel_unref(ch);

    gtk_main();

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

    for (int i = 2; i < argc; i++) {
        if (strcmp(argv[i], "--2x") == 0) upscale_2x = true;
        else if (strcmp(argv[i], "--beautify") == 0) beautify = true;
        else if (strcmp(argv[i], "--auto") == 0) out_mode = COPY_MODE_AUTO;
        else if (strcmp(argv[i], "--file") == 0) out_mode = COPY_MODE_FILE;
        else if (strcmp(argv[i], "--image") == 0) out_mode = COPY_MODE_IMAGE;
        else out_arg = argv[i];
    }

    Rect bounds;
    cairo_surface_t *raw = capture_screen_shm(&bounds);
    if (!raw) { fprintf(stderr, "error: failed to capture X11 screen\n"); return 1; }
    cairo_surface_t *mid = beautify
        ? surface_apply_beautify(raw, g_app.cfg.beautify_radius, g_app.cfg.beautify_shadow, g_app.cfg.beautify_transparent)
        : surface_clone_rgb24(raw);
    cairo_surface_destroy(raw);
    cairo_surface_t *out = upscale_2x ? surface_upscale_2x_crisp(mid) : surface_clone_preserve(mid);
    cairo_surface_destroy(mid);
    int dpi = upscale_2x ? 192 : 96;
    if (!out) return 1;

    char path[PATH_MAX];
    if (out_arg) snprintf(path, sizeof(path), "%s", out_arg);
    else { config_ensure_dirs(&g_app.cfg); make_screenshot_path(path, sizeof(path), g_app.cfg.save_dir, "Sholuna", "png"); }

    if (!png_save_surface(out, path, g_app.cfg.png_level, dpi)) {
        fprintf(stderr, "error: failed to save PNG to %s\n", path);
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
        "  sholuna full [--auto|--file|--image] [--2x] [--beautify] [output.png]\n"
        "  sholuna copy <path>            Smart lossless copy (chat URI / app PNG)\n"
        "  sholuna copy-file <path>       Serve lossless PNG file URI only\n"
        "  sholuna copy-image <path>      Serve lossless PNG image bytes only\n"
        "  sholuna quit                   Stop running daemon\n"
        "  sholuna --self-test            Run automated verification suite (11/11)\n"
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

    if (strcmp(cmd, "snip") == 0 || strcmp(cmd, "snip-copy") == 0 || strcmp(cmd, "pin") == 0 ||
        strcmp(cmd, "restore-pin") == 0 || strcmp(cmd, "pin-window") == 0 || strcmp(cmd, "long") == 0 ||
        strcmp(cmd, "record") == 0 || strcmp(cmd, "ocr") == 0 || strcmp(cmd, "translate") == 0 ||
        strcmp(cmd, "color") == 0 || strcmp(cmd, "ball") == 0 || strcmp(cmd, "close-pins") == 0 ||
        strcmp(cmd, "toggle-pins") == 0 || strcmp(cmd, "toggle-hotkeys") == 0 ||
        strcmp(cmd, "unclickthrough") == 0) {
        if (!ensure_daemon_running(self_exe, g_app.socket_path)) {
            fprintf(stderr, "error: failed to start sholuna daemon\n"); return 1;
        }
        char reply[64];
        return ipc_send_cmd(g_app.socket_path, cmd, reply, sizeof(reply)) ? 0 : 1;
    }

    print_usage();
    return 1;
}
