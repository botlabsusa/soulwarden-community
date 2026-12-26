#!/usr/bin/env bash
# Installs a desktop shortcut for the Soulwarden Linux launcher.
set -euo pipefail
HERE="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd -P)"
APPS="${XDG_DATA_HOME:-${HOME}/.local/share}/applications"
ICON_DIR="${XDG_DATA_HOME:-${HOME}/.local/share}/icons/hicolor/scalable/apps"
mkdir -p -- "${APPS}" "${ICON_DIR}"
install -m 644 "${HERE}/soulwarden-icon.svg" "${ICON_DIR}/soulwarden.svg"

write_entry() {
    local dest="$1"
    cat >"${dest}" <<EOF
[Desktop Entry]
Type=Application
Version=1.0
Name=Soulwarden
Comment=Steam-free Soulwarden launcher for New World build 22469132
Exec="${HERE}/Soulwarden-Linux-Launcher.sh"
Path=${HERE}
Icon=${ICON_DIR}/soulwarden.svg
Terminal=false
Categories=Game;
StartupNotify=true
EOF
    chmod 755 "${dest}"
    echo "Installed ${dest}"
}

write_entry "${APPS}/soulwarden-linux.desktop"
if [[ -d "${HOME}/Desktop" ]]; then
    write_entry "${HOME}/Desktop/Soulwarden.desktop"
fi
if command -v update-desktop-database >/dev/null 2>&1; then
    update-desktop-database "${APPS}" >/dev/null 2>&1 || true
fi
