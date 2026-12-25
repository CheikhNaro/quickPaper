/* traductions : anglais intégré, le reste dans lang/<code>.lang (clé = texte) */
#include "qp.h"

static const char *keys[S_COUNT] = { "search", "search_wallhaven", "none", "local", "categories", "general", "anime", "sorting", "relevance", "random", "date", "views", "favorites", "toplist", "actions", "download", "apply", "applying", "done", "failed", "failed_hint", "applied_hint", "browse", "batches", "hint_apply", "hide", "request_failed", "no_results", "downloading", "download_failed", "saved", "loading_more" };
static const char *text[S_COUNT] = {
    "Search …", "Keyword, then Enter …", "none", "Local", "Categories", "General", "Anime",
    "Sorting method", "Relevance", "Random", "Date", "Views", "Favorites", "Top", "Actions",
    "Download", "Apply", "Applying …", "Done", "Failed", "failed — Esc to hide",
    "applied — Esc to hide", "browse", "jump", "apply", "Hide", "Request failed", "No results",
    "Downloading …", "Download failed", "Saved", "Loading more …" };

const char *tr(Str s) { return text[s]; }

void i18n_load(const char *config_path) {
    char code[16] = "en";
    const char *want = app.cfg.language;
    if (!*want || !strcmp(want, "auto")) {
        const char *vars[] = { "LC_ALL", "LC_MESSAGES", "LANG" };
        for (int i = 0; i < 3; i++) {
            want = getenv(vars[i]);
            if (want && *want) break;
        }
    }
    if (want && strlen(want) >= 2 && strcmp(want, "C.UTF-8") && strcmp(want, "POSIX"))
        g_strlcpy(code, want, 3);
    app.rtl = !strcmp(code, "ar") || !strcmp(code, "he") || !strcmp(code, "fa") || !strcmp(code, "ur");

    char *dir = g_path_get_dirname(config_path);
    char *path = g_strdup_printf("%s/lang/%s.lang", dir, code), *data = NULL;
    if (g_file_get_contents(path, &data, NULL, NULL)) {
        char **lines = g_strsplit(data, "\n", -1);
        for (char **l = lines; *l; l++) {
            char *eq = strchr(*l, '=');
            if (!eq || **l == '#') continue;
            *eq = 0;
            char *k = g_strstrip(*l), *v = g_strstrip(eq + 1);
            for (int i = 0; i < S_COUNT; i++)
                if (*v && !strcmp(k, keys[i])) text[i] = g_strdup(v);
        }
        g_strfreev(lines);
    } else if (strcmp(code, "en")) app.rtl = false;
    g_free(data); g_free(path); g_free(dir);
}
