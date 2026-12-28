#!/usr/bin/env bash
# Soulwarden Linux / CachyOS launcher (Steam-free, offline-capable).
#
# Stages the Soulwarden steam_api64.dll hook, writes a clean guest soulwarden.ini,
# checks the server (GET /v1/tls/ca.pem), optionally signs in a guest account
# (POST /v1/auth/login), and starts Bin64/NewWorld.exe through umu-launcher or
# Proton inside an isolated Wine prefix beside the game folder. Steam is not needed.
#
# The same script is the engine behind the GUI (soulwarden-launcher-gui.py).
set -euo pipefail

LAUNCHER_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd -P)"
CONFIG_DIR="${XDG_CONFIG_HOME:-${HOME}/.config}/soulwarden"
CONFIG_FILE="${SOULWARDEN_LINUX_CONFIG:-${CONFIG_DIR}/linux-launcher.conf}"
RUNTIME_DIR="${LAUNCHER_DIR}/runtime"
EXTRACT_DIR="${SOULWARDEN_RUNTIME_EXTRACT_DIR:-${RUNTIME_DIR}/extracted}"
LOG_DIR="${XDG_STATE_HOME:-${HOME}/.local/state}/soulwarden/logs"

LAN_HOST="127.0.0.1"
TAILSCALE_HOST="203.0.113.10"
DEFAULT_HTTP_PORT="32200"
DEFAULT_DTLS_PORT="32210"
HOOK_SHA256="6347A3EFC04284F2E7BE9DF5C60AA9DEE3C36B8DA54646D4F7EE0C6E898C455D"
EXPECTED_EXE_SHA256="8654F01D324636D9F74F1C793B0CC4A417C3C5FA9847D9913C358CA29E0FDC8E"
STEAM_APP_ID="1063730"
DEFAULT_LOCAL_STEAM_ID="76561198000000001"

MODE="lan"
SERVER=""
GAME_DIR=""
PROTON="auto"
DISPLAY_NAME=""
USERNAME=""
PASSWORD=""
DTLS_PORT=""
STEAM_ID=""
DRY_RUN=0
OFFLINE_DRY_RUN=0
STAGE_ONLY=0
CHECK_ONLY=0
EXTRACT_ONLY=0
LIST_RUNTIMES=0
VERIFY_EXE=0
SAVE_CONFIG=1
PASSWORD_STDIN=0
USE_GAMEMODE="${SOULWARDEN_GAMEMODE:-0}"
USE_MANGOHUD="${SOULWARDEN_MANGOHUD:-0}"
USE_GAMESCOPE="${SOULWARDEN_GAMESCOPE:-0}"
GAME_ARGS=()

log()  { printf '%s\n' "$*"; }
warn() { printf 'WARNING: %s\n' "$*" >&2; }
die()  { printf 'ERROR: %s\n' "$*" >&2; exit 1; }

usage() {
    cat <<'EOF'
Soulwarden Linux launcher (Steam-free)

Usage: play-soulwarden-linux.sh [options] [-- extra game arguments]

  --mode lan|tailscale|custom   Server preset (lan = 127.0.0.1, tailscale = 203.0.113.10; use --server for your own address)
  --server URL|HOST[:PORT]      Custom server (implies --mode custom), e.g. http://host:32200
  --game-dir PATH               New World build 22469132 folder (contains Bin64/NewWorld.exe)
  --proton auto|bundled|cachyos|PATH
                                Proton runtime (auto = bundled GE-Proton, else proton-cachyos)
  --display-name NAME           Local player name (SteamName)
  --username NAME               Guest account username (sign in with POST /v1/auth/login)
  --password PASS               Guest password (visible in the process list; prefer --password-stdin)
  --password-stdin              Read the guest password from standard input
  --steam-id ID                 Use this 17-digit SteamID64 instead of the saved/generated one
  --dtls-port PORT              DTLS port (default 32210)
  --stage-only                  Stage steam_api64.dll, ca.pem and soulwarden.ini, then exit
  --check                       Only check the server and print ONLINE/OFFLINE
  --dry-run                     Do everything except start Wine/NewWorld.exe; print launch env
  --offline-dry-run             Like --dry-run, but skip all network access
  --extract-runtime             Extract the bundled GE-Proton + umu-launcher, then exit
  --list-runtimes               List detected Proton runtimes and umu-run, then exit
  --verify-exe                  Also SHA-256 check Bin64/NewWorld.exe against build 22469132
  --gamemode | --mangohud | --gamescope
                                Wrap the launch with gamemoderun / mangohud / gamescope
  --no-save                     Do not write the settings file
  -h, --help                    Show this help

Settings persist in ${XDG_CONFIG_HOME:-$HOME/.config}/soulwarden/linux-launcher.conf
(passwords and session tokens are never saved).
EOF
}

conf_get() {
    local key="$1"
    [[ -f "${CONFIG_FILE}" ]] || return 0
    sed -n "s/^[[:space:]]*${key}[[:space:]]*=[[:space:]]*//p" "${CONFIG_FILE}" | tail -n 1 | sed 's/[[:space:]]*$//'
}

