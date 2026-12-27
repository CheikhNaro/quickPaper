/* Wayland : layer-shell, tampons partagés, clavier, souris, boucle poll */
#include "qp.h"
#include <errno.h>
#include <fcntl.h>
#include <linux/input-event-codes.h>
#include <locale.h>
#include <poll.h>
#include <signal.h>
#include <sys/file.h>
#include <sys/mman.h>
#include <sys/signalfd.h>
#include <unistd.h>
#include <wayland-client.h>
#include <wayland-cursor.h>
#include <xkbcommon/xkbcommon.h>
#include <xkbcommon/xkbcommon-compose.h>
#include "wlr-layer-shell-unstable-v1-client-protocol.h"

static struct wl_display *dpy;
static struct wl_compositor *comp;
static struct wl_shm *shm;
static struct wl_seat *seat;
static struct zwlr_layer_shell_v1 *shell;
static struct wl_surface *surf, *cursor_surf;
static struct zwlr_layer_surface_v1 *layer;
static struct wl_pointer *pointer;
static struct wl_keyboard *keyboard;
static struct wl_cursor_theme *cursor_theme;
static int width, height, scale = 1;
static bool frame_pending;

typedef struct { struct wl_buffer *wl; void *data; size_t size; int w, h; bool busy; } Buffer;
static Buffer buffers[2];

/* ── tampons et rendu ──────────────────────────────────────────── */
static void released(void *d, struct wl_buffer *b) { (void)b; ((Buffer *)d)->busy = false; }
static const struct wl_buffer_listener buffer_listener = { released };

static bool make_buffer(Buffer *b, int w, int h) {
    if (b->wl && b->w == w && b->h == h) return true;
    if (b->wl) { wl_buffer_destroy(b->wl); munmap(b->data, b->size); b->wl = NULL; }
    size_t size = (size_t)w * h * 4;
    int fd = memfd_create("quickpaper", MFD_CLOEXEC);
    if (fd < 0 || ftruncate(fd, size)) return false;
    b->data = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (b->data == MAP_FAILED) { close(fd); return false; }
    struct wl_shm_pool *pool = wl_shm_create_pool(shm, fd, size);
    b->wl = wl_shm_pool_create_buffer(pool, 0, w, h, w * 4, WL_SHM_FORMAT_ARGB8888);
    wl_shm_pool_destroy(pool);
    close(fd);
    wl_buffer_add_listener(b->wl, &buffer_listener, b);
    b->size = size; b->w = w; b->h = h;
    return true;
}

static void redraw(void);
static void frame_done(void *d, struct wl_callback *cb, uint32_t t) {
    (void)d; (void)t;
    wl_callback_destroy(cb);
    frame_pending = false;
    if (ui_moving()) app.dirty = true;   /* barre de chargement cadencée par ui_tick */
}
static const struct wl_callback_listener frame_listener = { frame_done };

static void redraw(void) {
    if (!width || frame_pending || !app.dirty) return;
    Buffer *b = !buffers[0].busy ? &buffers[0] : !buffers[1].busy ? &buffers[1] : NULL;
    if (!b || !make_buffer(b, width * scale, height * scale)) return;
    cairo_surface_t *cs = cairo_image_surface_create_for_data(b->data, CAIRO_FORMAT_ARGB32, b->w, b->h, b->w * 4);
    cairo_surface_set_device_scale(cs, scale, scale);
    cairo_t *cr = cairo_create(cs);
    app.dirty = false;
    ui_draw(cr, width, height, scale);
    cairo_destroy(cr);
    cairo_surface_destroy(cs);
    wl_surface_set_buffer_scale(surf, scale);
    wl_surface_attach(surf, b->wl, 0, 0);
    wl_surface_damage_buffer(surf, 0, 0, b->w, b->h);
    wl_callback_add_listener(wl_surface_frame(surf), &frame_listener, NULL);
    frame_pending = true;
    b->busy = true;
    wl_surface_commit(surf);
}

