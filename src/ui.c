/* rendu (cairo + pango) et interactions : même disposition que shell.qml */
#include "qp.h"
#include <math.h>
#include <setjmp.h>
#include <sys/eventfd.h>
#include <sys/resource.h>
#include <unistd.h>
#include <jpeglib.h>
#include <pango/pangocairo.h>
#include <xkbcommon/xkbcommon.h>

#define MONO "JetBrainsMono Nerd Font"
#define SANS "Noto Sans"

enum { A_TAB_LOCAL = 1, A_TAB_WH, A_GENERAL, A_ANIME, A_DOWNLOAD, A_APPLY, A_SEARCH, A_SORT0 };
typedef struct { double x, y, w, h; int act; } Rect;
static Rect hits[32];
static double hx = -1e9, hy = -1e9;
static int nhits;
static double view_w, view_h;
static double goal;            /* position visée */
static bool hover_live;        /* le pointeur est le dernier moyen de navigation utilisé */
static int hover_card = -1;    /* carte sous le pointeur au dernier contrôle */
#define INTRO_MS 800           /* glissement d'ouverture, comme shell.qml */
#define INTRO_CARDS 6
static int64_t intro_us;       /* début de l'intro (0 = terminée) */
static double intro_from;
typedef struct { double poly[8]; int index; } CardHit;
static CardHit cards[160];
static int ncards;

List *cur_list(void) { return app.tab == TAB_WALLHAVEN ? &app.wh : &app.view; }

/* la liste ne boucle pas : l'indice reste borné comme dans la version QML */
Entry *entry_at(int v) {
    List *l = cur_list();
    return v >= 0 && v < l->n ? l->v[v] : NULL;
}

static double out_cubic(double t) { t = 1 - CLAMP(t, 0, 1); return 1 - t * t * t; }
static double lerp(double a, double b, double t) { return a + (b - a) * t; }

/* Mouvement : app.pos suit « goal » comme un ressort amorti sans rebond.
 * app.vel = vitesse actuelle : un nouvel ordre ne la remet jamais à zéro,
 * donc pas d'arrêt ni de redémarrage entre deux cartes. */
static void update_pos(void) {
    if (!app.pos_anim) return;
    int64_t now = now_ms();
    double dt = CLAMP(now - app.pos_us, 0, 50) / 1000.0;
    app.pos_us = now;
    int n = cur_list()->n;
    if (intro_us) {                                /* OutQuint */
        double t = CLAMP((now - intro_us) / (double)INTRO_MS, 0, 1), r = 1 - t;
        app.pos = intro_from + (goal - intro_from) * (1 - r * r * r * r * r);
        if (t >= 1) { intro_us = 0; app.pos_anim = false; }
        return;
    }
    double w = 4000.0 / MAX(app.cfg.scroll_duration, 1);   /* raideur */
    double x = app.pos - goal, b = app.vel + w * x, k = exp(-w * dt);
    app.pos = goal + (x + b * dt) * k;
    app.vel = (app.vel - w * b * dt) * k;
    app.pos = CLAMP(app.pos, 0, MAX(0, n - 1));
    if (fabs(app.pos - goal) < .001 && fabs(app.vel) < .01) {
        app.pos = goal;
        app.vel = 0;
        app.pos_anim = false;
    }
}

static void start_motion(void) {
    if (!app.pos_anim) {
        app.pos_us = now_ms();
        app.vel = 0;
        app.pos_anim = true;
    }
    app.dirty = true;
}

void select_index(int i, bool animate) {
    int n = cur_list()->n;
    update_pos();
    intro_us = 0;
    if (!n) i = 0;
    else i = CLAMP(i, 0, n - 1);
    app.sel = i;
    goal = i;
    if (animate && app.cfg.scroll_duration > 0) {
        if (fabs(app.pos - goal) > 6) app.pos = goal + (app.pos > goal ? 6 : -6);  /* grands sauts */
        if (app.pos != goal) start_motion();
    } else {
        app.pos = i;
        app.vel = 0;
        app.pos_anim = false;
    }
    app.dirty = true;
    if (app.tab == TAB_WALLHAVEN) wh_more();
}

/* ── images ────────────────────────────────────────────────────── */
struct jerr { struct jpeg_error_mgr mgr; jmp_buf jb; };
static void jfail(j_common_ptr c) { longjmp(((struct jerr *)c->err)->jb, 1); }
static void jquiet(j_common_ptr c) { (void)c; }

static cairo_surface_t *load_jpeg(const char *path, int tw, int th) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    struct jpeg_decompress_struct d;
    struct jerr e;
    cairo_surface_t *volatile s = NULL;
    d.err = jpeg_std_error(&e.mgr);
    e.mgr.error_exit = jfail;
    e.mgr.output_message = jquiet;
    if (setjmp(e.jb)) {
        jpeg_destroy_decompress(&d);
        fclose(f);
        if (s) cairo_surface_destroy(s);
        return NULL;
    }
    jpeg_create_decompress(&d);
    jpeg_stdio_src(&d, f);
    jpeg_read_header(&d, TRUE);
    d.out_color_space = JCS_EXT_BGRX;          /* = CAIRO_FORMAT_RGB24 (little endian) */
    d.scale_denom = 8;
    for (d.scale_num = 1; d.scale_num < 8; d.scale_num++)
        if (d.image_width * d.scale_num / 8 >= (unsigned)tw && d.image_height * d.scale_num / 8 >= (unsigned)th) break;
    jpeg_start_decompress(&d);
    s = cairo_image_surface_create(CAIRO_FORMAT_RGB24, d.output_width, d.output_height);
    if (cairo_surface_status(s)) longjmp(e.jb, 1);
    unsigned char *px = cairo_image_surface_get_data(s);
    int stride = cairo_image_surface_get_stride(s);
    while (d.output_scanline < d.output_height) {
        JSAMPROW row = px + (size_t)stride * d.output_scanline;
        jpeg_read_scanlines(&d, &row, 1);
    }
    cairo_surface_mark_dirty(s);
    jpeg_finish_decompress(&d);
    jpeg_destroy_decompress(&d);
    fclose(f);
    return s;
}

