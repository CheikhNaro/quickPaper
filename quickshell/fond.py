#!/usr/bin/env python3
"""Mango blur radius for quickPaper (value read from config.json).

Usage: fond.py on   apply config.blur
       fond.py off  restore the original radius
"""
import json
import os
import subprocess
import sys

DIR = os.path.dirname(os.path.abspath(__file__))
CONFIG = os.path.join(DIR, "config.json")
APPEARANCE = os.path.join(os.path.expanduser("~"), ".config", "mango", "modules", "appearance.conf")
RUN = os.environ.get("XDG_RUNTIME_DIR", "/tmp")
STATE = os.path.join(RUN, "quickpaper-fond.json")


def mmsg(*args):
    try:
        subprocess.run(["mmsg", *args], stdout=subprocess.DEVNULL,
                       stderr=subprocess.DEVNULL, timeout=3, check=False)
    except (OSError, subprocess.SubprocessError):
        pass


def original_radius():
    try:
        with open(APPEARANCE) as f:
            for line in f:
                if line.startswith("blur_params_radius="):
                    return line.split("=", 1)[1].strip()
    except OSError:
        pass
    return None


def read_state():
    try:
        with open(STATE) as f:
            return json.load(f)
    except (OSError, ValueError):
        return {}


def apply():
    try:
        with open(CONFIG) as f:
            radius = max(0, min(100, int(json.load(f).get("blur", 5))))
    except (OSError, ValueError, TypeError):
        return
    state = read_state()
    if "radius" not in state:
        state["radius"] = original_radius()
    mmsg("dispatch", "setoption,blur_params_radius," + str(radius))
    try:
        with open(STATE, "w") as f:
            json.dump(state, f)
    except OSError:
        pass


def restore():
    state = read_state()
    if state:
        if state.get("radius") is not None:
            mmsg("dispatch", "setoption,blur_params_radius," + str(state["radius"]))
        try:
            os.unlink(STATE)
        except OSError:
            pass


if __name__ == "__main__":
    restore() if len(sys.argv) > 1 and sys.argv[1] == "off" else apply()