load_config() {
    local v
    v="$(conf_get MODE)";         [[ -n "$v" ]] && MODE="$v"
    v="$(conf_get SERVER)";       [[ -n "$v" ]] && SERVER="$v"
    v="$(conf_get GAME_DIR)";     [[ -n "$v" ]] && GAME_DIR="$v"
    v="$(conf_get PROTON)";       [[ -n "$v" ]] && PROTON="$v"
    v="$(conf_get DISPLAY_NAME)"; [[ -n "$v" ]] && DISPLAY_NAME="$v"
    v="$(conf_get USERNAME)";     [[ -n "$v" ]] && USERNAME="$v"
    v="$(conf_get STEAM_ID)";     [[ -n "$v" ]] && STEAM_ID="$v"
    v="$(conf_get DTLS_PORT)";    [[ -n "$v" ]] && DTLS_PORT="$v"
    return 0
}

save_config() {
    [[ "${SAVE_CONFIG}" == 1 ]] || return 0
    mkdir -p -- "$(dirname -- "${CONFIG_FILE}")"
    local tmp="${CONFIG_FILE}.tmp.$$"
    {
        echo "# Soulwarden Linux launcher settings (passwords and session tokens are never saved)"
        echo "MODE=${MODE}"
        echo "SERVER=${SERVER}"
        echo "GAME_DIR=${GAME_DIR}"
        echo "PROTON=${PROTON}"
        echo "DISPLAY_NAME=${DISPLAY_NAME}"
        echo "USERNAME=${USERNAME}"
        echo "STEAM_ID=${STEAM_ID}"
        echo "DTLS_PORT=${DTLS_PORT:-${DEFAULT_DTLS_PORT}}"
    } >"${tmp}"
    chmod 600 "${tmp}"
    mv -f -- "${tmp}" "${CONFIG_FILE}"
}

parse_args() {
    while (($#)); do
        case "$1" in
            --mode) MODE="${2:?--mode needs a value}"; shift 2 ;;
            --mode=*) MODE="${1#*=}"; shift ;;
            --server) SERVER="${2:?--server needs a value}"; MODE="custom"; shift 2 ;;
            --server=*) SERVER="${1#*=}"; MODE="custom"; shift ;;
            --game-dir) GAME_DIR="${2:?--game-dir needs a value}"; shift 2 ;;
            --game-dir=*) GAME_DIR="${1#*=}"; shift ;;
            --proton) PROTON="${2:?--proton needs a value}"; shift 2 ;;
            --proton=*) PROTON="${1#*=}"; shift ;;
            --display-name) DISPLAY_NAME="${2:?--display-name needs a value}"; shift 2 ;;
            --display-name=*) DISPLAY_NAME="${1#*=}"; shift ;;
            --username) USERNAME="${2:?--username needs a value}"; shift 2 ;;
            --username=*) USERNAME="${1#*=}"; shift ;;
            --password) PASSWORD="${2:?--password needs a value}"; shift 2 ;;
            --password=*) PASSWORD="${1#*=}"; shift ;;
            --password-stdin) PASSWORD_STDIN=1; shift ;;
            --steam-id) STEAM_ID="${2:?--steam-id needs a value}"; shift 2 ;;
            --dtls-port) DTLS_PORT="${2:?--dtls-port needs a value}"; shift 2 ;;
            --stage-only) STAGE_ONLY=1; shift ;;
            --check) CHECK_ONLY=1; shift ;;
            --dry-run) DRY_RUN=1; shift ;;
            --offline-dry-run) DRY_RUN=1; OFFLINE_DRY_RUN=1; shift ;;
            --extract-runtime) EXTRACT_ONLY=1; shift ;;
            --list-runtimes) LIST_RUNTIMES=1; shift ;;
            --verify-exe) VERIFY_EXE=1; shift ;;
            --gamemode) USE_GAMEMODE=1; shift ;;
            --mangohud) USE_MANGOHUD=1; shift ;;
            --gamescope) USE_GAMESCOPE=1; shift ;;
            --no-save) SAVE_CONFIG=0; shift ;;
            -h|--help) usage; exit 0 ;;
            --) shift; GAME_ARGS=("$@"); break ;;
            *) die "Unknown option: $1 (see --help)" ;;
        esac
    done
    if [[ "${PASSWORD_STDIN}" == 1 ]]; then
        IFS= read -r PASSWORD || true
    fi
}

