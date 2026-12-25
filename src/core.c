/* configuration, processus asynchrones, scan local, filtre flou */
#include "qp.h"
#include <ctype.h>
#include <dirent.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

App app;

int64_t now_ms(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

/* ── processus ─────────────────────────────────────────────────── */
typedef struct { pid_t pid; int pidfd, out; GString *buf; JobCb cb; void *data; } Job;
#define MAXJOBS 64
static Job jobs[MAXJOBS];

bool spawn(char *const argv[], bool capture, JobCb cb, void *data) {
    int slot = -1, p[2] = {-1, -1};
    for (int i = 0; i < MAXJOBS && slot < 0; i++) if (!jobs[i].pid) slot = i;
    if (slot < 0 || (capture && pipe2(p, O_CLOEXEC))) return false;
    pid_t pid = fork();
    if (pid == 0) {
        sigset_t none;
        sigemptyset(&none);
        sigprocmask(SIG_SETMASK, &none, NULL);
        setsid();                       /* survit à la fermeture du panneau */
        int null = open("/dev/null", O_RDWR);
        dup2(null, 0);
        dup2(capture ? p[1] : null, 1);
        dup2(null, 2);
        execvp(argv[0], argv);
        _exit(127);
    }
    if (capture) close(p[1]);
    if (pid < 0) { if (capture) close(p[0]); return false; }
    if (capture) fcntl(p[0], F_SETFL, O_NONBLOCK);
    jobs[slot] = (Job){ pid, (int)syscall(SYS_pidfd_open, pid, 0),
                        capture ? p[0] : -1, capture ? g_string_new(NULL) : NULL, cb, data };
    return true;
}

int jobs_fill(void *pollfds, int max) {
    struct pollfd *f = pollfds;
    int n = 0;
    for (int i = 0; i < MAXJOBS && n + 2 <= max; i++) {
        if (!jobs[i].pid) continue;
        f[n++] = (struct pollfd){ jobs[i].pidfd, POLLIN, 0 };
        if (jobs[i].out >= 0) f[n++] = (struct pollfd){ jobs[i].out, POLLIN, 0 };
    }
    return n;
}

static void drain(Job *j) {
    char b[4096];
    ssize_t r;
    while (j->out >= 0 && (r = read(j->out, b, sizeof b)) > 0) g_string_append_len(j->buf, b, r);
}

void jobs_dispatch(void *pollfds, int n) {
    struct pollfd *f = pollfds;
    for (int k = 0; k < n; k++) {
        if (!f[k].revents) continue;
        for (int i = 0; i < MAXJOBS; i++) {
            Job *j = &jobs[i];
            if (!j->pid) continue;
            if (j->out == f[k].fd) { drain(j); break; }
            if (j->pidfd != f[k].fd) continue;
            int st = 0;
            if (waitpid(j->pid, &st, WNOHANG) != j->pid) break;
            drain(j);
            Job done = *j;
            memset(j, 0, sizeof *j);
            close(done.pidfd);
            if (done.out >= 0) close(done.out);
            if (done.cb) done.cb(WIFEXITED(st) ? WEXITSTATUS(st) : 1,
                                 done.buf ? done.buf->str : "", done.data);
            if (done.buf) g_string_free(done.buf, TRUE);
            break;
        }
    }
}

/* ── configuration (clé = valeur) ──────────────────────────────── */
static void expand(const char *in, char *out, size_t n) {
    GString *s = g_string_new(NULL);
    if (in[0] == '~') { g_string_append(s, g_get_home_dir()); in++; }
    while (*in) {
        if (*in == '$') {
            const char *b = ++in;
            if (*in == '{') b = ++in;
            while (isalnum((unsigned char)*in) || *in == '_') in++;
            char *name = g_strndup(b, in - b);
            const char *v = getenv(name);
            if (v) g_string_append(s, v);
            g_free(name);
            if (*in == '}') in++;
        } else g_string_append_c(s, *in++);
    }
    while (s->len > 1 && s->str[s->len - 1] == '/') g_string_truncate(s, s->len - 1);
    g_strlcpy(out, s->str, n);
    g_string_free(s, TRUE);
}

#define I(k) {#k, 'i', offsetof(Config, k)}
#define F(k) {#k, 'f', offsetof(Config, k)}
#define B(k) {#k, 'b', offsetof(Config, k)}
#define P(k) {#k, 'p', offsetof(Config, k)}
static const struct { const char *key; char type; size_t off; } keys[] = {
    {"language", 's', offsetof(Config, language)},
    P(wallpaper_path), P(cache_path), P(wallhaven_dir), P(apply_script), P(blur_conf),
    I(cache_batch_size), I(blur), B(blur_enabled), B(overlay_enabled), F(overlay_opacity),
    F(slant), F(neighbor_opacity), I(visible_neighbors), I(card_width), I(card_height),
    I(card_margin), I(card_radius), I(neighbor_width), I(spacing), I(vertical_width),
    I(vertical_active_height), I(vertical_neighbor_width), I(vertical_neighbor_height),
    I(vertical_spacing), I(vertical_visible_neighbors), I(vertical_margin), I(vertical_top),
    I(vertical_bottom), I(vertical_search_top), I(fast_jump), I(fill_duration),
    I(unfill_duration), I(pulse_duration), I(loading_width), I(loading_height),
    I(scroll_duration),
};

void config_load(const char *path) {
    Config *c = &app.cfg;
    *c = (Config){ .cache_batch_size = 4, .blur = 15, .overlay_enabled = 1,
        .overlay_opacity = .7, .slant = .2, .neighbor_opacity = .7, .visible_neighbors = 15,
        .card_width = 500, .card_height = 275, .card_margin = 60, .card_radius = 18,
        .neighbor_width = 90, .spacing = 5, .vertical_width = 440,
        .vertical_active_height = 280, .vertical_neighbor_width = 300,
        .vertical_neighbor_height = 50, .vertical_spacing = 8, .vertical_visible_neighbors = 8,
        .vertical_margin = 48, .vertical_top = 140, .vertical_bottom = 70,
        .vertical_search_top = 40, .fast_jump = 5, .fill_duration = 3000,
        .unfill_duration = 3000, .pulse_duration = 2000, .loading_width = 300,
        .loading_height = 5, .scroll_duration = 200 };
    expand("~/Images/Wallpaper", c->wallpaper_path, sizeof c->wallpaper_path);
    expand("~/.cache/quickpaper", c->cache_path, sizeof c->cache_path);
    expand("~/.config/quickpaper/theme.sh", c->apply_script, sizeof c->apply_script);
    expand("~/.config/mango/modules/appearance.conf", c->blur_conf, sizeof c->blur_conf);

    FILE *f = fopen(path, "r");
    if (!f) fprintf(stderr, "quickpaper: %s introuvable, valeurs par défaut\n", path);
    char line[1200];
    while (f && fgets(line, sizeof line, f)) {
        char *s = g_strstrip(line), *eq = strchr(s, '=');
        if (*s == '#' || *s == '[' || !eq) continue;
        *eq = 0;
        char *k = g_strstrip(s), *v = g_strstrip(eq + 1);
        char *hash = strstr(v, " #");
        if (hash) { *hash = 0; g_strchomp(v); }
        size_t len = strlen(v);
        if (len > 1 && v[0] == '"' && v[len - 1] == '"') { v[len - 1] = 0; v++; }
        if (!strcmp(k, "view_mode")) { c->vertical = !strcmp(v, "vertical"); continue; }
        if (!strcmp(k, "vertical_side")) { c->right_side = !strcmp(v, "right"); continue; }
        size_t i = 0;
        for (; i < G_N_ELEMENTS(keys); i++) if (!strcmp(k, keys[i].key)) break;
        if (i == G_N_ELEMENTS(keys)) { fprintf(stderr, "quickpaper: clé inconnue: %s\n", k); continue; }
        char *dst = (char *)c + keys[i].off;
        switch (keys[i].type) {
            case 'i': *(int *)dst = atoi(v); break;
            case 'f': *(double *)dst = g_ascii_strtod(v, NULL); break;
            case 'b': *(int *)dst = !strcmp(v, "true") || !strcmp(v, "1") || !strcmp(v, "yes"); break;
            case 'p': expand(v, dst, 1024); break;
            case 's': g_strlcpy(dst, v, 16); break;
        }
    }
    if (f) fclose(f);
    if (!c->wallhaven_dir[0]) g_strlcpy(c->wallhaven_dir, c->wallpaper_path, sizeof c->wallhaven_dir);
    c->cache_batch_size = CLAMP(c->cache_batch_size, 1, 16);
    c->visible_neighbors = CLAMP(c->visible_neighbors, 0, 64);
    c->vertical_visible_neighbors = CLAMP(c->vertical_visible_neighbors, 0, 64);
    c->card_width = MAX(c->card_width, 16); c->card_height = MAX(c->card_height, 16);
    c->fast_jump = MAX(c->fast_jump, 1); c->pulse_duration = MAX(c->pulse_duration, 100);
    c->fill_duration = MAX(c->fill_duration, 1); c->unfill_duration = MAX(c->unfill_duration, 1);
    c->vertical_neighbor_width = MIN(c->vertical_neighbor_width, c->vertical_width);
    c->vertical_active_height = MAX(c->vertical_active_height, c->vertical_neighbor_height);
}

char *cache_file(const char *name) { return g_build_filename(app.cfg.cache_path, name, NULL); }

/* ── liste ─────────────────────────────────────────────────────── */
void list_push(List *l, Entry *e) {
    if (l->n == l->cap) {
        l->cap = l->cap ? l->cap * 2 : 64;
        l->v = g_renew(Entry *, l->v, l->cap);
    }
    l->v[l->n++] = e;
}

void entry_drop_surface(Entry *e) {
    if (e->surf) cairo_surface_destroy(e->surf);
    e->surf = NULL;
}

/* ── scan local ────────────────────────────────────────────────── */
static int by_path(const void *a, const void *b) {
    return g_ascii_strcasecmp((*(Entry *const *)a)->path, (*(Entry *const *)b)->path);
}

void scan_local(void) {
    char *thumbs = cache_file("thumbs");
    g_mkdir_with_parents(thumbs, 0755);
    DIR *d = opendir(app.cfg.wallpaper_path);
    struct dirent *de;
    while (d && (de = readdir(d))) {
        const char *dot = strrchr(de->d_name, '.');
        if (!dot || (g_ascii_strcasecmp(dot, ".jpg") && g_ascii_strcasecmp(dot, ".jpeg") &&
                     g_ascii_strcasecmp(dot, ".png") && g_ascii_strcasecmp(dot, ".webp") &&
                     g_ascii_strcasecmp(dot, ".avif"))) continue;
        char *path = g_build_filename(app.cfg.wallpaper_path, de->d_name, NULL);
        struct stat src, th;
        if (stat(path, &src) || !S_ISREG(src.st_mode)) { g_free(path); continue; }
        Entry *e = g_new0(Entry, 1);
        e->path = path;
        char *base = g_strndup(de->d_name, dot - de->d_name);
        char *file = g_strconcat(base, ".jpg", NULL);      /* même nom que theme.sh */
        e->thumb = g_build_filename(thumbs, file, NULL);
        e->need_thumb = stat(e->thumb, &th) || th.st_mtime < src.st_mtime;
        const char *n = base;
        if (strlen(n) > 3 && isdigit((unsigned char)n[0]) && isdigit((unsigned char)n[1]) && n[2] == '-') n += 3;
        char *name = g_strdup(n);
        g_strdelimit(name, "-_", ' ');
        e->name = g_utf8_make_valid(name, -1);
        g_free(name); g_free(file); g_free(base);
        list_push(&app.all, e);
    }
    if (d) closedir(d);
    g_free(thumbs);
    if (app.all.n) qsort(app.all.v, app.all.n, sizeof(Entry *), by_path);
}

/* ── miniatures (cache_batch_size en parallèle) ────────────────── */
static int running_local, running_net;

static const char *magick(void) {
    static char *m;
    if (!m) m = g_find_program_in_path("magick");
    if (!m) m = g_find_program_in_path("convert");
    return m ? m : "magick";
}

static void thumb_done(int status, const char *out, void *data) {
    (void)out;
    Entry *e = data;
    if (e->url) running_net--; else running_local--;
    e->queued = false;
    e->need_thumb = false;
    e->failed = status != 0;
    entry_drop_surface(e);
    app.dirty = true;
    thumbs_pump();
}

static void start_thumb(Entry *e) {
    bool ok;
    if (e->url) {
        char *a[] = { "sh", "-c",
            "curl -fsS --max-time 20 -o \"$2.part\" \"$1\" && mv -f \"$2.part\" \"$2\" || { rm -f \"$2.part\"; exit 1; }",
            "sh", e->thumb_url, e->thumb, NULL };
        ok = spawn(a, false, thumb_done, e);
        if (ok) running_net++;
    } else {
        char *a[] = { "sh", "-c",
            "\"$1\" \"$2[0]\" -thumbnail '720x405^' -gravity center -extent 720x405 -quality 85 \"$3.part.jpg\" && mv -f \"$3.part.jpg\" \"$3\"",
            "sh", (char *)magick(), e->path, e->thumb, NULL };
        ok = spawn(a, false, thumb_done, e);
        if (ok) running_local++;
    }
    e->queued = ok;
}

void thumbs_pump(void) {
    List *l = app.tab == TAB_WALLHAVEN ? &app.wh : &app.all;
    int *running = app.tab == TAB_WALLHAVEN ? &running_net : &running_local;
    int max = app.tab == TAB_WALLHAVEN ? 8 : app.cfg.cache_batch_size;
    for (int i = 0; i < l->n && *running < max; i++)
        if (l->v[i]->need_thumb && !l->v[i]->queued) start_thumb(l->v[i]);
}

/* à la fermeture : termine les miniatures restantes en arrière-plan */
void thumbs_finish_detached(void) {
    GPtrArray *a = g_ptr_array_new();
    char *jobs_n = g_strdup_printf("%d", app.cfg.cache_batch_size);
    char *head[] = { "bash", "-c",
        "im=$1 max=$2; shift 2; n=0\n"
        "while [ $# -ge 2 ]; do\n"
        "  { \"$im\" \"$1[0]\" -thumbnail '720x405^' -gravity center -extent 720x405 -quality 85 \"$2.part.jpg\" && mv -f \"$2.part.jpg\" \"$2\"; } &\n"
        "  shift 2; n=$((n+1)); [ $n -ge $max ] && { wait -n; n=$((n-1)); }\n"
        "done; wait", "_", (char *)magick(), jobs_n };
    for (size_t i = 0; i < G_N_ELEMENTS(head); i++) g_ptr_array_add(a, head[i]);
    guint base = a->len;
    for (int i = 0; i < app.all.n; i++) {
        Entry *e = app.all.v[i];
        if (!e->need_thumb || e->queued) continue;
        g_ptr_array_add(a, e->path);
        g_ptr_array_add(a, e->thumb);
    }
    if (a->len > base) {
        g_ptr_array_add(a, NULL);
        spawn((char **)a->pdata, false, NULL, NULL);
    }
    g_ptr_array_free(a, TRUE);
    g_free(jobs_n);
}

/* ── accent et fond courant ────────────────────────────────────── */
static bool parse_color(const char *s, double c[3]) {
    unsigned r, g, b;
    if (!s || sscanf(s, "#%2x%2x%2x", &r, &g, &b) != 3) return false;
    c[0] = r / 255.0; c[1] = g / 255.0; c[2] = b / 255.0;
    return true;
}

static bool accent_from(const char *rel) {
    char *p = g_build_filename(g_get_home_dir(), rel, NULL);
    FILE *f = fopen(p, "r");
    g_free(p);
    if (!f) return false;
    char line[256], col[32];
    bool ok = false;
    while (!ok && fgets(line, sizeof line, f))
        ok = sscanf(line, "active_border_color %31s", col) == 1 && parse_color(col, app.accent);
    fclose(f);
    return ok;
}

void read_accent(void) {
    if (parse_color(getenv("QUICKPAPER_ACCENT"), app.accent)) return;
    if (accent_from(".cache/matugen/quickpaper-accent.conf")) return;
    if (accent_from(".config/kitty/themes/noctalia.conf")) return;
    parse_color("#58d6f7", app.accent);
}

void set_current(const char *path) {
    char *copy = g_strdup(path);
    g_free(app.current);
    app.current = copy;
}

static void query_done(int status, const char *out, void *data) {
    (void)status; (void)data;
    const char *tag = "currently displaying: image:";
    const char *p = strstr(out, tag);
    if (!p || app.current) return;
    p += strlen(tag);
    char *v = g_strndup(p, strcspn(p, "\n"));
    set_current(g_strstrip(v));
    g_free(v);
    if (app.tab == TAB_LOCAL && !app.query[0][0])
        for (int i = 0; i < app.view.n; i++)
            if (!strcmp(app.view.v[i]->path, app.current)) select_index(i, false);
}

void read_current(void) {
    const char *env = getenv("QUICKPAPER_CURRENT");
    if (env) { set_current(env); return; }
    char *p = cache_file("depart"), *s = NULL;
    if (g_file_get_contents(p, &s, NULL, NULL) && *g_strstrip(s)) set_current(s);
    else {
        char *a[] = { "awww", "query", NULL };
        spawn(a, true, query_done, NULL);
    }
    g_free(s); g_free(p);
}

/* ── recherche « fzf-like » ────────────────────────────────────── */
static gunichar *normalize(const char *s, int *len) {
    char *nfd = g_utf8_normalize(s, -1, G_NORMALIZE_NFD);
    gunichar *u = g_new(gunichar, strlen(nfd ? nfd : "") + 1);
    int n = 0;
    for (char *p = nfd; p && *p; p = g_utf8_next_char(p)) {
        gunichar c = g_utf8_get_char(p);
        if (!g_unichar_ismark(c)) u[n++] = g_unichar_tolower(c);
    }
    u[n] = 0;
    g_free(nfd);
    *len = n;
    return u;
}

static double fuzzy(const gunichar *t, int tn, const gunichar *s, int sn) {
    int best = -1;
    for (int start = 0; start < sn; start++) {
        if (s[start] != t[0]) continue;
        int ti = start, score = 0, run = 0, last = -2, i = 0;
        for (; i < tn; i++) {
            while (ti < sn && s[ti] != t[i]) ti++;
            if (ti >= sn) break;
            int at = ti++;
            bool word = at == 0 || (s[at - 1] < 128 && strchr(" \t_-./", (int)s[at - 1]));
            run = at == last + 1 ? run + 1 : 0;
            score += 16 + (word ? 14 : 0) + run * 10;
            if (i == 0) score += MAX(0, 12 - at);
            if (last >= 0 && at > last + 1) score -= (at - last - 1) * 2;
            last = at;
        }
        if (i == tn && score > best) best = score;
    }
    return best < 0 ? -1 : best - sn * 0.05;
}

typedef struct { Entry *e; double score; int len, order; } Hit;
static int by_score(const void *a, const void *b) {
    const Hit *x = a, *y = b;
    if (x->score != y->score) return x->score < y->score ? 1 : -1;
    return x->len != y->len ? x->len - y->len : x->order - y->order;
}

void filter_local(void) {
    Entry *keep = app.tab == TAB_LOCAL ? entry_at(app.sel) : NULL;
    char **terms = g_strsplit_set(app.query[0], " \t", -1);
    Hit *hits = g_new(Hit, app.all.n + 1);
    int n = 0;
    for (int i = 0; i < app.all.n; i++) {
        int len;
        gunichar *name = normalize(app.all.v[i]->name, &len);
        double total = 0;
        for (char **t = terms; *t && total >= 0; t++) {
            if (!**t) continue;
            int tn;
            gunichar *term = normalize(*t, &tn);
            double s = tn ? fuzzy(term, tn, name, len) : 0;
            total = s < 0 && tn ? -1 : total + s;
            g_free(term);
        }
        if (total >= 0) hits[n++] = (Hit){ app.all.v[i], total, len, i };
        g_free(name);
    }
    if (app.query[0][0]) qsort(hits, n, sizeof *hits, by_score);
    app.view.n = 0;
    int sel = 0, cur = -1;
    for (int i = 0; i < n; i++) {
        list_push(&app.view, hits[i].e);
        if (hits[i].e == keep) sel = i, cur = i;
        if (cur < 0 && app.current && !strcmp(hits[i].e->path, app.current)) sel = i;
    }
    if (app.tab == TAB_LOCAL) select_index(sel, false);
    g_free(hits);
    g_strfreev(terms);
}

/* ── flou Mango (ex fond.py) ───────────────────────────────────── */
static char old_radius[32];

static void set_radius(const char *r) {
    char *arg = g_strdup_printf("setoption,blur_params_radius,%s", r);
    char *a[] = { "mmsg", "dispatch", arg, NULL };
    spawn(a, false, NULL, NULL);
    g_free(arg);
}

void blur_apply(void) {
    if (!app.cfg.blur_enabled) return;
    FILE *f = fopen(app.cfg.blur_conf, "r");
    char line[256];
    while (f && fgets(line, sizeof line, f))
        if (g_str_has_prefix(line, "blur_params_radius="))
            g_strlcpy(old_radius, g_strstrip(line + 19), sizeof old_radius);
    if (f) fclose(f);
    char r[16];
    snprintf(r, sizeof r, "%d", CLAMP(app.cfg.blur, 0, 100));
    set_radius(r);
}

void blur_restore(void) { if (old_radius[0]) set_radius(old_radius); }