/* recadrage « PreserveAspectCrop » une seule fois, à la taille de la carte */
static cairo_surface_t *scale_card(const char *path, int w, int h, int scale) {
    int pw = w * scale, ph = h * scale;
    cairo_surface_t *src = load_jpeg(path, pw, ph);
    if (!src) return NULL;
    double sw = cairo_image_surface_get_width(src), sh = cairo_image_surface_get_height(src);
    double k = MAX(pw / sw, ph / sh);
    cairo_surface_t *out = cairo_image_surface_create(CAIRO_FORMAT_RGB24, pw, ph);
    cairo_t *cr = cairo_create(out);
    cairo_translate(cr, (pw - sw * k) / 2, (ph - sh * k) / 2);
    cairo_scale(cr, k, k);
    cairo_set_source_surface(cr, src, 0, 0);
    cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_GOOD);
    cairo_paint(cr);
    cairo_destroy(cr);
    cairo_surface_destroy(src);
    cairo_surface_set_device_scale(out, scale, scale);
    return out;
}

/* ── décodage dans un thread : l'animation n'attend jamais le disque ── */
typedef struct { Entry *e; char *path; int w, h, scale; cairo_surface_t *out; } Load;
static GMutex load_lock;
static GCond load_cond;
static GQueue load_req = G_QUEUE_INIT, load_res = G_QUEUE_INIT;
static int wake_fd = -1;
#define MAX_PENDING_LOADS 24

static gpointer loader(gpointer unused) {
    (void)unused;
    setpriority(PRIO_PROCESS, 0, 8);   /* ne prive jamais le thread de rendu */
    for (;;) {
        g_mutex_lock(&load_lock);
        while (g_queue_is_empty(&load_req)) g_cond_wait(&load_cond, &load_lock);
        Load *l = g_queue_pop_head(&load_req);   /* LIFO : cartes visibles d'abord */
        g_mutex_unlock(&load_lock);
        l->out = scale_card(l->path, l->w, l->h, l->scale);
        g_mutex_lock(&load_lock);
        g_queue_push_tail(&load_res, l);
        g_mutex_unlock(&load_lock);
        uint64_t one = 1;
        if (write(wake_fd, &one, sizeof one) < 0) continue;
    }
    return NULL;
}

int loader_fd(void) {
    if (wake_fd < 0) {
        wake_fd = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
        g_thread_unref(g_thread_new("images", loader, NULL));
    }
    return wake_fd;
}

void loader_collect(void) {
    uint64_t n;
    if (read(wake_fd, &n, sizeof n) < 0) return;
    Load *l;
    g_mutex_lock(&load_lock);
    while ((l = g_queue_pop_head(&load_res))) {
        g_mutex_unlock(&load_lock);
        entry_drop_surface(l->e);
        l->e->surf = l->out;
        l->e->surf_scale = l->scale;
        l->e->loading = false;
        l->e->failed = !l->out;
        g_free(l->path);
        g_free(l);
        app.dirty = true;
        g_mutex_lock(&load_lock);
    }
    g_mutex_unlock(&load_lock);
}

static cairo_surface_t *card_surface(Entry *e, int w, int h, int scale) {
    if (e->surf && e->surf_scale == scale) return e->surf;
    if (!e->loading && !e->failed && !e->need_thumb) {
        loader_fd();
        Load *l = g_new0(Load, 1);
        *l = (Load){ e, g_strdup(e->thumb), w, h, scale, NULL };
        e->loading = true;
        g_mutex_lock(&load_lock);
        /* au défilement rapide, on jette les vieilles demandes devenues inutiles */
        while (g_queue_get_length(&load_req) >= MAX_PENDING_LOADS) {
            Load *old = g_queue_pop_tail(&load_req);
            if (old) {
                old->e->loading = false;
                g_free(old->path);
                g_free(old);
            }
        }
        g_queue_push_head(&load_req, l);
        g_cond_signal(&load_cond);
        g_mutex_unlock(&load_lock);
    }
    return e->surf;
}

/* ── primitives ────────────────────────────────────────────────── */
static void rounded(cairo_t *cr, double x, double y, double w, double h, double r) {
    r = MAX(0, MIN(r, MIN(w, h) / 2));
    cairo_new_sub_path(cr);
    cairo_arc(cr, x + w - r, y + r, r, -G_PI / 2, 0);
    cairo_arc(cr, x + w - r, y + h - r, r, 0, G_PI / 2);
    cairo_arc(cr, x + r, y + h - r, r, G_PI / 2, G_PI);
    cairo_arc(cr, x + r, y + r, r, G_PI, 3 * G_PI / 2);
    cairo_close_path(cr);
}

static void quad(cairo_t *cr, double cx, double cy, double x, double y) {
    double x0, y0;
    cairo_get_current_point(cr, &x0, &y0);
    cairo_curve_to(cr, x0 + 2 * (cx - x0) / 3, y0 + 2 * (cy - y0) / 3,
                   x + 2 * (cx - x) / 3, y + 2 * (cy - y) / 3, x, y);
}