SERVER_BASE=""
SERVER_HOST=""
SERVER_HTTP_PORT=""
resolve_server() {
    local raw=""
    case "${MODE}" in
        lan) raw="http://${LAN_HOST}:${DEFAULT_HTTP_PORT}" ;;
        tailscale) raw="http://${TAILSCALE_HOST}:${DEFAULT_HTTP_PORT}" ;;
        custom)
            raw="${SERVER}"
            [[ -n "${raw}" ]] || die "--mode custom needs --server URL|HOST[:PORT]"
            ;;
        *) die "--mode must be lan, tailscale or custom (got '${MODE}')" ;;
    esac
    raw="${raw%/}"
    [[ "${raw}" =~ ^https?:// ]] || raw="http://${raw}"
    local scheme="${raw%%://*}" rest="${raw#*://}"
    rest="${rest%%/*}"
    SERVER_HOST="${rest%%:*}"
    if [[ "${rest}" == *:* ]]; then SERVER_HTTP_PORT="${rest##*:}"; else
        if [[ "${scheme}" == https ]]; then SERVER_HTTP_PORT=443; else SERVER_HTTP_PORT="${DEFAULT_HTTP_PORT}"; fi
    fi
    [[ -n "${SERVER_HOST}" ]] || die "Could not parse server '${raw}'"
    [[ "${SERVER_HTTP_PORT}" =~ ^[0-9]+$ ]] || die "Invalid server port '${SERVER_HTTP_PORT}'"
    SERVER_BASE="${scheme}://${SERVER_HOST}:${SERVER_HTTP_PORT}"
    DTLS_PORT="${DTLS_PORT:-${DEFAULT_DTLS_PORT}}"
}

CA_FILE_TMP=""
SERVER_ONLINE=0
check_server() {
    if [[ "${OFFLINE_DRY_RUN}" == 1 ]]; then
        log "Server check skipped (--offline-dry-run): ${SERVER_BASE}"
        return 0
    fi
    command -v curl >/dev/null 2>&1 || die "curl is required"
    CA_FILE_TMP="$(mktemp)"
    local code
    code="$(curl -s -m 6 -o "${CA_FILE_TMP}" -w '%{http_code}' "${SERVER_BASE}/v1/tls/ca.pem" || true)"
    if [[ "${code}" == 200 ]] && grep -q -- "-----BEGIN CERTIFICATE-----" "${CA_FILE_TMP}"; then
        SERVER_ONLINE=1
        log "Server ONLINE at ${SERVER_BASE} (TLS CA certificate received)."
    else
        SERVER_ONLINE=0
        log "Server OFFLINE at ${SERVER_BASE}/v1/tls/ca.pem (HTTP ${code:-none})."
    fi
}

SESSION_TOKEN=""
SESSION_STEAM_ID=""
SESSION_DISPLAY_NAME=""
guest_login() {
    [[ -n "${USERNAME}" && -n "${PASSWORD}" ]] || return 0
    if [[ "${OFFLINE_DRY_RUN}" == 1 ]]; then log "Guest sign-in skipped (--offline-dry-run)."; return 0; fi
    [[ "${SERVER_ONLINE}" == 1 ]] || die "Cannot sign in: server ${SERVER_BASE} is offline."
    command -v python3 >/dev/null 2>&1 || die "python3 is required for guest sign-in"
    local body resp code json
    # Credentials travel on stdin only: never on argv, never written to disk.
    body="$(printf '%s\n%s\n' "${USERNAME}" "${PASSWORD}" | python3 -c '
import json, sys
u = sys.stdin.readline().rstrip("\n").strip()
p = sys.stdin.readline().rstrip("\n")
sys.stdout.write(json.dumps({"username": u, "password": p}))
')"
    resp="$(printf '%s' "${body}" | curl -s -m 10 -w '\n%{http_code}' -H 'Content-Type: application/json' \
        --data-binary @- "${SERVER_BASE}/v1/auth/login" || true)"
    body=""
    PASSWORD=""
    code="${resp##*$'\n'}"
    json="${resp%$'\n'*}"
    if [[ "${code}" != 200 ]]; then
        local msg
        msg="$(printf '%s' "${json}" | python3 -c 'import json,sys
try:
    d=json.load(sys.stdin); print(d.get("error") or d.get("message") or "")
except Exception: print("")' 2>/dev/null || true)"
        case "${code}" in
            401) msg="${msg:-Invalid username or password.}" ;;
            403) msg="${msg:-This guest account is disabled.}" ;;
            *)   msg="${msg:-Sign-in failed (HTTP ${code}).}" ;;
        esac
        die "Guest sign-in failed: ${msg}"
    fi
    local parsed
    parsed="$(printf '%s' "${json}" | python3 -c '
import json, sys
d = json.load(sys.stdin)
print(d.get("sessionToken") or "")
print(d.get("steamId") or "")
print((d.get("displayName") or d.get("username") or "").replace("\n", " "))
')"
    SESSION_TOKEN="$(sed -n 1p <<<"${parsed}")"
    SESSION_STEAM_ID="$(sed -n 2p <<<"${parsed}")"
    SESSION_DISPLAY_NAME="$(sed -n 3p <<<"${parsed}")"
    [[ -n "${SESSION_TOKEN}" && -n "${SESSION_STEAM_ID}" ]] || die "Server returned an incomplete login response."
    log "Signed in as ${USERNAME} (server SteamID64 ...${SESSION_STEAM_ID: -4})."
}

is_guest_steam_id() {
    [[ "$1" =~ ^[0-9]{17}$ ]] || return 1
    [[ "$1" != "${DEFAULT_LOCAL_STEAM_ID}" ]] || return 1
    python3 -c 'import sys; i=int(sys.argv[1]); sys.exit(0 if (i >> 32) == 0x01100001 and (i & 0xFFFFFFFF) >= 2 else 1)' "$1"
}

generate_guest_steam_id() {
    python3 -c '
import secrets
base = 0x0110000100000000
while True:
    a = secrets.randbits(32)
    if 2 <= a <= 0xFFFFFFFE and a != 39734273:
        print(base | a); break
'
}

ini_get() {
    local file="$1" key="$2"
    [[ -f "${file}" ]] || return 0
    sed -n "s/^[[:space:]]*${key}[[:space:]]*=[[:space:]]*//p" "${file}" | tail -n 1 | tr -d '\r' | sed 's/[[:space:]]*$//'
}

