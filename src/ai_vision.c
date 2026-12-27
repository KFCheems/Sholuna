#include "sholuna.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <zlib.h>

static void json_esc(GString *gs, const char *s) {
    g_string_append_c(gs, '"');
    for (; *s; s++) {
        unsigned char c = (unsigned char)*s;
        if (c == '"') g_string_append(gs, "\\\"");
        else if (c == '\\') g_string_append(gs, "\\\\");
        else if (c == '\n') g_string_append(gs, "\\n");
        else if (c == '\r') g_string_append(gs, "\\r");
        else if (c == '\t') g_string_append(gs, "\\t");
        else if (c < 0x20) g_string_append_printf(gs, "\\u%04x", c);
        else g_string_append_c(gs, (char)c);
    }
    g_string_append_c(gs, '"');
}

static char *extract_content_json(const char *json) {
    const char *p = strstr(json, "\"content\"");
    if (!p) return NULL;
    p = strchr(p + 9, ':');
    if (!p) return NULL;
    p++;
    while (*p && isspace((unsigned char)*p)) p++;
    if (*p != '"') return NULL;
    p++;

    GString *out = g_string_new("");
    while (*p && *p != '"') {
        if (*p == '\\' && p[1]) {
            p++;
            if (*p == 'n') g_string_append_c(out, '\n');
            else if (*p == 'r') {}
            else if (*p == 't') g_string_append_c(out, '\t');
            else if (*p == '"' || *p == '\\' || *p == '/') g_string_append_c(out, *p);
            else if (*p == 'u' && isxdigit((unsigned char)p[1]) && isxdigit((unsigned char)p[2]) &&
                     isxdigit((unsigned char)p[3]) && isxdigit((unsigned char)p[4])) {
                unsigned int cp = 0; sscanf(p + 1, "%4x", &cp);
                g_string_append_unichar(out, (gunichar)cp); p += 4;
            } else g_string_append_c(out, *p);
        } else {
            g_string_append_c(out, *p);
        }
        p++;
    }
    char *res = strdup(out->str);
    g_string_free(out, TRUE);
    return res;
}

static char *strip_code_fences(char *s) {
    if (!s) return NULL;
    while (*s && isspace((unsigned char)*s)) s++;
    if (strncmp(s, "```", 3) == 0) {
        char *nl = strchr(s, '\n');
        if (nl) s = nl + 1;
    }
    char *res = strdup(s);
    char *end = strstr(res, "```");
    if (end) *end = '\0';
    size_t l = strlen(res);
    while (l > 0 && isspace((unsigned char)res[l - 1])) res[--l] = '\0';
    return res;
}

char *ai_vision_chat_surface_sync(cairo_surface_t *surf, const char *prompt, char **out_err) {
    if (out_err) *out_err = NULL;
    if (!surf || !prompt) return NULL;

    size_t png_len = 0;
    uint8_t *png_buf = png_encode_memory(surf, 2, 96, &png_len);
    if (!png_buf || png_len == 0) {
        if (out_err) *out_err = strdup("PNG 编码失败");
        return NULL;
    }
    gchar *b64 = g_base64_encode(png_buf, png_len);
    free(png_buf);

    GString *body = g_string_new("{\"model\":");
    json_esc(body, g_app.cfg.ai_model);
    g_string_append(body, ",\"temperature\":0.0,\"messages\":[{\"role\":\"user\",\"content\":[{\"type\":\"text\",\"text\":");
    json_esc(body, prompt);
    g_string_append(body, "},{\"type\":\"image_url\",\"image_url\":{\"url\":\"data:image/png;base64,");
    g_string_append(body, b64);
    g_string_append(body, "\"}}]}]}");
    g_free(b64);

    char tmpl[] = "/tmp/sholuna-vis-XXXXXX.json";
    int fd = mkstemps(tmpl, 5);
    if (fd < 0) {
        g_string_free(body, TRUE);
        if (out_err) *out_err = strdup("无法创建临时请求文件");
        return NULL;
    }
    size_t off = 0;
    while (off < body->len) {
        ssize_t wr = write(fd, body->str + off, body->len - off);
        if (wr <= 0) break;
        off += (size_t)wr;
    }
    close(fd);
    g_string_free(body, TRUE);

    char auth_hdr[320] = {0};
    char data_arg[PATH_MAX + 4];
    snprintf(data_arg, sizeof(data_arg), "@%s", tmpl);
    char *argv[16]; int n = 0;
    argv[n++] = "/usr/bin/curl"; argv[n++] = "-sS"; argv[n++] = "--max-time"; argv[n++] = "60";
    argv[n++] = "-X"; argv[n++] = "POST";
    argv[n++] = "-H"; argv[n++] = "Content-Type: application/json";
    if (g_app.cfg.ai_api_key[0]) {
        snprintf(auth_hdr, sizeof(auth_hdr), "Authorization: Bearer %s", g_app.cfg.ai_api_key);
        argv[n++] = "-H"; argv[n++] = auth_hdr;
    }
    argv[n++] = "--data-binary"; argv[n++] = data_arg;
    argv[n++] = g_app.cfg.ai_api_url; argv[n] = NULL;

    gchar *out_buf = NULL, *err_buf = NULL;
    gint status = 0; GError *err = NULL;
    gboolean ok = g_spawn_sync(NULL, argv, NULL, G_SPAWN_DEFAULT, NULL, NULL,
                               &out_buf, &err_buf, &status, &err);
    unlink(tmpl);
    if (err) g_error_free(err);

    char *res = NULL;
    if (ok && status == 0 && out_buf && *out_buf) {
        char *raw = extract_content_json(out_buf);
        if (raw) { res = strip_code_fences(raw); free(raw); }
        else if (out_err) *out_err = strdup("视觉模型返回无法解析（请确认模型支持图像输入）");
    } else if (out_err) {
        char msg[1024];
        snprintf(msg, sizeof(msg), "无法连接视觉模型 (%s)：%s", g_app.cfg.ai_api_url,
                 (err_buf && *err_buf) ? err_buf : "请确认服务已启动");
        *out_err = strdup(msg);
    }
    g_free(out_buf); g_free(err_buf);
    return res;
}

/* ---- Pure-C LaTeX -> Typst / AsciiMath / MathML Converters ---- */
static const char *read_brace_group(const char *p, GString *dst) {
    while (*p && isspace((unsigned char)*p)) p++;
    if (*p != '{') {
        if (*p) g_string_append_c(dst, *p++);
        return p;
    }
    p++;
    int depth = 1;
    while (*p && depth > 0) {
        if (*p == '{') depth++;
        else if (*p == '}') { depth--; if (depth == 0) { p++; break; } }
        g_string_append_c(dst, *p++);
    }
    return p;
}

char *formula_latex_to_typst(const char *latex) {
    if (!latex) return strdup("");
    GString *gs = g_string_new("$ ");
    const char *p = latex;
    while (*p) {
        if (strncmp(p, "\\frac", 5) == 0 && !isalpha((unsigned char)p[5])) {
            GString *a = g_string_new(""), *b = g_string_new("");
            p = read_brace_group(p + 5, a); p = read_brace_group(p, b);
            char *ta = formula_latex_to_typst(a->str), *tb = formula_latex_to_typst(b->str);
            /* strip outer $ ... $ */
            size_t la = strlen(ta), lb = strlen(tb);
            if (la >= 4) { ta[la - 2] = '\0'; }
            if (lb >= 4) { tb[lb - 2] = '\0'; }
            g_string_append_printf(gs, "(%s) / (%s)", la >= 4 ? ta + 2 : a->str, lb >= 4 ? tb + 2 : b->str);
            free(ta); free(tb); g_string_free(a, TRUE); g_string_free(b, TRUE);
        } else if (strncmp(p, "\\sqrt", 5) == 0 && !isalpha((unsigned char)p[5])) {
            GString *a = g_string_new(""); p = read_brace_group(p + 5, a);
            g_string_append_printf(gs, "sqrt(%s)", a->str); g_string_free(a, TRUE);
        } else if (strncmp(p, "\\left", 5) == 0) { p += 5; }
        else if (strncmp(p, "\\right", 6) == 0) { p += 6; }
        else if (strncmp(p, "\\cdot", 5) == 0) { g_string_append(gs, "dot "); p += 5; }
        else if (strncmp(p, "\\times", 6) == 0) { g_string_append(gs, "times "); p += 6; }
        else if (strncmp(p, "\\leq", 4) == 0 || strncmp(p, "\\le", 3) == 0) { g_string_append(gs, "<= "); p += (p[3] == 'q' ? 4 : 3); }
        else if (strncmp(p, "\\geq", 4) == 0 || strncmp(p, "\\ge", 3) == 0) { g_string_append(gs, ">= "); p += (p[3] == 'q' ? 4 : 3); }
        else if (strncmp(p, "\\neq", 4) == 0) { g_string_append(gs, "!= "); p += 4; }
        else if (strncmp(p, "\\infty", 6) == 0) { g_string_append(gs, "oo "); p += 6; }
        else if (strncmp(p, "\\pm", 3) == 0) { g_string_append(gs, "plus.minus "); p += 3; }
        else if (*p == '\\') {
            p++;
            while (*p && isalpha((unsigned char)*p)) g_string_append_c(gs, *p++);
        } else if (*p == '{') { g_string_append_c(gs, '('); p++; }
        else if (*p == '}') { g_string_append_c(gs, ')'); p++; }
        else if (*p == '$') { p++; }
        else { g_string_append_c(gs, *p++); }
    }
    g_string_append(gs, " $");
    char *r = strdup(gs->str); g_string_free(gs, TRUE); return r;
}

