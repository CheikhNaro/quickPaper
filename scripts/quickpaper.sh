#!/usr/bin/env bash
# quickPaper — toggle the resident Quickshell instance or launch a new one.

if qs ipc -c quickPaper show >/dev/null 2>&1; then
    qs ipc -c quickPaper call quickPaper toggle >/dev/null 2>&1
    exit 0
fi

exec qs -n -c quickPaper
