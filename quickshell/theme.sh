#!/usr/bin/env bash
# theme.sh <image>
# Noctalia est l'unique source : fond d'écran, palette et templates appliqués.
set -u

orig="${1:-}"
[ -n "$orig" ] || exit 1

# Met à jour le cache `depart` immédiatement pour éviter un appel IPC au prochain lancement
cache_dir="${XDG_CACHE_HOME:-$HOME/.cache}/quickpaper"
mkdir -p "$cache_dir" 2>/dev/null && printf '%s' "$orig" > "$cache_dir/depart"

# Génère side.jpg / powermenu.jpg immédiatement en parallèle (sans attendre les templates Noctalia)
bash "$HOME/.config/rofi/scripts/rofi-side-image.sh" "$orig" >/dev/null 2>&1 </dev/null &

exec noctalia msg wallpaper-set "$orig"