char *formula_latex_to_asciimath(const char *latex) {
    if (!latex) return strdup("");
    GString *gs = g_string_new("");
    const char *p = latex;
    while (*p) {
        if (strncmp(p, "\\frac", 5) == 0 && !isalpha((unsigned char)p[5])) {
            GString *a = g_string_new(""), *b = g_string_new("");
            p = read_brace_group(p + 5, a); p = read_brace_group(p, b);
            g_string_append_printf(gs, "(%s)/(%s)", a->str, b->str);
            g_string_free(a, TRUE); g_string_free(b, TRUE);
        } else if (strncmp(p, "\\sqrt", 5) == 0 && !isalpha((unsigned char)p[5])) {
            GString *a = g_string_new(""); p = read_brace_group(p + 5, a);
            g_string_append_printf(gs, "sqrt(%s)", a->str); g_string_free(a, TRUE);
        } else if (strncmp(p, "\\left", 5) == 0) { p += 5; }
        else if (strncmp(p, "\\right", 6) == 0) { p += 6; }
        else if (strncmp(p, "\\times", 6) == 0) { g_string_append(gs, "xx "); p += 6; }
        else if (strncmp(p, "\\cdot", 5) == 0) { g_string_append(gs, "* "); p += 5; }
        else if (strncmp(p, "\\infty", 6) == 0) { g_string_append(gs, "oo "); p += 6; }
        else if (*p == '\\') {
            p++;
            while (*p && isalpha((unsigned char)*p)) g_string_append_c(gs, *p++);
        } else if (*p == '$') { p++; }
        else { g_string_append_c(gs, *p++); }
    }
    char *r = strdup(gs->str); g_string_free(gs, TRUE); return r;
}

static void mathml_append_expr(GString *gs, const char *s) {
    const char *p = s;
    while (*p) {
        if (isspace((unsigned char)*p) || *p == '$') { p++; continue; }
        if (strncmp(p, "\\frac", 5) == 0 && !isalpha((unsigned char)p[5])) {
            GString *a = g_string_new(""), *b = g_string_new("");
            p = read_brace_group(p + 5, a); p = read_brace_group(p, b);
            g_string_append(gs, "<mfrac><mrow>"); mathml_append_expr(gs, a->str);
            g_string_append(gs, "</mrow><mrow>"); mathml_append_expr(gs, b->str);
            g_string_append(gs, "</mrow></mfrac>");
            g_string_free(a, TRUE); g_string_free(b, TRUE);
        } else if (strncmp(p, "\\sqrt", 5) == 0 && !isalpha((unsigned char)p[5])) {
            GString *a = g_string_new(""); p = read_brace_group(p + 5, a);
            g_string_append(gs, "<msqrt>"); mathml_append_expr(gs, a->str);
            g_string_append(gs, "</msqrt>"); g_string_free(a, TRUE);
        } else if (*p == '^' || *p == '_') {
            bool is_sup = (*p == '^');
            GString *a = g_string_new(""); p = read_brace_group(p + 1, a);
            g_string_append(gs, is_sup ? "<msup><mrow/>" : "<msub><mrow/>");
            g_string_append(gs, "<mrow>"); mathml_append_expr(gs, a->str);
            g_string_append(gs, is_sup ? "</mrow></msup>" : "</mrow></msub>");
            g_string_free(a, TRUE);
        } else if (*p == '\\') {
            p++;
            char cmd[32]; int k = 0;
            while (*p && isalpha((unsigned char)*p) && k < 30) cmd[k++] = *p++;
            cmd[k] = '\0';
            if (strcmp(cmd, "pm") == 0) g_string_append(gs, "<mo>&#xB1;</mo>");
            else if (strcmp(cmd, "times") == 0) g_string_append(gs, "<mo>&#xD7;</mo>");
            else if (strcmp(cmd, "cdot") == 0) g_string_append(gs, "<mo>&#xB7;</mo>");
            else if (strcmp(cmd, "infty") == 0) g_string_append(gs, "<mi>&#x221E;</mi>");
            else if (strcmp(cmd, "leq") == 0 || strcmp(cmd, "le") == 0) g_string_append(gs, "<mo>&#x2264;</mo>");
            else if (strcmp(cmd, "geq") == 0 || strcmp(cmd, "ge") == 0) g_string_append(gs, "<mo>&#x2265;</mo>");
            else if (strcmp(cmd, "neq") == 0) g_string_append(gs, "<mo>&#x2260;</mo>");
            else if (strcmp(cmd, "sum") == 0) g_string_append(gs, "<mo>&#x2211;</mo>");
            else if (strcmp(cmd, "int") == 0) g_string_append(gs, "<mo>&#x222B;</mo>");
            else if (strcmp(cmd, "left") != 0 && strcmp(cmd, "right") != 0 && k > 0)
                g_string_append_printf(gs, "<mi>%s</mi>", cmd);
        } else if (isdigit((unsigned char)*p)) {
            g_string_append(gs, "<mn>");
            while (isdigit((unsigned char)*p) || *p == '.') g_string_append_c(gs, *p++);
            g_string_append(gs, "</mn>");
        } else if (isalpha((unsigned char)*p)) {
            g_string_append_printf(gs, "<mi>%c</mi>", *p++);
        } else if (*p == '{' || *p == '}') {
            p++;
        } else {
            gchar *esc = g_markup_escape_text(p, 1);
            g_string_append_printf(gs, "<mo>%s</mo>", esc); g_free(esc); p++;
        }
    }
}

char *formula_latex_to_mathml(const char *latex) {
    GString *gs = g_string_new("<math xmlns=\"http://www.w3.org/1998/Math/MathML\"><mrow>");
    if (latex) mathml_append_expr(gs, latex);
    g_string_append(gs, "</mrow></math>");
    char *r = strdup(gs->str); g_string_free(gs, TRUE); return r;
}