/* ── layer-shell et surface ────────────────────────────────────── */
static void configure(void *d, struct zwlr_layer_surface_v1 *l, uint32_t serial, uint32_t w, uint32_t h) {
    (void)d;
    zwlr_layer_surface_v1_ack_configure(l, serial);
    width = w; height = h;
    app.dirty = true;
}
static void closed(void *d, struct zwlr_layer_surface_v1 *l) { (void)d; (void)l; app.quit = true; }
static const struct zwlr_layer_surface_v1_listener layer_listener = { configure, closed };

static void s_enter(void *d, struct wl_surface *s, struct wl_output *o) { (void)d; (void)s; (void)o; }
static void s_scale(void *d, struct wl_surface *s, int32_t f) { (void)d; (void)s; scale = f; app.dirty = true; }
static void s_transform(void *d, struct wl_surface *s, uint32_t t) { (void)d; (void)s; (void)t; }
static const struct wl_surface_listener surface_listener = { s_enter, s_enter, s_scale, s_transform };

/* ── clavier ───────────────────────────────────────────────────── */
static struct xkb_context *xkb;
static struct xkb_keymap *keymap;
static struct xkb_state *xstate;
static struct xkb_compose_state *compose;
static int rate = 25, delay = 600;
static uint32_t repeat_key;
static int64_t repeat_at;

static void press(uint32_t code, bool first) {
    if (!xstate) return;
    xkb_keysym_t sym = xkb_state_key_get_one_sym(xstate, code);
    char utf8[64] = "";
    xkb_state_key_get_utf8(xstate, code, utf8, sizeof utf8);
    if (compose && first && xkb_compose_state_feed(compose, sym) == XKB_COMPOSE_FEED_ACCEPTED) {
        switch (xkb_compose_state_get_status(compose)) {
            case XKB_COMPOSE_COMPOSING: repeat_key = 0; return;
            case XKB_COMPOSE_COMPOSED:
                xkb_compose_state_get_utf8(compose, utf8, sizeof utf8);
                sym = xkb_compose_state_get_one_sym(compose);
                break;
            case XKB_COMPOSE_CANCELLED: xkb_compose_state_reset(compose); return;
            default: break;
        }
    }
    bool ctrl = xkb_state_mod_name_is_active(xstate, XKB_MOD_NAME_CTRL, XKB_STATE_MODS_EFFECTIVE) > 0;
    bool shift = xkb_state_mod_name_is_active(xstate, XKB_MOD_NAME_SHIFT, XKB_STATE_MODS_EFFECTIVE) > 0;
    ui_key(sym, utf8, ctrl, shift);
}

static void k_keymap(void *d, struct wl_keyboard *k, uint32_t fmt, int32_t fd, uint32_t size) {
    (void)d; (void)k;
    char *map = fmt == WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1 ? mmap(NULL, size, PROT_READ, MAP_PRIVATE, fd, 0) : MAP_FAILED;
    close(fd);
    if (map == MAP_FAILED) return;
    xkb_state_unref(xstate);
    xkb_keymap_unref(keymap);
    keymap = xkb_keymap_new_from_string(xkb, map, XKB_KEYMAP_FORMAT_TEXT_V1, XKB_KEYMAP_COMPILE_NO_FLAGS);
    munmap(map, size);
    xstate = keymap ? xkb_state_new(keymap) : NULL;
}
static void k_enter(void *d, struct wl_keyboard *k, uint32_t s, struct wl_surface *sf, struct wl_array *a) {
    (void)d; (void)k; (void)s; (void)sf; (void)a;
}
static void k_leave(void *d, struct wl_keyboard *k, uint32_t s, struct wl_surface *sf) {
    (void)d; (void)k; (void)s; (void)sf; repeat_key = 0;
}
static void k_key(void *d, struct wl_keyboard *k, uint32_t serial, uint32_t time, uint32_t key, uint32_t state) {
    (void)d; (void)k; (void)serial; (void)time;
    uint32_t code = key + 8;
    if (state != WL_KEYBOARD_KEY_STATE_PRESSED) { if (repeat_key == code) repeat_key = 0; return; }
    if (keymap && xkb_keymap_key_repeats(keymap, code) && rate > 0) repeat_key = code, repeat_at = now_ms() + delay;
    press(code, true);
}
static void k_mods(void *d, struct wl_keyboard *k, uint32_t s, uint32_t dep, uint32_t lat, uint32_t lock, uint32_t group) {
    (void)d; (void)k; (void)s;
    if (xstate) xkb_state_update_mask(xstate, dep, lat, lock, 0, 0, group);
}
static void k_repeat(void *d, struct wl_keyboard *k, int32_t r, int32_t dl) { (void)d; (void)k; rate = r; delay = dl; }
static const struct wl_keyboard_listener keyboard_listener = { k_keymap, k_enter, k_leave, k_key, k_mods, k_repeat };

