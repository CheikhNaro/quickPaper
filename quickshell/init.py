#!/usr/bin/env python3
# init.py — prépare les données du lanceur le plus vite possible.
# Objectif latence : pas de ThreadPoolExecutor (import lourd), IPC lancés en
# parallèle via Popen, scan pendant que Noctalia répond, miniatures détachées.
import json
import os
import subprocess

HOME = os.path.expanduser("~")
CONFIG_FILE = os.path.join(os.path.dirname(os.path.abspath(__file__)), "config.json")

def load_config():
    try:
        with open(CONFIG_FILE) as f:
            return json.load(f)
    except Exception:
        return {}

CFG = load_config()
WP_DIR = os.path.expandvars(os.path.expanduser(str(CFG.get("wallpaper_path", os.path.join(HOME, "Images", "Wallpaper")))))
CACHE_BASE = os.path.expandvars(os.path.expanduser(str(CFG.get("cache_path", os.path.join(HOME, ".cache", "quickshell")))))
try:
    JOBS = max(1, int(CFG.get("cache_batch_size", 4)))
except (TypeError, ValueError):
    JOBS = 4
STATE_DIR = CACHE_BASE
MINI_DIR = os.path.join(STATE_DIR, "thumbs")
DEPART_FILE = os.path.join(STATE_DIR, "depart")
RUN_DIR = os.environ.get("XDG_RUNTIME_DIR", "/tmp")
LIST_FILE = os.path.join(RUN_DIR, "quickpaper-liste")
EXTS = {".jpg", ".jpeg", ".png", ".webp", ".avif"}

def demarrer(cmd):
    """Lance un process sans bloquer ; None si le binaire est absent."""
    try:
        return subprocess.Popen(
            cmd, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, text=True
        )
    except OSError:
        return None

def terminer(p, timeout=1.0):
    """Récupère la sortie d'un process lancé par demarrer()."""
    if p is None:
        return ""
    try:
        out, _ = p.communicate(timeout=timeout)
        return (out or "").strip()
    except Exception:
        p.kill()
        return ""

def lire_depart():
    try:
        with open(DEPART_FILE) as f:
            return f.read().strip()
    except OSError:
        return ""

def ecrire_depart(valeur):
    """Cache du fond courant : évite de dépendre de l'IPC au prochain lancement."""
    if not valeur:
        return
    try:
        os.makedirs(STATE_DIR, exist_ok=True)
        with open(DEPART_FILE, "w") as f:
            f.write(valeur)
    except OSError:
        pass

def get_accent():
    p = os.path.join(HOME, ".config", "kitty", "themes", "noctalia.conf")
    try:
        with open(p) as f:
            for l in f:
                if l.startswith("active_border_color"):
                    parts = l.split()
                    if len(parts) >= 2:
                        return parts[1].strip()
    except OSError:
        pass
    return "#58d6f7"

def ecran_depuis_json(texte):
    try:
        d = json.loads(texte)
        return d.get("monitor") or d.get("monitor_name") or d.get("name") or ""
    except Exception:
        return ""

def generer_miniatures(manquantes):
    """Génération détachée, parallélisme borné pour ne pas saturer le CPU."""
    if not manquantes:
        return
    args = [f"{src}|{out}" for src, out in manquantes]
    script = r'''
max=$QUICKPAPER_JOBS
n=0
for item in "$@"; do
  magick "${item%%|*}[0]" -thumbnail '720x405^' -gravity center -extent 720x405 -quality 85 "${item#*|}" &
  n=$((n + 1))
  if [ "$n" -ge "$max" ]; then wait -n; n=$((n - 1)); fi
done
wait
'''
    try:
        subprocess.Popen(
            ["bash", "-c", script, "_"] + args,
            stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL,
            start_new_session=True,
            env={**os.environ, "QUICKPAPER_JOBS": str(JOBS)},
        )
    except OSError:
        pass

def scan_wallpapers():
    os.makedirs(MINI_DIR, exist_ok=True)

    # Cache chaud : on relit la liste sans re-stater les 450 fichiers.
    if os.path.isdir(WP_DIR) and os.path.isfile(LIST_FILE):
        try:
            cfg_mtime = os.path.getmtime(CONFIG_FILE) if os.path.isfile(CONFIG_FILE) else 0
            if os.path.getmtime(LIST_FILE) >= max(os.path.getmtime(WP_DIR), cfg_mtime):
                entries = []
                with open(LIST_FILE) as f:
                    for line in f:
                        line = line.rstrip("\n")
                        if not line:
                            continue
                        parts = line.split("\t")
                        if len(parts) >= 3:
                            entries.append(
                                {
                                    "nom": parts[0],
                                    "chemin": parts[1],
                                    "mini": parts[2],
                                }
                            )
                if entries:
                    return entries
        except OSError:
            pass

    entries = []
    manquantes = []
    if os.path.isdir(WP_DIR):
        with os.scandir(WP_DIR) as it:
            for entry in it:
                base, ext = os.path.splitext(entry.name)
                if ext.lower() not in EXTS:
                    continue
                try:
                    if not entry.is_file():
                        continue
                except OSError:
                    continue
                mini = os.path.join(MINI_DIR, base + ".jpg")
                try:
                    if os.stat(mini).st_mtime < entry.stat().st_mtime:
                        manquantes.append((entry.path, mini))
                except OSError:
                    manquantes.append((entry.path, mini))
                nom = base
                if len(nom) > 3 and nom[:2].isdigit() and nom[2] == "-":
                    nom = nom[3:]
                entries.append(
                    {
                        "nom": nom.replace("-", " ").replace("_", " "),
                        "chemin": entry.path,
                        "mini": mini,
                    }
                )

    entries.sort(key=lambda e: e["chemin"].lower())

    lignes = "".join(
        f"{e['nom']}\t{e['chemin']}\t{e['mini']}\n" for e in entries
    )
    try:
        with open(LIST_FILE, "w") as f:
            f.write(lignes)
    except OSError:
        pass

    generer_miniatures(manquantes)
    return entries

def main():
    env_cur = os.environ.get("QUICKPAPER_CURRENT", "")
    env_screen = os.environ.get("QUICKPAPER_ECRAN", "")
    env_accent = os.environ.get("QUICKPAPER_ACCENT", "")

    # IPC lancés tout de suite, en parallèle du scan (qui prend ~5 ms).
    p_cur = None if env_cur else demarrer(["noctalia", "msg", "wallpaper-get"])
    p_screen = None if env_screen else demarrer(["mmsg", "get", "cursorpos"])

    entries = scan_wallpapers()

    depart = env_cur or terminer(p_cur)
    if depart:
        ecrire_depart(depart)
    else:
        depart = lire_depart()

    screen = env_screen or ecran_depuis_json(terminer(p_screen))
    accent = env_accent or get_accent()

    print(
        json.dumps(
            {"depart": depart, "screen": screen, "accent": accent, "entries": entries}
        )
    )


if __name__ == "__main__":
    main()