resolve_identity() {
    if [[ -n "${SESSION_STEAM_ID}" ]]; then
        STEAM_ID="${SESSION_STEAM_ID}"
        if [[ -n "${SESSION_DISPLAY_NAME}" ]]; then
            DISPLAY_NAME="${SESSION_DISPLAY_NAME}"
        fi
        return 0
    fi
    if [[ -n "${STEAM_ID}" ]] && is_guest_steam_id "${STEAM_ID}"; then return 0; fi
    local c
    for c in "$(ini_get "${LAUNCHER_DIR}/soulwarden.ini" SteamId)" \
             "$(ini_get "${GAME_DIR}/Bin64/soulwarden.ini" SteamId)" \
             "$(ini_get "${GAME_DIR}/soulwarden.ini" SteamId)"; do
        if [[ -n "${c}" ]] && is_guest_steam_id "${c}"; then STEAM_ID="${c}"; return 0; fi
    done
    STEAM_ID="$(generate_guest_steam_id)"
    log "Generated a persistent local SteamID64 (...${STEAM_ID: -4})."
}

clean_name() {
    local n="${1//$'\r'/}"; n="${n//$'\n'/}"
    n="$(sed 's/^[[:space:]]*//; s/[[:space:]]*$//' <<<"${n}")"
    printf '%s' "${n:-Adventurer}"
}

resolve_game_dir() {
    if [[ -z "${GAME_DIR}" ]]; then
        local c
        for c in "${LAUNCHER_DIR}/../client" "${LAUNCHER_DIR}/client" "${LAUNCHER_DIR}"; do
            if [[ -f "${c}/Bin64/NewWorld.exe" ]]; then GAME_DIR="${c}"; break; fi
        done
    fi
    [[ -n "${GAME_DIR}" ]] || die "Game folder not found. Use --game-dir PATH (the folder containing Bin64/NewWorld.exe)."
    GAME_DIR="$(cd -- "${GAME_DIR}" 2>/dev/null && pwd -P)" || die "Game folder does not exist: ${GAME_DIR}"
    [[ -f "${GAME_DIR}/Bin64/NewWorld.exe" ]] || die "Bin64/NewWorld.exe not found in ${GAME_DIR}"
    log "Game folder: ${GAME_DIR}"
    if [[ "${VERIFY_EXE}" == 1 ]]; then
        local h
        h="$(sha_upper "${GAME_DIR}/Bin64/NewWorld.exe")"
        if [[ "${h}" == "${EXPECTED_EXE_SHA256}" ]]; then
            log "Bin64/NewWorld.exe matches build 22469132."
        else
            warn "Bin64/NewWorld.exe SHA-256 ${h} does not match build 22469132 (${EXPECTED_EXE_SHA256})."
        fi
    fi
}

sha_upper() { sha256sum "$1" | cut -d' ' -f1 | tr 'a-f' 'A-F'; }

stage_hook() {
    local bin64="${GAME_DIR}/Bin64"
    local target="${bin64}/steam_api64.dll"
    local backup="${bin64}/steam_api64.dll.orig"
    local source=""
    local c
    for c in "${LAUNCHER_DIR}/steam_api64.dll" "${LAUNCHER_DIR}/../steam_api64.dll"; do
        if [[ -f "${c}" ]]; then source="${c}"; break; fi
    done
    if [[ -n "${source}" ]] && [[ "$(sha_upper "${source}")" != "${HOOK_SHA256}" ]]; then
        warn "Local hook ${source} does not match the expected SHA-256; ignoring it."
        source=""
    fi
    if [[ -z "${source}" && "${SERVER_ONLINE}" == 1 ]]; then
        local dl="${bin64}/.steam_api64.dll.download"
        log "Fetching steam_api64.dll from ${SERVER_BASE}/v1/client/files/steam_api64.dll ..."
        if curl -sf -m 60 -o "${dl}" "${SERVER_BASE}/v1/client/files/steam_api64.dll" && [[ "$(sha_upper "${dl}")" == "${HOOK_SHA256}" ]]; then
            source="${dl}"
        else
            rm -f -- "${dl}"
            warn "Downloaded steam_api64.dll failed SHA-256 verification."
        fi
    fi
    if [[ -f "${target}" ]] && [[ "$(sha_upper "${target}")" == "${HOOK_SHA256}" ]]; then
        log "Soulwarden steam_api64.dll hook already staged in Bin64."
        [[ "${source}" == *.download ]] && rm -f -- "${source}"
        return 0
    fi
    [[ -n "${source}" ]] || die "Soulwarden steam_api64.dll hook not found beside the launcher and could not be downloaded."
    if [[ -f "${target}" && ! -f "${backup}" ]]; then
        log "Backing up original Bin64/steam_api64.dll -> steam_api64.dll.orig"
        cp -p -- "${target}" "${backup}"
    fi
    cp -f -- "${source}" "${target}"
    [[ "${source}" == *.download ]] && rm -f -- "${source}"
    [[ "$(sha_upper "${target}")" == "${HOOK_SHA256}" ]] || die "Staged steam_api64.dll failed SHA-256 verification."
    log "Staged Soulwarden steam_api64.dll hook into Bin64 (SHA-256 verified)."
}

stage_ca() {
    local dest="${GAME_DIR}/Bin64/soulwarden-ca.pem"
    if [[ "${SERVER_ONLINE}" == 1 && -n "${CA_FILE_TMP}" ]]; then
        cp -f -- "${CA_FILE_TMP}" "${dest}"
        log "Saved server TLS CA certificate to Bin64/soulwarden-ca.pem (reference copy; the hook fetches /v1/tls/ca.pem itself at startup)."
    elif [[ -f "${dest}" ]]; then
        log "Server not checked or offline; keeping existing Bin64/soulwarden-ca.pem."
    else
        log "Server not checked or offline; no ca.pem saved."
    fi
}