static void pango_math_append(GString *gs, const char *s) {
    static const struct { const char *cmd; const char *uni; } SYMS[] = {
        {"alpha","α"},{"beta","β"},{"gamma","γ"},{"delta","δ"},{"epsilon","ε"},
        {"varepsilon","ε"},{"zeta","ζ"},{"eta","η"},{"theta","θ"},{"lambda","λ"},
        {"mu","μ"},{"nu","ν"},{"xi","ξ"},{"pi","π"},{"rho","ρ"},{"sigma","σ"},
        {"tau","τ"},{"phi","φ"},{"varphi","φ"},{"chi","χ"},{"psi","ψ"},{"omega","ω"},
        {"Gamma","Γ"},{"Delta","Δ"},{"Theta","Θ"},{"Lambda","Λ"},{"Pi","Π"},
        {"Sigma","Σ"},{"Phi","Φ"},{"Psi","Ψ"},{"Omega","Ω"},
        {"int","∫"},{"iint","∬"},{"sum","∑"},{"prod","∏"},{"infty","∞"},
        {"pm","±"},{"mp","∓"},{"times","×"},{"cdot","·"},{"div","÷"},
        {"le","≤"},{"leq","≤"},{"ge","≥"},{"geq","≥"},{"ne","≠"},{"neq","≠"},
        {"approx","≈"},{"equiv","≡"},{"to","→"},{"rightarrow","→"},{"leftarrow","←"},
        {"Rightarrow","⇒"},{"partial","∂"},{"nabla","∇"},{"in","∈"},{"notin","∉"},
        {"subset","⊂"},{"forall","∀"},{"exists","∃"},{"degree","°"},
        {"quad","  "},{"qquad","    "},{","," "},{";"," "},{" "," "}
    };
    const char *p = s;
    while (*p) {
        if (*p == '\\') {
            p++;
            char cmd[32]; int k = 0;
            if (isalpha((unsigned char)*p)) {
                while (isalpha((unsigned char)*p) && k < 30) cmd[k++] = *p++;
            } else if (*p) { cmd[k++] = *p++; }
            cmd[k] = '\0';
            while (*p == ' ') p++;
            if (strcmp(cmd, "frac") == 0) {
                char a[160] = {0}, b[160] = {0};
                if (*p == '{') {
                    p++; int dep = 1, ai = 0;
                    while (*p && dep > 0) {
                        if (*p == '{') dep++;
                        else if (*p == '}') { if (--dep == 0) { p++; break; } }
                        if (ai < 158) a[ai++] = *p;
                        p++;
                    }
                }
                while (*p == ' ') p++;
                if (*p == '{') {
                    p++; int dep = 1, bi = 0;
                    while (*p && dep > 0) {
                        if (*p == '{') dep++;
                        else if (*p == '}') { if (--dep == 0) { p++; break; } }
                        if (bi < 158) b[bi++] = *p;
                        p++;
                    }
                }
                g_string_append(gs, "("); pango_math_append(gs, a);
                g_string_append(gs, ")/("); pango_math_append(gs, b);
                g_string_append(gs, ")");
            } else if (strcmp(cmd, "sqrt") == 0) {
                char a[160] = {0};
                if (*p == '{') {
                    p++; int dep = 1, ai = 0;
                    while (*p && dep > 0) {
                        if (*p == '{') dep++;
                        else if (*p == '}') { if (--dep == 0) { p++; break; } }
                        if (ai < 158) a[ai++] = *p;
                        p++;
                    }
                }
                g_string_append(gs, "√("); pango_math_append(gs, a); g_string_append(gs, ")");
            } else if (strcmp(cmd, "left") == 0 || strcmp(cmd, "right") == 0 ||
                       strcmp(cmd, "text") == 0 || strcmp(cmd, "mathrm") == 0) {
                /* keep inner text */
            } else {
                bool found = false;
                for (size_t i = 0; i < sizeof(SYMS) / sizeof(SYMS[0]); i++) {
                    if (strcmp(cmd, SYMS[i].cmd) == 0) {
                        g_string_append(gs, SYMS[i].uni); found = true; break;
                    }
                }
                if (!found && k > 0) {
                    gchar *esc = g_markup_escape_text(cmd, -1);
                    g_string_append(gs, esc); g_free(esc);
                }
            }
        } else if (*p == '^' || *p == '_') {
            bool is_sup = (*p == '^'); p++;
            char sub[128] = {0};
            if (*p == '{') {
                p++; int dep = 1, si = 0;
                while (*p && dep > 0) {
                    if (*p == '{') dep++;
                    else if (*p == '}') { if (--dep == 0) { p++; break; } }
                    if (si < 126) sub[si++] = *p;
                    p++;
                }
            } else if (*p) {
                const char *nx = g_utf8_find_next_char(p, NULL);
                gssize cl = (nx && nx > p) ? (gssize)(nx - p) : 1;
                if (cl > 126) cl = 126;
                memcpy(sub, p, (size_t)cl); sub[cl] = '\0'; p += cl;
            }
            g_string_append(gs, is_sup ? "<sup>" : "<sub>");
            pango_math_append(gs, sub);
            g_string_append(gs, is_sup ? "</sup>" : "</sub>");
        } else if (*p == '{' || *p == '}') {
            p++;
        } else {
            const char *nx = g_utf8_find_next_char(p, NULL);
            gssize cl = (nx && nx > p) ? (gssize)(nx - p) : 1;
            if (g_utf8_validate(p, cl, NULL)) {
                gchar *esc = g_markup_escape_text(p, cl);
                g_string_append(gs, esc); g_free(esc);
            }
            p += cl;
        }
    }
}

char *formula_latex_to_pango_preview(const char *latex) {
    if (!latex || !*latex) return strdup("<span foreground='#94A3B8'>(无公式内容)</span>");
    GString *gs = g_string_new("<span font_desc='Serif 17' foreground='#F1F5F9'>");
    pango_math_append(gs, latex);
    g_string_append(gs, "</span>");
    char *r = strdup(gs->str); g_string_free(gs, TRUE);
    if (!pango_parse_markup(r, -1, 0, NULL, NULL, NULL, NULL)) {
        free(r);
        gchar *safe = g_markup_escape_text(latex, -1);
        GString *fb = g_string_new("<span font_desc='Serif 15' foreground='#F1F5F9'>");
        g_string_append(fb, safe); g_string_append(fb, "</span>");
        g_free(safe);
        r = strdup(fb->str); g_string_free(fb, TRUE);
    }
    return r;
}

/* ---- Formula Dialog ---- */
typedef struct { GtkWidget *win; GtkWidget *preview_lbl; GtkTextBuffer *buf; } FormulaCtx;
static void f_buf_changed(GtkTextBuffer *buf, gpointer d) {
    FormulaCtx *ctx = d;
    GtkTextIter s, e; gtk_text_buffer_get_bounds(buf, &s, &e);
    gchar *t = gtk_text_buffer_get_text(buf, &s, &e, FALSE);
    char *mk = formula_latex_to_pango_preview(t ? t : "");
    gtk_label_set_markup(GTK_LABEL(ctx->preview_lbl), mk);
    free(mk); g_free(t);
}
static gboolean win_esc_close(GtkWidget *w, GdkEventKey *ev, gpointer d) {
    (void)d;
    if (ev->keyval == GDK_KEY_Escape) { gtk_widget_destroy(w); return TRUE; }
    return FALSE;
}
static void f_copy_fmt(GtkButton *b, gpointer d) {
    int mode = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(b), "fmt"));
    FormulaCtx *ctx = d;
    GtkTextIter s, e; gtk_text_buffer_get_bounds(ctx->buf, &s, &e);
    gchar *t = gtk_text_buffer_get_text(ctx->buf, &s, &e, FALSE);
    if (!t) return;
    char *out = NULL;
    if (mode == 0) out = strdup(t);
    else if (mode == 1) out = formula_latex_to_typst(t);
    else if (mode == 2) out = formula_latex_to_asciimath(t);
    else out = formula_latex_to_mathml(t);
    clipboard_copy_text(out);
    sholuna_notify("Sholuna 公式识别", mode == 0 ? "已复制 LaTeX" : mode == 1 ? "已复制 Typst" : mode == 2 ? "已复制 AsciiMath" : "已复制 MathML");
    free(out); g_free(t);
}
static void f_destroy(GtkWidget *w, gpointer d) { (void)w; free(d); }