/* parallélogramme arrondi, identique au ParallelogramPath QML */
static void parallelogram(cairo_t *cr, double x, double y, double w, double h, double sh, double radius) {
    double r = MAX(0, MIN(radius, MIN(MAX(0, w - sh), h) / 2));
    double hy = hypot(sh, h), sx = r * sh / hy, sy = r * h / hy;
    cairo_move_to(cr, x + sh - sx, y + sy);
    quad(cr, x + sh, y, x + sh + r, y);
    cairo_line_to(cr, x + w - r, y);
    quad(cr, x + w, y, x + w - sx, y + sy);
    cairo_line_to(cr, x + w - sh + sx, y + h - sy);
    quad(cr, x + w - sh, y + h, x + w - sh - r, y + h);
    cairo_line_to(cr, x + r, y + h);
    quad(cr, x, y + h, x + sx, y + h - sy);
    cairo_close_path(cr);
}

static void rgba(cairo_t *cr, const double c[3], double a) { cairo_set_source_rgba(cr, c[0], c[1], c[2], a); }
static const double WHITE[3] = { 1, 1, 1 }, BLACK[3] = { 0, 0, 0 }, RED[3] = { 1, .42, .42 };

/* align : -1 gauche, 0 centré, 1 droite ; retourne la largeur */
static double text(cairo_t *cr, const char *s, const char *font, int px, double x, double y,
                   double maxw, int align, const double col[3], double a, bool shadow) {
    static GHashTable *fonts;
    if (!fonts) fonts = g_hash_table_new(g_str_hash, g_str_equal);
    char fkey[128];
    g_snprintf(fkey, sizeof fkey, "%s@%d", font, px);
    PangoFontDescription *fd = g_hash_table_lookup(fonts, fkey);
    if (!fd) {
        fd = pango_font_description_from_string(font);
        pango_font_description_set_absolute_size(fd, px * PANGO_SCALE);
        g_hash_table_insert(fonts, g_strdup(fkey), fd);
    }
    PangoLayout *l = pango_cairo_create_layout(cr);
    pango_layout_set_font_description(l, fd);
    pango_layout_set_text(l, s, -1);
    if (maxw > 0) {
        pango_layout_set_width(l, maxw * PANGO_SCALE);
        pango_layout_set_wrap(l, PANGO_WRAP_WORD_CHAR);
        pango_layout_set_alignment(l, align < 0 ? PANGO_ALIGN_LEFT : align ? PANGO_ALIGN_RIGHT : PANGO_ALIGN_CENTER);
    }
    int w, h;
    pango_layout_get_pixel_size(l, &w, &h);
    double dx = x;
    if (maxw <= 0) dx = align < 0 ? x : align ? x - w : x - w / 2.0;
    if (col) {
        if (shadow) {
            rgba(cr, BLACK, .6);
            cairo_move_to(cr, dx, y + 1);
            pango_cairo_show_layout(cr, l);
        }
        rgba(cr, col, a);
        cairo_move_to(cr, dx, y);
        pango_cairo_show_layout(cr, l);
    }
    g_object_unref(l);
    return w;
}

static void add_hit(double x, double y, double w, double h, int act) {
    if (nhits < (int)G_N_ELEMENTS(hits)) hits[nhits++] = (Rect){ x, y, w, h, act };
}

/* ── puces (onglets) et sections (filtres Wallhaven) ───────────── */
typedef struct { const char *label; int act; bool on; } Chip;
typedef struct { const char *title; Chip c[6]; int n; } Section;

static double chip_width(cairo_t *cr, const Chip *c) {
    return text(cr, c->label, MONO " Bold", 12, 0, 0, 0, -1, NULL, 0, false) + 22;
}

static void chip(cairo_t *cr, const Chip *c, double x, double y, double w) {
    rounded(cr, x, y, w, 28, 9);
    if (c->on) rgba(cr, app.accent, 1); else rgba(cr, BLACK, .9);
    cairo_fill_preserve(cr);
    rgba(cr, c->on ? app.accent : WHITE, c->on ? 1 : .25);
    cairo_set_line_width(cr, 1.5);
    cairo_stroke(cr);
    static const double dark[3] = { .07, .07, .1 };
    text(cr, c->label, MONO " Bold", 12, x + w / 2, y + 6, 0, 0, c->on ? dark : WHITE, c->on ? 1 : .85, false);
    add_hit(x, y, w, 28, c->act);
}

/* puces avec retour à la ligne ; en arabe l'ordre est inversé */
static double chip_rows(cairo_t *cr, const Chip *c, int n, double x, double y, double maxw, bool center) {
    int i = 0;
    while (i < n) {
        double w[8], total = 0;
        int k = 0;
        while (i + k < n && k < 8) {
            double cw = chip_width(cr, &c[i + k]);
            if (k && total + 6 + cw > maxw) break;
            total += (k ? 6 : 0) + cw;
            w[k++] = cw;
        }
        double cx = center ? x + (maxw - total) / 2 : app.rtl ? x + maxw - total : x;
        for (int j = 0; j < k; j++) {
            int m = app.rtl ? k - 1 - j : j;
            chip(cr, &c[i + m], cx, y, w[m]);
            cx += w[m] + 6;
        }
        i += k;
        y += 34;
    }
    return y;
}

