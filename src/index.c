#include "sholuna.h"

#include <sqlite3.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

typedef struct {
    sqlite3 *db;
    GMutex mu;
    GAsyncQueue *queue;
    GThread *worker;
    volatile gint stop_flag;
    /* Cached prepared statements: prepared once, reset+rebound on every reuse */
    sqlite3_stmt *stmt_fts_del;
    sqlite3_stmt *stmt_fts_ins;
    sqlite3_stmt *stmt_upsert;
    sqlite3_stmt *stmt_sel_tags;
    sqlite3_stmt *stmt_sel_mtime;
    sqlite3_stmt *stmt_get_meta;
    sqlite3_stmt *stmt_count_idx;
} IndexState;

static IndexState g_idx = {0};
static bool g_idx_mu_init = false;

static void ensure_mu(void) {
    if (!g_idx_mu_init) { g_mutex_init(&g_idx.mu); g_idx_mu_init = true; }
}

/* Lazy prepare + reset/clear on reuse. Caller must hold g_idx.mu. */
static sqlite3_stmt *idx_stmt(sqlite3_stmt **slot, const char *sql) {
    if (!g_idx.db) return NULL;
    if (*slot) {
        sqlite3_reset(*slot);
        sqlite3_clear_bindings(*slot);
        return *slot;
    }
    if (sqlite3_prepare_v2(g_idx.db, sql, -1, slot, NULL) != SQLITE_OK) {
        *slot = NULL;
        return NULL;
    }
    return *slot;
}

static bool has_image_ext(const char *path) {
    const char *dot = strrchr(path, '.');
    if (!dot) return false;
    return strcasecmp(dot, ".png") == 0 || strcasecmp(dot, ".jpg") == 0 ||
           strcasecmp(dot, ".jpeg") == 0 || strcasecmp(dot, ".webp") == 0 ||
           strcasecmp(dot, ".bmp") == 0 || strcasecmp(dot, ".avif") == 0;
}