typedef struct { cairo_surface_t *surf; char *latex; char *err; } FormulaJob;
static gboolean formula_done_idle(gpointer d) {
    FormulaJob *job = d;
    FormulaCtx *ctx = calloc(1, sizeof(FormulaCtx));
    GtkWidget *win = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_title(GTK_WINDOW(win), "Sholuna 公式识别 (LaTeX / Typst / AsciiMath / MathML)");
    gtk_window_set_default_size(GTK_WINDOW(win), 580, 340);
    gtk_window_set_keep_above(GTK_WINDOW(win), TRUE);
    gtk_window_set_position(GTK_WINDOW(win), GTK_WIN_POS_CENTER);
    gtk_style_context_add_class(gtk_widget_get_style_context(win), "sholuna-dark");
    ctx->win = win;

    GtkWidget *vb = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_container_set_border_width(GTK_CONTAINER(vb), 12);

    GtkWidget *pframe = gtk_frame_new("实时预览");
    ctx->preview_lbl = gtk_label_new("");
    gtk_label_set_selectable(GTK_LABEL(ctx->preview_lbl), TRUE);
    gtk_label_set_line_wrap(GTK_LABEL(ctx->preview_lbl), TRUE);
    gtk_widget_set_margin_top(ctx->preview_lbl, 10);
    gtk_widget_set_margin_bottom(ctx->preview_lbl, 10);
    gtk_widget_set_margin_start(ctx->preview_lbl, 12);
    gtk_widget_set_margin_end(ctx->preview_lbl, 12);
    char *mk0 = formula_latex_to_pango_preview(job->latex ? job->latex : (job->err ? job->err : ""));
    gtk_label_set_markup(GTK_LABEL(ctx->preview_lbl), mk0);
    free(mk0);
    gtk_container_add(GTK_CONTAINER(pframe), ctx->preview_lbl);
    gtk_box_pack_start(GTK_BOX(vb), pframe, FALSE, FALSE, 0);

    GtkWidget *sc = gtk_scrolled_window_new(NULL, NULL);
    GtkWidget *tv = gtk_text_view_new();
    gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(tv), GTK_WRAP_WORD_CHAR);
    ctx->buf = gtk_text_view_get_buffer(GTK_TEXT_VIEW(tv));
    gtk_text_buffer_set_text(ctx->buf, job->latex ? job->latex : (job->err ? job->err : ""), -1);
    g_signal_connect(ctx->buf, "changed", G_CALLBACK(f_buf_changed), ctx);
    gtk_container_add(GTK_CONTAINER(sc), tv);
    gtk_box_pack_start(GTK_BOX(vb), sc, TRUE, TRUE, 0);

    GtkWidget *hb = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    static const char *LBLS[4] = { "复制 LaTeX", "复制 Typst", "复制 AsciiMath", "复制 MathML" };
    for (int i = 0; i < 4; i++) {
        GtkWidget *b = gtk_button_new_with_label(LBLS[i]);
        if (i == 0) gtk_style_context_add_class(gtk_widget_get_style_context(b), "sholuna-accent");
        g_object_set_data(G_OBJECT(b), "fmt", GINT_TO_POINTER(i));
        g_signal_connect(b, "clicked", G_CALLBACK(f_copy_fmt), ctx);
        gtk_box_pack_start(GTK_BOX(hb), b, FALSE, FALSE, 0);
    }
    g_signal_connect(win, "key-press-event", G_CALLBACK(win_esc_close), NULL);
    g_signal_connect(win, "destroy", G_CALLBACK(f_destroy), ctx);
    gtk_box_pack_start(GTK_BOX(vb), hb, FALSE, FALSE, 0);
    gtk_container_add(GTK_CONTAINER(win), vb);
    gtk_widget_show_all(win);
    gtk_widget_grab_focus(tv);

    if (job->latex && *job->latex) clipboard_copy_text(job->latex);
    cairo_surface_destroy(job->surf); free(job->latex); free(job->err); free(job);
    return G_SOURCE_REMOVE;
}
static gpointer formula_thread(gpointer d) {
    FormulaJob *job = d;
    job->latex = ai_vision_chat_surface_sync(
        job->surf,
        "Recognize the mathematical formula in this image. Output ONLY the clean LaTeX source expression, without any explanation, markdown fences, or outer $$ delimiters.",
        &job->err);
    g_idle_add(formula_done_idle, job);
    return NULL;
}
void ai_formula_run_on_surface(cairo_surface_t *surf) {
    if (!surf) return;
    FormulaJob *job = calloc(1, sizeof(FormulaJob));
    job->surf = surface_clone_rgb24(surf);
    sholuna_notify("Sholuna 公式识别", "正在识别数学公式...");
    g_thread_unref(g_thread_new("sholuna-formula", formula_thread, job));
}

/* ---- Table Recognition & Pure-C Minimal .xlsx (OpenXML ZIP with zlib crc32) ---- */
static void le16(GByteArray *ba, uint16_t v) { uint8_t b[2] = { (uint8_t)v, (uint8_t)(v >> 8) }; g_byte_array_append(ba, b, 2); }
static void le32(GByteArray *ba, uint32_t v) {
    uint8_t b[4] = { (uint8_t)v, (uint8_t)(v >> 8), (uint8_t)(v >> 16), (uint8_t)(v >> 24) };
    g_byte_array_append(ba, b, 4);
}

typedef struct { const char *name; const uint8_t *data; uint32_t len; uint32_t crc; uint32_t off; } ZipEnt;

static bool write_stored_zip(const char *path, ZipEnt *ents, int n) {
    GByteArray *out = g_byte_array_new();
    for (int i = 0; i < n; i++) {
        ents[i].off = out->len;
        ents[i].crc = (uint32_t)crc32(0L, ents[i].data, ents[i].len);
        uint16_t nl = (uint16_t)strlen(ents[i].name);
        le32(out, 0x04034B50u); le16(out, 20); le16(out, 0); le16(out, 0);
        le16(out, 0); le16(out, 0); le32(out, ents[i].crc);
        le32(out, ents[i].len); le32(out, ents[i].len);
        le16(out, nl); le16(out, 0);
        g_byte_array_append(out, (const uint8_t *)ents[i].name, nl);
        g_byte_array_append(out, ents[i].data, ents[i].len);
    }
    uint32_t cd_off = out->len;
    for (int i = 0; i < n; i++) {
        uint16_t nl = (uint16_t)strlen(ents[i].name);
        le32(out, 0x02014B50u); le16(out, 20); le16(out, 20); le16(out, 0); le16(out, 0);
        le16(out, 0); le16(out, 0); le32(out, ents[i].crc);
        le32(out, ents[i].len); le32(out, ents[i].len);
        le16(out, nl); le16(out, 0); le16(out, 0); le16(out, 0); le16(out, 0);
        le32(out, 0); le32(out, ents[i].off);
        g_byte_array_append(out, (const uint8_t *)ents[i].name, nl);
    }
    uint32_t cd_sz = out->len - cd_off;
    le32(out, 0x06054B50u); le16(out, 0); le16(out, 0);
    le16(out, (uint16_t)n); le16(out, (uint16_t)n);
    le32(out, cd_sz); le32(out, cd_off); le16(out, 0);

    FILE *fp = fopen(path, "wb");
    bool ok = false;
    if (fp) { ok = (fwrite(out->data, 1, out->len, fp) == out->len); fclose(fp); }
    g_byte_array_free(out, TRUE);
    return ok;
}

static void col_name_xlsx(int c, char *out) {
    char tmp[8]; int n = 0; c++;
    while (c > 0 && n < 7) { c--; tmp[n++] = (char)('A' + (c % 26)); c /= 26; }
    for (int i = 0; i < n; i++) out[i] = tmp[n - 1 - i];
    out[n] = '\0';
}

bool table_export_xlsx(char ***cells, int rows, int cols, const char *path) {
    if (!cells || rows <= 0 || cols <= 0 || !path) return false;
    static const char *CT =
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>"
        "<Types xmlns=\"http://schemas.openxmlformats.org/package/2006/content-types\">"
        "<Default Extension=\"rels\" ContentType=\"application/vnd.openxmlformats-package.relationships+xml\"/>"
        "<Default Extension=\"xml\" ContentType=\"application/xml\"/>"
        "<Override PartName=\"/xl/workbook.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.spreadsheetml.sheet.main+xml\"/>"
        "<Override PartName=\"/xl/worksheets/sheet1.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.spreadsheetml.worksheet+xml\"/></Types>";
    static const char *RELS =
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>"
        "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">"
        "<Relationship Id=\"rId1\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/officeDocument\" Target=\"xl/workbook.xml\"/></Relationships>";
    static const char *WB =
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>"
        "<workbook xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\" xmlns:r=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships\">"
        "<sheets><sheet name=\"Sheet1\" sheetId=\"1\" r:id=\"rId1\"/></sheets></workbook>";
    static const char *WBR =
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>"
        "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">"
        "<Relationship Id=\"rId1\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/worksheet\" Target=\"worksheets/sheet1.xml\"/></Relationships>";

    GString *sh = g_string_new(
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>"
        "<worksheet xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\"><sheetData>");
    for (int r = 0; r < rows; r++) {
        g_string_append_printf(sh, "<row r=\"%d\">", r + 1);
        for (int c = 0; c < cols; c++) {
            const char *txt = (cells[r] && cells[r][c]) ? cells[r][c] : "";
            char cn[8]; col_name_xlsx(c, cn);
            gchar *esc = g_markup_escape_text(txt, -1);
            g_string_append_printf(sh, "<c r=\"%s%d\" t=\"inlineStr\"><is><t>%s</t></is></c>", cn, r + 1, esc);
            g_free(esc);
        }
        g_string_append(sh, "</row>");
    }
    g_string_append(sh, "</sheetData></worksheet>");

    ZipEnt ents[5] = {
        { "[Content_Types].xml", (const uint8_t *)CT, (uint32_t)strlen(CT), 0, 0 },
        { "_rels/.rels", (const uint8_t *)RELS, (uint32_t)strlen(RELS), 0, 0 },
        { "xl/workbook.xml", (const uint8_t *)WB, (uint32_t)strlen(WB), 0, 0 },
        { "xl/_rels/workbook.xml.rels", (const uint8_t *)WBR, (uint32_t)strlen(WBR), 0, 0 },
        { "xl/worksheets/sheet1.xml", (const uint8_t *)sh->str, (uint32_t)sh->len, 0, 0 },
    };
    bool ok = write_stored_zip(path, ents, 5);
    g_string_free(sh, TRUE);
    return ok;
}

