# quickPaper (C)

A keyboard-driven wallpaper browser for Wayland, written in C with wlroots
layer-shell, Cairo/Pango and libjpeg. It replaces the previous Quickshell/QML
implementation (kept on the `main` branch) with a single fast native binary.

One keybind opens a full-screen overlay: a slanted carousel (or a vertical
column) of your wallpaper folder, with live filtering on the Local tab and an
online browser on the Wallhaven tab. Applying a wallpaper updates `awww`,
Matugen colors and the lock-screen background in parallel via `theme.sh`.

- **Native C / Wayland** — no Quickshell or Python runtime; only a few small
  libraries and `wayland-scanner` at build time
- **Thumbnail cache** — `720x405` JPEG thumbnails generated in parallel with
  ImageMagick; only missing or outdated thumbnails are rebuilt
- **Two layouts** — horizontal slanted carousel or vertical column, switchable
  in the config
- **Local + Wallhaven tabs** — browse local files or search/download from
  [Wallhaven](https://wallhaven.cc) without leaving the overlay
- **Translations** — 15 languages loaded from plain `lang/<code>.lang` files
- **Theme integration** — `theme.sh` drives `awww` with an immediate
  background transition, then updates Matugen colors, Rofi side artwork,
  `prism-lock` and SDDM artwork in the background

---

## Dependencies

Void Linux:

```bash
sudo xbps-install -S base-devel pkg-config wayland-devel wayland-protocols \
    cairo-devel pango-devel glib-devel libxkbcommon-devel \
    libjpeg-turbo-devel ImageMagick curl jq
```

Runtime tools used by `theme.sh` / Wallhaven:

| Tool | Used for |
|---|---|
| `awww` | Wallpaper display and transition |
| `matugen` | Material You color generation from the wallpaper |
| `magick` (`imagemagick`) | Thumbnail generation and wallpaper tools |
| `curl`, `jq` | Wallhaven search and downloads |
| `JetBrainsMono Nerd Font` + `Noto Sans` | UI and icon rendering |
| `noto-fonts-cjk` (optional) | Chinese / Japanese / Korean text |

`theme.sh` also invokes the user's `side-image.sh`, `sddm-pixie-sync.sh` and
updates `~/.config/prism-lock/config.toml` when present.

---

## Build & Install

```bash
make
make install
```

`make install` installs:

- `~/.local/bin/quickpaper`
- `~/.config/quickpaper/theme.sh`
- `~/.config/quickpaper/lang/*.lang`
- `~/.config/quickpaper/quickpaper.conf` **only if it does not exist yet**
  (an existing configuration is never overwritten)

Build options:

- `PREFIX` (default `$HOME/.local`) — binary prefix
- `CONFDIR` (default `$HOME/.config/quickpaper`) — config directory
- `DESTDIR` — packaging root

To uninstall, remove the installed files above.

---

## Launch

```bash
quickpaper              # Local tab
quickpaper wallhaven    # Wallhaven tab
```

Launching the binary again toggles behavior: it closes the overlay when open
or switches tabs, via the single-instance lock in `$XDG_RUNTIME_DIR`.

MangoWM keybinds:

```ini
bindn=SUPER,W,spawn,quickpaper
bindn=SUPER+SHIFT,W,spawn,quickpaper wallhaven
```

`theme.sh` is executed with the selected image path:

```bash
~/.config/quickpaper/theme.sh /path/to/image.jpg
```

The configuration is reloaded every time the overlay opens.

---

## Usage

| Key / Input | Action |
|---|---|
| Arrow keys / `Tab` | Previous / next wallpaper |
| `PgUp` / `PgDn` | Jump `fast_jump` cards |
| `Home` / `End` | First / last wallpaper |
| Mouse wheel | Scroll the carousel |
| Hover / click | Select / apply a card |
| Hover screen edge | Continuously scroll the carousel while the pointer stays at the edge |
| `Enter` | Apply the selected wallpaper |
| `Esc` | Close the overlay |
| `Ctrl+W` | Toggle Local / Wallhaven |
| `Ctrl+U` | Clear the search field |
| Type text | Filter the Local list (or enter a Wallhaven search) |
| `Ctrl+G` / `Ctrl+N` | Wallhaven: general / anime results |
| `Ctrl+S` (`Shift`: previous) | Wallhaven: cycle sorting |
| `Ctrl+D` / `Ctrl+R` | Wallhaven: download selected / refresh |

Local lists are bounded: navigation stops at the first and last wallpaper and
does not wrap around.

---

## Configuration (`~/.config/quickpaper/quickpaper.conf`)

`key = value` format; `~` and `$HOME` are expanded. See `quickpaper.conf` in
the repository for commented defaults.

Main sections:

- **Folders & scripts** — `wallpaper_path`, `cache_path`, `wallhaven_dir`,
  `apply_script` (`theme.sh`), `blur_conf`, `cache_batch_size`
- **Panel background** — `blur`, `blur_enabled`, `overlay_enabled`,
  `overlay_opacity`
- **Layout** — `view_mode = carousel | vertical`, `vertical_side = left | right`
- **Carousel** — `visible_neighbors`, `slant`, `card_width`, `card_height`,
  `card_margin`, `card_radius`, `neighbor_width`, `spacing`,
  `neighbor_opacity`
- **Vertical column** — `vertical_width`, `vertical_active_height`,
  `vertical_neighbor_width`, `vertical_neighbor_height`, `vertical_spacing`,
  `vertical_visible_neighbors`, `vertical_margin`, `vertical_top`,
  `vertical_bottom`, `vertical_search_top`
- **Navigation & animations (ms)** — `fast_jump`, `fill_duration`,
  `unfill_duration`, `pulse_duration`, `loading_width`, `loading_height`,
  `scroll_duration`
- **Language** — `language = auto` follows `$LANG`; otherwise one of the codes
  in `lang/`. Adding a language only requires a new `lang/<code>.lang` file,
  no recompilation.

---

## Thumbnail Generation

Thumbnails (`720x405` JPEGs) live in `<cache_path>/thumbs/`. Missing or
outdated thumbnails are generated in the background when the overlay starts,
using `cache_batch_size` parallel ImageMagick jobs. No separate manual
generation step is required.

To force a full rebuild, remove the cache directory:

```bash
rm -rf ~/.cache/quickpaper/thumbs
```

---

## Source Layout

```
src/main.c        Wayland client, layer surface, input, main loop
src/ui.c          Cairo/Pango rendering, carousel/vertical layout, input handling
src/core.c        Config, local scan, thumbnails, jobs, theme application
src/wallhaven.c   Wallhaven API search and downloads
src/i18n.c        Language file loading
src/qp.h          Shared structures and prototypes
lang/             Translation files
protocols/        wlr-layer-shell protocol XML
theme.sh          Wallpaper + Matugen / lock-screen / SDDM worker
quickpaper.conf   Default configuration
Makefile          Build and install targets
```

---

## Branches

- `C` — native C implementation (this branch)
- `main` — previous Quickshell/QML implementation, kept for reference