static void fts_sync_row_locked(const char *path, const char *ocr_text, const char *tags) {
    sqlite3_stmt *del = idx_stmt(&g_idx.stmt_fts_del, "DELETE FROM captures_fts WHERE path=?1;");
    if (del) {
        sqlite3_bind_text(del, 1, path, -1, SQLITE_TRANSIENT);
        sqlite3_step(del);
        sqlite3_reset(del);
    }
    sqlite3_stmt *ins = idx_stmt(&g_idx.stmt_fts_ins,
                                 "INSERT INTO captures_fts(path, ocr_text, tags) VALUES(?1, ?2, ?3);");
    if (ins) {
        sqlite3_bind_text(ins, 1, path, -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(ins, 2, ocr_text ? ocr_text : "", -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(ins, 3, tags ? tags : "", -1, SQLITE_TRANSIENT);
        sqlite3_step(ins);
        sqlite3_reset(ins);
    }
}

bool index_upsert_sync(const char *path, const char *ocr_text, int w, int h, int64_t mtime) {
    if (!path || !*path) return false;
    ensure_mu();
    g_mutex_lock(&g_idx.mu);
    if (!g_idx.db) { g_mutex_unlock(&g_idx.mu); return false; }

    const char *txt = ocr_text ? ocr_text : "";
    bool ok = false;
    sqlite3_stmt *st = idx_stmt(&g_idx.stmt_upsert,
        "INSERT INTO captures(path, ocr_text, w, h, mtime) VALUES(?1, ?2, ?3, ?4, ?5) "
        "ON CONFLICT(path) DO UPDATE SET ocr_text=excluded.ocr_text, w=excluded.w, h=excluded.h, mtime=excluded.mtime;");
    if (st) {
        sqlite3_bind_text(st, 1, path, -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(st, 2, txt, -1, SQLITE_TRANSIENT);
        sqlite3_bind_int(st, 3, w);
        sqlite3_bind_int(st, 4, h);
        sqlite3_bind_int64(st, 5, (sqlite3_int64)mtime);
        ok = (sqlite3_step(st) == SQLITE_DONE);
        sqlite3_reset(st);
    }
    if (ok) {
        char tags[128] = {0};
        sqlite3_stmt *ts = idx_stmt(&g_idx.stmt_sel_tags, "SELECT tags FROM captures WHERE path=?1;");
        if (ts) {
            sqlite3_bind_text(ts, 1, path, -1, SQLITE_TRANSIENT);
            if (sqlite3_step(ts) == SQLITE_ROW) {
                const unsigned char *tv = sqlite3_column_text(ts, 0);
                if (tv) snprintf(tags, sizeof(tags), "%s", (const char *)tv);
            }
            sqlite3_reset(ts);
        }
        fts_sync_row_locked(path, txt, tags);
    }
    g_mutex_unlock(&g_idx.mu);
    return ok;
}

static bool index_needs_update(const char *path, int64_t mtime) {
    ensure_mu();
    g_mutex_lock(&g_idx.mu);
    if (!g_idx.db) { g_mutex_unlock(&g_idx.mu); return false; }
    bool need = true;
    sqlite3_stmt *st = idx_stmt(&g_idx.stmt_sel_mtime, "SELECT mtime FROM captures WHERE path=?1;");
    if (st) {
        sqlite3_bind_text(st, 1, path, -1, SQLITE_TRANSIENT);
        if (sqlite3_step(st) == SQLITE_ROW) {
            if ((int64_t)sqlite3_column_int64(st, 0) == mtime) need = false;
        }
        sqlite3_reset(st);
    }
    g_mutex_unlock(&g_idx.mu);
    return need;
}

static cairo_surface_t *load_any_image_surface(const char *path) {
    cairo_surface_t *s = png_load_file(path);
    if (s) return s;
    GdkPixbuf *pb = gdk_pixbuf_new_from_file(path, NULL);
    if (!pb) return NULL;
    int w = gdk_pixbuf_get_width(pb), h = gdk_pixbuf_get_height(pb);
    s = cairo_image_surface_create(CAIRO_FORMAT_RGB24, w, h);
    cairo_t *cr = cairo_create(s);
    gdk_cairo_set_source_pixbuf(cr, pb, 0, 0);
    cairo_paint(cr);
    cairo_destroy(cr);
    g_object_unref(pb);
    return s;
}

static gpointer index_worker_fn(gpointer d) {
    (void)d;
    while (!g_atomic_int_get(&g_idx.stop_flag)) {
        char *path = g_async_queue_timeout_pop(g_idx.queue, 300000);
        if (!path) continue;
        if (strcmp(path, "__QUIT__") == 0) { free(path); break; }
        if (g_atomic_int_get(&g_idx.stop_flag)) { free(path); break; }
        if (!has_image_ext(path)) { free(path); continue; }

        struct stat st;
        if (stat(path, &st) != 0 || !S_ISREG(st.st_mode)) { free(path); continue; }
        int64_t mtime = (int64_t)st.st_mtime;
        if (!index_needs_update(path, mtime)) { free(path); continue; }

        cairo_surface_t *surf = load_any_image_surface(path);
        if (!surf) { free(path); continue; }
        int w = cairo_image_surface_get_width(surf), h = cairo_image_surface_get_height(surf);
        char *ocr = ocr_recognize_surface_sync(surf);
        cairo_surface_destroy(surf);
        index_upsert_sync(path, ocr ? ocr : "", w, h, mtime);
        free(ocr);
        free(path);
    }
    return NULL;
}

bool index_init_at_path(const char *db_path) {
    if (!db_path || !*db_path) return false;
    index_close();
    ensure_mu();
    g_mutex_lock(&g_idx.mu);
    if (sqlite3_open(db_path, &g_idx.db) != SQLITE_OK) {
        if (g_idx.db) { sqlite3_close(g_idx.db); g_idx.db = NULL; }
        g_mutex_unlock(&g_idx.mu);
        return false;
    }
    const char *ddl =
        "PRAGMA journal_mode=WAL;"
        "PRAGMA synchronous=NORMAL;"
        "PRAGMA temp_store=MEMORY;"
        "PRAGMA mmap_size=67108864;"
        "PRAGMA cache_size=-8000;"
        "CREATE TABLE IF NOT EXISTS captures("
        "  path TEXT PRIMARY KEY,"
        "  ocr_text TEXT NOT NULL DEFAULT '',"
        "  tags TEXT NOT NULL DEFAULT '',"
        "  starred INTEGER NOT NULL DEFAULT 0,"
        "  w INTEGER DEFAULT 0,"
        "  h INTEGER DEFAULT 0,"
        "  mtime INTEGER DEFAULT 0"
        ");"
        "CREATE VIRTUAL TABLE IF NOT EXISTS captures_fts USING fts5("
        "  path UNINDEXED, ocr_text, tags, tokenize='trigram'"
        ");";
    char *err = NULL;
    int rc = sqlite3_exec(g_idx.db, ddl, NULL, NULL, &err);
    if (err) sqlite3_free(err);
    if (rc != SQLITE_OK) {
        sqlite3_close(g_idx.db); g_idx.db = NULL;
        g_mutex_unlock(&g_idx.mu);
        return false;
    }
    g_mutex_unlock(&g_idx.mu);

    if (!g_app.headless_mode) {
        g_atomic_int_set(&g_idx.stop_flag, 0);
        g_idx.queue = g_async_queue_new_full(free);
        g_idx.worker = g_thread_new("sholuna-index", index_worker_fn, NULL);
    }
    return true;
}

bool index_init(void) {
    char dir[PATH_MAX - 32], db_path[PATH_MAX];
    const char *xdg = getenv("XDG_DATA_HOME");
    const char *home = getenv("HOME");
    if (xdg && *xdg) snprintf(dir, sizeof(dir), "%s/sholuna", xdg);
    else if (home && *home) snprintf(dir, sizeof(dir), "%s/.local/share/sholuna", home);
    else snprintf(dir, sizeof(dir), "/tmp/sholuna");
    g_mkdir_with_parents(dir, 0755);
    snprintf(db_path, sizeof(db_path), "%s/index.db", dir);
    return index_init_at_path(db_path);
}

void index_close(void) {
    g_atomic_int_set(&g_idx.stop_flag, 1);
    if (g_idx.queue) g_async_queue_push(g_idx.queue, strdup("__QUIT__"));
    if (g_idx.worker) { g_thread_join(g_idx.worker); g_idx.worker = NULL; }
    if (g_idx.queue) { g_async_queue_unref(g_idx.queue); g_idx.queue = NULL; }
    if (g_idx_mu_init) {
        g_mutex_lock(&g_idx.mu);
        sqlite3_stmt **slots[] = {
            &g_idx.stmt_fts_del, &g_idx.stmt_fts_ins, &g_idx.stmt_upsert,
            &g_idx.stmt_sel_tags, &g_idx.stmt_sel_mtime,
            &g_idx.stmt_get_meta, &g_idx.stmt_count_idx
        };
        for (size_t i = 0; i < sizeof(slots) / sizeof(slots[0]); i++) {
            if (*slots[i]) { sqlite3_finalize(*slots[i]); *slots[i] = NULL; }
        }
        if (g_idx.db) { sqlite3_close(g_idx.db); g_idx.db = NULL; }
        g_mutex_unlock(&g_idx.mu);
    }
}

void index_enqueue_async(const char *path) {
    if (!path || !*path || !g_idx.queue || g_atomic_int_get(&g_idx.stop_flag)) return;
    if (!has_image_ext(path)) return;
    g_async_queue_push(g_idx.queue, strdup(path));
}

void index_rebuild_all_async(void) {
    for (int i = 0; i < g_app.history_count; i++) {
        index_enqueue_async(g_app.history[i].path);
    }
}

static void make_snippet(const char *ocr_text, const char *query, char *out, size_t out_sz) {
    out[0] = '\0';
    if (!ocr_text || !*ocr_text) return;
    const char *pos = NULL;
    if (query && *query) {
        char *low_t = g_utf8_strdown(ocr_text, -1);
        char *low_q = g_utf8_strdown(query, -1);
        char *m = strstr(low_t, low_q);
        if (m) {
            glong ch_off = g_utf8_pointer_to_offset(low_t, m);
            pos = g_utf8_offset_to_pointer(ocr_text, ch_off);
        }
        g_free(low_t); g_free(low_q);
    }
    const char *start = ocr_text;
    if (pos) {
        glong ch_pos = g_utf8_pointer_to_offset(ocr_text, pos);
        glong ch_start = ch_pos > 16 ? ch_pos - 16 : 0;
        start = g_utf8_offset_to_pointer(ocr_text, ch_start);
    }
    size_t op = 0;
    const char *s = start;
    int chars = 0;
    while (*s && chars < 56 && op + 5 < out_sz) {
        const char *nx = g_utf8_find_next_char(s, NULL);
        size_t cl = (nx && nx > s) ? (size_t)(nx - s) : 1;
        if (*s == '\n' || *s == '\r' || *s == '\t') out[op++] = ' ';
        else { memcpy(out + op, s, cl); op += cl; }
        s += cl; chars++;
    }
    out[op] = '\0';
}

static char *quote_fts5_term(const char *q) {
    GString *gs = g_string_new("\"");
    for (const char *p = q; *p; p++) {
        if (*p == '"') g_string_append(gs, "\"\"");
        else g_string_append_c(gs, *p);
    }
    g_string_append_c(gs, '"');
    char *r = strdup(gs->str);
    g_string_free(gs, TRUE);
    return r;
}

int index_search(const char *query, bool only_starred, IndexHit *out, int max_n) {
    if (!out || max_n <= 0) return 0;
    ensure_mu();
    g_mutex_lock(&g_idx.mu);
    if (!g_idx.db) { g_mutex_unlock(&g_idx.mu); return 0; }

    const char *q = query ? query : "";
    while (*q == ' ' || *q == '\t') q++;
    glong qchars = g_utf8_strlen(q, -1);

    sqlite3_stmt *st = NULL;
    int rc = SQLITE_ERROR;
    if (qchars == 0) {
        const char *sql = only_starred
            ? "SELECT path, ocr_text, tags, starred, w, h, mtime FROM captures WHERE starred=1 ORDER BY mtime DESC LIMIT ?1;"
            : "SELECT path, ocr_text, tags, starred, w, h, mtime FROM captures ORDER BY mtime DESC LIMIT ?1;";
        rc = sqlite3_prepare_v2(g_idx.db, sql, -1, &st, NULL);
        if (rc == SQLITE_OK) sqlite3_bind_int(st, 1, max_n);
    } else if (qchars >= 3) {
        char *fq = quote_fts5_term(q);
        char *lq = g_strdup_printf("%%%s%%", q);
        const char *sql = only_starred
            ? "SELECT c.path, c.ocr_text, c.tags, c.starred, c.w, c.h, c.mtime FROM captures c "
              "WHERE c.starred=1 AND (c.path IN (SELECT path FROM captures_fts WHERE captures_fts MATCH ?1) "
              "OR c.path LIKE ?2 OR c.ocr_text LIKE ?2 OR c.tags LIKE ?2) ORDER BY c.mtime DESC LIMIT ?3;"
            : "SELECT c.path, c.ocr_text, c.tags, c.starred, c.w, c.h, c.mtime FROM captures c "
              "WHERE (c.path IN (SELECT path FROM captures_fts WHERE captures_fts MATCH ?1) "
              "OR c.path LIKE ?2 OR c.ocr_text LIKE ?2 OR c.tags LIKE ?2) ORDER BY c.mtime DESC LIMIT ?3;";
        rc = sqlite3_prepare_v2(g_idx.db, sql, -1, &st, NULL);
        if (rc == SQLITE_OK) {
            sqlite3_bind_text(st, 1, fq, -1, SQLITE_TRANSIENT);
            sqlite3_bind_text(st, 2, lq, -1, SQLITE_TRANSIENT);
            sqlite3_bind_int(st, 3, max_n);
        }
        free(fq); g_free(lq);
    } else {
        char *lq = g_strdup_printf("%%%s%%", q);
        const char *sql = only_starred
            ? "SELECT path, ocr_text, tags, starred, w, h, mtime FROM captures "
              "WHERE starred=1 AND (path LIKE ?1 OR ocr_text LIKE ?1 OR tags LIKE ?1) ORDER BY mtime DESC LIMIT ?2;"
            : "SELECT path, ocr_text, tags, starred, w, h, mtime FROM captures "
              "WHERE (path LIKE ?1 OR ocr_text LIKE ?1 OR tags LIKE ?1) ORDER BY mtime DESC LIMIT ?2;";
        rc = sqlite3_prepare_v2(g_idx.db, sql, -1, &st, NULL);
        if (rc == SQLITE_OK) {
            sqlite3_bind_text(st, 1, lq, -1, SQLITE_TRANSIENT);
            sqlite3_bind_int(st, 2, max_n);
        }
        g_free(lq);
    }

    int count = 0;
    if (rc == SQLITE_OK && st) {
        while (sqlite3_step(st) == SQLITE_ROW && count < max_n) {
            IndexHit *h = &out[count];
            memset(h, 0, sizeof(*h));
            const unsigned char *p = sqlite3_column_text(st, 0);
            const unsigned char *ocr = sqlite3_column_text(st, 1);
            const unsigned char *tg = sqlite3_column_text(st, 2);
            if (p) snprintf(h->path, sizeof(h->path), "%s", (const char *)p);
            if (ocr) make_snippet((const char *)ocr, q, h->snippet, sizeof(h->snippet));
            if (tg) snprintf(h->tags, sizeof(h->tags), "%s", (const char *)tg);
            h->starred = sqlite3_column_int(st, 3) != 0;
            h->w = sqlite3_column_int(st, 4);
            h->h = sqlite3_column_int(st, 5);
            h->mtime = (int64_t)sqlite3_column_int64(st, 6);
            count++;
        }
        sqlite3_finalize(st);
    }
    g_mutex_unlock(&g_idx.mu);
    return count;
}

bool index_set_star(const char *path, bool starred) {
    if (!path || !*path) return false;
    ensure_mu();
    g_mutex_lock(&g_idx.mu);
    if (!g_idx.db) { g_mutex_unlock(&g_idx.mu); return false; }
    sqlite3_stmt *st = NULL; bool ok = false;
    if (sqlite3_prepare_v2(
            g_idx.db,
            "INSERT INTO captures(path, starred) VALUES(?1, ?2) "
            "ON CONFLICT(path) DO UPDATE SET starred=excluded.starred;",
            -1, &st, NULL) == SQLITE_OK) {
        sqlite3_bind_text(st, 1, path, -1, SQLITE_TRANSIENT);
        sqlite3_bind_int(st, 2, starred ? 1 : 0);
        ok = (sqlite3_step(st) == SQLITE_DONE);
        sqlite3_finalize(st);
    }
    g_mutex_unlock(&g_idx.mu);
    return ok;
}

bool index_set_tags(const char *path, const char *tags) {
    if (!path || !*path) return false;
    ensure_mu();
    g_mutex_lock(&g_idx.mu);
    if (!g_idx.db) { g_mutex_unlock(&g_idx.mu); return false; }
    const char *tg = tags ? tags : "";
    sqlite3_stmt *st = NULL; bool ok = false;
    if (sqlite3_prepare_v2(
            g_idx.db,
            "INSERT INTO captures(path, tags) VALUES(?1, ?2) "
            "ON CONFLICT(path) DO UPDATE SET tags=excluded.tags;",
            -1, &st, NULL) == SQLITE_OK) {
        sqlite3_bind_text(st, 1, path, -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(st, 2, tg, -1, SQLITE_TRANSIENT);
        ok = (sqlite3_step(st) == SQLITE_DONE);
        sqlite3_finalize(st);
    }
    if (ok) {
        char ocr_buf[8192] = {0};
        sqlite3_stmt *os = NULL;
        if (sqlite3_prepare_v2(g_idx.db, "SELECT ocr_text FROM captures WHERE path=?1;", -1, &os, NULL) == SQLITE_OK) {
            sqlite3_bind_text(os, 1, path, -1, SQLITE_TRANSIENT);
            if (sqlite3_step(os) == SQLITE_ROW) {
                const unsigned char *ov = sqlite3_column_text(os, 0);
                if (ov) snprintf(ocr_buf, sizeof(ocr_buf), "%s", (const char *)ov);
            }
            sqlite3_finalize(os);
        }
        fts_sync_row_locked(path, ocr_buf, tg);
    }
    g_mutex_unlock(&g_idx.mu);
    return ok;
}

bool index_get_meta(const char *path, bool *starred, char *tags_out, size_t tags_sz) {
    if (starred) *starred = false;
    if (tags_out && tags_sz > 0) tags_out[0] = '\0';
    if (!path || !*path) return false;
    ensure_mu();
    g_mutex_lock(&g_idx.mu);
    if (!g_idx.db) { g_mutex_unlock(&g_idx.mu); return false; }
    bool found = false;
    sqlite3_stmt *st = idx_stmt(&g_idx.stmt_get_meta, "SELECT starred, tags FROM captures WHERE path=?1;");
    if (st) {
        sqlite3_bind_text(st, 1, path, -1, SQLITE_TRANSIENT);
        if (sqlite3_step(st) == SQLITE_ROW) {
            found = true;
            if (starred) *starred = sqlite3_column_int(st, 0) != 0;
            if (tags_out && tags_sz > 0) {
                const unsigned char *tv = sqlite3_column_text(st, 1);
                if (tv) snprintf(tags_out, tags_sz, "%s", (const char *)tv);
            }
        }
        sqlite3_reset(st);
    }
    g_mutex_unlock(&g_idx.mu);
    return found;
}

void index_remove(const char *path) {
    if (!path || !*path) return;
    ensure_mu();
    g_mutex_lock(&g_idx.mu);
    if (!g_idx.db) { g_mutex_unlock(&g_idx.mu); return; }
    sqlite3_stmt *st = NULL;
    if (sqlite3_prepare_v2(g_idx.db, "DELETE FROM captures WHERE path=?1;", -1, &st, NULL) == SQLITE_OK) {
        sqlite3_bind_text(st, 1, path, -1, SQLITE_TRANSIENT);
        sqlite3_step(st);
        sqlite3_finalize(st);
    }
    st = idx_stmt(&g_idx.stmt_fts_del, "DELETE FROM captures_fts WHERE path=?1;");
    if (st) {
        sqlite3_bind_text(st, 1, path, -1, SQLITE_TRANSIENT);
        sqlite3_step(st);
        sqlite3_reset(st);
    }
    g_mutex_unlock(&g_idx.mu);
}

void index_stats(int *total, int *indexed) {
    if (total) *total = g_app.history_count;
    if (indexed) *indexed = 0;
    ensure_mu();
    g_mutex_lock(&g_idx.mu);
    if (g_idx.db && indexed) {
        sqlite3_stmt *st = idx_stmt(&g_idx.stmt_count_idx,
                                    "SELECT COUNT(*) FROM captures WHERE ocr_text != '';");
        if (st) {
            if (sqlite3_step(st) == SQLITE_ROW) *indexed = sqlite3_column_int(st, 0);
            sqlite3_reset(st);
        }
    }
    g_mutex_unlock(&g_idx.mu);
}