bool table_export_csv(char ***cells, int rows, int cols, const char *path) {
    FILE *fp = fopen(path, "w");
    if (!fp) return false;
    for (int r = 0; r < rows; r++) {
        for (int c = 0; c < cols; c++) {
            const char *t = (cells[r] && cells[r][c]) ? cells[r][c] : "";
            if (c > 0) fputc(',', fp);
            bool q = (strchr(t, ',') || strchr(t, '"') || strchr(t, '\n'));
            if (q) fputc('"', fp);
            for (const char *p = t; *p; p++) { if (*p == '"') fputs("\"\"", fp); else fputc(*p, fp); }
            if (q) fputc('"', fp);
        }
        fputc('\n', fp);
    }
    fclose(fp);
    return true;
}

bool table_export_markdown(char ***cells, int rows, int cols, char **out_md) {
    if (!cells || rows <= 0 || cols <= 0 || !out_md) return false;
    GString *gs = g_string_new("");
    for (int r = 0; r < rows; r++) {
        g_string_append_c(gs, '|');
        for (int c = 0; c < cols; c++) {
            g_string_append_printf(gs, " %s |", (cells[r] && cells[r][c]) ? cells[r][c] : "");
        }
        g_string_append_c(gs, '\n');
        if (r == 0) {
            g_string_append_c(gs, '|');
            for (int c = 0; c < cols; c++) g_string_append(gs, " --- |");
            g_string_append_c(gs, '\n');
        }
    }
    *out_md = strdup(gs->str);
    g_string_free(gs, TRUE);
    return true;
}

typedef struct {
    GtkWidget *win;
    char ***cells;
    int rows, cols;
} TableCtx;

static void free_cells(char ***cells, int rows, int cols) {
    if (!cells) return;
    for (int r = 0; r < rows; r++) {
        if (!cells[r]) continue;
        for (int c = 0; c < cols; c++) free(cells[r][c]);
        free(cells[r]);
    }
    free(cells);
}

static char ***parse_tsv_table(const char *tsv, int *out_rows, int *out_cols) {
    *out_rows = 0; *out_cols = 0;
    if (!tsv || !*tsv) return NULL;
    char *dup = strdup(tsv);
    int rows = 0, max_c = 0;
    for (char *p = dup; *p; p++) if (*p == '\n') rows++;
    rows += 1;
    char ***cells = calloc((size_t)rows, sizeof(char **));
    int r = 0;
    char *sp = NULL;
    for (char *ln = strtok_r(dup, "\n", &sp); ln && r < rows; ln = strtok_r(NULL, "\n", &sp)) {
        int nc = 1; for (char *q = ln; *q; q++) if (*q == '\t') nc++;
        if (nc > max_c) max_c = nc;
        r++;
    }
    free(dup);
    if (r == 0 || max_c == 0) { free(cells); return NULL; }
    for (int i = 0; i < r; i++) cells[i] = calloc((size_t)max_c, sizeof(char *));
    dup = strdup(tsv);
    int ri = 0; sp = NULL;
    for (char *ln = strtok_r(dup, "\n", &sp); ln && ri < r; ln = strtok_r(NULL, "\n", &sp)) {
        int ci = 0; char *cp = ln;
        while (ci < max_c) {
            char *tab = strchr(cp, '\t');
            if (tab) *tab = '\0';
            cells[ri][ci++] = strdup(cp);
            if (!tab) break;
            cp = tab + 1;
        }
        for (; ci < max_c; ci++) cells[ri][ci] = strdup("");
        ri++;
    }
    free(dup);
    *out_rows = ri; *out_cols = max_c;
    return cells;
}

static void tbl_btn_cb(GtkButton *b, gpointer d) {
    int mode = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(b), "mode"));
    TableCtx *ctx = d;
    if (mode == 0) {
        GString *gs = g_string_new("");
        for (int r = 0; r < ctx->rows; r++) {
            for (int c = 0; c < ctx->cols; c++) {
                if (c > 0) g_string_append_c(gs, '\t');
                g_string_append(gs, ctx->cells[r][c] ? ctx->cells[r][c] : "");
            }
            g_string_append_c(gs, '\n');
        }
        clipboard_copy_text(gs->str); g_string_free(gs, TRUE);
        sholuna_notify("Sholuna 表格识别", "已复制 TSV（可直接粘贴至 Excel/WPS）");
    } else if (mode == 1) {
        char *md = NULL;
        if (table_export_markdown(ctx->cells, ctx->rows, ctx->cols, &md)) {
            clipboard_copy_text(md); free(md);
            sholuna_notify("Sholuna 表格识别", "已复制 Markdown 表格");
        }
    } else {
        config_ensure_dirs(&g_app.cfg);
        char path[PATH_MAX];
        make_screenshot_path(path, sizeof(path), g_app.cfg.save_dir, "Sholuna_table", mode == 2 ? "xlsx" : "csv");
        bool ok = (mode == 2) ? table_export_xlsx(ctx->cells, ctx->rows, ctx->cols, path)
                              : table_export_csv(ctx->cells, ctx->rows, ctx->cols, path);
        if (ok) { clipboard_copy_file(path); sholuna_notify("Sholuna 表格已导出", path); }
    }
}
static void tbl_destroy(GtkWidget *w, gpointer d) {
    (void)w; TableCtx *ctx = d;
    free_cells(ctx->cells, ctx->rows, ctx->cols); free(ctx);
}

