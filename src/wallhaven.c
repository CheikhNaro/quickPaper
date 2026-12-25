/* Wallhaven : mêmes filtres que rofipaper (SFW, sans clé d'API) */
#include "qp.h"

const char *sort_ids[6] = { "relevance", "random", "date_added", "views", "favorites", "toplist" };

static void save_state(void) {
    char *p = cache_file("wallhaven-state");
    char *s = g_strdup_printf("%d\n%d\n%d\n%d\n%s\n", app.cat_general, app.cat_anime,
                              app.sort, app.page, app.query[1]);
    g_file_set_contents(p, s, -1, NULL);
    g_free(s); g_free(p);
}

void wh_init(void) {
    app.cat_general = app.cat_anime = true;
    app.page = app.last_page = 1;
    app.wh_dirty = true;          /* première recherche à l'ouverture de l'onglet */
    char *p = cache_file("wallhaven-state"), *s = NULL;
    if (g_file_get_contents(p, &s, NULL, NULL)) {
        char **l = g_strsplit(s, "\n", 6);
        if (g_strv_length(l) >= 5) {
            app.cat_general = atoi(l[0]);
            app.cat_anime = atoi(l[1]);
            app.sort = CLAMP(atoi(l[2]), 0, 5);
            g_strlcpy(app.query[1], l[4], sizeof app.query[1]);
        }
        g_strfreev(l);
    }
    g_free(s); g_free(p);
    char *dir = cache_file("wallhaven");
    g_mkdir_with_parents(dir, 0755);
    char *a[] = { "find", dir, "-type", "f", "-mtime", "+14", "-delete", NULL };
    spawn(a, false, NULL, NULL);
    g_free(dir);
}

static void fetched(int status, const char *out, void *data) {
    app.dirty = true;
    if (GPOINTER_TO_INT(data) != app.wh_gen) return;     /* réponse périmée */
    app.wh_loading = false;
    bool append = app.wh_append;
    if (status || !*out) {
        g_strlcpy(app.message, tr(S_REQUEST_FAILED), sizeof app.message);
        if (append) app.page--;                          /* réessayé au prochain déplacement */
        else app.last_page = 1;                          /* ne pas compléter l'ancienne liste */
        return;
    }
    char **lines = g_strsplit(out, "\n", -1);
    app.last_page = MAX(atoi(lines[0]), 1);
    const char *tab = strchr(lines[0], '\t');
    g_strlcpy(app.seed, tab ? tab + 1 : "", sizeof app.seed);
    if (!append) {
        /* les anciennes entrées restent allouées : des tâches peuvent encore les viser */
        for (int i = 0; i < app.wh.n; i++) { entry_drop_surface(app.wh.v[i]); app.wh.v[i]->need_thumb = false; }
        app.wh.n = 0;
    }
    char *dir = cache_file("wallhaven");
    for (int i = 1; lines[i]; i++) {
        char **f = g_strsplit(lines[i], "\t", 5);
        bool dup = false;
        for (int k = 0; g_strv_length(f) == 5 && k < app.wh.n && !dup; k++) dup = !strcmp(app.wh.v[k]->id, f[0]);
        if (g_strv_length(f) == 5 && !dup) {
            Entry *e = g_new0(Entry, 1);
            const char *ext = strrchr(f[1], '.');
            e->id = g_strdup(f[0]);
            e->url = g_strdup(f[1]);
            e->thumb_url = g_strdup(f[2]);
            e->name = g_strdup_printf("%s · ♥ %s", f[3], f[4]);
            e->path = g_strdup_printf("%s/wallhaven-%s%s", app.cfg.wallhaven_dir, f[0], ext ? ext : ".jpg");
            e->thumb = g_strdup_printf("%s/%s.jpg", dir, f[0]);
            e->need_thumb = !g_file_test(e->thumb, G_FILE_TEST_EXISTS);
            list_push(&app.wh, e);
        }
        g_strfreev(f);
    }
    g_free(dir);
    g_strfreev(lines);
    g_strlcpy(app.message, app.wh.n ? "" : tr(S_NO_RESULTS), sizeof app.message);
    if (app.tab == TAB_WALLHAVEN) {
        if (!append) select_index(0, false);
        thumbs_pump();
    }
}

void wh_fetch(bool append) {
    char cats[4], page[12];
    if (!append) app.page = 1, app.seed[0] = 0;
    snprintf(cats, sizeof cats, "%d%d0", app.cat_general, app.cat_anime);
    snprintf(page, sizeof page, "%d", app.page);
    app.wh_append = append;
    app.wh_dirty = false;
    app.wh_loading = true;
    app.message[0] = 0;
    if (append) g_strlcpy(app.message, tr(S_LOADING_MORE), sizeof app.message);
    app.wh_gen++;
    save_state();
    char *a[] = { "sh", "-c",
        "top=; [ \"$3\" = toplist ] && top='-d topRange=1M'\n"
        "curl -fsS --max-time 15 -G https://wallhaven.cc/api/v1/search --data-urlencode \"q=$1\""
        " -d \"categories=$2\" -d purity=100 -d \"sorting=$3\" -d order=desc -d \"page=$4\" -d \"seed=$5\" $top |"
        " jq -r '\"\\(.meta.last_page // 1)\\t\\(.meta.seed // \"\")\", (.data[] | [.id,.path,.thumbs.large,.resolution,(.favorites|tostring)] | @tsv)'",
        "sh", app.query[1], cats, (char *)sort_ids[app.sort], page, app.seed, NULL };
    if (!spawn(a, true, fetched, GINT_TO_POINTER(app.wh_gen))) app.wh_loading = false;
}

/* défilement infini : charge la page suivante à l'approche de la fin */
void wh_more(void) {
    if (app.wh_loading || app.wh_dirty || !app.wh.n || app.page >= app.last_page) return;
    if (app.wh.n - app.sel > 12) return;
    app.page++;
    wh_fetch(true);
}

/* télécharge puis (option) applique ; le processus survit à la fermeture */
#define DL_SCRIPT \
    "mkdir -p \"$(dirname \"$1\")\"\n" \
    "if [ ! -s \"$1\" ]; then curl -fsSL --max-time 120 -o \"$1.part\" \"$2\" && mv -f \"$1.part\" \"$1\"" \
    " || { rm -f \"$1.part\"; command -v notify-send >/dev/null && notify-send -a quickpaper Wallhaven \"$5\"; exit 1; }; fi\n" \
    "if [ -n \"$3\" ]; then exec \"$3\" \"$1\"; fi\n" \
    "command -v notify-send >/dev/null && notify-send -a quickpaper Wallhaven \"$4: $1\"; exit 0"

static void downloaded(int status, const char *out, void *data) {
    (void)out; (void)data;
    g_strlcpy(app.message, tr(status ? S_DOWNLOAD_FAILED : S_SAVED), sizeof app.message);
    app.dirty = true;
}

void wh_download(Entry *e) {
    g_strlcpy(app.message, tr(S_DOWNLOADING), sizeof app.message);
    char *a[] = { "sh", "-c", DL_SCRIPT, "sh", e->path, e->url, "", (char *)tr(S_SAVED), (char *)tr(S_DOWNLOAD_FAILED), NULL };
    spawn(a, false, downloaded, NULL);
}

void wh_apply(Entry *e, JobCb cb) {
    char *a[] = { "sh", "-c", DL_SCRIPT, "sh", e->path, e->url, app.cfg.apply_script, (char *)tr(S_SAVED), (char *)tr(S_DOWNLOAD_FAILED), NULL };
    if (!spawn(a, false, cb, NULL) && cb) cb(1, "", NULL);
}