static int tab_chips(Chip *c) {
    c[0] = (Chip){ tr(S_LOCAL), A_TAB_LOCAL, app.tab == TAB_LOCAL };
    c[1] = (Chip){ "Wallhaven", A_TAB_WH, app.tab == TAB_WALLHAVEN };
    return 2;
}

static void sections(Section s[3]) {
    s[0] = (Section){ tr(S_CATEGORIES), { { tr(S_GENERAL), A_GENERAL, app.cat_general },
                                          { tr(S_ANIME), A_ANIME, app.cat_anime } }, 2 };
    s[1] = (Section){ tr(S_SORTING), { { NULL } }, 6 };
    for (int i = 0; i < 6; i++) s[1].c[i] = (Chip){ tr(S_RELEVANCE + i), A_SORT0 + i, app.sort == i };
    s[2] = (Section){ tr(S_ACTIONS), { { tr(S_DOWNLOAD), A_DOWNLOAD, false },
                                       { tr(S_APPLY), A_APPLY, false } }, 2 };
}

static double title_width(cairo_t *cr, const char *s) {
    return text(cr, s, SANS " Bold", 12, 0, 0, 0, -1, NULL, 0, false);
}

/* « Titre : [puce] [puce] » encadré, en rangées centrées (carrousel).
 * draw=false : mesure seulement la hauteur. */
static double section_bar(cairo_t *cr, const Section *s, int W, double y, bool draw) {
    double sw[3], tw[3], h = 0;
    for (int i = 0; i < 3; i++) {
        tw[i] = title_width(cr, s[i].title);
        sw[i] = 24 + tw[i] + 10;
        for (int k = 0; k < s[i].n; k++) sw[i] += chip_width(cr, &s[i].c[k]) + 6;
    }
    for (int i = 0; i < 3;) {
        double total = sw[i];
        int j = i + 1;
        while (j < 3 && total + 14 + sw[j] <= W - 40) total += 14 + sw[j++];
        double x = (W - total) / 2;
        for (int m = i; draw && m < j; m++) {
            int q = app.rtl ? j - 1 - (m - i) : m;
            rounded(cr, x, y + h, sw[q], 40, 13);
            rgba(cr, BLACK, .55);
            cairo_fill_preserve(cr);
            rgba(cr, WHITE, .14);
            cairo_set_line_width(cr, 1);
            cairo_stroke(cr);
            double tx = app.rtl ? x + sw[q] - 12 - tw[q] : x + 12;
            text(cr, s[q].title, SANS " Bold", 12, tx, y + h + 11, 0, -1, app.accent, 1, false);
            chip_rows(cr, s[q].c, s[q].n, app.rtl ? x + 12 : x + 22 + tw[q], y + h + 6,
                      sw[q] - 34 - tw[q] + 6, false);
            x += sw[q] + 14;
        }
        i = j;
        h += 46;
    }
    return h;
}

/* ── éléments communs ──────────────────────────────────────────── */
static void search_bar(cairo_t *cr, double x, double y, double w) {
    const char *q = app.query[app.tab];
    rounded(cr, x, y, w, 40, 12);
    rgba(cr, BLACK, .9);
    cairo_fill_preserve(cr);
    if (*q) rgba(cr, app.accent, 1); else rgba(cr, WHITE, .25);
    cairo_set_line_width(cr, 1.5);
    cairo_stroke(cr);
    add_hit(x, y, w, 40, A_SEARCH);
    text(cr, "󰍉", MONO, 18, x + 14, y + 8, 0, -1, app.accent, 1, false);

    char count[48];
    int n = cur_list()->n;
    if (app.tab == TAB_WALLHAVEN && app.wh_loading && !n) g_strlcpy(count, "…", sizeof count);
    else if (n) snprintf(count, sizeof count, "%d / %d", app.sel + 1, n);
    else g_strlcpy(count, tr(S_NONE), sizeof count);
    double cw = text(cr, count, MONO, 12, x + w - 14, y + 12, 0, 1, WHITE, .6, false);

    double tx = x + 44, avail = w - 44 - cw - 22;
    cairo_save(cr);
    cairo_rectangle(cr, tx, y, avail, 40);
    cairo_clip(cr);
    double tw = *q ? text(cr, q, SANS, 15, 0, 0, 0, -1, NULL, 0, false) : 0;
    double off = MIN(0, avail - tw - 2);
    if (*q) text(cr, q, SANS, 15, tx + off, y + 9, 0, -1, WHITE, 1, false);
    else text(cr, tr(app.tab == TAB_WALLHAVEN ? S_SEARCH_WALLHAVEN : S_SEARCH), SANS, 15,
              app.rtl ? tx + avail : tx + 6, y + 9, 0, app.rtl ? 1 : -1, WHITE, .5, false);
    rgba(cr, app.accent, 1);
    cairo_rectangle(cr, tx + tw + off + 1, y + 11, 1.5, 18);
    cairo_fill(cr);
    cairo_restore(cr);
}