typedef struct { cairo_surface_t *surf; char ***cells; int rows, cols; } TableJob;
static gboolean table_done_idle(gpointer d) {
    TableJob *job = d;
    TableCtx *ctx = calloc(1, sizeof(TableCtx));
    ctx->cells = job->cells; ctx->rows = job->rows; ctx->cols = job->cols;
    GtkWidget *win = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_title(GTK_WINDOW(win), "Sholuna 表格识别 (Excel / CSV / Markdown)");
    gtk_window_set_default_size(GTK_WINDOW(win), 660, 360);
    gtk_window_set_keep_above(GTK_WINDOW(win), TRUE);
    gtk_window_set_position(GTK_WINDOW(win), GTK_WIN_POS_CENTER);
    gtk_style_context_add_class(gtk_widget_get_style_context(win), "sholuna-dark");
    ctx->win = win;

    GtkWidget *vb = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_container_set_border_width(GTK_CONTAINER(vb), 12);

    if (ctx->rows > 0 && ctx->cols > 0) {
        GType *types = malloc((size_t)ctx->cols * sizeof(GType));
        for (int c = 0; c < ctx->cols; c++) types[c] = G_TYPE_STRING;
        GtkListStore *ls = gtk_list_store_newv(ctx->cols, types);
        free(types);
        for (int r = 0; r < ctx->rows; r++) {
            GtkTreeIter it; gtk_list_store_append(ls, &it);
            for (int c = 0; c < ctx->cols; c++)
                gtk_list_store_set(ls, &it, c, ctx->cells[r][c] ? ctx->cells[r][c] : "", -1);
        }
        GtkWidget *tv = gtk_tree_view_new_with_model(GTK_TREE_MODEL(ls));
        g_object_unref(ls);
        for (int c = 0; c < ctx->cols; c++) {
            char cn[8]; col_name_xlsx(c, cn);
            GtkTreeViewColumn *col = gtk_tree_view_column_new_with_attributes(
                cn, gtk_cell_renderer_text_new(), "text", c, NULL);
            gtk_tree_view_append_column(GTK_TREE_VIEW(tv), col);
        }
        GtkWidget *sc = gtk_scrolled_window_new(NULL, NULL);
        gtk_container_add(GTK_CONTAINER(sc), tv);
        gtk_box_pack_start(GTK_BOX(vb), sc, TRUE, TRUE, 0);
    } else {
        gtk_box_pack_start(GTK_BOX(vb), gtk_label_new("(未识别到表格内容)"), TRUE, TRUE, 0);
    }

    GtkWidget *hb = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    static const char *LBLS[4] = { "复制 Excel/TSV", "复制 Markdown", "导出 .xlsx", "导出 .csv" };
    for (int i = 0; i < 4; i++) {
        GtkWidget *b = gtk_button_new_with_label(LBLS[i]);
        if (i == 0) gtk_style_context_add_class(gtk_widget_get_style_context(b), "sholuna-accent");
        gtk_widget_set_sensitive(b, ctx->rows > 0 && ctx->cols > 0);
        g_object_set_data(G_OBJECT(b), "mode", GINT_TO_POINTER(i));
        g_signal_connect(b, "clicked", G_CALLBACK(tbl_btn_cb), ctx);
        gtk_box_pack_start(GTK_BOX(hb), b, FALSE, FALSE, 0);
    }
    g_signal_connect(win, "key-press-event", G_CALLBACK(win_esc_close), NULL);
    g_signal_connect(win, "destroy", G_CALLBACK(tbl_destroy), ctx);
    gtk_box_pack_start(GTK_BOX(vb), hb, FALSE, FALSE, 0);
    gtk_container_add(GTK_CONTAINER(win), vb);
    gtk_widget_show_all(win);

    cairo_surface_destroy(job->surf); free(job);
    return G_SOURCE_REMOVE;
}

static gpointer table_thread(gpointer d) {
    TableJob *job = d;
    char *err = NULL;
    char *tsv = ai_vision_chat_surface_sync(
        job->surf,
        "Extract the table in this image as pure TSV (tab-separated values, one row per line). Output ONLY the TSV data, no markdown fences or explanation.",
        &err);
    free(err);
    if (tsv && *tsv) {
        job->cells = parse_tsv_table(tsv, &job->rows, &job->cols);
        free(tsv);
    }
    if (!job->cells) {
        /* Offline fallback: cluster Tesseract TSV words by line and X-gap */
        OcrWordList wl;
        if (ocr_extract_words_sync(job->surf, &wl)) {
            GString *gs = g_string_new("");
            int cur_ln = -1, cur_par = -1, prev_r = -1;
            for (int i = 0; i < wl.count; i++) {
                OcrWord *w = &wl.words[i];
                if (i > 0 && (w->par_id != cur_par || w->line_id != cur_ln)) {
                    g_string_append_c(gs, '\n'); prev_r = -1;
                } else if (prev_r >= 0) {
                    if (w->x - prev_r >= 24) g_string_append_c(gs, '\t');
                    else g_string_append_c(gs, ' ');
                }
                g_string_append(gs, w->text);
                cur_par = w->par_id; cur_ln = w->line_id; prev_r = w->x + w->w;
            }
            ocr_words_free(&wl);
            job->cells = parse_tsv_table(gs->str, &job->rows, &job->cols);
            g_string_free(gs, TRUE);
        }
    }
    g_idle_add(table_done_idle, job);
    return NULL;
}

void ai_table_run_on_surface(cairo_surface_t *surf) {
    if (!surf) return;
    TableJob *job = calloc(1, sizeof(TableJob));
    job->surf = surface_clone_rgb24(surf);
    sholuna_notify("Sholuna 表格识别", "正在提取表格结构...");
    g_thread_unref(g_thread_new("sholuna-table", table_thread, job));
}

/* ---- AI Visual Copilot (Multi-Turn Ask AI) & Semantic Redaction ---- */
char *ai_extract_first_code_block(const char *md) {
    if (!md) return strdup("");
    const char *start = strstr(md, "```");
    if (!start) {
        const char *s = md;
        while (*s && isspace((unsigned char)*s)) s++;
        char *r = strdup(s);
        size_t l = strlen(r);
        while (l > 0 && isspace((unsigned char)r[l - 1])) r[--l] = '\0';
        return r;
    }
    const char *nl = strchr(start + 3, '\n');
    const char *body = nl ? (nl + 1) : (start + 3);
    const char *end = strstr(body, "```");
    size_t len = end ? (size_t)(end - body) : strlen(body);
    while (len > 0 && (body[len - 1] == '\n' || body[len - 1] == '\r')) len--;
    return g_strndup(body, len);
}

static char *ai_vision_multiturn_sync(const char *b64_png, const char **roles,
                                      const char **msgs, int n_msgs, char **out_err) {
    if (out_err) *out_err = NULL;
    if (!b64_png || n_msgs <= 0) return NULL;
    GString *body = g_string_new("{\"model\":");
    json_esc(body, g_app.cfg.ai_model);
    g_string_append(body, ",\"temperature\":0.2,\"messages\":[");
    for (int i = 0; i < n_msgs; i++) {
        if (i > 0) g_string_append_c(body, ',');
        g_string_append(body, "{\"role\":");
        json_esc(body, roles[i]);
        g_string_append(body, ",\"content\":");
        if (i == 0 && strcmp(roles[i], "user") == 0) {
            g_string_append(body, "[{\"type\":\"text\",\"text\":");
            json_esc(body, msgs[i]);
            g_string_append(body, "},{\"type\":\"image_url\",\"image_url\":{\"url\":\"data:image/png;base64,");
            g_string_append(body, b64_png);
            g_string_append(body, "\"}}]}");
        } else {
            json_esc(body, msgs[i]);
            g_string_append_c(body, '}');
        }
    }
    g_string_append(body, "]}");

    char tmpl[] = "/tmp/sholuna-ask-XXXXXX.json";
    int fd = mkstemps(tmpl, 5);
    if (fd < 0) {
        g_string_free(body, TRUE);
        if (out_err) *out_err = strdup("无法创建临时请求文件");
        return NULL;
    }
    size_t off = 0;
    while (off < body->len) {
        ssize_t wr = write(fd, body->str + off, body->len - off);
        if (wr <= 0) break;
        off += (size_t)wr;
    }
    close(fd);
    g_string_free(body, TRUE);

    char auth_hdr[320] = {0};
    char data_arg[PATH_MAX + 4];
    snprintf(data_arg, sizeof(data_arg), "@%s", tmpl);
    char *argv[16]; int n = 0;
    argv[n++] = "/usr/bin/curl"; argv[n++] = "-sS"; argv[n++] = "--max-time"; argv[n++] = "90";
    argv[n++] = "-X"; argv[n++] = "POST";
    argv[n++] = "-H"; argv[n++] = "Content-Type: application/json";
    if (g_app.cfg.ai_api_key[0]) {
        snprintf(auth_hdr, sizeof(auth_hdr), "Authorization: Bearer %s", g_app.cfg.ai_api_key);
        argv[n++] = "-H"; argv[n++] = auth_hdr;
    }
    argv[n++] = "--data-binary"; argv[n++] = data_arg;
    argv[n++] = g_app.cfg.ai_api_url; argv[n] = NULL;

    gchar *out_buf = NULL, *err_buf = NULL;
    gint status = 0; GError *err = NULL;
    gboolean ok = g_spawn_sync(NULL, argv, NULL, G_SPAWN_DEFAULT, NULL, NULL,
                               &out_buf, &err_buf, &status, &err);
    unlink(tmpl);
    if (err) g_error_free(err);

    char *res = NULL;
    if (ok && status == 0 && out_buf && *out_buf) {
        res = extract_content_json(out_buf);
        if (!res && out_err) *out_err = strdup("视觉模型返回无法解析");
    } else if (out_err) {
        char msg[1024];
        snprintf(msg, sizeof(msg), "请求失败 (%s)：%s", g_app.cfg.ai_api_url,
                 (err_buf && *err_buf) ? err_buf : "请确认服务已启动");
        *out_err = strdup(msg);
    }
    g_free(out_buf); g_free(err_buf);
    return res;
}

