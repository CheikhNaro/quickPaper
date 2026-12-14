# quickPaper

A keyboard-driven wallpaper carousel for Wayland, built on [Quickshell](https://quickshell.out-of-focus.com/).
One keybind opens a full-screen overlay: a slanted carousel of your wallpaper folder with live fuzzy search (`fzf`), `Enter` applies instantly via Noctalia, the overlay stays open so you can keep browsing, and `Esc` closes.

https://github.com/user-attachments/assets/64fb38bd-edce-492a-b874-7c6a7d92b201

- **720×405 thumbnail cache** — generated in parallel with ImageMagick; only new or modified files are regenerated
- **Static image formats** (`jpg`, `jpeg`, `png`, `webp`, `avif`) — no video/animated wallpapers
- **Live `config.json` reload** — geometry, paths, blur, and animation timings update immediately
- **Monitor-aware & toggleable** — opens on the focused MangoWM output and toggles cleanly on repeated keybind presses
- **Noctalia integration** — applies wallpapers with `noctalia msg wallpaper-set` and updates Rofi side/powermenu artwork in parallel (`theme.sh`)

> Looking for wallpapers? Check out my curated collection at **[CheikhNaro/Wallpapers](https://github.com/CheikhNaro/Wallpapers)**.

---

## Dependencies

| Tool | Used for |
|---|---|
| `quickshell` (`qs`) | Overlay UI and IPC |
| `python3` | `init.py` (scanner & thumbnail generator) and `fond.py` (blur state) |
| `imagemagick` (`magick`) | Parallel `720x405` thumbnail generation |
| `fzf` | Fuzzy filtering of the wallpaper list |
| `noctalia` | Setting the wallpaper and syncing theme colors |
| `mangoWM` (`mmsg`) | Focused output detection and dynamic blur radius |
| `JetBrainsMono Nerd Font` + `Noto Sans` | UI & icon rendering |

---

## Installation

### Automated Install

```bash
git clone https://github.com/CheikhNaro/quickPaper.git
cd quickPaper
chmod +x install.sh
./install.sh
```

`install.sh` checks dependencies and installs the widget files (`shell.qml`, `config.json`, `init.py`, `fond.py`, `theme.sh`) into `$HOME/.config/quickshell/quickPaper/` and the launcher helper into `$HOME/.local/bin/quickpaper.sh`.

### Manual Install

```bash
mkdir -p "$HOME/.config/quickshell/quickPaper"
cp -a quickshell/. "$HOME/.config/quickshell/quickPaper/"
chmod +x "$HOME/.config/quickshell/quickPaper/"*.py "$HOME/.config/quickshell/quickPaper/"*.sh
```

### MangoWM Keybind Example

```ini
# Toggle quickPaper (uses IPC when already running)
bindn=SUPER,W,spawn,bash -c 'qs ipc -c quickPaper call quickPaper toggle >/dev/null 2>&1 || exec qs -n -c quickPaper'
```

---

## Configuration (`config.json`)

All settings live in `$HOME/.config/quickshell/quickPaper/config.json` and are hot-reloaded by `shell.qml`:

```json
{
    "wallpaper_path": "$HOME/Images/Wallpaper/",
    "cache_path": "$HOME/.cache/quickpaper",
    "cache_batch_size": 4,
    "blur": 15,
    "blur_enabled": false,
    "visible_neighbors": 20,
    "slant": 0.20,
    "card_width": 500,
    "card_height": 275,
    "card_margin": 60,
    "card_radius": 18,
    "neighbor_width": 90,
    "spacing": 8,
    "neighbor_opacity": 0.6,
    "overlay_opacity": 0.7,
    "fast_jump": 7,
    "fill_duration": 2000,
    "unfill_duration": 1500,
    "pulse_duration": 2000,
    "loading_width": 300,
    "loading_height": 5,
    "scroll_duration": 200,
    "opacity_duration": 200
}
```

| Key | Description |
|---|---|
| `wallpaper_path` | Directory scanned for wallpapers (`$HOME` and `~` are supported) |
| `cache_path` | Base directory for generated thumbnails (`thumbs/`) and state |
| `cache_batch_size` | Number of parallel `magick` jobs during thumbnail generation |
| `blur` / `blur_enabled` | MangoWM background blur radius and toggle (`fond.py`) |
| `visible_neighbors` | Number of neighbor cards rendered on each side |
| `slant` | Horizontal parallelogram slant factor (`0` for straight rectangles) |
| `card_width` / `card_height` / `card_radius` | Active card dimensions and corner radius |
| `neighbor_width` / `spacing` / `neighbor_opacity` | Neighbor strip width, gap, and opacity |
| `overlay_opacity` | Full-screen dark backdrop opacity |
| `fast_jump` | Number of cards jumped with `PgUp` / `PgDn` |

---

## Thumbnail Generation

Thumbnails (`720x405` JPEGs) are stored in `$HOME/.cache/quickpaper/thumbs/` (or `<cache_path>/thumbs/`).

- **Automatic:** `init.py` runs whenever `quickPaper` starts and generates missing or outdated thumbnails in the background (`cache_batch_size` parallel `magick` processes).
- **Manual:** To pre-generate or refresh thumbnails from the terminal without opening the UI:
  ```bash
  python3 "$HOME/.config/quickshell/quickPaper/init.py"
  ```
- **Force full rebuild:**
  ```bash
  rm -rf "$HOME/.cache/quickpaper/thumbs" "${XDG_RUNTIME_DIR:-/tmp}/quickpaper-liste"
  python3 "$HOME/.config/quickshell/quickPaper/init.py"
  ```

---

## Usage

| Key / Input | Action |
|---|---|
| Type anything | Fuzzy-search wallpapers (`fzf`) |
| `←` `→` / `Tab` | Previous / next card |
| `PgUp` `PgDn` | Jump `fast_jump` cards |
| `Home` `End` | First / last wallpaper |
| Mouse wheel | Scroll the carousel |
| Hover / click | Select / apply a card |
| `Enter` | Apply selected wallpaper (overlay stays open) |
| `Esc` | Close overlay |

## License

Released under the [MIT License](LICENSE).