/* texte d'état + barre de chargement pulsée */
static void legend(cairo_t *cr, double cx, double y) {
    int64_t t = now_ms() - app.state_start;
    const double *col = app.state == ST_FAILED ? RED : app.accent;
    const char *label = app.state == ST_APPLYING ? tr(S_APPLYING) : app.state == ST_FAILED ? tr(S_FAILED)
                      : app.state == ST_DONE ? tr(S_DONE) : app.message;
    if (*label) text(cr, label, MONO, 12, cx, y, 0, 0, col, .85, false);
    if (app.state != ST_APPLYING && app.state != ST_DONE) return;
    double w = app.cfg.loading_width, h = app.cfg.loading_height, by = y + 26;
    double fill = app.state == ST_APPLYING ? out_cubic(t / (double)app.cfg.fill_duration)
                : app.fill_from * (1 - out_cubic(t / (double)app.cfg.unfill_duration));
    double pulse = .575 + .425 * cos(2 * G_PI * (t % app.cfg.pulse_duration) / app.cfg.pulse_duration);
    rounded(cr, cx - w / 2, by, w, h, h / 2);
    rgba(cr, app.accent, .25);
    cairo_fill(cr);
    if (fill * w >= 1) {
        rounded(cr, cx - w / 2, by, fill * w, h, h / 2);
        rgba(cr, col, pulse);
        cairo_fill(cr);
    }
}

/* aide : des paires « touche libellé », mises en ordre selon la langue */
static void help(cairo_t *cr, bool vertical, double x, double y, double maxw, bool center) {
    const double *col = WHITE;
    double a = .53;
    const char *msg = NULL;
    if (app.state == ST_FAILED) msg = tr(S_FAILED_HINT), col = RED, a = 1;
    else if (now_ms() < app.confirm_until) msg = tr(S_APPLIED_HINT), col = app.accent, a = 1;
    if (msg) { text(cr, msg, MONO, 12, x + maxw / 2, y, 0, 0, col, a, false); return; }

    struct { const char *key, *label; } h[5];
    int n = 0;
    h[n].key = vertical ? "↑↓" : "←→"; h[n++].label = tr(S_BROWSE);
    h[n].key = "⇞⇟"; h[n++].label = tr(S_BATCHES);
    h[n].key = "⏎"; h[n++].label = tr(S_HINT_APPLY);
    if (app.tab == TAB_WALLHAVEN) { h[n].key = "Ctrl+D"; h[n++].label = tr(S_DOWNLOAD); }
    h[n].key = "Ctrl+W"; h[n++].label = app.tab == TAB_WALLHAVEN ? tr(S_LOCAL) : "Wallhaven";

    char *items[5];
    double w[5], total = 0;
    for (int i = 0; i < n; i++) {
        items[i] = app.rtl ? g_strdup_printf("%s \u2066%s\u2069", h[i].label, h[i].key)
                           : g_strdup_printf("%s %s", h[i].key, h[i].label);
        w[i] = text(cr, items[i], MONO, 12, 0, 0, 0, -1, NULL, 0, false);
        total += w[i] + (i ? 24 : 0);
    }
    double cx = center ? x + MAX(0, (maxw - total) / 2) : x, start = cx;
    for (int j = 0; j < n; j++) {
        int i = app.rtl ? n - 1 - j : j;
        if (cx + w[i] > start + maxw && cx > start) cx = start, y += 18;
        text(cr, items[i], MONO, 12, cx, y, 0, -1, col, a, false);
        cx += w[i] + 24;
    }
    for (int i = 0; i < n; i++) g_free(items[i]);
}

/* image peinte dans le chemin courant, conservé pour la bordure */
static void paint_card(cairo_t *cr, Entry *e, double x, double y, int w, int h, int scale,
                       double alpha, double vis) {
    cairo_surface_t *s = card_surface(e, w, h, scale);
    if (s) {
        cairo_set_source_surface(cr, s, round(x * scale) / scale, round(y * scale) / scale);
        cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_BILINEAR);
    } else cairo_set_source_rgb(cr, .12, .12, .15);
    if (vis >= .999) {
        cairo_fill_preserve(cr);
        if (alpha < .999) {                      /* assombrit les voisines */
            cairo_set_source_rgba(cr, 0, 0, 0, 1 - alpha);
            cairo_fill_preserve(cr);
        }
    } else {                                     /* bords : vrai fondu */
        cairo_path_t *p = cairo_copy_path(cr);
        cairo_save(cr);
        cairo_clip(cr);
        cairo_paint_with_alpha(cr, alpha * vis);
        cairo_restore(cr);
        cairo_new_path(cr);
        cairo_append_path(cr, p);
        cairo_path_destroy(p);
    }
}

static void border(cairo_t *cr, double a) {
    if (a <= .01) { cairo_new_path(cr); return; }
    rgba(cr, WHITE, .99 * a);
    cairo_set_line_width(cr, 3);
    cairo_stroke(cr);
}