#define MAX_ASK_TURNS 24

typedef struct {
    GtkWidget *win, *entry, *btn_send, *btn_presets[5], *lbl_status;
    GtkTextBuffer *buf;
    GtkWidget *tv;
    gchar *b64_png;
    char *roles[MAX_ASK_TURNS];
    char *msgs[MAX_ASK_TURNS];
    int n_msgs;
    char *last_reply;
    bool busy;
    bool alive;
    int refcount;
} AskCtx;

static void ask_ctx_unref(AskCtx *ctx) {
    if (--ctx->refcount > 0) return;
    g_free(ctx->b64_png);
    for (int i = 0; i < ctx->n_msgs; i++) { free(ctx->roles[i]); free(ctx->msgs[i]); }
    free(ctx->last_reply);
    free(ctx);
}

static void ask_append(AskCtx *ctx, const char *who, const char *text, const char *tag) {
    GtkTextIter end;
    gtk_text_buffer_get_end_iter(ctx->buf, &end);
    if (gtk_text_buffer_get_char_count(ctx->buf) > 0)
        gtk_text_buffer_insert(ctx->buf, &end, "\n\n", -1);
    gtk_text_buffer_insert_with_tags_by_name(ctx->buf, &end, who, -1, tag, NULL);
    gtk_text_buffer_insert(ctx->buf, &end, "\n", -1);
    gtk_text_buffer_insert(ctx->buf, &end, text ? text : "", -1);
    GtkTextMark *m = gtk_text_buffer_get_insert(ctx->buf);
    gtk_text_buffer_get_end_iter(ctx->buf, &end);
    gtk_text_buffer_place_cursor(ctx->buf, &end);
    gtk_text_view_scroll_to_mark(GTK_TEXT_VIEW(ctx->tv), m, 0.0, TRUE, 0.0, 1.0);
}

typedef struct {
    AskCtx *ctx;
    char *reply;
    char *err;
    gchar *b64_copy;
    char *roles[MAX_ASK_TURNS];
    char *msgs[MAX_ASK_TURNS];
    int n_msgs;
} AskJob;

static void ask_set_busy(AskCtx *ctx, bool busy) {
    ctx->busy = busy;
    gtk_widget_set_sensitive(ctx->btn_send, !busy);
    for (int i = 0; i < 5; i++) gtk_widget_set_sensitive(ctx->btn_presets[i], !busy);
    gtk_label_set_text(GTK_LABEL(ctx->lbl_status), busy ? "思考中..." : "就绪 (Esc 关闭)");
}

static gboolean ask_done_idle(gpointer d) {
    AskJob *job = d;
    AskCtx *ctx = job->ctx;
    if (ctx->alive) {
        ask_set_busy(ctx, false);
        if (job->reply) {
            if (ctx->n_msgs < MAX_ASK_TURNS) {
                ctx->roles[ctx->n_msgs] = strdup("assistant");
                ctx->msgs[ctx->n_msgs] = strdup(job->reply);
                ctx->n_msgs++;
            }
            free(ctx->last_reply);
            ctx->last_reply = strdup(job->reply);
            ask_append(ctx, "Sholuna AI:", job->reply, "ai-tag");
        } else {
            ask_append(ctx, "错误:", job->err ? job->err : "无回复", "err-tag");
        }
    }
    for (int i = 0; i < job->n_msgs; i++) { free(job->roles[i]); free(job->msgs[i]); }
    g_free(job->b64_copy);
    free(job->reply); free(job->err); free(job);
    ask_ctx_unref(ctx);
    return G_SOURCE_REMOVE;
}

static gpointer ask_thread_fn(gpointer d) {
    AskJob *job = d;
    job->reply = ai_vision_multiturn_sync(job->b64_copy, (const char **)job->roles,
                                          (const char **)job->msgs, job->n_msgs, &job->err);
    g_idle_add(ask_done_idle, job);
    return NULL;
}

static void ask_send_prompt(AskCtx *ctx, const char *prompt) {
    if (!ctx || !ctx->alive || ctx->busy || !prompt || !*prompt) return;
    if (ctx->n_msgs >= MAX_ASK_TURNS - 1) {
        ask_append(ctx, "提示:", "已达最大对话轮次，请重开窗口。", "err-tag");
        return;
    }
    ctx->roles[ctx->n_msgs] = strdup("user");
    ctx->msgs[ctx->n_msgs] = strdup(prompt);
    ctx->n_msgs++;
    ask_append(ctx, "你:", prompt, "user-tag");
    ask_set_busy(ctx, true);

    AskJob *job = calloc(1, sizeof(AskJob));
    ctx->refcount++;
    job->ctx = ctx;
    job->b64_copy = g_strdup(ctx->b64_png);
    job->n_msgs = ctx->n_msgs;
    for (int i = 0; i < ctx->n_msgs; i++) {
        job->roles[i] = strdup(ctx->roles[i]);
        job->msgs[i] = strdup(ctx->msgs[i]);
    }
    g_thread_unref(g_thread_new("sholuna-ask", ask_thread_fn, job));
}

static void on_ask_send(GtkWidget *w, gpointer d) {
    (void)w; AskCtx *ctx = d;
    const char *txt = gtk_entry_get_text(GTK_ENTRY(ctx->entry));
    if (!txt || !*txt) return;
    char *copy = strdup(txt);
    gtk_entry_set_text(GTK_ENTRY(ctx->entry), "");
    ask_send_prompt(ctx, copy);
    free(copy);
}

static void on_ask_preset(GtkButton *b, gpointer d) {
    AskCtx *ctx = d;
    const char *prompt = (const char *)g_object_get_data(G_OBJECT(b), "prompt");
    if (prompt) ask_send_prompt(ctx, prompt);
}

static void on_ask_copy_last(GtkButton *b, gpointer d) {
    (void)b; AskCtx *ctx = d;
    if (ctx->last_reply) { clipboard_copy_text(ctx->last_reply); sholuna_notify("Sholuna AI", "已复制最后回复"); }
}
static void on_ask_copy_code(GtkButton *b, gpointer d) {
    (void)b; AskCtx *ctx = d;
    if (!ctx->last_reply) return;
    char *code = ai_extract_first_code_block(ctx->last_reply);
    clipboard_copy_text(code); free(code);
    sholuna_notify("Sholuna AI", "已提取并复制代码块");
}
static void on_ask_pin_md(GtkButton *b, gpointer d) {
    (void)b; AskCtx *ctx = d;
    if (ctx->last_reply) pin_create_from_text(ctx->last_reply);
}
static void on_ask_destroy(GtkWidget *w, gpointer d) {
    (void)w; AskCtx *ctx = d;
    ctx->alive = false;
    ask_ctx_unref(ctx);
}