/* ── souris ────────────────────────────────────────────────────── */
static double px, py, axis;
static void p_enter(void *d, struct wl_pointer *p, uint32_t serial, struct wl_surface *s, wl_fixed_t x, wl_fixed_t y) {
    (void)d; (void)s;
    px = wl_fixed_to_double(x); py = wl_fixed_to_double(y);
    ui_motion(px, py);
    if (!cursor_theme) cursor_theme = wl_cursor_theme_load(getenv("XCURSOR_THEME"),
        (getenv("XCURSOR_SIZE") ? atoi(getenv("XCURSOR_SIZE")) : 24) * scale, shm);
    struct wl_cursor *c = cursor_theme ? wl_cursor_theme_get_cursor(cursor_theme, "left_ptr") : NULL;
    if (!c) return;
    struct wl_cursor_image *i = c->images[0];
    wl_surface_set_buffer_scale(cursor_surf, scale);
    wl_pointer_set_cursor(p, serial, cursor_surf, i->hotspot_x / scale, i->hotspot_y / scale);
    wl_surface_attach(cursor_surf, wl_cursor_image_get_buffer(i), 0, 0);
    wl_surface_damage_buffer(cursor_surf, 0, 0, i->width, i->height);
    wl_surface_commit(cursor_surf);
}
static void p_leave(void *d, struct wl_pointer *p, uint32_t s, struct wl_surface *sf) {
    (void)d; (void)p; (void)s; (void)sf;
    ui_leave();
}
static void p_motion(void *d, struct wl_pointer *p, uint32_t t, wl_fixed_t x, wl_fixed_t y) {
    (void)d; (void)p; (void)t;
    px = wl_fixed_to_double(x); py = wl_fixed_to_double(y);
    ui_motion(px, py);
}
static void p_button(void *d, struct wl_pointer *p, uint32_t s, uint32_t t, uint32_t button, uint32_t state) {
    (void)d; (void)p; (void)s; (void)t;
    if (button == BTN_LEFT && state == WL_POINTER_BUTTON_STATE_PRESSED) ui_click(px, py);
}
static void p_axis(void *d, struct wl_pointer *p, uint32_t t, uint32_t a, wl_fixed_t v) {
    (void)d; (void)p; (void)t; (void)a;
    axis += wl_fixed_to_double(v);             /* cumul : molette et pavé tactile */
    int steps = (int)(axis / 10);
    if (steps) { ui_wheel(steps); axis -= steps * 10; }
}
static void p_frame(void *d, struct wl_pointer *p) { (void)d; (void)p; }
static void p_source(void *d, struct wl_pointer *p, uint32_t s) { (void)d; (void)p; (void)s; }
static void p_stop(void *d, struct wl_pointer *p, uint32_t t, uint32_t a) { (void)d; (void)p; (void)t; (void)a; }
static void p_discrete(void *d, struct wl_pointer *p, uint32_t a, int32_t v) { (void)d; (void)p; (void)a; (void)v; }
static const struct wl_pointer_listener pointer_listener = {
    .enter = p_enter, .leave = p_leave, .motion = p_motion, .button = p_button, .axis = p_axis,
    .frame = p_frame, .axis_source = p_source, .axis_stop = p_stop, .axis_discrete = p_discrete };

