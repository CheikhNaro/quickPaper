#!/usr/bin/env bash
# theme.sh <image>
# Workflow sans lag :
#   1. Matugen génère D'ABORD la palette Noctalia, en priorité : il lit la
#      miniature 720x405 déjà en cache (~50 ms) et son post_hook demande à
#      Noctalia de recharger la palette. Aucune animation ne tourne encore.
#   2. Noctalia recolore son shell. On lui laisse le temps de peindre avant de
#      lancer quoi que ce soit d'autre.
#   3. awww démarre ensuite sa transition : plus de contention CPU/IO avec la
#      recoloration, donc pas de lag.
#   4. Le reste (autres templates Matugen, SDDM, Rofi side-image) part dans un
#      worker détaché unique, en basse priorité, après la transition.
#
# Le worker du reste coalesce les changements rapprochés : si deux fonds sont
# appliqués coup sur coup, seul le plus récent est traité. Cela évite qu'un
# ancien Matugen termine après le nouveau et écrase la palette.
set -u

orig="${1:-}"
[ -n "$orig" ] || exit 1

cache_dir="${XDG_CACHE_HOME:-$HOME/.cache}/quickpaper"
mkdir -p "$cache_dir" 2>/dev/null || exit 1
printf '%s' "$orig" > "$cache_dir/depart"

# Durée de la transition awww. Le worker du reste attend la fin complète de
# cette animation (+ une petite marge) avant de lancer les templates lourds.
transition=3

req="$cache_dir/matugen.request"
lock="$cache_dir/matugen.lock"
fast_lock="$cache_dir/noctalia.lock"

mode=$(noctalia msg config-get theme.mode 2>/dev/null | tr -d "'\"[:space:]" || true)
case "$mode" in
    light) mode="light" ;;
    *)     mode="dark" ;;
esac

# Sépare la config Matugen : palette Noctalia seule (passage rapide) et le
# reste. set_wallpaper est désactivé car awww/Noctalia gère le fond, et Matugen
# reçoit une miniature (il ne doit jamais la définir comme wallpaper).
cfg="$HOME/.config/matugen/config.toml"
noc_cfg="$cache_dir/matugen-noctalia.toml"
rest_cfg="$cache_dir/matugen-rest.toml"
if [ -r "$cfg" ] && \
   { [ ! -s "$noc_cfg" ] || [ ! -s "$rest_cfg" ] || \
     [ "$cfg" -nt "$noc_cfg" ] || [ "$cfg" -nt "$rest_cfg" ]; }; then
    printf '[config]\nreload_apps = false\nset_wallpaper = false\n\n' > "$noc_cfg"
    : > "$rest_cfg"
    awk -v noc="$noc_cfg" -v rest="$rest_cfg" '
        /^\[/ {
            in_noc = ($0 == "[templates.noctalia-palette]")
            if (in_noc) {
                if (!seen) { print "" >> noc; seen = 1 }
                print $0 >> noc
            } else {
                print $0 > rest
            }
            next
        }
        { if (in_noc) print $0 >> noc; else print $0 > rest }
    ' "$cfg"
    sed -i -E 's/^([[:space:]]*set_wallpaper[[:space:]]*=[[:space:]]*).*/\1false/' "$rest_cfg"
fi
[ -s "$noc_cfg" ] || noc_cfg=""
[ -s "$rest_cfg" ] || rest_cfg="$cfg"

# Source rapide pour Matugen : la miniature 720x405 de quickPaper (déjà en
# cache), sinon le fichier original. La miniature étant recadrée en 16:9,
# l'utiliser seulement si le ratio du fichier est proche.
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

# ── 1. Palette Noctalia en priorité, avant toute animation ──────────────
# Verrou dédié : deux changements rapprochés ne lancent pas deux Matugen
# Noctalia en même temps. Le second passe juste après le premier.
exec 8>"$fast_lock"
flock 8

if [ -n "$noc_cfg" ]; then
    /usr/bin/matugen image "$src" -c "$noc_cfg" \
        -t scheme-smart -m "$mode" --source-color-index 0 -q >/dev/null 2>&1 || true
fi

# ── 2. Noctalia a reçu color-scheme-set (post_hook) : on lui laisse le
#      temps de repeindre son shell avant de démarrer awww.
sleep 0.10

# ── 3. Animation du fond, une fois le shell recolorié ───────────────────
awww img --transition-step 255 --transition-duration "$transition" --transition-type any "$orig"

# Le fond de verrouillage prism-lock suit le fond choisi. Écriture atomique
# (tmp + mv) pour que prism-lock ne lise jamais un fichier à moitié réécrit ;
# seule la première ligne active "wallpaper =" est remplacée. Le chemin est
# stocké en "~/..." comme dans la config par défaut.
prism_cfg="$HOME/.config/prism-lock/config.toml"
if [ -f "$prism_cfg" ]; then
    wp="$orig"
    case "$wp" in "$HOME"/*) wp="~/${wp#"$HOME"/}" ;; esac
    wp=${wp//\\/\\\\}
    wp=${wp//\"/\\\"}
    tmp=$(mktemp "$prism_cfg.XXXXXX" 2>/dev/null || true)
    if [ -n "$tmp" ]; then
        # ENVIRON, pas -v : awk réinterprète les échappements de -v et
        # casserait les guillemets/antislashs présents dans le chemin.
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

exec 8>&-

# ── 4. Worker détaché pour le reste, sérialisé par flock ────────────────
# Chaque appel écrit sa demande AVANT de lancer le worker ; le worker relit
# toujours la dernière demande disponible (coalescence).
printf '%s\n%s\n%s\n' "$orig" "$mode" "$src" > "$req"
setsid -f bash -c '
    req=$1 lock=$2 cache_dir=$3 rest_cfg=$4 transition=$5
    exec 9>"$lock"
    flock 9

    while [ -f "$req" ]; do
        orig=$(sed -n "1p" "$req")
        mode=$(sed -n "2p" "$req")
        src=$(sed -n "3p" "$req")
        rm -f "$req"
        [ -n "$orig" ] || continue
        [ -n "$src" ] || src="$orig"
        [ -n "$mode" ] || mode="dark"
        case "$mode" in
            light) mode="light" ;;
            *)     mode="dark" ;;
        esac

        # Court debounce : une demande plus récente annule celle-ci.
        sleep 0.08
        [ -f "$req" ] && continue

        # Laisse la transition awww se terminer entièrement avant le reste :
        # les templates lourds ne doivent jamais concurrencer awww.
        sleep "$transition"
        sleep 0.2
        [ -f "$req" ] && continue

        nice -n 10 bash "$HOME/.config/rofi/scripts/rofi-side-image.sh" "$orig" >/dev/null 2>&1 || true
        nice -n 19 ionice -c3 /usr/bin/matugen image "$src" -c "$rest_cfg" \
            -t scheme-smart -m "$mode" --source-color-index 0 -q >/dev/null 2>&1 || true
        nice -n 19 ionice -c3 sh "$HOME/.config/matugen/scripts/sddm-pixie-sync.sh" "$orig" >/dev/null 2>&1 || true
    done
' bash "$req" "$lock" "$cache_dir" "$rest_cfg" "$transition" >/dev/null 2>&1 </dev/null
