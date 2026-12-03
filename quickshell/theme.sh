#!/usr/bin/env bash
# theme.sh <image>
# Noctalia est l'unique source : fond d'écran, palette et templates appliqués.
set -u

orig="${1:-}"
[ -n "$orig" ] || exit 1

# Génère side.jpg / powermenu.jpg immédiatement en parallèle (sans attendre les templates Noctalia)
bash "$HOME/.config/rofi/scripts/rofi-side-image.sh" "$orig" >/dev/null 2>&1 </dev/null &

exec noctalia msg wallpaper-set "$orig"
