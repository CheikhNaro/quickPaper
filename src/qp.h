/* quickpaper — sélecteur de fonds d'écran (Wayland layer-shell + cairo) */
#ifndef QP_H
#define QP_H
#define _GNU_SOURCE
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <cairo.h>
#include <glib.h>

typedef struct {
    char wallpaper_path[1024], cache_path[1024], wallhaven_dir[1024];
    char apply_script[1024], blur_conf[1024], language[16];
    int cache_batch_size, blur, blur_enabled, vertical, right_side, overlay_enabled;
    double overlay_opacity, slant, neighbor_opacity;
    int visible_neighbors, card_width, card_height, card_margin, card_radius,
        neighbor_width, spacing;
    int vertical_width, vertical_active_height, vertical_neighbor_width,
        vertical_neighbor_height, vertical_spacing, vertical_visible_neighbors,
        vertical_margin, vertical_top, vertical_bottom, vertical_search_top;
    int fast_jump, fill_duration, unfill_duration, pulse_duration,
        loading_width, loading_height, scroll_duration;
} Config;

typedef struct {
    char *name, *path, *thumb;   /* path = fichier local (ou destination) */
    char *id, *url, *thumb_url;  /* Wallhaven seulement */
    cairo_surface_t *surf;       /* carte pré-mise à l'échelle (LRU) */
    int surf_scale;
    bool failed, queued, need_thumb, loading;
} Entry;

typedef struct { Entry **v; int n, cap; } List;

enum { TAB_LOCAL, TAB_WALLHAVEN };
enum { ST_IDLE, ST_APPLYING, ST_DONE, ST_FAILED };

typedef struct {
    Config cfg;
    int tab, sel;
    List all, view, wh;
    char query[2][256];
    char *current;            /* fond actuellement affiché */
    double accent[3];
    /* Wallhaven */
    bool cat_general, cat_anime, wh_loading, wh_dirty;
    int sort, page, last_page, wh_gen; bool wh_append, rtl; char seed[16];
    char message[128];
    /* animations */
    double pos, vel; int64_t pos_us, confirm_until; bool pos_anim;
    int state; int64_t state_start, filter_at, hint_until;
    double fill_from;
    bool proc_done, confirmed; int exit_code;
    Entry *pending;
    bool dirty, quit;
} App;

extern App app;
extern const char *sort_ids[6];

/* i18n.c */
typedef enum { S_SEARCH, S_SEARCH_WALLHAVEN, S_NONE, S_LOCAL, S_CATEGORIES, S_GENERAL, S_ANIME, S_SORTING, S_RELEVANCE, S_RANDOM, S_DATE, S_VIEWS, S_FAVORITES, S_TOPLIST, S_ACTIONS, S_DOWNLOAD, S_APPLY, S_APPLYING, S_DONE, S_FAILED, S_FAILED_HINT, S_APPLIED_HINT, S_BROWSE, S_BATCHES, S_HINT_APPLY, S_HIDE, S_REQUEST_FAILED, S_NO_RESULTS, S_DOWNLOADING, S_DOWNLOAD_FAILED, S_SAVED, S_LOADING_MORE, S_COUNT } Str;
void i18n_load(const char *config_path);
const char *tr(Str s);

/* core.c */
typedef void (*JobCb)(int status, const char *out, void *data);
bool spawn(char *const argv[], bool capture, JobCb cb, void *data);
int jobs_fill(void *pollfds, int max);
void jobs_dispatch(void *pollfds, int n);
int64_t now_ms(void);
void config_load(const char *path);
void list_push(List *l, Entry *e);
void entry_drop_surface(Entry *e);
void scan_local(void);
void read_accent(void);
void read_current(void);
void set_current(const char *path);
void thumbs_pump(void);
void thumbs_finish_detached(void);
void filter_local(void);
void blur_apply(void);
void blur_restore(void);
char *cache_file(const char *name);

/* wallhaven.c */
void wh_init(void);
void wh_fetch(bool append);
void wh_more(void);
void wh_download(Entry *e);
void wh_apply(Entry *e, JobCb cb);

/* ui.c */
List *cur_list(void);
Entry *entry_at(int v);
int loader_fd(void);
void loader_collect(void);
void select_index(int i, bool animate);
void ui_draw(cairo_t *cr, int w, int h, int scale);
bool ui_animating(void);
bool ui_moving(void);
int64_t ui_tick(void);
void ui_switch_tab(int tab);
void ui_key(uint32_t sym, const char *utf8, bool ctrl, bool shift);
void ui_click(double x, double y);
void ui_motion(double x, double y);
void ui_leave(void);
void ui_wheel(int dir);
#endif