/* ── carrousel horizontal ──────────────────────────────────────── */
static void draw_carousel(cairo_t *cr, int W, int H, int scale) {
    Config *c = &app.cfg;
    List *l = cur_list();
    double sh = c->slant * c->card_height, rowh = c->card_height + c->card_margin + 16;
    double legh = 26 + c->loading_height;
    double top = (H - (rowh + 24 + legh + 10 + 40 + 12 + 16)) / 2;
    double cy = top + (rowh - c->card_height) / 2, cx = W / 2.0;
    double step = c->neighbor_width + c->spacing, gap = (c->card_width - c->neighbor_width) / 2.0;
    int iw = ceil(c->card_width + sh);
    int reach = c->visible_neighbors + 2;
    
    /* de l'extérieur vers le centre : la carte active est au-dessus */
    for (int k = reach + 1; k >= 0; k--)
        for (int side = 0; side < (k ? 2 : 1); side++) {
            int i = (int)lround(app.pos) + (side ? -k : k);
            Entry *e = entry_at(i);
            if (!e) continue;
            double d = i - app.pos, act = MAX(0, 1 - fabs(d));
            double vis = CLAMP(c->visible_neighbors + 1 - fabs(d), 0, 1);
            double w = lerp(c->neighbor_width, c->card_width, act) + sh;
            double mid = cx + d * step + CLAMP(d, -1, 1) * gap;
            double x = mid - w / 2;
            if (vis <= 0 || x > W || x + w < 0) continue;
            parallelogram(cr, x, cy, w, c->card_height, sh, c->card_radius);
            paint_card(cr, e, mid - iw / 2.0, cy, iw, c->card_height, scale,
                       lerp(c->neighbor_opacity, 1, act), vis);
            border(cr, act);
            if (ncards < (int)G_N_ELEMENTS(cards))
                cards[ncards++] = (CardHit){ { x + sh, cy, x + w, cy, x + w - sh, cy + c->card_height, x, cy + c->card_height }, i };
        }

    if (l->n) text(cr, entry_at(app.sel)->name, SANS, 17, cx, top + (rowh + c->card_height) / 2 + 10, 0, 0, WHITE, .88, true);

    Chip chips[2];
    int n = tab_chips(chips);
    double above = cy - 8;
    if (app.tab == TAB_WALLHAVEN) {
        Section s[3];
        sections(s);
        above -= section_bar(cr, s, W, 0, false);
        section_bar(cr, s, W, above, true);
    }
    chip_rows(cr, chips, n, cx - 300, above - 38, 600, true);

    double y = top + rowh + 24;
    legend(cr, cx, y);
    y += legh + 10;
    search_bar(cr, cx - 180, y, 360);
    help(cr, false, 20, y + 52, W - 40, true);
}

/* ── colonne verticale ─────────────────────────────────────────── */
static void draw_vertical(cairo_t *cr, int W, int H, int scale) {
    Config *c = &app.cfg;
    List *l = cur_list();
    double vw = c->vertical_width, ah = c->vertical_active_height, nh = c->vertical_neighbor_height;
    double lx = c->right_side ? W - vw - c->vertical_margin : c->vertical_margin;
    double ly = c->vertical_top, lh = MAX(1, H - c->vertical_top - c->vertical_bottom);
    double mx = lx + vw / 2, my = ly + lh / 2;
    double step = nh + c->vertical_spacing, gap = MAX(0, (ah - nh) / 2);
    int reach = c->vertical_visible_neighbors + 2;

    cairo_save(cr);
    cairo_rectangle(cr, lx - 2, ly, vw + 4, lh);
    cairo_clip(cr);
    for (int k = reach + 1; k >= 0; k--)
        for (int side = 0; side < (k ? 2 : 1); side++) {
            int i = (int)lround(app.pos) + (side ? -k : k);
            Entry *e = entry_at(i);
            if (!e) continue;
            double d = i - app.pos, act = MAX(0, 1 - fabs(d));
            double vis = CLAMP(c->vertical_visible_neighbors + 1 - fabs(d), 0, 1);
            double w = lerp(c->vertical_neighbor_width, vw, act), h = lerp(nh, ah, act);
            double mid = my + d * step + CLAMP(d, -1, 1) * gap;
            double x = mx - w / 2, y = mid - h / 2;
            if (vis <= 0 || y > ly + lh || y + h < ly) continue;
            rounded(cr, x, y, w, h, c->card_radius);
            paint_card(cr, e, mx - vw / 2, mid - ah / 2, vw, ah, scale,
                       lerp(c->neighbor_opacity, 1, act), vis);
            /* bordure intérieure, comme Rectangle.border */
            cairo_new_path(cr);
            rounded(cr, x + 1.5, y + 1.5, w - 3, h - 3, c->card_radius - 1.5);
            border(cr, act);
            if (ncards < (int)G_N_ELEMENTS(cards))
                cards[ncards++] = (CardHit){ { x, MAX(y, ly), x + w, MAX(y, ly), x + w, MIN(y + h, ly + lh), x, MIN(y + h, ly + lh) }, i };
        }
    cairo_restore(cr);

    double sw = MIN(360, vw);
    search_bar(cr, mx - sw / 2, c->vertical_search_top, sw);
    legend(cr, mx, c->vertical_search_top + 52);

    double tx = c->right_side ? c->vertical_margin : lx + vw + 32;
    double tw = c->right_side ? lx - c->vertical_margin - 32 : W - tx - c->vertical_margin;
    int align = c->right_side ? 1 : -1;
    if (l->n && tw > 40)
        text(cr, entry_at(app.sel)->name, SANS " Medium", 30, tx, my - 20, tw, align, WHITE, .9, true);

    /* onglets et filtres : à côté de la colonne, à la hauteur de la recherche */
    Chip chips[2];
    int n = tab_chips(chips);
    if (tw > 120) {
        double fw = MIN(tw, 460), fx = c->right_side ? lx - 32 - fw : tx;
        double y = chip_rows(cr, chips, n, fx, c->vertical_search_top + 6, fw, false) + 8;
        if (app.tab == TAB_WALLHAVEN) {
            Section s[3];
            sections(s);
            for (int i = 0; i < 3; i++) {
                text(cr, s[i].title, SANS " Bold", 13, app.rtl ? fx + fw : fx, y, 0, app.rtl ? 1 : -1, app.accent, 1, true);
                y = chip_rows(cr, s[i].c, s[i].n, fx, y + 22, fw, false) + 6;
            }
        }
    }

    help(cr, true, lx, H - 58, vw, false);
}

static void hover_check(void);

