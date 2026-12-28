#!/usr/bin/env bash
# Soulwarden Linux prerequisites installer.
#
# Checks for (and installs) what the Steam-free Soulwarden Linux launcher needs:
#   python3 with a GUI toolkit (Tk or GTK 3), curl, tar, umu-launcher, and GE-Proton 11.
# GE-Proton 11 and umu-launcher are NOT bundled in the launcher zip; this script
# downloads them from their official GitHub releases.
#
# Supported: CachyOS / Arch, Ubuntu / Debian, Fedora, SteamOS (user-space only).
#
# Usage:
#   ./install-linux-prereqs.sh              Install anything that is missing
#   ./install-linux-prereqs.sh --check      Read-only status (exit 0 = all present, 1 = something missing)
#   ./install-linux-prereqs.sh --dry-run    Print every command that would run; change nothing
#   ./install-linux-prereqs.sh --force      Re-download GE-Proton 11 even if it is already installed
set -euo pipefail

MODE="install"
FORCE=0
for arg in "$@"; do
    case "${arg}" in
        --check) MODE="check" ;;
        --dry-run) MODE="dry-run" ;;
        --force) FORCE=1 ;;
        -h|--help) sed -n '2,16p' "${BASH_SOURCE[0]}" | sed 's/^# \{0,1\}//' ; exit 0 ;;
        *) echo "Unknown option: ${arg} (try --help)" >&2; exit 2 ;;
    esac
done

say()  { printf '%s\n' "$*"; }
ok()   { printf '  [ok]      %s\n' "$*"; }
miss() { printf '  [missing] %s\n' "$*"; }
warn() { printf '  [warn]    %s\n' "$*" >&2; }

GE_API="https://api.github.com/repos/GloriousEggroll/proton-ge-custom/releases?per_page=100"
UMU_API="https://api.github.com/repos/Open-Wine-Components/umu-launcher/releases/latest"
USER_BIN="${HOME}/.local/bin"

# ---------------------------------------------------------------- distro
DISTRO="unknown"
DISTRO_NAME="unknown"
detect_distro() {
    local id="" like="" name=""
    if [[ -r /etc/os-release ]]; then
        # shellcheck disable=SC1091
        id="$(. /etc/os-release; printf '%s' "${ID:-}")"
        like="$(. /etc/os-release; printf '%s' "${ID_LIKE:-}")"
        name="$(. /etc/os-release; printf '%s' "${PRETTY_NAME:-${NAME:-unknown}}")"
    fi
    DISTRO_NAME="${name:-unknown}"
    case " ${id} ${like} " in
        *" steamos "*) DISTRO="steamos" ;;
        *" cachyos "*|*" arch "*|*" archlinux "*|*" manjaro "*|*" endeavouros "*) DISTRO="arch" ;;
        *" ubuntu "*|*" debian "*|*" linuxmint "*|*" pop "*) DISTRO="debian" ;;
        *" fedora "*|*" rhel "*|*" nobara "*) DISTRO="fedora" ;;
        *)
            if command -v pacman >/dev/null 2>&1; then DISTRO="arch"
            elif command -v apt-get >/dev/null 2>&1; then DISTRO="debian"
            elif command -v dnf >/dev/null 2>&1; then DISTRO="fedora"
            fi ;;
    esac
    [[ "${id}" == "steamos" || -e /etc/steamos-release ]] && DISTRO="steamos"
    return 0
}

# ---------------------------------------------------------------- checks
have_python() { command -v python3 >/dev/null 2>&1; }
have_tk()     { have_python && python3 -c 'import tkinter' >/dev/null 2>&1; }
have_gtk()    { have_python && python3 -c 'import gi; gi.require_version("Gtk", "3.0"); from gi.repository import Gtk' >/dev/null 2>&1; }

find_umu() {
    if command -v umu-run >/dev/null 2>&1; then command -v umu-run; return 0; fi
    [[ -x "${USER_BIN}/umu-run" ]] && { printf '%s\n' "${USER_BIN}/umu-run"; return 0; }
    return 1
}