write_ini() {
    local file="$1"
    local name; name="$(clean_name "${DISPLAY_NAME}")"
    python3 - "${file}" "${SERVER_HOST}" "${SERVER_HTTP_PORT}" "${DTLS_PORT}" "${STEAM_ID}" "${name}" <<'PY'
import os, sys
path, host, http, dtls, steam_id, name = sys.argv[1:7]
privileged = {"admintoken", "enableadminoverlay"}
wanted = [("BackendHost", host), ("HttpPort", http), ("DtlsPort", dtls),
          ("SteamId", steam_id), ("SteamName", name)]
lines = []
if os.path.exists(path):
    with open(path, "r", encoding="utf-8-sig", errors="replace") as f:
        lines = f.read().splitlines()
if not lines:
    lines = ["[Soulwarden]"]
out, seen, in_section, section_seen = [], set(), False, False

def flush_missing():
    for k, v in wanted:
        if k not in seen:
            out.append(f"{k}={v}")
            seen.add(k)

for line in lines:
    s = line.strip()
    if s.startswith("[") and s.endswith("]"):
        if in_section:
            flush_missing()
        in_section = s[1:-1].strip().lower() == "soulwarden"
        section_seen = section_seen or in_section
        out.append(line)
        continue
    if in_section and "=" in s and not s.startswith((";", "#")):
        key = s.split("=", 1)[0].strip()
        if key.lower() in privileged:
            continue
        match = next((kv for kv in wanted if kv[0].lower() == key.lower()), None)
        if match:
            if match[0] in seen:
                continue
            out.append(f"{match[0]}={match[1]}")
            seen.add(match[0])
            continue
    out.append(line)
if in_section:
    flush_missing()
elif not section_seen:
    out.append("[Soulwarden]")
    flush_missing()
else:
    out.append("[Soulwarden]")
    flush_missing()
tmp = path + ".tmp"
with open(tmp, "w", encoding="utf-8", newline="\r\n") as f:
    f.write("\n".join(out) + "\n")
os.replace(tmp, path)
PY
}

strip_privileged_ini() {
    local file="$1"
    [[ -f "${file}" ]] || return 0
    python3 - "${file}" <<'PY'
import sys
p = sys.argv[1]
priv = {"admintoken", "enableadminoverlay"}
with open(p, "r", encoding="utf-8-sig", errors="replace") as f:
    lines = f.read().splitlines()
kept = [l for l in lines if not ("=" in l and l.strip().split("=", 1)[0].strip().lower() in priv)]
if kept != lines:
    with open(p, "w", encoding="utf-8", newline="\r\n") as f:
        f.write("\n".join(kept) + "\n")
PY
}

stage_ini() {
    write_ini "${LAUNCHER_DIR}/soulwarden.ini"
    local bin_ini="${GAME_DIR}/Bin64/soulwarden.ini"
    write_ini "${bin_ini}"
    strip_privileged_ini "${GAME_DIR}/soulwarden.ini"
    log "Wrote guest soulwarden.ini: ${bin_ini}"
}

find_bundled_archive() {
    ls -1 "${RUNTIME_DIR}"/GE-Proton*.tar.gz 2>/dev/null | grep -v aarch64 | sort -V | tail -n 1 || true
}
find_umu_archive() {
    ls -1 "${RUNTIME_DIR}"/umu-launcher-*.tar* 2>/dev/null | sort -V | tail -n 1 || true
}

find_extracted_proton() {
    local d
    for d in "${EXTRACT_DIR}"/GE-Proton*; do
        [[ -x "${d}/proton" ]] && { printf '%s\n' "${d}"; return 0; }
    done
    return 1
}

find_extracted_umu() {
    local f
    for f in "${EXTRACT_DIR}"/umu/umu-run "${EXTRACT_DIR}"/umu-run "${EXTRACT_DIR}"/umu/umu/umu-run; do
        [[ -f "${f}" ]] && { printf '%s\n' "${f}"; return 0; }
    done
    f="$(find "${EXTRACT_DIR}" -maxdepth 4 -name umu-run -type f 2>/dev/null | head -n 1 || true)"
    [[ -n "${f}" ]] && { printf '%s\n' "${f}"; return 0; }
    return 1
}

extract_runtime() {
    mkdir -p -- "${EXTRACT_DIR}"
    if ! find_extracted_proton >/dev/null; then
        local arc; arc="$(find_bundled_archive)"
        if [[ -n "${arc}" ]]; then
            log "Extracting bundled $(basename "${arc}") into ${EXTRACT_DIR} (first run) ..."
            tar -xzf "${arc}" -C "${EXTRACT_DIR}"
        fi
    fi
    if ! find_extracted_umu >/dev/null; then
        local uarc; uarc="$(find_umu_archive)"
        if [[ -n "${uarc}" ]]; then
            log "Extracting bundled $(basename "${uarc}") into ${EXTRACT_DIR}/umu ..."
            mkdir -p -- "${EXTRACT_DIR}/umu"
            case "${uarc}" in
                *.tar.gz|*.tgz) tar -xzf "${uarc}" -C "${EXTRACT_DIR}/umu" ;;
                *) tar -xf "${uarc}" -C "${EXTRACT_DIR}/umu" ;;
            esac
            local u; u="$(find_extracted_umu || true)"
            [[ -n "${u}" ]] && chmod +x "${u}"
        fi
    fi
    install_steam_runtime
    return 0
}