static void caps(void *d, struct wl_seat *s, uint32_t c) {
    (void)d;
    bool has_p = c & WL_SEAT_CAPABILITY_POINTER, has_k = c & WL_SEAT_CAPABILITY_KEYBOARD;
    if (has_p && !pointer)
        wl_pointer_add_listener(pointer = wl_seat_get_pointer(s), &pointer_listener, NULL);
    else if (!has_p && pointer) { wl_pointer_destroy(pointer); pointer = NULL; }
    if (has_k && !keyboard)
        wl_keyboard_add_listener(keyboard = wl_seat_get_keyboard(s), &keyboard_listener, NULL);
    else if (!has_k && keyboard) { wl_keyboard_destroy(keyboard); keyboard = NULL; repeat_key = 0; }
}
static void seat_name(void *d, struct wl_seat *s, const char *n) { (void)d; (void)s; (void)n; }
static const struct wl_seat_listener seat_listener = { caps, seat_name };

static void global(void *d, struct wl_registry *r, uint32_t name, const char *iface, uint32_t ver) {
    (void)d;
    if (!strcmp(iface, wl_compositor_interface.name))
        comp = wl_registry_bind(r, name, &wl_compositor_interface, MIN(ver, 6));
    else if (!strcmp(iface, wl_shm_interface.name)) shm = wl_registry_bind(r, name, &wl_shm_interface, 1);
    else if (!strcmp(iface, wl_seat_interface.name) && !seat) {
        seat = wl_registry_bind(r, name, &wl_seat_interface, MIN(ver, 5));
        wl_seat_add_listener(seat, &seat_listener, NULL);
    } else if (!strcmp(iface, zwlr_layer_shell_v1_interface.name))
        shell = wl_registry_bind(r, name, &zwlr_layer_shell_v1_interface, MIN(ver, 4));
}
static void global_remove(void *d, struct wl_registry *r, uint32_t n) { (void)d; (void)r; (void)n; }
static const struct wl_registry_listener registry_listener = { global, global_remove };

/* ── instance unique : relancer = fermer ou changer d'onglet ───── */
static bool single_instance(int tab) {
    char *path = g_build_filename(g_get_user_runtime_dir(), "quickpaper.lock", NULL);
    int fd = open(path, O_RDWR | O_CREAT | O_CLOEXEC, 0600);
    g_free(path);
    if (fd < 0) return true;
    if (flock(fd, LOCK_EX | LOCK_NB)) {
        char b[32] = "";
        if (read(fd, b, sizeof b - 1) > 0 && atoi(b) > 1) kill(atoi(b), tab ? SIGUSR2 : SIGUSR1);
        return false;
    }
    if (ftruncate(fd, 0) == 0) dprintf(fd, "%d\n", getpid());
    return true;                               /* fd gardé ouvert = verrou */
}