compat_dirs() {
    printf '%s\n' "${HOME}/.local/share/Steam/compatibilitytools.d" \
                   "${HOME}/.steam/root/compatibilitytools.d" \
                   "${HOME}/.steam/steam/compatibilitytools.d" \
                   "/usr/share/steam/compatibilitytools.d"
}

find_ge11() {
    local base d
    while IFS= read -r base; do
        [[ -d "${base}" ]] || continue
        for d in "${base}"/GE-Proton11*; do
            [[ -x "${d}/proton" ]] && { printf '%s\n' "${d}"; return 0; }
        done
    done < <(compat_dirs)
    return 1
}

target_compat_dir() {
    if [[ -d "${HOME}/.steam/root" && ! -d "${HOME}/.local/share/Steam" ]]; then
        printf '%s\n' "${HOME}/.steam/root/compatibilitytools.d"
    elif [[ -d "${HOME}/.local/share/Steam" ]]; then
        printf '%s\n' "${HOME}/.local/share/Steam/compatibilitytools.d"
    elif [[ -d "${HOME}/.steam/root" ]]; then
        printf '%s\n' "${HOME}/.steam/root/compatibilitytools.d"
    else
        printf '%s\n' "${HOME}/.local/share/Steam/compatibilitytools.d"
    fi
}

MISSING=0
status_report() {
    MISSING=0
    say "Soulwarden Linux prerequisites"
    say "  Distro:   ${DISTRO_NAME} (family: ${DISTRO})"
    if have_python; then ok "python3 ($(python3 --version 2>&1))"; else miss "python3"; MISSING=1; fi
    if have_tk; then ok "Tk GUI toolkit (tkinter)"
    elif have_gtk; then ok "GTK 3 GUI toolkit (PyGObject)"
    else miss "GUI toolkit (Tk or GTK 3) - the command-line launcher still works"; MISSING=1; fi
    if command -v curl >/dev/null 2>&1; then ok "curl"; else miss "curl"; MISSING=1; fi
    if command -v tar >/dev/null 2>&1; then ok "tar"; else miss "tar"; MISSING=1; fi
    local u g
    if u="$(find_umu)"; then ok "umu-launcher (${u})"; else miss "umu-launcher (umu-run)"; MISSING=1; fi
    if g="$(find_ge11)"; then ok "GE-Proton 11 (${g})"
    else miss "GE-Proton 11 (would install into $(target_compat_dir))"; MISSING=1; fi
    if [[ "${MISSING}" == 0 ]]; then
        say "All prerequisites are present."
    else
        say "Some prerequisites are missing. Run: ./install-linux-prereqs.sh"
    fi
    return "${MISSING}"
}

# ---------------------------------------------------------------- runner
run() {
    if [[ "${MODE}" == "dry-run" ]]; then
        printf '  [dry-run] '; printf '%q ' "$@"; printf '\n'
        return 0
    fi
    "$@"
}

SUDO=""
need_sudo() {
    if [[ "$(id -u)" == 0 ]]; then SUDO=""; return 0; fi
    if command -v sudo >/dev/null 2>&1; then SUDO="sudo"; return 0; fi
    warn "Root privileges are needed to install packages, and sudo was not found."
    return 1
}

as_root() {
    need_sudo || return 1
    if [[ -n "${SUDO}" ]]; then run "${SUDO}" "$@"; else run "$@"; fi
}