void ui_draw(cairo_t *cr, int w, int h, int scale) {
    view_w = w; view_h = h;
    static bool opened;
    if (!opened) {                 /* ouverture : on arrive en glissant sur le fond actuel */
        opened = true;
        if (app.sel > 0 && app.cfg.scroll_duration > 0) {
            intro_from = app.pos = MAX(0, app.sel - INTRO_CARDS);
            goal = app.sel;
            intro_us = app.pos_us = now_ms();
            app.pos_anim = true;
        }
    }
    update_pos();
    nhits = ncards = 0;
    cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
    cairo_set_source_rgba(cr, 0, 0, 0, app.cfg.overlay_enabled ? app.cfg.overlay_opacity : 0);
    cairo_paint(cr);
    cairo_set_operator(cr, CAIRO_OPERATOR_OVER);
    /* précharge au-delà de l'écran (pas pendant une transition de fond :
       matugen/awww utilisent déjà le CPU), puis borne la mémoire */
    Config *c = &app.cfg;
    List *l = cur_list();
    int vis = c->vertical ? c->vertical_visible_neighbors : c->visible_neighbors;
    int iw = c->vertical ? c->vertical_width : (int)ceil(c->card_width + c->slant * c->card_height);
    int ih = c->vertical ? c->vertical_active_height : c->card_height;
    if (app.state != ST_APPLYING) {
        for (int k = 1; k <= 6; k++) {
            Entry *a = entry_at(app.sel + vis + k), *b = entry_at(app.sel - vis - k);
            if (a) card_surface(a, iw, ih, scale);
            if (b) card_surface(b, iw, ih, scale);
        }
    }
    if (app.cfg.vertical) draw_vertical(cr, w, h, scale);
    else draw_carousel(cr, w, h, scale);

    hover_check();   /* les cartes ont pu glisser sous un pointeur immobile */

    int keep = vis + 16, cur = app.sel;
    for (int i = 0; i < l->n; i++) {
        int d = abs(i - cur);
        if (d > keep) entry_drop_surface(l->v[i]);
    }
}

/* ── temps ─────────────────────────────────────────────────────── */
bool ui_animating(void) {
    return app.pos_anim || app.state == ST_APPLYING || app.state == ST_DONE;
}

bool ui_moving(void) { return app.pos_anim || intro_us; }

static void launch(Entry *e);

static void applied(int status, const char *out, void *data) {
    (void)out; (void)data;
    app.proc_done = true;
    app.exit_code = status;
}

static void launch(Entry *e) {
    app.state = ST_APPLYING;
    app.state_start = now_ms();
    app.proc_done = false;
    app.confirm_until = 0;
    app.message[0] = 0;
    set_current(e->path);
    if (e->url) wh_apply(e, applied);
    else {
        char *a[] = { "bash", app.cfg.apply_script, e->path, NULL };
        if (!spawn(a, false, applied, NULL)) applied(1, "", NULL);
    }
    app.dirty = true;
}

/* traite les échéances ; renvoie la prochaine (0 = aucune) */
int64_t ui_tick(void) {
    int64_t now = now_ms(), next = 0;
#define WAKE(t) do { int64_t t_ = (t); if (!next || t_ < next) next = t_; } while (0)
    if (app.filter_at) {
        if (now >= app.filter_at) { app.filter_at = 0; filter_local(); app.dirty = true; }
        else WAKE(app.filter_at);
    }
    /* une demande en attente part dès que le script précédent est fini,
       sans attendre la fin de l'animation de remplissage */
    if (app.state == ST_APPLYING && app.proc_done &&
        (app.pending || now - app.state_start >= app.cfg.fill_duration)) {
        if (app.pending) {
            Entry *e = app.pending;
            app.pending = NULL;
            launch(e);
        } else {
            app.fill_from = app.exit_code ? 0 : 1;
            app.state = app.exit_code ? ST_FAILED : ST_DONE;
            app.state_start = now;
            app.confirm_until = now + 2000;
            if (!app.exit_code) read_accent();
            app.dirty = true;
        }
    }
    if (app.state == ST_DONE || app.state == ST_FAILED) {
        int64_t end = app.state_start + app.cfg.unfill_duration;
        if (now >= end) { app.state = ST_IDLE; app.dirty = true; }
        else WAKE(end);
    }
    if (app.confirm_until) {
        if (now >= app.confirm_until) { app.confirm_until = 0; app.dirty = true; }
        else WAKE(app.confirm_until);
    }
    /* barre de chargement : 30 i/s suffisent (le défilement reste à 60 i/s) */
    if ((app.state == ST_APPLYING || app.state == ST_DONE) && !app.pos_anim) {
        static int64_t anim_next;
        if (!anim_next || now >= anim_next) {
            anim_next = now + 33;
            app.dirty = true;
        }
        WAKE(anim_next);
    }
    return next;
}

/* ── entrées ───────────────────────────────────────────────────── */
static void apply_selected(void) {
    List *l = cur_list();
    if (!l->n) return;
    Entry *e = entry_at(app.sel);
    if (app.current && !strcmp(e->path, app.current)) app.confirm_until = now_ms() + 2000;
    else if (app.state == ST_APPLYING) app.pending = e;
    else launch(e);
    app.dirty = true;
}

void ui_switch_tab(int tab) {
    if (tab == app.tab) return;
    app.tab = tab;
    app.message[0] = 0;
    int sel = 0;
    if (tab == TAB_LOCAL)
        for (int i = 0; i < app.view.n; i++)
            if (app.current && !strcmp(app.view.v[i]->path, app.current)) sel = i;
    select_index(sel, false);
    if (tab == TAB_WALLHAVEN && app.wh_dirty) wh_fetch(false);
    thumbs_pump();
}

