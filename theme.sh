#!/usr/bin/env bash
# theme.sh <image>
# Workflow sans lag :
#   1. awww démarre immédiatement (sans attendre magick identify).
#   2. Le fond prism-lock est mis à jour atomiquement.
#   3. Un worker détaché unique (coalescent via flock) choisit la source rapide
#      (miniature ou original) puis lance rofi-side-image, matugen et sddm-pixie-sync
#      en parallèle, immédiatement (sans attendre la fin de la transition awww).
set -u

orig="${1:-}"
[ -n "$orig" ] || exit 1

cache_dir="${XDG_CACHE_HOME:-$HOME/.cache}/quickpaper"
mkdir -p "$cache_dir" 2>/dev/null || exit 1
printf '%s' "$orig" > "$cache_dir/depart"

transition=2

req="$cache_dir/matugen.request"
lock="$cache_dir/matugen.lock"

scheme=$(gsettings get org.gnome.desktop.interface color-scheme 2>/dev/null || true)
case "$scheme" in
    *light*) mode="light" ;;
    *)       mode="dark" ;;
esac

cfg="$HOME/.config/matugen/config.toml"
matugen_cfg="$cache_dir/matugen-quickpaper.toml"
if [ -r "$cfg" ] && { [ ! -s "$matugen_cfg" ] || [ "$cfg" -nt "$matugen_cfg" ]; }; then
    sed -E 's/^([[:space:]]*set_wallpaper[[:space:]]*=[[:space:]]*).*/\1false/' "$cfg" > "$matugen_cfg"
fi
[ -s "$matugen_cfg" ] || matugen_cfg="$cfg"

# ── 1. Animation du fond via awww (démarrage immédiat à 60 fps) ─────────
awww img --transition-fps 60 --transition-step 90 --transition-duration "$transition" --transition-type random "$orig"

# ── 2. Fond de verrouillage prism-lock (écriture atomique) ──────────────
prism_cfg="$HOME/.config/prism-lock/config.toml"
if [ -f "$prism_cfg" ]; then
    wp="$orig"
    case "$wp" in "$HOME"/*) wp="~/${wp#"$HOME"/}" ;; esac
    wp=${wp//\\/\\\\}
    wp=${wp//\"/\\\"}
    tmp=$(mktemp "$prism_cfg.XXXXXX" 2>/dev/null || true)
    if [ -n "$tmp" ]; then
        if val="$wp" awk '
            !done && /^[[:space:]]*wallpaper[[:space:]]*=/ {
                match($0, /^[[:space:]]*/)
                print substr($0, 1, RLENGTH) "wallpaper = \"" ENVIRON["val"] "\""
                done = 1
                next
            }
            { print }
        ' "$prism_cfg" > "$tmp" && [ -s "$tmp" ]; then
            if cmp -s "$tmp" "$prism_cfg"; then
                rm -f "$tmp"
            else
                chmod --reference="$prism_cfg" "$tmp" 2>/dev/null || true
                mv -f "$tmp" "$prism_cfg"
            fi
        else
            rm -f "$tmp"
        fi
    fi
fi

# ── 3. Worker détaché pour Matugen & scripts annexes ────────────────────
printf '%s\n%s\n' "$orig" "$mode" > "$req"
setsid -f bash -c '
    req=$1 lock=$2 cache_dir=$3 matugen_cfg=$4 transition=$5
    exec 9>"$lock"
    flock 9

    while [ -f "$req" ]; do
        orig=$(sed -n "1p" "$req")
        mode=$(sed -n "2p" "$req")
        rm -f "$req"
        [ -n "$orig" ] || continue
        [ -n "$mode" ] || mode="dark"

        # Source rapide : miniature 720x405 si ratio proche, sinon original.
        base=${orig##*/}
        base=${base%.*}
        thumb="$cache_dir/thumbs/$base.jpg"
        src="$orig"
        if [ -f "$thumb" ] && [ "$thumb" -nt "$orig" ]; then
            dims=$(magick identify -ping -format "%w %h" "$orig" 2>/dev/null || true)
            w=${dims% *}
            h=${dims#* }
            case "$w$h" in
                ""|*[!0-9]*) ;;
                *)
                    if [ "$h" -gt 0 ] 2>/dev/null; then
                        ratio=$((w * 100 / h))
                        if [ "$ratio" -ge 147 ] && [ "$ratio" -le 207 ]; then
                            src="$thumb"
                        fi
                    fi
                    ;;
            esac
        fi

        # Independent outputs: launch everything at once.
        # 9>&- : aucun enfant ne doit hériter du verrou (sinon un daemon comme
        # swayosd-server le garde ouvert et bloque tous les workers suivants).
        nice -n 19 ionice -c3 bash "$HOME/.config/rofi/scripts/side-image.sh" "$orig" >/dev/null 2>&1 9>&- &
        nice -n 19 ionice -c3 /usr/bin/matugen image "$src" -c "$matugen_cfg" \
            -t scheme-smart -m "$mode" --source-color-index 0 -q >/dev/null 2>&1 9>&- &
        nice -n 19 ionice -c3 sh "$HOME/.config/matugen/scripts/sddm-pixie-sync.sh" "$orig" >/dev/null 2>&1 9>&- &
        wait

        # A newer wallpaper may have arrived while these were running.
    done
' bash "$req" "$lock" "$cache_dir" "$matugen_cfg" "$transition" >/dev/null 2>&1 </dev/null