# ---------------------------------------------------------------- packages
install_base_packages() {
    local pkgs=()
    case "${DISTRO}" in
        arch)
            have_python || pkgs+=(python)
            if ! have_tk && ! have_gtk; then pkgs+=(tk); fi
            command -v curl >/dev/null 2>&1 || pkgs+=(curl)
            command -v tar >/dev/null 2>&1 || pkgs+=(tar)
            [[ "${#pkgs[@]}" == 0 ]] && return 0
            as_root pacman -S --needed --noconfirm "${pkgs[@]}"
            ;;
        debian)
            have_python || pkgs+=(python3)
            if ! have_tk && ! have_gtk; then pkgs+=(python3-tk); fi
            command -v curl >/dev/null 2>&1 || pkgs+=(curl)
            command -v tar >/dev/null 2>&1 || pkgs+=(tar)
            [[ "${#pkgs[@]}" == 0 ]] && return 0
            as_root apt-get update
            as_root apt-get install -y "${pkgs[@]}"
            ;;
        fedora)
            have_python || pkgs+=(python3)
            if ! have_tk && ! have_gtk; then pkgs+=(python3-tkinter); fi
            command -v curl >/dev/null 2>&1 || pkgs+=(curl)
            command -v tar >/dev/null 2>&1 || pkgs+=(tar)
            [[ "${#pkgs[@]}" == 0 ]] && return 0
            as_root dnf install -y "${pkgs[@]}"
            ;;
        steamos)
            if ! have_python; then warn "python3 is missing on SteamOS; it ships with the system image."; fi
            if ! have_tk && ! have_gtk; then warn "No Tk/GTK 3 toolkit found; the command-line launcher still works."; fi
            ;;
        *)
            warn "Unknown distribution. Install python3 (with Tk or GTK 3), curl and tar with your package manager."
            ;;
    esac
}

# ---------------------------------------------------------------- umu-launcher
fetch_json() {
    curl -fsSL -H 'Accept: application/vnd.github+json' "$1"
}

json_asset_urls() {
    # json_asset_urls <regex>  reads JSON on stdin, prints matching browser_download_url values
    python3 -c '
import json, re, sys
pat = re.compile(sys.argv[1])
data = json.load(sys.stdin)
rels = data if isinstance(data, list) else [data]
for rel in rels:
    if rel.get("draft"):
        continue
    for a in rel.get("assets", []):
        if pat.search(a.get("name", "")):
            print(a["browser_download_url"])
' "$1"
}

TMP_DIR=""
cleanup() { [[ -n "${TMP_DIR}" && -d "${TMP_DIR}" ]] && rm -rf -- "${TMP_DIR}"; return 0; }
trap cleanup EXIT

install_umu_zipapp() {
    local url
    url="$(fetch_json "${UMU_API}" | json_asset_urls 'zipapp\.tar$' | head -n 1 || true)"
    [[ -n "${url}" ]] || { warn "Could not find the umu-launcher zipapp release."; return 1; }
    say "Installing umu-launcher (zipapp) into ${USER_BIN} from ${url}"
    run mkdir -p -- "${USER_BIN}" "${HOME}/.local/lib/umu-launcher"
    if [[ "${MODE}" == "dry-run" ]]; then
        run curl -fL -o "${HOME}/.local/lib/umu-launcher/umu-zipapp.tar" "${url}"
        run tar -xf "${HOME}/.local/lib/umu-launcher/umu-zipapp.tar" -C "${HOME}/.local/lib/umu-launcher"
        run ln -sf "${HOME}/.local/lib/umu-launcher/umu/umu-run" "${USER_BIN}/umu-run"
        return 0
    fi
    [[ -n "${TMP_DIR}" ]] || TMP_DIR="$(mktemp -d)"
    curl -fL --retry 3 -o "${TMP_DIR}/umu-zipapp.tar" "${url}"
    tar -xf "${TMP_DIR}/umu-zipapp.tar" -C "${HOME}/.local/lib/umu-launcher"
    chmod +x "${HOME}/.local/lib/umu-launcher/umu/umu-run"
    ln -sf "${HOME}/.local/lib/umu-launcher/umu/umu-run" "${USER_BIN}/umu-run"
}