# GE-Proton 11 requires the Steam Linux Runtime 4 container (toolmanifest require_tool_appid
# 4183110). umu-launcher downloads it from repo.steampowered.com on first use, which fails when
# fully offline, so the package bundles it and installs it into umu's data folder here.
install_steam_runtime() {
    local arc dest data_home
    arc="$(ls -1 "${RUNTIME_DIR}"/SteamLinuxRuntime_4*.tar.xz 2>/dev/null | head -n 1 || true)"
    [[ -n "${arc}" ]] || return 0
    if [[ -n "${UMU_FOLDERS_PATH:-}" ]]; then data_home="${UMU_FOLDERS_PATH}"; else data_home="${XDG_DATA_HOME:-${HOME}/.local/share}"; fi
    dest="${data_home}/umu/steamrt4"
    if [[ -f "${dest}/.installed.ok" ]]; then
        return 0
    fi
    command -v xz >/dev/null 2>&1 || tar -tJf "${arc}" >/dev/null 2>&1 || { warn "xz support missing; cannot extract $(basename "${arc}"). umu will try to download the runtime."; return 0; }
    log "Installing bundled Steam Linux Runtime 4 into ${dest} (first run) ..."
    mkdir -p -- "${data_home}/umu"
    local tmp
    tmp="$(mktemp -d "${data_home}/umu/.steamrt4.XXXXXX")"
    tar -xJf "${arc}" -C "${tmp}"
    rm -rf -- "${dest}"
    mv -- "${tmp}/SteamLinuxRuntime_4" "${dest}"
    rm -rf -- "${tmp}"
    [[ -e "${dest}/umu" ]] || ln -s _v2-entry-point "${dest}/umu"
    echo ok >"${dest}/.installed.ok"
    log "Steam Linux Runtime 4 installed."
}

detect_cachyos_proton() {
    local d
    for d in /usr/share/steam/compatibilitytools.d/proton-cachyos* \
             "${HOME}/.local/share/Steam/compatibilitytools.d/proton-cachyos"* \
             "${HOME}/.steam/root/compatibilitytools.d/proton-cachyos"* \
             "${HOME}/.steam/steam/compatibilitytools.d/proton-cachyos"* \
             /opt/proton-cachyos* \
             /usr/share/proton-cachyos*; do
        [[ -x "${d}/proton" ]] && { printf '%s\n' "${d}"; return 0; }
    done
    return 1
}