static void set_sort(int s) { app.sort = s; wh_fetch(false); }

static void toggle_category(bool *mine, const bool *other) {
    *mine = !*mine;
    if (!*mine && !*other) *mine = true;      /* au moins une catégorie */
    wh_fetch(false);
}

static void query_changed(void) {
    if (app.tab == TAB_LOCAL) app.filter_at = now_ms() + 120;
    else app.wh_dirty = true;
    app.dirty = true;
}

static void action(int act) {
    switch (act) {
        case A_TAB_LOCAL: ui_switch_tab(TAB_LOCAL); break;
        case A_TAB_WH: ui_switch_tab(TAB_WALLHAVEN); break;
        case A_GENERAL: toggle_category(&app.cat_general, &app.cat_anime); break;
        case A_ANIME: toggle_category(&app.cat_anime, &app.cat_general); break;
        case A_DOWNLOAD: if (app.wh.n) wh_download(entry_at(app.sel)); break;
        case A_APPLY: apply_selected(); break;
        case A_SEARCH: break;
        default: if (act >= A_SORT0) set_sort(act - A_SORT0);
    }
    app.dirty = true;
}

void ui_key(uint32_t sym, const char *utf8, bool ctrl, bool shift) {
    hover_live = false;      /* le clavier reprend la main */
    bool v = app.cfg.vertical, wh = app.tab == TAB_WALLHAVEN;
    char *q = app.query[app.tab];
    int n = cur_list()->n;
    if (sym == XKB_KEY_Escape) { app.quit = true; return; }
    if (ctrl) {
        uint32_t k = xkb_keysym_to_lower(sym);
        if (k == XKB_KEY_w) ui_switch_tab(!app.tab);
        else if (k == XKB_KEY_u || k == XKB_KEY_BackSpace) { *q = 0; query_changed(); }
        else if (!wh) return;
        else if (k == XKB_KEY_g) action(A_GENERAL);
        else if (k == XKB_KEY_n) action(A_ANIME);
        else if (k == XKB_KEY_d) action(A_DOWNLOAD);
        else if (k == XKB_KEY_r) wh_fetch(false);
        else if (k == XKB_KEY_s) set_sort((app.sort + (shift ? 5 : 1)) % 6);
        app.dirty = true;
        return;
    }
    switch (sym) {
        case XKB_KEY_Return: case XKB_KEY_KP_Enter:
            if (wh && app.wh_dirty) { wh_fetch(false); app.dirty = true; }
            else apply_selected();
            return;
        case XKB_KEY_Tab: select_index(app.sel + 1, true); return;
        case XKB_KEY_ISO_Left_Tab: select_index(app.sel - 1, true); return;
        case XKB_KEY_Right: if (!v) select_index(app.sel + 1, true); return;
        case XKB_KEY_Left: if (!v) select_index(app.sel - 1, true); return;
        case XKB_KEY_Down: if (v) select_index(app.sel + 1, true); return;
        case XKB_KEY_Up: if (v) select_index(app.sel - 1, true); return;
        case XKB_KEY_Page_Down: select_index(app.sel + app.cfg.fast_jump, true); return;
        case XKB_KEY_Page_Up: select_index(app.sel - app.cfg.fast_jump, true); return;
        case XKB_KEY_Home: select_index(0, true); return;
        case XKB_KEY_End: select_index(n - 1, true); return;
        case XKB_KEY_BackSpace:
            if (*q) { *g_utf8_find_prev_char(q, q + strlen(q)) = 0; query_changed(); }
            return;
    }
    if (utf8 && (unsigned char)*utf8 >= 32 && *utf8 != 127 && strlen(q) + strlen(utf8) < sizeof app.query[0]) {
        strcat(q, utf8);
        query_changed();
    }
}

static int card_at(double x, double y) {
    for (int k = ncards - 1; k >= 0; k--) {   /* la dernière dessinée est au-dessus */
        const double *p = cards[k].poly;
        double h = p[5] - p[1];
        if (h <= 0 || y < p[1] || y > p[5]) continue;
        double t = (y - p[1]) / h;
        if (x >= lerp(p[0], p[6], t) && x <= lerp(p[2], p[4], t)) return cards[k].index;
    }
    return INT32_MIN;
}

/* survol, comme le onEntered de shell.qml : dès qu'une autre carte arrive
 * sous le pointeur (souris qui bouge OU cartes qui glissent), elle devient la
 * carte active. Loin du centre, le défilement s'enchaîne donc tout seul. */
static void hover_check(void) {
    if (!hover_live || intro_us) return;
    int i = card_at(hx, hy);
    if (i == INT32_MIN || i == hover_card) return;
    hover_card = i;
    if (i != app.sel) select_index(i, true);
}

void ui_leave(void) { hover_live = false; hover_card = -1; hx = hy = -1e9; }

void ui_motion(double x, double y) {
    if (x == hx && y == hy) return;
    hx = x; hy = y;
    hover_live = true;
    hover_check();
}

void ui_click(double x, double y) {
    for (int k = 0; k < nhits; k++)
        if (x >= hits[k].x && x <= hits[k].x + hits[k].w && y >= hits[k].y && y <= hits[k].y + hits[k].h) {
            action(hits[k].act);
            return;
        }
    int i = card_at(x, y);
    if (i != INT32_MIN) { select_index(i, true); apply_selected(); }
    else app.quit = true;
}

void ui_wheel(int dir) { hover_live = false; select_index(app.sel + dir, true); }