void ai_ask_run_on_surface(cairo_surface_t *surf) {
    if (!surf) return;
    size_t png_len = 0;
    uint8_t *png_buf = png_encode_memory(surf, 2, 96, &png_len);
    if (!png_buf || png_len == 0) return;

    AskCtx *ctx = calloc(1, sizeof(AskCtx));
    ctx->b64_png = g_base64_encode(png_buf, png_len);
    ctx->alive = true;
    ctx->refcount = 1;

    GdkPixbufLoader *ld = gdk_pixbuf_loader_new();
    gdk_pixbuf_loader_write(ld, png_buf, png_len, NULL);
    gdk_pixbuf_loader_close(ld, NULL);
    GdkPixbuf *pb = gdk_pixbuf_loader_get_pixbuf(ld);
    GdkPixbuf *thumb = NULL;
    if (pb) {
        int pw = gdk_pixbuf_get_width(pb), ph = gdk_pixbuf_get_height(pb);
        double sc = fmin(160.0 / pw, 92.0 / ph); if (sc > 1.0) sc = 1.0;
        thumb = gdk_pixbuf_scale_simple(pb, (int)(pw * sc) > 1 ? (int)(pw * sc) : 1,
                                        (int)(ph * sc) > 1 ? (int)(ph * sc) : 1, GDK_INTERP_BILINEAR);
    }
    g_object_unref(ld);
    free(png_buf);

    GtkWidget *win = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_title(GTK_WINDOW(win), "Sholuna AI 视觉副驾");
    gtk_window_set_default_size(GTK_WINDOW(win), 740, 560);
    gtk_window_set_keep_above(GTK_WINDOW(win), TRUE);
    gtk_window_set_position(GTK_WINDOW(win), GTK_WIN_POS_CENTER);
    gtk_style_context_add_class(gtk_widget_get_style_context(win), "sholuna-dark");
    ctx->win = win;

    GtkWidget *vb = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_container_set_border_width(GTK_CONTAINER(vb), 12);

    GtkWidget *top = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
    if (thumb) {
        GtkWidget *im = gtk_image_new_from_pixbuf(thumb);
        g_object_unref(thumb);
        gtk_box_pack_start(GTK_BOX(top), im, FALSE, FALSE, 0);
    }
    GtkWidget *tvb = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    static const struct { const char *lbl; const char *prompt; } PRESETS[5] = {
        {"提取代码", "请准确提取截图中的全部代码，使用 Markdown 代码块输出，保持缩进原样。"},
        {"诊断报错", "请诊断截图中的报错或异常原因，并给出简洁可执行的修复步骤。"},
        {"总结要点", "请用简洁中文要点总结截图中的核心信息。"},
        {"还原HTML", "请用简洁的 HTML+CSS 还原截图中的界面结构。"},
        {"深度解读", "请详细解释截图中的内容、逻辑与关键细节。"},
    };
    GtkWidget *prow = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 5);
    for (int i = 0; i < 5; i++) {
        ctx->btn_presets[i] = gtk_button_new_with_label(PRESETS[i].lbl);
        g_object_set_data(G_OBJECT(ctx->btn_presets[i]), "prompt", (gpointer)PRESETS[i].prompt);
        g_signal_connect(ctx->btn_presets[i], "clicked", G_CALLBACK(on_ask_preset), ctx);
        gtk_box_pack_start(GTK_BOX(prow), ctx->btn_presets[i], FALSE, FALSE, 0);
    }
    gtk_box_pack_start(GTK_BOX(tvb), prow, FALSE, FALSE, 0);
    ctx->lbl_status = gtk_label_new("就绪 · 点击上方快捷指令或输入问题追问 (Esc 关闭)");
    gtk_widget_set_halign(ctx->lbl_status, GTK_ALIGN_START);
    gtk_style_context_add_class(gtk_widget_get_style_context(ctx->lbl_status), "sholuna-dim");
    gtk_box_pack_start(GTK_BOX(tvb), ctx->lbl_status, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(top), tvb, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(vb), top, FALSE, FALSE, 0);

    GtkWidget *sc = gtk_scrolled_window_new(NULL, NULL);
    ctx->tv = gtk_text_view_new();
    gtk_text_view_set_editable(GTK_TEXT_VIEW(ctx->tv), FALSE);
    gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(ctx->tv), GTK_WRAP_WORD_CHAR);
    gtk_text_view_set_left_margin(GTK_TEXT_VIEW(ctx->tv), 8);
    gtk_text_view_set_right_margin(GTK_TEXT_VIEW(ctx->tv), 8);
    ctx->buf = gtk_text_view_get_buffer(GTK_TEXT_VIEW(ctx->tv));
    gtk_text_buffer_create_tag(ctx->buf, "user-tag", "foreground", "#38BDF8", "weight", PANGO_WEIGHT_BOLD, NULL);
    gtk_text_buffer_create_tag(ctx->buf, "ai-tag", "foreground", "#4ADE80", "weight", PANGO_WEIGHT_BOLD, NULL);
    gtk_text_buffer_create_tag(ctx->buf, "err-tag", "foreground", "#F87171", "weight", PANGO_WEIGHT_BOLD, NULL);
    gtk_container_add(GTK_CONTAINER(sc), ctx->tv);
    gtk_box_pack_start(GTK_BOX(vb), sc, TRUE, TRUE, 0);

    GtkWidget *ihb = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    ctx->entry = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(ctx->entry), "向本地多模态模型提问或继续追问...");
    ctx->btn_send = gtk_button_new_with_label("发送");
    gtk_style_context_add_class(gtk_widget_get_style_context(ctx->btn_send), "sholuna-accent");
    g_signal_connect(ctx->entry, "activate", G_CALLBACK(on_ask_send), ctx);
    g_signal_connect(ctx->btn_send, "clicked", G_CALLBACK(on_ask_send), ctx);
    gtk_box_pack_start(GTK_BOX(ihb), ctx->entry, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(ihb), ctx->btn_send, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(vb), ihb, FALSE, FALSE, 0);

    GtkWidget *fhb = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    GtkWidget *bc = gtk_button_new_with_label("复制最后回复");
    GtkWidget *bcode = gtk_button_new_with_label("复制代码块");
    GtkWidget *bpin = gtk_button_new_with_label("贴图为 Markdown 卡片");
    g_signal_connect(bc, "clicked", G_CALLBACK(on_ask_copy_last), ctx);
    g_signal_connect(bcode, "clicked", G_CALLBACK(on_ask_copy_code), ctx);
    g_signal_connect(bpin, "clicked", G_CALLBACK(on_ask_pin_md), ctx);
    gtk_box_pack_start(GTK_BOX(fhb), bc, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(fhb), bcode, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(fhb), bpin, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(vb), fhb, FALSE, FALSE, 0);

    g_signal_connect(win, "key-press-event", G_CALLBACK(win_esc_close), NULL);
    g_signal_connect(win, "destroy", G_CALLBACK(on_ask_destroy), ctx);
    gtk_container_add(GTK_CONTAINER(win), vb);
    gtk_widget_show_all(win);
    gtk_widget_grab_focus(ctx->entry);
}

int ai_smart_redact_surface_sync(cairo_surface_t *surf, const OcrWordList *wl,
                                 Rect *out_rects, int max_rects) {
    if (!surf || !wl || wl->count == 0 || !out_rects || max_rects <= 0) return 0;
    GString *lines = g_string_new("");
    int cur_ln = -1, cur_par = -1;
    for (int i = 0; i < wl->count; i++) {
        const OcrWord *w = &wl->words[i];
        if (i > 0 && (w->par_id != cur_par || w->line_id != cur_ln)) g_string_append_c(lines, '\n');
        else if (i > 0) g_string_append_c(lines, ' ');
        g_string_append(lines, w->text);
        cur_par = w->par_id; cur_ln = w->line_id;
    }
    char prompt[8192];
    snprintf(prompt, sizeof(prompt),
             "Identify all sensitive PII substrings in this screenshot (person names, usernames, emails, "
             "phone numbers, IPs, URLs with secrets, API tokens/keys, ID numbers, company/group names, addresses). "
             "OCR reference:\n%s\n\nOutput ONLY the exact sensitive substrings, one per line, with NO bullets or explanation.",
             lines->str);
    g_string_free(lines, TRUE);

    char *err = NULL;
    char *resp = ai_vision_chat_surface_sync(surf, prompt, &err);
    free(err);
    if (!resp || !*resp) { free(resp); return 0; }

    int found = 0;
    char *sp = NULL;
    for (char *ln = strtok_r(resp, "\n", &sp); ln && found < max_rects; ln = strtok_r(NULL, "\n", &sp)) {
        while (*ln == ' ' || *ln == '\t' || *ln == '-' || *ln == '*') ln++;
        size_t l = strlen(ln);
        while (l > 0 && (ln[l - 1] == '\r' || ln[l - 1] == ' ' || ln[l - 1] == '\t')) ln[--l] = '\0';
        if (l < 2) continue;

        /* Match single OCR word or substring overlap */
        for (int i = 0; i < wl->count && found < max_rects; i++) {
            const OcrWord *w = &wl->words[i];
            if (!w->text || strlen(w->text) < 2) continue;
            if (strcasestr(w->text, ln) || (strlen(w->text) >= 3 && strcasestr(ln, w->text))) {
                Rect r = { w->x - 2, w->y - 2, w->w + 4, w->h + 4 };
                bool dup = false;
                for (int k = 0; k < found; k++) {
                    if (abs(out_rects[k].x - r.x) < 4 && abs(out_rects[k].y - r.y) < 4) { dup = true; break; }
                }
                if (!dup) out_rects[found++] = r;
            }
        }
    }
    free(resp);
    return found;
}