install_umu_deb() {
    local arch codename url="" pattern
    arch="$(dpkg --print-architecture 2>/dev/null || echo amd64)"
    # shellcheck disable=SC1091
    codename="$(. /etc/os-release; printf '%s' "${VERSION_CODENAME:-}${UBUNTU_CODENAME:+}")"
    local json; json="$(fetch_json "${UMU_API}")"
    for pattern in "python3-umu-launcher_.*_${arch}_ubuntu-${codename}\\.deb$" \
                   "python3-umu-launcher_.*_${arch}_debian-${codename}\\.deb$" \
                   "python3-umu-launcher_.*_${arch}_debian-13\\.deb$"; do
        [[ "${codename}" == "" && "${pattern}" != *debian-13* ]] && continue
        url="$(printf '%s' "${json}" | json_asset_urls "${pattern}" | head -n 1 || true)"
        [[ -n "${url}" ]] && break
    done
    if [[ -z "${url}" ]]; then install_umu_zipapp; return; fi
    say "Installing umu-launcher from ${url}"
    if [[ "${MODE}" == "dry-run" ]]; then
        run curl -fL -o "/tmp/$(basename "${url}")" "${url}"
        as_root apt-get install -y "/tmp/$(basename "${url}")"
        return 0
    fi
    [[ -n "${TMP_DIR}" ]] || TMP_DIR="$(mktemp -d)"
    curl -fL --retry 3 -o "${TMP_DIR}/$(basename "${url}")" "${url}"
    as_root apt-get install -y "${TMP_DIR}/$(basename "${url}")"
}

install_umu() {
    if find_umu >/dev/null; then return 0; fi
    case "${DISTRO}" in
        arch)
            if pacman -Si umu-launcher >/dev/null 2>&1; then
                as_root pacman -S --needed --noconfirm umu-launcher
            elif command -v paru >/dev/null 2>&1; then
                run paru -S --needed --noconfirm umu-launcher
            elif command -v yay >/dev/null 2>&1; then
                run yay -S --needed --noconfirm umu-launcher
            else
                say "umu-launcher is not in the pacman repos and paru/yay were not found; using the user-space zipapp."
                install_umu_zipapp
            fi
            ;;
        debian)
            if apt-cache show umu-launcher >/dev/null 2>&1; then
                as_root apt-get install -y umu-launcher
            else
                install_umu_deb
            fi
            ;;
        fedora)
            if dnf -q list --available umu-launcher >/dev/null 2>&1 || rpm -q umu-launcher >/dev/null 2>&1; then
                as_root dnf install -y umu-launcher
            else
                local ver url=""
                ver="$(. /etc/os-release; printf '%s' "${VERSION_ID:-}")"
                url="$(fetch_json "${UMU_API}" | json_asset_urls "umu-launcher-.*\\.fc${ver}\\.$(uname -m)\\.rpm$" | head -n 1 || true)"
                if [[ -n "${url}" ]]; then
                    say "Installing umu-launcher from ${url}"
                    if [[ "${MODE}" == "dry-run" ]]; then
                        run curl -fL -o "/tmp/$(basename "${url}")" "${url}"
                        as_root dnf install -y "/tmp/$(basename "${url}")"
                    else
                        [[ -n "${TMP_DIR}" ]] || TMP_DIR="$(mktemp -d)"
                        curl -fL --retry 3 -o "${TMP_DIR}/$(basename "${url}")" "${url}"
                        as_root dnf install -y "${TMP_DIR}/$(basename "${url}")"
                    fi
                else
                    install_umu_zipapp
                fi
            fi
            ;;
        steamos|*)
            install_umu_zipapp
            ;;
    esac
    if [[ "${MODE}" != "dry-run" ]] && ! find_umu >/dev/null; then
        warn "umu-launcher still not found after install."
    fi
    if [[ -d "${USER_BIN}" && ":$PATH:" != *":${USER_BIN}:"* ]]; then
        say "Note: ${USER_BIN} is not on PATH. The Soulwarden launcher looks there anyway."
    fi
}

