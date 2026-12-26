#!/usr/bin/env bash
# Opens the Soulwarden Linux GUI when a graphical session is available,
# otherwise falls back to the command-line launcher.
set -euo pipefail
HERE="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd -P)"
if [[ "${1:-}" == "--cli" ]]; then
    shift
    exec bash "${HERE}/play-soulwarden-linux.sh" "$@"
fi
if [[ -n "${DISPLAY:-}${WAYLAND_DISPLAY:-}" ]] && command -v python3 >/dev/null 2>&1; then
    if python3 -c 'import tkinter' >/dev/null 2>&1 || python3 -c 'import gi; gi.require_version("Gtk", "3.0"); from gi.repository import Gtk' >/dev/null 2>&1; then
        exec python3 "${HERE}/soulwarden-launcher-gui.py" "$@"
    fi
    echo "No GUI toolkit found (install 'tk' / python-tk, or python-gobject + gtk3). Using the command-line launcher." >&2
fi
exec bash "${HERE}/play-soulwarden-linux.sh" "$@"