list_other_protons() {
    local d
    for d in "${HOME}/.local/share/Steam/compatibilitytools.d/"* \
             /usr/share/steam/compatibilitytools.d/* \
             "${HOME}/.steam/root/compatibilitytools.d/"* \
             "${HOME}/.local/share/Steam/steamapps/common/Proton"*; do
        [[ -x "${d}/proton" ]] && printf '%s\n' "${d}"
    done | sort -u
}

PROTON_DIR=""
PROTON_LABEL=""
resolve_proton() {
    case "${PROTON}" in
        bundled)
            PROTON_DIR="$(find_extracted_proton || true)"
            if [[ -z "${PROTON_DIR}" && -n "$(find_bundled_archive)" ]]; then
                PROTON_DIR="${EXTRACT_DIR}/$(basename "$(find_bundled_archive)" .tar.gz)"
                PROTON_LABEL="bundled $(basename "${PROTON_DIR}") (extracted on first launch)"
                return 0
            fi
            [[ -n "${PROTON_DIR}" ]] || die "Bundled GE-Proton is not extracted and no GE-Proton*.tar.gz was found in ${RUNTIME_DIR}."
            PROTON_LABEL="bundled $(basename "${PROTON_DIR}")"
            ;;
        cachyos)
            PROTON_DIR="$(detect_cachyos_proton || true)"
            [[ -n "${PROTON_DIR}" ]] || die "System proton-cachyos was not found."
            PROTON_LABEL="system $(basename "${PROTON_DIR}")"
            ;;
        auto|"")
            PROTON_DIR="$(find_extracted_proton || true)"
            if [[ -n "${PROTON_DIR}" ]]; then
                PROTON_LABEL="bundled $(basename "${PROTON_DIR}")"
            elif [[ -n "$(find_bundled_archive)" ]]; then
                PROTON_DIR="${EXTRACT_DIR}/$(basename "$(find_bundled_archive)" .tar.gz)"
                PROTON_LABEL="bundled $(basename "${PROTON_DIR}") (extracted on first launch)"
            else
                PROTON_DIR="$(detect_cachyos_proton || true)"
                if [[ -z "${PROTON_DIR}" ]]; then
                    PROTON_DIR="$(list_other_protons | head -n 1 || true)"
                fi
                [[ -n "${PROTON_DIR}" ]] || die "No Proton runtime found (bundled GE-Proton or system proton-cachyos)."
                PROTON_LABEL="system $(basename "${PROTON_DIR}")"
            fi
            ;;
        *)
            PROTON_DIR="${PROTON}"
            [[ -x "${PROTON_DIR}/proton" ]] || die "No 'proton' executable in ${PROTON_DIR}"
            PROTON_DIR="$(cd -- "${PROTON_DIR}" && pwd -P)"
            PROTON_LABEL="custom $(basename "${PROTON_DIR}")"
            ;;
    esac
}

UMU_RUN=""
UMU_LABEL=""
resolve_umu() {
    local u
    u="$(find_extracted_umu || true)"
    if [[ -n "${u}" ]]; then UMU_RUN="${u}"; UMU_LABEL="bundled umu-run"; return 0; fi
    if [[ -n "$(find_umu_archive)" ]]; then
        UMU_RUN=""
        UMU_LABEL="bundled $(basename "$(find_umu_archive)") (extracted on first launch)"
        return 0
    fi
    if command -v umu-run >/dev/null 2>&1; then UMU_RUN="$(command -v umu-run)"; UMU_LABEL="system umu-run"; return 0; fi
    # User-space install (SteamOS, or distros without a umu-launcher package).
    if [[ -x "${HOME}/.local/bin/umu-run" ]]; then UMU_RUN="${HOME}/.local/bin/umu-run"; UMU_LABEL="user umu-run (~/.local/bin)"; return 0; fi
    UMU_RUN=""; UMU_LABEL="none (Proton direct fallback)"
}

print_runtimes() {
    local p
    echo "Bundled archive: $(find_bundled_archive)"
    p="$(find_extracted_proton || true)"; echo "Bundled extracted: ${p:-none}"
    p="$(detect_cachyos_proton || true)"; echo "System proton-cachyos: ${p:-none}"
    echo "Other Protons:"
    list_other_protons | sed 's/^/  /' || true
    p="$(find_extracted_umu || true)"; echo "Bundled umu-run: ${p:-none}"
    echo "Bundled umu archive: $(find_umu_archive)"
    echo "System umu-run: $(command -v umu-run || echo none)"
    echo "User umu-run (~/.local/bin): $([[ -x "${HOME}/.local/bin/umu-run" ]] && echo "${HOME}/.local/bin/umu-run" || echo none)"
}

WINEPREFIX_DIR=""
resolve_prefix() {
    WINEPREFIX_DIR="${SOULWARDEN_WINEPREFIX:-${GAME_DIR}/.soulwarden-wineprefix}"
}

LAUNCH_CMD=()
build_launch_cmd() {
    LAUNCH_CMD=()
    if [[ "${USE_GAMESCOPE}" == 1 ]]; then LAUNCH_CMD+=(gamescope --); fi
    if [[ "${USE_GAMEMODE}" == 1 ]]; then LAUNCH_CMD+=(gamemoderun); fi
    if [[ "${USE_MANGOHUD}" == 1 ]]; then LAUNCH_CMD+=(mangohud); fi
    if [[ -n "${UMU_RUN}" ]]; then
        if [[ -x "${UMU_RUN}" ]]; then LAUNCH_CMD+=("${UMU_RUN}"); else LAUNCH_CMD+=(python3 "${UMU_RUN}"); fi
    elif [[ "${UMU_LABEL}" == bundled* ]]; then
        LAUNCH_CMD+=("${EXTRACT_DIR}/umu/umu/umu-run")
    else
        LAUNCH_CMD+=("${PROTON_DIR}/proton" run)
    fi
    LAUNCH_CMD+=("${GAME_DIR}/Bin64/NewWorld.exe")
    if ((${#GAME_ARGS[@]})); then LAUNCH_CMD+=("${GAME_ARGS[@]}"); fi
}

print_launch_plan() {
    echo "---- Launch plan ----"
    echo "Server:            ${SERVER_BASE} (${MODE}), DTLS UDP ${DTLS_PORT}"
    echo "Game folder:       ${GAME_DIR}"
    echo "Player:            $(clean_name "${DISPLAY_NAME}")  SteamID64 ...${STEAM_ID: -4}${SESSION_TOKEN:+  (guest session)}"
    echo "Proton:            ${PROTON_LABEL} -> ${PROTON_DIR}"
    echo "Runner:            ${UMU_LABEL}${UMU_RUN:+ -> ${UMU_RUN}}"
    echo "WINEPREFIX:        ${WINEPREFIX_DIR}"
    echo "PROTONPATH:        ${PROTON_DIR}"
    echo "STEAM_COMPAT_DATA_PATH: ${WINEPREFIX_DIR}"
    echo "WINEDLLOVERRIDES:  steam_api64=n,b"
    echo "GAMEID:            umu-0 (offline-safe, no umu-database lookup)"
    echo "SteamAppId:        ${STEAM_APP_ID}"
    echo "SOULWARDEN_BACKEND_HOST: ${SERVER_HOST}"
    echo "SOULWARDEN_HTTP_PORT:    ${SERVER_HTTP_PORT}"
    echo "SOULWARDEN_DTLS_PORT:    ${DTLS_PORT}"
    echo "SOULWARDEN_STEAM_ID:     ${STEAM_ID}"
    echo "SOULWARDEN_STEAM_NAME:   $(clean_name "${DISPLAY_NAME}")"
    echo "SOULWARDEN_SESSION_TOKEN: $([[ -n "${SESSION_TOKEN}" ]] && echo '<set>' || echo '<unset>')"
    printf 'Command:           '
    printf '%q ' "${LAUNCH_CMD[@]}"
    echo
}

launch_game() {
    mkdir -p -- "${WINEPREFIX_DIR}" "${WINEPREFIX_DIR}/steam-client" "${LOG_DIR}"
    export PROTONPATH="${PROTON_DIR}"
    export WINEPREFIX="${WINEPREFIX_DIR}"
    export STEAM_COMPAT_DATA_PATH="${WINEPREFIX_DIR}"
    export STEAM_COMPAT_CLIENT_INSTALL_PATH="${WINEPREFIX_DIR}/steam-client"
    export STEAM_COMPAT_INSTALL_PATH="${GAME_DIR}"
    export STEAM_COMPAT_APP_ID="${STEAM_APP_ID}"
    export GAMEID="umu-0"
    export STORE="none"
    export UMU_RUNTIME_UPDATE="${UMU_RUNTIME_UPDATE:-0}"
    export SteamAppId="${STEAM_APP_ID}"
    export SteamGameId="${STEAM_APP_ID}"
    export WINEDLLOVERRIDES="steam_api64=n,b"
    export PROTON_LOG_DIR="${LOG_DIR}"
    export SOULWARDEN_BACKEND_HOST="${SERVER_HOST}"
    export SOULWARDEN_HTTP_PORT="${SERVER_HTTP_PORT}"
    export SOULWARDEN_DTLS_PORT="${DTLS_PORT}"
    export SOULWARDEN_STEAM_ID="${STEAM_ID}"
    export SOULWARDEN_STEAM_NAME="$(clean_name "${DISPLAY_NAME}")"
    export SOULWARDEN_TOOL_WINDOW="0"
    unset SOULWARDEN_ADMIN_TOKEN || true
    if [[ -n "${SESSION_TOKEN}" ]]; then
        export SOULWARDEN_SESSION_TOKEN="${SESSION_TOKEN}"
    else
        unset SOULWARDEN_SESSION_TOKEN || true
    fi
    cd -- "${GAME_DIR}/Bin64"
    log "Launching NewWorld.exe as $(clean_name "${DISPLAY_NAME}") -> ${SERVER_HOST}:${SERVER_HTTP_PORT} / UDP ${DTLS_PORT}"
    log "Log folder: ${LOG_DIR}"
    exec "${LAUNCH_CMD[@]}"
}

# Automatic guest client updates: compare the Linux launcher files and Bin64/steam_api64.dll
# with the server manifest (/v1/client/manifest.json -> linuxFiles) and replace mismatches.
# Never fatal: an unreachable server or a failed download just leaves the local files as they are.
sync_client_updates() {
    [[ "${SERVER_ONLINE}" == 1 ]] || return 0
    [[ "${SOULWARDEN_SKIP_AUTO_UPDATE:-0}" == 1 ]] && return 0
    command -v python3 >/dev/null 2>&1 || return 0
    [[ -f "${LAUNCHER_DIR}/soulwarden-launcher-gui.py" ]] || return 0
    local game="${GAME_DIR:-}"
    if [[ -z "${game}" ]]; then game="$(conf_get GAME_DIR)"; fi
    local -a upd=(python3 "${LAUNCHER_DIR}/soulwarden-launcher-gui.py" --sync-updates --server-base "${SERVER_BASE}")
    if [[ -n "${game}" && -d "${game}/Bin64" ]]; then upd+=(--game-dir "${game}"); fi
    "${upd[@]}" 2>&1 | while IFS= read -r line; do
        [[ "${line}" == "GUI_UPDATED=1" ]] || log "Update check: ${line}"
    done || true
    return 0
}

cleanup() { [[ -n "${CA_FILE_TMP}" ]] && rm -f -- "${CA_FILE_TMP}"; return 0; }
trap cleanup EXIT

main() {
    load_config
    parse_args "$@"

    if [[ "${LIST_RUNTIMES}" == 1 ]]; then print_runtimes; exit 0; fi
    if [[ "${EXTRACT_ONLY}" == 1 ]]; then
        extract_runtime
        print_runtimes
        exit 0
    fi

    resolve_server
    log "=== Soulwarden Linux Launcher (Steam-free) ==="
    log "Connection mode: ${MODE} -> ${SERVER_BASE}"

    if [[ "${CHECK_ONLY}" == 1 ]]; then
        check_server
        [[ "${SERVER_ONLINE}" == 1 ]] && exit 0 || exit 2
    fi

    check_server
    if [[ "${SERVER_ONLINE}" != 1 && "${DRY_RUN}" != 1 && "${STAGE_ONLY}" != 1 ]]; then
        die "Could not reach the Soulwarden server at ${SERVER_BASE}. Check LAN/Tailscale and try again."
    fi

    sync_client_updates
    guest_login
    if [[ -n "${USERNAME}" && -n "${SESSION_TOKEN}" ]]; then
        sync_client_updates
    fi
    resolve_game_dir
    resolve_identity
    DISPLAY_NAME="$(clean_name "${DISPLAY_NAME}")"

    stage_hook
    stage_ca
    stage_ini
    resolve_prefix

    if [[ "${DRY_RUN}" != 1 && "${STAGE_ONLY}" != 1 ]]; then
        extract_runtime
    fi
    resolve_proton
    resolve_umu
    if [[ "${DRY_RUN}" != 1 && "${STAGE_ONLY}" != 1 && -z "${UMU_RUN}" && "${UMU_LABEL}" == bundled* ]]; then
        # extraction already ran; if still missing, fall back
        resolve_umu
    fi

    save_config
    build_launch_cmd
    print_launch_plan

    if [[ "${STAGE_ONLY}" == 1 ]]; then log "Staging complete (--stage-only)."; exit 0; fi
    if [[ "${DRY_RUN}" == 1 ]]; then log "Dry run complete; NewWorld.exe was not started."; exit 0; fi
    launch_game
}

main "$@"