int main(int argc, char **argv) {
    setlocale(LC_CTYPE, "");
    int tab = TAB_LOCAL;
    char *conf = g_build_filename(g_get_user_config_dir(), "quickpaper", "quickpaper.conf", NULL);
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "wallhaven")) tab = TAB_WALLHAVEN;
        else if (!strcmp(argv[i], "local")) tab = TAB_LOCAL;
        else if (!strcmp(argv[i], "-c") && i + 1 < argc) { g_free(conf); conf = g_strdup(argv[++i]); }
        else { fprintf(stderr, "usage: quickpaper [local|wallhaven] [-c fichier.conf]\n"); return 2; }
    }
    /* les signaux sont bloqués AVANT le verrou pour ne jamais tuer brutalement */
    sigset_t mask;
    sigemptyset(&mask);
    sigaddset(&mask, SIGINT); sigaddset(&mask, SIGTERM);
    sigaddset(&mask, SIGUSR1); sigaddset(&mask, SIGUSR2);
    sigprocmask(SIG_BLOCK, &mask, NULL);
    if (!single_instance(tab)) return 0;
    int sfd = signalfd(-1, &mask, SFD_CLOEXEC);

    config_load(conf);
    i18n_load(conf);
    g_free(conf);
    g_mkdir_with_parents(app.cfg.cache_path, 0755);

    dpy = wl_display_connect(NULL);
    if (!dpy) { fprintf(stderr, "quickpaper: pas de session Wayland\n"); return 1; }
    wl_registry_add_listener(wl_display_get_registry(dpy), &registry_listener, NULL);
    wl_display_roundtrip(dpy);
    if (!comp || !shm || !shell) { fprintf(stderr, "quickpaper: compositeur sans wlr-layer-shell\n"); return 1; }

    xkb = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
    const char *locale = setlocale(LC_CTYPE, NULL);
    struct xkb_compose_table *table = xkb_compose_table_new_from_locale(xkb, locale ? locale : "C", XKB_COMPOSE_COMPILE_NO_FLAGS);
    if (table) compose = xkb_compose_state_new(table, XKB_COMPOSE_STATE_NO_FLAGS);

    read_accent();
    read_current();
    scan_local();
    filter_local();
    wh_init();

    surf = wl_compositor_create_surface(comp);
    cursor_surf = wl_compositor_create_surface(comp);
    wl_surface_add_listener(surf, &surface_listener, NULL);
    /* output NULL : le compositeur choisit l'écran actif */
    layer = zwlr_layer_shell_v1_get_layer_surface(shell, surf, NULL, ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY,
                app.cfg.blur_enabled ? "quickPaper" : "quickPaper-noblur");
    zwlr_layer_surface_v1_add_listener(layer, &layer_listener, NULL);
    zwlr_layer_surface_v1_set_anchor(layer, 15);
    zwlr_layer_surface_v1_set_exclusive_zone(layer, -1);
    zwlr_layer_surface_v1_set_keyboard_interactivity(layer, ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_EXCLUSIVE);
    blur_apply();
    wl_surface_commit(surf);
    if (tab == TAB_WALLHAVEN) ui_switch_tab(tab);
    thumbs_pump();

    while (!app.quit) {
        int64_t deadline = ui_tick();
        redraw();
        while (wl_display_prepare_read(dpy)) wl_display_dispatch_pending(dpy);
        if (wl_display_flush(dpy) < 0 && errno != EAGAIN) { wl_display_cancel_read(dpy); break; }

        struct pollfd fds[141] = { { wl_display_get_fd(dpy), POLLIN, 0 }, { sfd, POLLIN, 0 }, { loader_fd(), POLLIN, 0 } };
        int njobs = jobs_fill(fds + 3, 138);
        if (repeat_key && (!deadline || repeat_at < deadline)) deadline = repeat_at;
        int timeout = deadline ? (int)MAX(0, deadline - now_ms()) : -1;
        if (app.dirty && !frame_pending) timeout = (buffers[0].busy && buffers[1].busy) ? 16 : 0;
        if (app.quit) timeout = 0;
        if (poll(fds, 3 + njobs, timeout) < 0 && errno != EINTR) { wl_display_cancel_read(dpy); break; }

        if (fds[0].revents & POLLIN) wl_display_read_events(dpy);
        else wl_display_cancel_read(dpy);
        if (fds[0].revents & (POLLERR | POLLHUP)) break;
        if (wl_display_dispatch_pending(dpy) < 0) break;

        if (fds[1].revents & POLLIN) {
            struct signalfd_siginfo si;
            if (read(sfd, &si, sizeof si) == sizeof si) {
                int want = si.ssi_signo == SIGUSR1 ? TAB_LOCAL : si.ssi_signo == SIGUSR2 ? TAB_WALLHAVEN : -1;
                if (want < 0 || want == app.tab) app.quit = true;
                else ui_switch_tab(want);
            }
        }
        if (fds[2].revents & POLLIN) loader_collect();
        jobs_dispatch(fds + 3, njobs);
        if (repeat_key && now_ms() >= repeat_at) {
            repeat_at = now_ms() + 1000 / MAX(rate, 1);
            press(repeat_key, false);
        }
    }

    /* un fond mis en attente est tout de même appliqué */
    if (app.pending) {
        Entry *e = app.pending;
        if (e->url) wh_apply(e, NULL);
        else {
            char *a[] = { "bash", app.cfg.apply_script, e->path, NULL };
            spawn(a, false, NULL, NULL);
        }
    }
    blur_restore();
    thumbs_finish_detached();
    wl_display_flush(dpy);
    wl_display_disconnect(dpy);
    return 0;
}