# ---------------------------------------------------------------- GE-Proton 11
install_ge11() {
    local existing=""
    existing="$(find_ge11 || true)"
    if [[ -n "${existing}" && "${FORCE}" != 1 ]]; then
        say "GE-Proton 11 already installed: ${existing} (use --force to re-download)."
        return 0
    fi
    if ! command -v curl >/dev/null 2>&1 || ! have_python; then
        if [[ "${MODE}" == "dry-run" ]]; then
            say "  [dry-run] query ${GE_API} for the latest GE-Proton11-* tarball"
        else
            warn "curl and python3 are needed to download GE-Proton 11."
            return 1
        fi
    fi
    local arch url=""
    case "$(uname -m)" in
        x86_64|amd64) arch="x86_64" ;;
        aarch64|arm64) arch="aarch64" ;;
        *) arch="$(uname -m)" ;;
    esac
    if command -v curl >/dev/null 2>&1 && have_python; then
        url="$(fetch_json "${GE_API}" | json_asset_urls "^GE-Proton11-[0-9]+-${arch}\\.tar\\.gz$" | head -n 1 || true)"
    fi
    if [[ -z "${url}" ]]; then
        if [[ "${MODE}" == "dry-run" ]]; then
            say "  [dry-run] latest GE-Proton11 ${arch} tarball URL could not be resolved now (offline?)"
            url="https://github.com/GloriousEggroll/proton-ge-custom/releases/download/<latest-GE-Proton11>/GE-Proton11-<n>-${arch}.tar.gz"
        else
            warn "Could not find a GE-Proton 11 release for ${arch} on GitHub."
            return 1
        fi
    fi
    local dest file
    dest="$(target_compat_dir)"
    file="$(basename "${url}")"
    say "Installing ${file%.tar.gz} into ${dest}"
    run mkdir -p -- "${dest}"
    if [[ "${MODE}" == "dry-run" ]]; then
        run curl -fL -o "/tmp/${file}" "${url}"
        run curl -fL -o "/tmp/${file%.tar.gz}.sha512sum" "${url%.tar.gz}.sha512sum"
        run sha512sum -c "${file%.tar.gz}.sha512sum"
        run tar -xzf "/tmp/${file}" -C "${dest}"
        return 0
    fi
    [[ -n "${TMP_DIR}" ]] || TMP_DIR="$(mktemp -d)"
    say "Downloading ${file} (about 600 MB) ..."
    curl -fL --retry 3 -o "${TMP_DIR}/${file}" "${url}"
    if curl -fsSL -o "${TMP_DIR}/${file%.tar.gz}.sha512sum" "${url%.tar.gz}.sha512sum"; then
        (cd "${TMP_DIR}" && sha512sum -c "${file%.tar.gz}.sha512sum") || { warn "GE-Proton checksum mismatch."; return 1; }
        say "SHA-512 checksum verified."
    else
        warn "No checksum file found; continuing without verification."
    fi
    tar -xzf "${TMP_DIR}/${file}" -C "${dest}"
    say "GE-Proton extracted into ${dest}."
}

# ---------------------------------------------------------------- main
detect_distro

if [[ "${MODE}" == "check" ]]; then
    status_report
    exit $?
fi

say "Soulwarden Linux prerequisites (${MODE})"
say "  Distro: ${DISTRO_NAME} (family: ${DISTRO})"
[[ "${DISTRO}" == "steamos" ]] && say "  SteamOS: user-space only; nothing is written to the system partition."

say ""
say "Before:"
status_report || true

say ""
say "Step 1/3: base packages (python3, GUI toolkit, curl, tar)"
install_base_packages || warn "Base package step did not complete."

say ""
say "Step 2/3: umu-launcher"
install_umu || warn "umu-launcher step did not complete."

say ""
say "Step 3/3: GE-Proton 11"
install_ge11 || warn "GE-Proton 11 step did not complete."

say ""
if [[ "${MODE}" == "dry-run" ]]; then
    say "Dry run finished. Nothing was changed."
    exit 0
fi
say "After:"
if status_report; then
    say "Done. Start the launcher with ./Soulwarden-Linux-Launcher.sh"
    exit 0
fi
say "Some prerequisites are still missing; see the lines above."
exit 1
