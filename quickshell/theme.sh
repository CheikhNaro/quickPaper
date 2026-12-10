#!/usr/bin/env bash
# theme.sh <image>
# Workflow sans lag :
#   1. Noctalia applique le wallpaper et anime sa transition sans contention CPU/IO
#   2. Après 0.6s (fin d'animation), Matugen + SDDM + Rofi side-image tournent en basse priorité
set -u

orig="${1:-}"
[ -n "$orig" ] || exit 1

cache_dir="${XDG_CACHE_HOME:-$HOME/.cache}/quickpaper"
mkdir -p "$cache_dir" 2>/dev/null && printf '%s' "$orig" > "$cache_dir/depart"

# Mode depuis Noctalia (persistant). On évite color-scheme, qui vaut
# temporairement l'inverse pendant le flip de gtk-theme-reload.
mode=$(noctalia msg config-get theme.mode 2>/dev/null | tr -d "'\"[:space:]" || true)
case "$mode" in
    light) mode="light" ;;
    *)     mode="dark" ;;
esac

setsid -f bash -c '
    orig=$1 mode=$2
    # Rofi (launcher + powermenu) : regenere tout de suite, en parallele
    # de la transition awww, pour que le fond rofi suive vite.
    bash "$HOME/.config/rofi/scripts/rofi-side-image.sh" "$orig" >/dev/null 2>&1 || true
    sleep 1.6
    nice -n 5 /usr/bin/matugen image "$orig" -t scheme-smart -m "$mode" --source-color-index 0 -q >/dev/null 2>&1 || true
    nice -n 19 ionice -c3 sh "$HOME/.config/matugen/scripts/sddm-pixie-sync.sh" "$orig" >/dev/null 2>&1 || true
' bash "$orig" "$mode" >/dev/null 2>&1 </dev/null

exec awww img --transition-step 255 --transition-duration 2 --transition-type any "$orig"
