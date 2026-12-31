#!/usr/bin/env python3
"""Soulwarden Linux launcher GUI (Steam-free).

Dark, gold-accented desktop launcher for CachyOS / Linux. All staging, INI,
runtime and launch logic is delegated to play-soulwarden-linux.sh so the GUI
and CLI behave identically.

Toolkit: Tkinter when available (python-tk), otherwise GTK 3 via PyGObject.

Bug reports: press F12 while the game is running (the hotkey can be changed in
the Bug Report card), or use the Report a bug button. You can also bind
    python3 /path/to/soulwarden-launcher-gui.py --bug-report
to a desktop shortcut key. It opens the form in the running launcher, or a
standalone form when no launcher is running.
"""
from __future__ import annotations

import os
import queue
import shlex
import shutil
import subprocess
import sys
import threading
from pathlib import Path

HERE = Path(__file__).resolve().parent
ENGINE = HERE / "play-soulwarden-linux.sh"
PREREQS = HERE / "install-linux-prereqs.sh"
CONFIG_FILE = Path(os.environ.get("SOULWARDEN_LINUX_CONFIG") or
                   Path(os.environ.get("XDG_CONFIG_HOME", Path.home() / ".config")) / "soulwarden" / "linux-launcher.conf")
LOG_DIR = Path(os.environ.get("XDG_STATE_HOME", Path.home() / ".local" / "state")) / "soulwarden" / "logs"

APP_TITLE = "Soulwarden Community Edition"
HERO_CANDIDATES = ("hero-aeternum.png", "hero-aeternum.jpg")


def hero_image_path() -> Path | None:
    """Aeternum background bundled beside this script, if present."""
    for name in HERO_CANDIDATES:
        candidate = HERE / name
        if candidate.is_file():
            return candidate
    return None


def _cover_box(src_w: int, src_h: int, dst_w: int, dst_h: int) -> tuple[float, float, float, float]:
    """Source crop rectangle that fills dst while keeping aspect ratio (centered)."""
    scale = max(dst_w / src_w, dst_h / src_h)
    crop_w = dst_w / scale
    crop_h = dst_h / scale
    left = (src_w - crop_w) / 2.0
    top = (src_h - crop_h) / 2.0
    return left, top, crop_w, crop_h


def render_hero_rgb(width: int, height: int):
    """Return (width, height, RGB bytes) of the scrimmed background, or None.

    Uses Pillow when installed (smooth scaling, JPEG support). Without Pillow the
    caller falls back to Tk's built-in PNG loader or a plain dark background.
    """
    path = hero_image_path()
    if path is None or width < 2 or height < 2:
        return None
    try:
        from PIL import Image
    except Exception:  # noqa: BLE001
        return None
    try:
        img = Image.open(path).convert("RGB")
        left, top, crop_w, crop_h = _cover_box(img.width, img.height, width, height)
        img = img.resize((width, height), Image.LANCZOS, box=(left, top, left + crop_w, top + crop_h))
        scrim = Image.new("RGB", (width, height), (10, 13, 19))
        img = Image.blend(img, scrim, 0.30)
        # Gentle vertical darkening toward the bottom so controls stay readable.
        grad = Image.linear_gradient("L").resize((width, height))
        dark = Image.new("RGB", (width, height), (6, 8, 12))
        img = Image.composite(dark, img, grad.point(lambda v: int(v * 0.35)))
        return img.tobytes()
    except Exception:  # noqa: BLE001
        return None

BG = "#0D0F14"
CARD = "#151922"
CARD2 = "#1B2030"
BORDER = "#2A3040"
GOLD = "#D4AF37"
GOLD_HI = "#F0CC5A"
TEXT = "#E8E6DF"
MUTED = "#9AA0AE"
OK = "#4CC38A"
BAD = "#E05A5A"
WARN = "#E0B04C"

LAN = "127.0.0.1:32200"
TAILSCALE = "203.0.113.10:32200"


def read_config() -> dict:
    cfg = {}
    try:
        for line in CONFIG_FILE.read_text(encoding="utf-8").splitlines():
            line = line.strip()
            if not line or line.startswith("#") or "=" not in line:
                continue
            k, v = line.split("=", 1)
            cfg[k.strip()] = v.strip()
    except OSError:
        pass
    return cfg


def default_game_dir(cfg: dict) -> str:
    saved = cfg.get("GAME_DIR", "")
    if saved and (Path(saved) / "Bin64" / "NewWorld.exe").is_file():
        return saved
    for cand in (HERE.parent / "client", HERE / "client", HERE):
        if (cand / "Bin64" / "NewWorld.exe").is_file():
            return str(cand.resolve())
    return saved


def detect_runtimes() -> list[tuple[str, str]]:
    """Return (label, value) pairs for the Proton picker."""
    items: list[tuple[str, str]] = [("Auto (GE-Proton 11, else proton-cachyos or another installed Proton)", "auto")]
    rt = HERE / "runtime"
    archives = sorted(p for p in rt.glob("GE-Proton*.tar.gz") if "aarch64" not in p.name)
    extracted = sorted(p for p in (rt / "extracted").glob("GE-Proton*") if (p / "proton").is_file()) if (rt / "extracted").is_dir() else []
    if extracted:
        items.append((f"Bundled {extracted[-1].name}", "bundled"))
    elif archives:
        items.append((f"Bundled {archives[-1].name[:-7]} (extracts on first launch)", "bundled"))
    home = Path.home()
    seen = set()
    patterns = [
        Path("/usr/share/steam/compatibilitytools.d"),
        home / ".local/share/Steam/compatibilitytools.d",
        home / ".steam/root/compatibilitytools.d",
        home / ".steam/steam/compatibilitytools.d",
        Path("/opt"),
    ]
    cachy, other = [], []
    for base in patterns:
        if not base.is_dir():
            continue
        for d in sorted(base.iterdir()):
            if not (d / "proton").is_file() or str(d) in seen:
                continue
            if base == Path("/opt") and not d.name.startswith("proton-cachyos"):
                continue
            seen.add(str(d))
            (cachy if d.name.startswith("proton-cachyos") else other).append(d)
    for d in cachy:
        items.append((f"System {d.name}  ({d.parent})", str(d)))
    for d in other:
        items.append((f"{d.name}  ({d.parent})", str(d)))
    items.append(("Custom folder...", "custom"))
    return items


class Engine:
    def __init__(self, log):
        self.log = log

    def run(self, args: list[str], password: str | None = None, wait: bool = True):
        cmd = ["bash", str(ENGINE), *args]
        self.log("$ play-soulwarden-linux.sh " + " ".join(a if " " not in a else f'"{a}"' for a in args))
        proc = subprocess.Popen(
            cmd,
            stdin=subprocess.PIPE if password is not None else subprocess.DEVNULL,
            stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT,
            text=True,
            cwd=str(HERE),
        )
        if password is not None:
            try:
                proc.stdin.write(password + "\n")
                proc.stdin.close()
            except OSError:
                pass
        if not wait:
            threading.Thread(target=self._pump, args=(proc,), daemon=True).start()
            return proc, ""
        out, _ = proc.communicate()
        for line in (out or "").splitlines():
            self.log(line)
        return proc, out or ""

    def _pump(self, proc):
        assert proc.stdout is not None
        for line in proc.stdout:
            self.log(line.rstrip("\n"))
        proc.wait()
        self.log(f"Game process exited with status {proc.returncode}.")


# ------------------------------------------------------- automatic client updates
LINUX_UPDATE_FILES = (
    "soulwarden-launcher-gui.py",
    "play-soulwarden-linux.sh",
    "Soulwarden-Linux-Launcher.sh",
    "install-linux-prereqs.sh",
)
GUI_FILE = "soulwarden-launcher-gui.py"
_update_lock = threading.Lock()


def server_base_from(mode: str, custom: str) -> str:
    """HTTP base URL for the selected connection mode (same rules as play-soulwarden-linux.sh)."""
    mode = (mode or "lan").strip()
    if mode == "tailscale":
        raw = "http://" + TAILSCALE
    elif mode == "custom":
        raw = (custom or "").strip()
        if not raw:
            return ""
    else:
        raw = "http://" + LAN
    raw = raw.rstrip("/")
    if not raw.startswith(("http://", "https://")):
        raw = "http://" + raw
    scheme, rest = raw.split("://", 1)
    rest = rest.split("/", 1)[0]
    if ":" in rest:
        host, port = rest.rsplit(":", 1)
    else:
        host, port = rest, ("443" if scheme == "https" else "32200")
    if not host or not port.isdigit():
        return ""
    return f"{scheme}://{host}:{port}"


def configured_server_base(cfg: dict | None = None) -> str:
    cfg = read_config() if cfg is None else cfg
    return server_base_from(cfg.get("MODE", "lan"), cfg.get("SERVER", ""))


def _sha256_file(path: Path) -> str:
    import hashlib
    h = hashlib.sha256()
    try:
        with open(path, "rb") as fh:
            for chunk in iter(lambda: fh.read(1 << 20), b""):
                h.update(chunk)
    except OSError:
        return ""
    return h.hexdigest().upper()


def _linux_manifest_entries(doc: dict) -> list[dict]:
    """Entries a Linux guest may install: linuxFiles (platform linux/common), never Windows-only files.
    Older servers without linuxFiles only offer the shared steam_api64.dll from patchFiles."""
    entries: list[dict] = []
    linux = doc.get("linuxFiles")
    if isinstance(linux, list):
        for item in linux:
            if not isinstance(item, dict):
                continue
            name = str(item.get("name") or "")
            platform = str(item.get("platform") or ("common" if name == "steam_api64.dll" else "linux"))
            if platform not in ("linux", "common"):
                continue
            if name == "steam_api64.dll" or name in LINUX_UPDATE_FILES:
                entries.append(item)
        return entries
    for item in doc.get("patchFiles") or []:
        if isinstance(item, dict) and item.get("name") == "steam_api64.dll":
            entries.append(item)
    return entries


def sync_client_updates(server_base: str, game_dir: str = "", log=print, timeout: float = 6.0) -> dict:
    """Compare local Linux launcher files (and Bin64/steam_api64.dll) with /v1/client/manifest.json
    and atomically replace mismatched files after SHA-256 verification.
    Returns {"reachable": bool, "updated": [names], "gui_updated": bool, "errors": [messages]}."""
    import json
    import tempfile
    import urllib.request

    result = {"reachable": False, "updated": [], "gui_updated": False, "errors": []}
    if not server_base:
        return result
    if not _update_lock.acquire(blocking=False):
        return result
    try:
        try:
            with urllib.request.urlopen(server_base + "/v1/client/manifest.json", timeout=timeout) as resp:
                if resp.status != 200:
                    return result
                doc = json.loads(resp.read().decode("utf-8"))
        except Exception:  # noqa: BLE001 - offline or unreachable: silently skip
            return result
        if not isinstance(doc, dict):
            return result
        result["reachable"] = True
        for item in _linux_manifest_entries(doc):
            name = str(item.get("name") or "")
            expected = str(item.get("sha256") or "").strip().upper()
            url = str(item.get("url") or f"/v1/client/files/{name}")
            if len(expected) != 64:
                continue
            if name == "steam_api64.dll":
                if not game_dir or not (Path(game_dir) / "Bin64").is_dir():
                    continue
                target = Path(game_dir) / "Bin64" / "steam_api64.dll"
            elif name in LINUX_UPDATE_FILES:
                target = HERE / name
            else:
                continue  # never SoulwardenGuestLauncher.exe or anything else
            if target.is_file() and _sha256_file(target) == expected:
                continue
            if url.startswith(("http://", "https://")):
                full_url = url
            else:
                full_url = server_base + (url if url.startswith("/") else "/" + url)
            tmp_path = None
            try:
                fd, tmp_name = tempfile.mkstemp(prefix=f".{name}.", suffix=".update", dir=str(target.parent))
                tmp_path = Path(tmp_name)
                with os.fdopen(fd, "wb") as out, urllib.request.urlopen(full_url, timeout=60) as resp:
                    if resp.status != 200:
                        raise OSError(f"HTTP {resp.status}")
                    shutil.copyfileobj(resp, out, 1 << 16)
                actual = _sha256_file(tmp_path)
                if actual != expected:
                    raise ValueError("SHA-256 mismatch; download discarded")
                if name.endswith((".sh", ".py")):
                    os.chmod(tmp_path, 0o755)
                elif target.exists():
                    os.chmod(tmp_path, target.stat().st_mode & 0o777)
                if name == "steam_api64.dll" and target.is_file():
                    backup = target.with_name("steam_api64.dll.orig")
                    if not backup.exists():
                        shutil.copy2(target, backup)
                os.replace(tmp_path, target)
                tmp_path = None
                result["updated"].append(name)
                log(f"Updated {name} from the server (SHA-256 {expected[:12]}... verified).")
                if name == GUI_FILE:
                    result["gui_updated"] = True
            except Exception as ex:  # noqa: BLE001
                result["errors"].append(f"{name}: {ex}")
                log(f"Could not update {name}: {ex}")
            finally:
                if tmp_path is not None:
                    try:
                        tmp_path.unlink()
                    except OSError:
                        pass
        if result["gui_updated"]:
            log("The launcher window (soulwarden-launcher-gui.py) was updated. Restart the launcher to use the new version.")
        elif not result["updated"] and not result["errors"]:
            log("Launcher files are up to date with the server.")
        return result
    finally:
        _update_lock.release()



# ------------------------------------------------------- prerequisites
TERMINALS: tuple[tuple[str, tuple[str, ...]], ...] = (
    ("konsole", ("-e",)),
    ("kitty", ()),
    ("alacritty", ("-e",)),
    ("ghostty", ("-e",)),
    ("gnome-terminal", ("--",)),
    ("ptyxis", ("--",)),
    ("kgx", ("--",)),
    ("xfce4-terminal", ("-x",)),
    ("mate-terminal", ("--",)),
    ("lxterminal", ("-e",)),
    ("terminator", ("-x",)),
    ("tilix", ("-e",)),
    ("foot", ()),
    ("xterm", ("-e",)),
)


def find_terminal() -> tuple[str, tuple[str, ...]] | None:
    """First installed terminal emulator, preferring the one named by $TERMINAL."""
    preferred = os.environ.get("TERMINAL", "").strip()
    order = list(TERMINALS)
    if preferred:
        order.sort(key=lambda t: Path(preferred).name != t[0])
    for name, flag in order:
        path = shutil.which(name) or (preferred if preferred and Path(preferred).name == name and Path(preferred).is_file() else None)
        if path:
            return path, flag
    return None


def run_prereq_check(log) -> int:
    """Run install-linux-prereqs.sh --check (read-only) and log its status lines."""
    if not PREREQS.is_file():
        log(f"Missing {PREREQS.name}; re-extract the launcher zip.")
        return 2
    log("$ install-linux-prereqs.sh --check")
    proc = subprocess.run(["bash", str(PREREQS), "--check"], stdin=subprocess.DEVNULL,
                          stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, cwd=str(HERE))
    for line in (proc.stdout or "").splitlines():
        log(line)
    return proc.returncode


def install_prereqs(log) -> None:
    """Check prerequisites; if anything is missing, run the installer in a terminal
    (so password prompts work) or stream it into the status log when no terminal exists."""
    rc = run_prereq_check(log)
    if rc == 0:
        log("Nothing to install. If the game still fails to start, see README-CACHYOS.txt.")
        return
    if rc == 2:
        return
    term = find_terminal()
    if term:
        path, flag = term
        inner = (f"bash {shlex.quote(str(PREREQS))}; rc=$?; echo; "
                 "echo Installer finished. Press Enter to close this window.; read -r _")
        try:
            subprocess.Popen([path, *flag, "bash", "-c", inner], cwd=str(HERE), start_new_session=True)
            log(f"Opened {Path(path).name} to run install-linux-prereqs.sh. "
                "Enter your password there if asked. When it finishes, click Install Prerequisites again to re-check.")
            return
        except OSError as ex:
            log(f"Could not open {Path(path).name}: {ex}")
    log("No terminal emulator found; running install-linux-prereqs.sh here (it cannot ask for a password).")
    log("$ install-linux-prereqs.sh")
    proc = subprocess.Popen(["bash", str(PREREQS)], stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                            stderr=subprocess.STDOUT, text=True, cwd=str(HERE))
    assert proc.stdout is not None
    for line in proc.stdout:
        log(line.rstrip("\n"))
    proc.wait()
    log(f"install-linux-prereqs.sh exited with status {proc.returncode}.")
    run_prereq_check(log)


# --------------------------------------------------------------------------- Tk
# ------------------------------------------------------------- guest PvP matches
# Phase 18C: friend-safe guest PvP. The session token lives only in this process's memory:
# it is never written to disk, logged, or passed on the command line.
import json as _json
import time as _time
import urllib.error as _urlerror
import urllib.request as _urlrequest

PVP_MODES = (
    ("Arena3v3", "Arena 3v3"),
    ("OutpostRush", "Outpost Rush"),
    ("War", "War"),
    ("CaptureTheFlag", "Capture the Flag"),
)
PVP_POLL_MS = 5000
PVP_SIGNED_OUT = "Sign in to use PvP matches. Your session is kept in memory only."


def pvp_mode_label(mode: str) -> str:
    return dict(PVP_MODES).get(mode, mode)


def build_pvp_request(base: str, action: str, token: str = "", mode: str = "",
                      username: str = "", password: str = ""):
    """Build a urllib Request for login, join, leave or status. Returns None for invalid input."""
    if not base or not base.startswith(("http://", "https://")):
        return None
    base = base.rstrip("/")
    headers = {"Accept": "application/json"}
    data = None
    if action == "login":
        method, path = "POST", "/v1/auth/login"
        data = _json.dumps({"username": username.strip(), "password": password},
                           separators=(",", ":")).encode("utf-8")
        headers["Content-Type"] = "application/json"
    elif action in ("join", "leave", "status", "flag_on", "flag_off"):
        if not token:
            return None
        headers["X-Soulwarden-Session"] = token
        if action in ("flag_on", "flag_off"):
            method, path = "POST", "/v1/pvp/flag"
            data = _json.dumps({"enabled": action == "flag_on"}, separators=(",", ":")).encode("utf-8")
            headers["Content-Type"] = "application/json"
        elif action == "join":
            if mode not in dict(PVP_MODES):
                return None
            method, path = "POST", "/v1/pvp/join"
            data = _json.dumps({"mode": mode}, separators=(",", ":")).encode("utf-8")
            headers["Content-Type"] = "application/json"
        elif action == "leave":
            method, path = "POST", "/v1/pvp/leave"
            data = b""
        else:
            method, path = "GET", "/v1/pvp/status"
    else:
        return None
    return _urlrequest.Request(base + path, data=data, headers=headers, method=method)


def parse_pvp_response(code: int, body: str, detail: str = "", retry_after: str = "") -> dict:
    """Return {"ok", "code", "data", "message"}; message is friendly text for failures."""
    try:
        data = _json.loads(body) if body else {}
    except (ValueError, TypeError):
        data = None
    valid = isinstance(data, dict)
    if 200 <= code < 300:
        if not valid:
            return {"ok": False, "code": code, "data": {}, "message": "Unexpected PvP status reply."}
        return {"ok": True, "code": code, "data": data, "message": ""}
    data = data if valid else {}
    server_msg = data.get("message") or data.get("error") or ""
    if not isinstance(server_msg, str):
        server_msg = ""
    if code == 0:
        message = f"Could not reach the Soulwarden server ({detail or 'connection failed'})."
    elif code == 401:
        message = "Your sign-in has expired. Please sign in again."
    elif code == 403:
        message = "The server refused this request."
    elif code == 409:
        message = server_msg or "Log into the game world first."
    elif code == 429:
        wait = retry_after.strip() if isinstance(retry_after, str) else ""
        if not wait.isdigit() or int(wait) <= 0:
            wait = "10"
        message = f"Too many PvP requests. Wait {wait} seconds and try again."
    else:
        message = server_msg or f"PvP request failed (HTTP {code})."
    return {"ok": False, "code": code, "data": {}, "message": message}


class _PvpNoRedirect(_urlrequest.HTTPRedirectHandler):
    def redirect_request(self, req, fp, code, msg, headers, newurl):
        return None  # never forward credentials or the session header to another address


def send_pvp_request(req, timeout: float = 8.0) -> dict:
    try:
        opener = _urlrequest.build_opener(_urlrequest.ProxyHandler({}), _PvpNoRedirect())
        with opener.open(req, timeout=timeout) as resp:
            return parse_pvp_response(resp.status, resp.read().decode("utf-8", errors="replace"),
                                      retry_after=resp.headers.get("Retry-After", "") or "")
    except _urlerror.HTTPError as ex:
        try:
            body = ex.read().decode("utf-8", errors="replace")
        except Exception:  # noqa: BLE001
            body = ""
        finally:
            ex.close()
        retry = ""
        try:
            retry = ex.headers.get("Retry-After", "") or ""
        except Exception:  # noqa: BLE001
            retry = ""
        return parse_pvp_response(ex.code, body, retry_after=retry)
    except Exception as ex:  # noqa: BLE001
        if isinstance(ex, TimeoutError) or isinstance(getattr(ex, "reason", None), TimeoutError):
            return parse_pvp_response(0, "", "timed out")
        return parse_pvp_response(0, "", "connection failed")


def _pvp_int(obj, key: str) -> int:
    v = obj.get(key) if isinstance(obj, dict) else None
    return int(v) if isinstance(v, (int, float)) and not isinstance(v, bool) else 0


def format_pvp_status(data, prefix: str = "") -> str:
    if not isinstance(data, dict):
        return "Unexpected PvP status reply."
    state = data.get("state") if isinstance(data.get("state"), str) else ""
    mode = pvp_mode_label(data.get("mode") if isinstance(data.get("mode"), str) else "")
    if state == "notInWorld":
        head = "Not in the game world. Log into the game world to join a match."
    elif state == "queued":
        head = f"Queued for {mode} ({_pvp_int(data, 'queuedSeconds')} s)."
    elif state in ("inMatch", "finished"):
        head = ("Match finished: " if state == "finished" else "In match: ") + mode
        team = _pvp_int(data, "team")
        if team > 0:
            head += f" · team {team}"
        scores = data.get("scores")
        if isinstance(scores, list) and len(scores) == 2:
            vals = [str(v) if isinstance(v, (int, float)) and not isinstance(v, bool) else "0" for v in scores]
            head += f" · score {vals[0]}–{vals[1]}"
        left = _pvp_int(data, "timeLeftSeconds")
        if state != "finished" and left > 0:
            head += f" · {left // 60}:{left % 60:02d} left"
    else:
        head = "Not queued and not in a match."
    queues = data.get("queues")
    tail = ""
    if isinstance(queues, dict):
        tail = "  ·  Queued players: " + ", ".join(
            f"{label} {_pvp_int(queues, key)}" for key, label in PVP_MODES)
    flag = data.get("flag") if isinstance(data, dict) else None
    flag_text = ""
    if isinstance(flag, dict):
        on = flag.get("pvpFlag") is True
        pending = flag.get("pending") is True
        if pending:
            flag_text = "PvP flag: on, turning off." if on else "PvP flag: off, turning on."
        else:
            flag_text = "PvP flag: on." if on else "PvP flag: off."
    return (prefix + " " if prefix else "") + head + tail + (("  ·  " + flag_text) if flag_text else "")


class PvpController:
    """Shared state for the Tk and GTK PvP panels. All UI callbacks run on the main thread."""

    def __init__(self, get_server, render, is_visible, transport=None, threaded: bool = True):
        self.get_server = get_server
        self.render = render
        self.is_visible = is_visible
        self.transport = transport or send_pvp_request
        self.threaded = threaded
        self._token = ""
        self._base = ""
        self.username = ""
        self.flag_on = False
        self.status = PVP_SIGNED_OUT
        self.busy = False
        self.closed = False
        self._generation = 0
        self._backoff_until = 0.0
        self._last_request = 0.0
        self._events: queue.Queue = queue.Queue()

    def __repr__(self) -> str:
        return f"<PvpController signed_in={self.signed_in}>"

    @property
    def signed_in(self) -> bool:
        return bool(self._token)

    def _clear_session(self, message: str) -> None:
        self._token = ""
        self._base = ""
        self.username = ""
        self._generation += 1
        self.busy = False
        self.status = message

    def _check_server(self) -> bool:
        if self.signed_in and self.get_server() != self._base:
            self._clear_session("The server address changed. Please sign in again.")
            self.render()
            return False
        return True

    def _start(self, action: str, req, base: str, mode: str = "", username: str = "") -> None:
        self.busy = True
        self._last_request = _time.monotonic()
        gen = self._generation

        def work():
            try:
                res = self.transport(req)
            except Exception:  # noqa: BLE001
                res = parse_pvp_response(0, "")
            self._events.put((gen, action, base, mode, username, res))

        if self.threaded:
            threading.Thread(target=work, daemon=True).start()
        else:
            work()
        self.render()

    def _limited(self, show: bool) -> bool:
        if _time.monotonic() < self._backoff_until:
            if show:
                self.status = "Too many PvP requests. Wait 10 seconds and try again."
                self.render()
            return True
        return False

    def login(self, username: str, password: str) -> bool:
        if self.closed or self.busy:
            return False
        if not username.strip() or not password:
            self.status = "Enter both username and password."
            self.render()
            return False
        base = self.get_server()
        req = build_pvp_request(base, "login", username=username, password=password)
        if req is None:
            self.status = "Set a valid server address first."
            self.render()
            return False
        self.status = "Signing in…"
        self._start("login", req, base, username=username.strip())
        return True

    def logout(self) -> None:
        self._clear_session(PVP_SIGNED_OUT)
        self.render()

    def request(self, action: str, mode: str = "", background: bool = False) -> bool:
        if self.closed or not self._check_server():
            return False
        if not self.signed_in:
            if not background:
                self.status = PVP_SIGNED_OUT
                self.render()
            return False
        if self.busy or self._limited(show=not background):
            return False
        req = build_pvp_request(self._base, action, token=self._token, mode=mode)
        if req is None:
            self.status = "Pick a PvP mode first."
            self.render()
            return False
        if action == "join":
            self.status = f"Joining {pvp_mode_label(mode)}…"
        elif action == "leave":
            self.status = "Leaving…"
        elif action == "flag_on":
            self.status = "Turning the PvP flag on…"
        elif action == "flag_off":
            self.status = "Turning the PvP flag off…"
        self._start(action, req, self._base, mode=mode)
        return True

    def poll(self) -> bool:
        if self.closed or not self._check_server() or not self.signed_in:
            return False
        try:
            visible = bool(self.is_visible())
        except Exception:  # noqa: BLE001
            visible = False
        if not visible:
            return False
        # Avoid stacking a poll right after a manual request.
        if _time.monotonic() - self._last_request < 2.0:
            return False
        return self.request("status", background=True)

    def pump(self) -> None:
        changed = False
        refresh = False
        while True:
            try:
                gen, action, base, mode, username, res = self._events.get_nowait()
            except queue.Empty:
                break
            if self.closed or gen != self._generation:
                continue
            self.busy = False
            changed = True
            data = res.get("data") or {}
            if action == "login":
                if not res["ok"]:
                    if res["code"] == 401:
                        self.status = "Invalid username or password. Please sign in again."
                    elif res["code"] == 403:
                        self.status = "Sign-in was refused. This guest account may be disabled."
                    else:
                        self.status = res["message"]
                    continue
                token = data.get("sessionToken")
                if not isinstance(token, str) or not token:
                    self.status = "Server returned an incomplete login response."
                    continue
                if self.get_server() != base:
                    self.status = "The server address changed. Please sign in again."
                    continue
                self._token = token
                self._base = base
                name = data.get("displayName") or data.get("username") or username
                self.username = name if isinstance(name, str) else username
                self.status = "Checking PvP status…"
                refresh = True
                continue
            if not res["ok"]:
                if res["code"] == 401:
                    self._clear_session(res["message"])
                elif res["code"] == 429:
                    self._backoff_until = _time.monotonic() + 10.0
                    self.status = res["message"]
                else:
                    self.status = res["message"]
                continue
            prefix = ""
            if action == "join":
                prefix = (f"{pvp_mode_label(mode)} match started." if data.get("message") == "launched"
                          else f"Joined the {pvp_mode_label(mode)} queue.")
            elif action == "leave":
                prefix = ("Left the PvP queue or match." if data.get("leftQueue") is True or data.get("leftMatch") is True
                          else "You were not queued or in a match.")
            self.status = format_pvp_status(data, prefix)
            flag = data.get("flag") if isinstance(data, dict) else None
            self.flag_on = isinstance(flag, dict) and flag.get("pvpFlag") is True
        if changed and not self.closed:
            self.render()
        if refresh and not self.closed:
            try:
                visible = bool(self.is_visible())
            except Exception:  # noqa: BLE001
                visible = False
            if visible:
                self.request("status", background=True)
                if not self._events.empty():
                    self.pump()

    def close(self) -> None:
        self._clear_session(PVP_SIGNED_OUT)
        self.closed = True


def pvp_selftest() -> list[str]:
    """Offline checks of PvP request building, response parsing and polling. No network is used."""
    failures: list[str] = []

    def check(cond, name: str) -> None:
        print(("PASS" if cond else "FAIL") + " pvp " + name)
        if not cond:
            failures.append(name)

    def hdr(req, name: str):
        return {k.lower(): v for k, v in req.header_items()}.get(name.lower())

    base = "http://127.0.0.1:32200"
    secret = "selftest-session"
    login = build_pvp_request(base, "login", username=" friend ", password="pw")
    check(login is not None and login.get_method() == "POST" and login.full_url == base + "/v1/auth/login"
          and _json.loads(login.data) == {"username": "friend", "password": "pw"}
          and hdr(login, "X-Soulwarden-Session") is None, "login request")
    for mode, _label in PVP_MODES:
        req = build_pvp_request(base, "join", token=secret, mode=mode)
        check(req is not None and req.get_method() == "POST" and req.full_url == base + "/v1/pvp/join"
              and req.data == ('{"mode":"' + mode + '"}').encode()
              and hdr(req, "X-Soulwarden-Session") == secret, "join request " + mode)
    check(build_pvp_request(base, "join", token=secret, mode="Unknown") is None, "unknown mode rejected")
    check(build_pvp_request(base, "status") is None, "status requires a session")
    leave = build_pvp_request(base, "leave", token=secret)
    check(leave is not None and leave.get_method() == "POST" and leave.full_url == base + "/v1/pvp/leave"
          and leave.data == b"" and hdr(leave, "X-Soulwarden-Session") == secret, "leave request")
    status = build_pvp_request(base, "status", token=secret)
    check(status is not None and status.get_method() == "GET" and status.full_url == base + "/v1/pvp/status"
          and status.data is None and hdr(status, "X-Soulwarden-Session") == secret, "status request")

    check(parse_pvp_response(409, '{"error":"not_in_world"}')["message"] == "not_in_world", "409 message")
    flag_on = build_pvp_request(base, "flag_on", token=secret)
    flag_off = build_pvp_request(base, "flag_off", token=secret)
    check(flag_on is not None and flag_on.get_method() == "POST" and flag_on.full_url == base + "/v1/pvp/flag"
          and flag_on.data == b'{"enabled":true}', "flag on request")
    check(flag_off is not None and flag_off.data == b'{"enabled":false}', "flag off request")
    check(parse_pvp_response(409, '{"error":"not_in_settlement","message":"You can only change the PvP flag in a settlement."}')["message"]
          == "You can only change the PvP flag in a settlement.", "409 rule message")
    check(parse_pvp_response(429, "", retry_after="7")["message"] == "Too many PvP requests. Wait 7 seconds and try again.", "429 Retry-After")
    check("PvP flag: on." in format_pvp_status({"state": "idle", "flag": {"pvpFlag": True, "pending": False}}), "status shows flag on")
    check("PvP flag: off." in format_pvp_status({"state": "idle", "flag": {"pvpFlag": False}}), "status shows flag off")
    check(parse_pvp_response(401, "")["message"] == "Your sign-in has expired. Please sign in again.", "401 message")
    check(parse_pvp_response(429, "")["message"] == "Too many PvP requests. Wait 10 seconds and try again.", "429 message")
    check(not parse_pvp_response(200, "not json")["ok"], "invalid JSON rejected")
    outside = parse_pvp_response(200, _json.dumps({"state": "notInWorld", "queues": {
        "Arena3v3": 1, "OutpostRush": 0, "War": 2, "CaptureTheFlag": 0}}))
    check(format_pvp_status(outside["data"]) == "Not in the game world. Log into the game world to join a match."
          "  ·  Queued players: Arena 3v3 1, Outpost Rush 0, War 2, Capture the Flag 0", "not in world with queue counts")
    check(format_pvp_status({"state": "queued", "mode": "OutpostRush", "queuedSeconds": 12})
          == "Queued for Outpost Rush (12 s).", "queued status")
    check(format_pvp_status({"state": "inMatch", "mode": "Arena3v3", "team": 2, "scores": [3, 1],
                             "timeLeftSeconds": 125}) == "In match: Arena 3v3 · team 2 · score 3–1 · 2:05 left",
          "in-match status")

    sent: list = []
    reply = {"code": 200, "body": {"state": "none", "queues": {}}}

    def fake(req):
        sent.append(req)
        if req.full_url.endswith("/v1/auth/login"):
            return parse_pvp_response(200, _json.dumps({"sessionToken": secret, "username": "friend"}))
        return parse_pvp_response(reply["code"], _json.dumps(reply["body"]))

    view = {"visible": True}
    server = {"base": base}
    c = PvpController(lambda: server["base"], lambda: None, lambda: view["visible"], transport=fake, threaded=False)
    check(not c.poll() and not sent, "no polling when signed out")
    c.login("friend", "pw")
    c.pump()
    check(c.signed_in and secret not in repr(c) and secret not in c.status, "login keeps session in memory")
    check(c.status == "Not queued and not in a match.  ·  Queued players: Arena 3v3 0, Outpost Rush 0, War 0, Capture the Flag 0",
          "status after login")
    view["visible"] = False
    n = len(sent)
    c._last_request = 0.0
    check(not c.poll() and len(sent) == n, "no polling when window hidden")
    view["visible"] = True
    check(c.poll() and len(sent) == n + 1, "polling when signed in and visible")
    c.pump()
    reply.update(code=409, body={})
    c.request("join", "War")
    c.pump()
    check(c.status == "Log into the game world first.", "join outside world")
    reply.update(code=429, body={})
    c.request("leave")
    c.pump()
    n = len(sent)
    c._last_request = 0.0
    check(not c.poll() and len(sent) == n, "429 pauses polling")
    c._backoff_until = 0.0
    reply.update(code=401, body={})
    c.request("status")
    c.pump()
    check(not c.signed_in and not c.poll() and c.status == "Your sign-in has expired. Please sign in again.",
          "401 clears session and stops polling")
    c.login("friend", "pw")
    c.pump()
    server["base"] = "http://127.0.0.1:32201"
    n = len(sent)
    check(not c.poll() and not c.signed_in and len(sent) == n, "server change clears session")
    c.close()
    return failures



# ------------------------------------------------------------- bug reports (Phase 19C)
# The guest session token is only read from the in-memory PvP sign-in (or a sign-in made in the form);
# it is never written to disk, logged, or passed on the command line.
import base64 as _b64
import socket as _socket
import struct as _struct
import tempfile as _tempfile
import zlib as _zlib

BUG_CATEGORIES = (("bug", "Bug"), ("quest", "Quest"), ("pvp", "PvP"), ("crash", "Crash"), ("other", "Other"))
BUG_KEYS = ("F12", "F10", "F9", "F8", "F7", "F6", "ScrollLock", "Pause")
BUG_KEYSYMS = {"F6": 0xFFC3, "F7": 0xFFC4, "F8": 0xFFC5, "F9": 0xFFC6, "F10": 0xFFC7, "F12": 0xFFC9,
               "ScrollLock": 0xFF14, "Pause": 0xFF13}
BUG_MAX_DESCRIPTION = 4000
BUG_TARGET_BYTES = 5 * 1024 * 1024 // 2  # 2.5 MiB, below the server's 3 MiB image cap
BUG_MAX_WIDTH = 2560
BUG_LAUNCHER_VERSION = "1.0.0"
BUG_LAUNCHER_KIND = "linux-guest"
BUG_CLIENT_BUILD = "22469132"
BUG_NO_SCREENSHOT = "No screenshot could be taken. You can still send a text-only report."


def bug_key_file() -> Path:
    return CONFIG_FILE.parent / "linux-launcher-bugkey"


def bug_report_command() -> str:
    """Exact command a player can bind to a desktop shortcut when the X11 hotkey cannot be grabbed."""
    return "python3 " + shlex.quote(str(Path(__file__).resolve())) + " --bug-report"


def read_bug_key() -> str:
    try:
        value = bug_key_file().read_text(encoding="utf-8").strip()
    except OSError:
        value = ""
    for k in BUG_KEYS:
        if k.lower() == value.lower():
            return k
    return "F12"


def write_bug_key(key: str) -> None:
    # Kept beside the launcher settings: play-soulwarden-linux.sh rewrites the main settings file.
    try:
        path = bug_key_file()
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(key + "\n", encoding="utf-8")
    except OSError:
        pass


def find_game_processes(proc_root: str = "/proc") -> list[int]:
    """PIDs whose command line contains NewWorld.exe (the game runs under Proton/Wine)."""
    pids: list[int] = []
    try:
        entries = os.listdir(proc_root)
    except OSError:
        return pids
    me = os.getpid()
    for name in entries:
        if not name.isdigit() or int(name) == me:
            continue
        try:
            with open(os.path.join(proc_root, name, "cmdline"), "rb") as f:
                cmd = f.read()
        except OSError:
            continue
        if b"NewWorld.exe" in cmd:
            pids.append(int(name))
    return pids


def game_running(proc_root: str = "/proc") -> bool:
    return bool(find_game_processes(proc_root))


# ---------------------------------------------------------------- X11 hotkey
class X11Hotkey:
    """Grabs the bug report key on the X11 root window with XGrabKey (works on X11 and XWayland)."""

    LockMask, Mod2Mask, Mod5Mask = 2, 16, 128
    GrabModeAsync = 1
    KeyPress = 2

    def __init__(self):
        self.x11 = None
        self.dpy = None
        self.root = 0
        self.keycode = 0
        self.grabbed = False
        self.mods: list[int] = []
        self.error = ""
        self._handler = None
        self._grab_failed = False

    def open(self) -> bool:
        if self.dpy:
            return True
        if not os.environ.get("DISPLAY"):
            self.error = "no X11 display (DISPLAY is not set)"
            return False
        try:
            import ctypes
            x11 = ctypes.cdll.LoadLibrary("libX11.so.6")
        except Exception:  # noqa: BLE001
            self.error = "libX11 is not available"
            return False
        x11.XOpenDisplay.restype = ctypes.c_void_p
        x11.XOpenDisplay.argtypes = [ctypes.c_char_p]
        dpy = x11.XOpenDisplay(None)
        if not dpy:
            self.error = "could not open the X11 display"
            return False
        self.x11 = x11
        self.dpy = ctypes.c_void_p(dpy)
        x11.XDefaultRootWindow.restype = ctypes.c_ulong
        x11.XDefaultRootWindow.argtypes = [ctypes.c_void_p]
        self.root = x11.XDefaultRootWindow(self.dpy)
        handler_type = ctypes.CFUNCTYPE(ctypes.c_int, ctypes.c_void_p, ctypes.c_void_p)

        def on_error(_dpy, _ev):
            self._grab_failed = True
            return 0

        self._handler = handler_type(on_error)
        return True

    def grab(self, key: str) -> bool:
        import ctypes
        self.ungrab()
        if not self.open():
            return False
        x11 = self.x11
        x11.XKeysymToKeycode.restype = ctypes.c_ubyte
        x11.XKeysymToKeycode.argtypes = [ctypes.c_void_p, ctypes.c_ulong]
        self.keycode = x11.XKeysymToKeycode(self.dpy, BUG_KEYSYMS.get(key, BUG_KEYSYMS["F12"]))
        if not self.keycode:
            self.error = f"the {key} key is not available on this keyboard"
            return False
        x11.XSetErrorHandler.restype = ctypes.c_void_p
        x11.XSetErrorHandler.argtypes = [ctypes.c_void_p]
        previous = x11.XSetErrorHandler(ctypes.cast(self._handler, ctypes.c_void_p))
        self._grab_failed = False
        combos = []
        for lock in (0, self.LockMask):
            for num in (0, self.Mod2Mask):
                for scroll in (0, self.Mod5Mask):
                    combos.append(lock | num | scroll)
        done = []
        for mods in combos:
            x11.XGrabKey(self.dpy, self.keycode, mods, self.root, True, self.GrabModeAsync, self.GrabModeAsync)
            done.append(mods)
        x11.XSync(self.dpy, False)
        x11.XSetErrorHandler(previous)
        if self._grab_failed:
            for mods in done:
                x11.XUngrabKey(self.dpy, self.keycode, mods, self.root)
            x11.XSync(self.dpy, False)
            self.error = f"{key} is already grabbed by another program"
            return False
        self.mods = done
        self.grabbed = True
        self.error = ""
        return True

    def ungrab(self) -> None:
        if self.grabbed and self.x11 and self.dpy:
            for mods in self.mods:
                self.x11.XUngrabKey(self.dpy, self.keycode, mods, self.root)
            self.x11.XSync(self.dpy, False)
        self.grabbed = False
        self.mods = []

    def pressed(self) -> bool:
        """True when the grabbed key was pressed since the last check."""
        if not self.grabbed:
            return False
        import ctypes
        hit = False
        buf = ctypes.create_string_buffer(256)
        while self.x11.XPending(self.dpy) > 0:
            self.x11.XNextEvent(self.dpy, buf)
            etype = _struct.unpack_from("i", buf.raw, 0)[0]
            keycode = _struct.unpack_from("I", buf.raw, 84)[0]
            if etype == self.KeyPress and keycode == self.keycode:
                hit = True
        return hit

    def close(self) -> None:
        self.ungrab()
        if self.dpy and self.x11:
            self.x11.XCloseDisplay(self.dpy)
        self.dpy = None


class BugHotkeyMonitor:
    """Keeps the key grabbed only while the game runs. tick() returns True when the key was pressed."""

    def __init__(self, key: str, hotkey=None, game_check=None):
        self.key = key
        self.hotkey = hotkey if hotkey is not None else X11Hotkey()
        self.game_check = game_check or game_running
        self.game = False
        self.active = False
        self.failed = False

    def set_key(self, key: str) -> None:
        self.key = key
        if self.active:
            self.active = self.hotkey.grab(key)
            self.failed = not self.active

    def tick(self) -> bool:
        running = self.game_check()
        if running and not self.active and not self.failed:
            self.active = self.hotkey.grab(self.key)
            self.failed = not self.active
        if not running:
            if self.active:
                self.hotkey.ungrab()
            self.active = False
            self.failed = False  # retry the grab next time the game starts
        self.game = running
        if self.active and self.hotkey.pressed():
            return running
        return False

    def describe(self) -> str:
        if not self.game:
            return f"{self.key} bug report: waiting for the game to start."
        if self.active:
            return f"{self.key} bug report: active (X11 XGrabKey)."
        why = getattr(self.hotkey, "error", "") or "hotkey unavailable"
        return (f"{self.key} hotkey unavailable: {why}. Use the Report a bug button, or bind "
                f"{bug_report_command()} to a desktop shortcut key.")

    def close(self) -> None:
        self.hotkey.close()


# ---------------------------------------------------------------- screenshots
def bug_temp_dir() -> str:
    runtime = os.environ.get("XDG_RUNTIME_DIR", "")
    if runtime and os.path.isdir(runtime) and os.access(runtime, os.W_OK):
        return runtime
    return _tempfile.gettempdir()


def screenshot_tools(which=None) -> list[str]:
    which = which or shutil.which
    order = []
    for name, exe in (("grim", "grim"), ("gnome-screenshot", "gnome-screenshot"), ("spectacle", "spectacle"),
                      ("scrot", "scrot"), ("import", "import")):
        if which(exe):
            order.append(name)
    order.append("xgetimage")
    return order


def _png_chunk(kind: bytes, data: bytes) -> bytes:
    return _struct.pack(">I", len(data)) + kind + data + _struct.pack(">I", _zlib.crc32(kind + data) & 0xFFFFFFFF)


def encode_png_rgb(width: int, height: int, rows: list[bytes]) -> bytes:
    raw = b"".join(b"\x00" + r for r in rows)
    return (b"\x89PNG\r\n\x1a\n" + _png_chunk(b"IHDR", _struct.pack(">IIBBBBB", width, height, 8, 2, 0, 0, 0))
            + _png_chunk(b"IDAT", _zlib.compress(raw, 6)) + _png_chunk(b"IEND", b""))


def xgetimage_png(window: int = 0) -> bytes | None:
    """Capture an X11 window (0 = root window) with XGetImage and return PNG bytes."""
    if not os.environ.get("DISPLAY"):
        return None
    try:
        import ctypes
        x11 = ctypes.cdll.LoadLibrary("libX11.so.6")
    except Exception:  # noqa: BLE001
        return None

    class XImage(ctypes.Structure):
        _fields_ = [("width", ctypes.c_int), ("height", ctypes.c_int), ("xoffset", ctypes.c_int),
                    ("format", ctypes.c_int), ("data", ctypes.c_void_p), ("byte_order", ctypes.c_int),
                    ("bitmap_unit", ctypes.c_int), ("bitmap_bit_order", ctypes.c_int),
                    ("bitmap_pad", ctypes.c_int), ("depth", ctypes.c_int), ("bytes_per_line", ctypes.c_int),
                    ("bits_per_pixel", ctypes.c_int), ("red_mask", ctypes.c_ulong),
                    ("green_mask", ctypes.c_ulong), ("blue_mask", ctypes.c_ulong)]

    class XWindowAttributes(ctypes.Structure):
        _fields_ = [("x", ctypes.c_int), ("y", ctypes.c_int), ("width", ctypes.c_int), ("height", ctypes.c_int),
                    ("border_width", ctypes.c_int), ("depth", ctypes.c_int), ("visual", ctypes.c_void_p),
                    ("root", ctypes.c_ulong), ("class_", ctypes.c_int), ("bit_gravity", ctypes.c_int),
                    ("win_gravity", ctypes.c_int), ("backing_store", ctypes.c_int),
                    ("backing_planes", ctypes.c_ulong), ("backing_pixel", ctypes.c_ulong),
                    ("save_under", ctypes.c_int), ("colormap", ctypes.c_ulong), ("map_installed", ctypes.c_int),
                    ("map_state", ctypes.c_int), ("all_event_masks", ctypes.c_long),
                    ("your_event_mask", ctypes.c_long), ("do_not_propagate_mask", ctypes.c_long),
                    ("override_redirect", ctypes.c_int), ("screen", ctypes.c_void_p)]

    x11.XOpenDisplay.restype = ctypes.c_void_p
    dpy = x11.XOpenDisplay(None)
    if not dpy:
        return None
    dpy = ctypes.c_void_p(dpy)
    try:
        x11.XDefaultRootWindow.restype = ctypes.c_ulong
        target = window or x11.XDefaultRootWindow(dpy)
        attrs = XWindowAttributes()
        x11.XGetWindowAttributes.argtypes = [ctypes.c_void_p, ctypes.c_ulong, ctypes.POINTER(XWindowAttributes)]
        if not x11.XGetWindowAttributes(dpy, target, ctypes.byref(attrs)) or attrs.width <= 0 or attrs.height <= 0:
            return None
        x11.XGetImage.restype = ctypes.POINTER(XImage)
        x11.XGetImage.argtypes = [ctypes.c_void_p, ctypes.c_ulong, ctypes.c_int, ctypes.c_int, ctypes.c_uint,
                                  ctypes.c_uint, ctypes.c_ulong, ctypes.c_int]
        img_p = x11.XGetImage(dpy, target, 0, 0, attrs.width, attrs.height, 0xFFFFFFFF, 2)  # ZPixmap
        if not img_p:
            return None
        img = img_p.contents
        try:
            bpp = img.bits_per_pixel
            if bpp not in (16, 24, 32) or img.depth < 15:
                return None
            nbytes = bpp // 8
            data = ctypes.string_at(img.data, img.bytes_per_line * img.height)
            masks = (img.red_mask, img.green_mask, img.blue_mask)
            shifts, widths = [], []
            for m in masks:
                s = 0
                while m and not (m >> s) & 1:
                    s += 1
                bits = 0
                while (m >> (s + bits)) & 1:
                    bits += 1
                shifts.append(s)
                widths.append(max(bits, 1))
            little = img.byte_order == 0
            rows = []
            step = max(1, img.width // BUG_MAX_WIDTH + (1 if img.width % BUG_MAX_WIDTH else 0)) if img.width > BUG_MAX_WIDTH else 1
            for y in range(0, img.height, step):
                base = y * img.bytes_per_line
                row = bytearray()
                for x in range(0, img.width, step):
                    off = base + x * nbytes
                    px = int.from_bytes(data[off:off + nbytes], "little" if little else "big")
                    for m, s, bits in zip(masks, shifts, widths):
                        v = (px & m) >> s
                        row.append((v * 255) // ((1 << bits) - 1) if bits < 8 else v)
                rows.append(bytes(row))
            return encode_png_rgb(len(rows[0]) // 3 if rows else 0, len(rows), rows)
        finally:
            x11.XDestroyImage.argtypes = [ctypes.POINTER(XImage)]
            x11.XDestroyImage(img_p)
    except Exception:  # noqa: BLE001
        return None
    finally:
        x11.XCloseDisplay(dpy)


def find_game_window() -> tuple[int, tuple[int, int, int, int] | None]:
    """X11 window id and root-relative geometry of the game window, via _NET_WM_PID. (0, None) if unknown."""
    pids = set(find_game_processes())
    if not pids or not os.environ.get("DISPLAY"):
        return 0, None
    try:
        import ctypes
        x11 = ctypes.cdll.LoadLibrary("libX11.so.6")
        x11.XOpenDisplay.restype = ctypes.c_void_p
        dpy = x11.XOpenDisplay(None)
        if not dpy:
            return 0, None
        dpy = ctypes.c_void_p(dpy)
    except Exception:  # noqa: BLE001
        return 0, None
    try:
        x11.XDefaultRootWindow.restype = ctypes.c_ulong
        root = x11.XDefaultRootWindow(dpy)
        x11.XInternAtom.restype = ctypes.c_ulong
        x11.XInternAtom.argtypes = [ctypes.c_void_p, ctypes.c_char_p, ctypes.c_int]

        def prop(win, name):
            atom = x11.XInternAtom(dpy, name, True)
            if not atom:
                return []
            actual_type = ctypes.c_ulong()
            actual_format = ctypes.c_int()
            nitems = ctypes.c_ulong()
            after = ctypes.c_ulong()
            data = ctypes.c_void_p()
            x11.XGetWindowProperty.argtypes = [ctypes.c_void_p, ctypes.c_ulong, ctypes.c_ulong, ctypes.c_long,
                                               ctypes.c_long, ctypes.c_int, ctypes.c_ulong,
                                               ctypes.POINTER(ctypes.c_ulong), ctypes.POINTER(ctypes.c_int),
                                               ctypes.POINTER(ctypes.c_ulong), ctypes.POINTER(ctypes.c_ulong),
                                               ctypes.POINTER(ctypes.c_void_p)]
            if x11.XGetWindowProperty(dpy, win, atom, 0, 4096, False, 0, ctypes.byref(actual_type),
                                      ctypes.byref(actual_format), ctypes.byref(nitems), ctypes.byref(after),
                                      ctypes.byref(data)) != 0 or not data.value:
                return []
            try:
                if actual_format.value != 32:
                    return []
                arr = (ctypes.c_ulong * nitems.value).from_address(data.value)
                return [int(v) for v in arr]
            finally:
                x11.XFree(data)

        windows = prop(root, b"_NET_CLIENT_LIST")
        for w in windows:
            pid = prop(w, b"_NET_WM_PID")
            if not pid or pid[0] not in pids:
                continue
            rx, ry = ctypes.c_int(), ctypes.c_int()
            child = ctypes.c_ulong()
            attrs_ok = True
            x11.XTranslateCoordinates.argtypes = [ctypes.c_void_p, ctypes.c_ulong, ctypes.c_ulong, ctypes.c_int,
                                                  ctypes.c_int, ctypes.POINTER(ctypes.c_int),
                                                  ctypes.POINTER(ctypes.c_int), ctypes.POINTER(ctypes.c_ulong)]
            x11.XTranslateCoordinates(dpy, w, root, 0, 0, ctypes.byref(rx), ctypes.byref(ry), ctypes.byref(child))
            geo = ctypes.c_uint(), ctypes.c_uint()
            x11.XGetGeometry.argtypes = [ctypes.c_void_p, ctypes.c_ulong, ctypes.POINTER(ctypes.c_ulong),
                                         ctypes.POINTER(ctypes.c_int), ctypes.POINTER(ctypes.c_int),
                                         ctypes.POINTER(ctypes.c_uint), ctypes.POINTER(ctypes.c_uint),
                                         ctypes.POINTER(ctypes.c_uint), ctypes.POINTER(ctypes.c_uint)]
            gx, gy, bw, depth = ctypes.c_int(), ctypes.c_int(), ctypes.c_uint(), ctypes.c_uint()
            dummy = ctypes.c_ulong()
            if not x11.XGetGeometry(dpy, w, ctypes.byref(dummy), ctypes.byref(gx), ctypes.byref(gy),
                                    ctypes.byref(geo[0]), ctypes.byref(geo[1]), ctypes.byref(bw), ctypes.byref(depth)):
                attrs_ok = False
            if attrs_ok and geo[0].value > 0 and geo[1].value > 0:
                return int(w), (rx.value, ry.value, int(geo[0].value), int(geo[1].value))
            return int(w), None
        return 0, None
    except Exception:  # noqa: BLE001
        return 0, None
    finally:
        x11.XCloseDisplay(dpy)


def _run_capture(cmd: list[str], out: str, timeout: float = 15.0) -> bool:
    try:
        subprocess.run(cmd, timeout=timeout, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, check=False)
    except Exception:  # noqa: BLE001
        return False
    try:
        return os.path.getsize(out) > 0
    except OSError:
        return False


def capture_screenshot(tools: list[str] | None = None, runner=None, xget=None, game_window=None,
                       from_hotkey: bool = False) -> tuple[bytes | None, str]:
    """Try screenshot tools in order. Returns (image bytes, tool name) or (None, "")."""
    runner = runner or _run_capture
    xget = xget or xgetimage_png
    tools = tools if tools is not None else screenshot_tools()
    wid, geo = (game_window or find_game_window)()
    tmpdir = _tempfile.mkdtemp(prefix="soulwarden-bug-", dir=bug_temp_dir())
    try:
        for tool in tools:
            out = os.path.join(tmpdir, tool + ".png")
            ok = False
            if tool == "grim":
                if geo:
                    ok = runner(["grim", "-g", f"{geo[0]},{geo[1]} {geo[2]}x{geo[3]}", out], out)
                if not ok:
                    ok = runner(["grim", out], out)
            elif tool == "gnome-screenshot":
                ok = runner(["gnome-screenshot", "-f", out], out)
            elif tool == "spectacle":
                ok = runner(["spectacle", "-b", "-n", "-o", out], out)
            elif tool == "scrot":
                if from_hotkey:
                    # Only the in-game hotkey targets the focused window; the button and --bug-report
                    # may be used while the launcher itself has focus.
                    ok = runner(["scrot", "-o", "-u", out], out)
                elif wid and geo:
                    x, y, w, h = geo
                    ok = runner(["scrot", "-o", "-a", f"{x},{y},{w},{h}", out], out)
                elif wid:
                    data = xget(wid)
                    if data:
                        return data, "xgetimage"
                if not ok:
                    ok = runner(["scrot", "-o", out], out)
            elif tool == "import":
                if wid:
                    ok = runner(["import", "-window", hex(wid), out], out)
                if not ok:
                    ok = runner(["import", "-window", "root", out], out)
            elif tool == "xgetimage":
                data = xget(wid) if wid else None
                if not data:
                    data = xget(0)
                if data:
                    return data, tool
                continue
            if ok:
                try:
                    with open(out, "rb") as f:
                        return f.read(), tool
                except OSError:
                    continue
        return None, ""
    finally:
        shutil.rmtree(tmpdir, ignore_errors=True)


# ---------------------------------------------------------------- image format and size
def image_kind(data: bytes) -> str:
    if data[:8] == b"\x89PNG\r\n\x1a\n":
        return "png"
    if data[:2] == b"\xff\xd8":
        return "jpeg"
    return ""


def png_size(data: bytes) -> tuple[int, int]:
    if image_kind(data) != "png" or len(data) < 24:
        return 0, 0
    return _struct.unpack(">II", data[16:24])


def _paeth(a: int, b: int, c: int) -> int:
    p = a + b - c
    pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
    return a if pa <= pb and pa <= pc else (b if pb <= pc else c)


def decode_png(data: bytes):
    """Decode an 8-bit non-interlaced PNG to (width, height, rows of RGB bytes). None if unsupported."""
    if image_kind(data) != "png":
        return None
    pos = 8
    width = height = 0
    ctype = 0
    idat = bytearray()
    palette = b""
    trns = b""
    while pos + 8 <= len(data):
        length, kind = _struct.unpack(">I4s", data[pos:pos + 8])
        chunk = data[pos + 8:pos + 8 + length]
        pos += 12 + length
        if kind == b"IHDR":
            width, height, depth, ctype, _comp, _filt, interlace = _struct.unpack(">IIBBBBB", chunk)
            if depth != 8 or interlace != 0 or ctype not in (0, 2, 3, 4, 6):
                return None
        elif kind == b"PLTE":
            palette = chunk
        elif kind == b"tRNS":
            trns = chunk
        elif kind == b"IDAT":
            idat += chunk
        elif kind == b"IEND":
            break
    if not width or not height or width * height > 80_000_000:
        return None
    channels = {0: 1, 2: 3, 3: 1, 4: 2, 6: 4}[ctype]
    try:
        raw = _zlib.decompress(bytes(idat))
    except _zlib.error:
        return None
    stride = width * channels
    if len(raw) < (stride + 1) * height:
        return None
    rows = []
    prev = bytearray(stride)
    p = 0
    for _y in range(height):
        ft = raw[p]
        line = bytearray(raw[p + 1:p + 1 + stride])
        p += 1 + stride
        for i in range(stride):
            a = line[i - channels] if i >= channels else 0
            b = prev[i]
            c = prev[i - channels] if i >= channels else 0
            if ft == 1:
                line[i] = (line[i] + a) & 0xFF
            elif ft == 2:
                line[i] = (line[i] + b) & 0xFF
            elif ft == 3:
                line[i] = (line[i] + (a + b) // 2) & 0xFF
            elif ft == 4:
                line[i] = (line[i] + _paeth(a, b, c)) & 0xFF
        prev = line
        if ctype == 2:
            rows.append(bytes(line))
        else:
            row = bytearray()
            for x in range(width):
                px = line[x * channels:(x + 1) * channels]
                if ctype == 0:
                    row += bytes((px[0], px[0], px[0]))
                elif ctype == 4:
                    row += bytes((px[0], px[0], px[0]))
                elif ctype == 6:
                    row += px[:3]
                elif ctype == 3:
                    i = px[0] * 3
                    row += palette[i:i + 3] if i + 3 <= len(palette) else b"\x00\x00\x00"
            rows.append(bytes(row))
    return width, height, rows


def downscale_rows(width: int, height: int, rows: list[bytes], new_width: int):
    if new_width >= width:
        return width, height, rows
    new_height = max(1, round(height * new_width / width))
    out = []
    for y in range(new_height):
        src = rows[min(height - 1, y * height // new_height)]
        row = bytearray()
        for x in range(new_width):
            sx = min(width - 1, x * width // new_width) * 3
            row += src[sx:sx + 3]
        out.append(bytes(row))
    return new_width, new_height, out


def _magick_convert(data: bytes, width: int, quality: int, which=None) -> bytes | None:
    which = which or shutil.which
    exe = which("magick") or which("convert")
    if not exe:
        return None
    tmpdir = _tempfile.mkdtemp(prefix="soulwarden-bug-", dir=bug_temp_dir())
    try:
        src = os.path.join(tmpdir, "in.img")
        dst = os.path.join(tmpdir, "out.jpg")
        with open(src, "wb") as f:
            f.write(data)
        cmd = [exe, src, "-resize", f"{width}x>", "-quality", str(quality), dst]
        try:
            subprocess.run(cmd, timeout=30, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, check=False)
            with open(dst, "rb") as f:
                out = f.read()
            return out if image_kind(out) == "jpeg" else None
        except Exception:  # noqa: BLE001
            return None
    finally:
        shutil.rmtree(tmpdir, ignore_errors=True)


def fit_screenshot(data: bytes, target: int = BUG_TARGET_BYTES, convert=None) -> tuple[bytes, str] | None:
    """Return (image, mime) at most BUG_MAX_WIDTH wide and at most target bytes, or None."""
    convert = convert or _magick_convert
    kind = image_kind(data)
    if not kind:
        return None
    w, _h = png_size(data) if kind == "png" else (0, 0)
    if len(data) <= target and (kind == "jpeg" or w <= BUG_MAX_WIDTH):
        return data, "image/png" if kind == "png" else "image/jpeg"
    for width in (BUG_MAX_WIDTH, 1920, 1600, 1280, 1024, 800):
        for quality in (85, 75, 65, 55):
            out = convert(data, width, quality)
            if out and len(out) <= target:
                return out, "image/jpeg"
    decoded = decode_png(data) if kind == "png" else None
    if decoded:
        width, height, rows = decoded
        for new_width in (BUG_MAX_WIDTH, 1920, 1280, 960, 640):
            nw, nh, nrows = downscale_rows(width, height, rows, min(new_width, width))
            out = encode_png_rgb(nw, nh, nrows)
            if len(out) <= target:
                return out, "image/png"
    return None


# ---------------------------------------------------------------- request body and replies
def bug_looks_like_path(text: str) -> bool:
    if "\\\\" in text or "../" in text or "..\\" in text or "file://" in text.lower():
        return True
    for i in range(len(text) - 2):
        boundary = i == 0 or not text[i - 1].isalnum()
        if boundary and text[i].isascii() and text[i].isalpha() and text[i + 1] == ":" and text[i + 2] in "\\/":
            return True
    return False


def build_bug_report_body(category: str, description: str, image: bytes | None, mime: str) -> bytes:
    cat = category if category in dict(BUG_CATEGORIES) else "other"
    desc = (description or "").strip()[:BUG_MAX_DESCRIPTION]
    body = {
        "category": cat,
        "description": desc,
        "client": {"launcherVersion": BUG_LAUNCHER_VERSION, "launcherKind": BUG_LAUNCHER_KIND,
                   "clientBuild": BUG_CLIENT_BUILD},
    }
    if image:
        body["screenshot"] = {"mime": mime, "data": _b64.b64encode(image).decode("ascii")}
    return _json.dumps(body, separators=(",", ":"), ensure_ascii=False).encode("utf-8")


def build_bug_report_request(base: str, token: str, body: bytes):
    if not base or not base.startswith(("http://", "https://")) or not token:
        return None
    return _urlrequest.Request(base.rstrip("/") + "/v1/bugreports", data=body, method="POST", headers={
        "Content-Type": "application/json", "Accept": "application/json", "X-Soulwarden-Session": token})


def _bug_wait_text(seconds: int) -> str:
    if seconds < 60:
        return f"{seconds} second" + ("" if seconds == 1 else "s")
    m = (seconds + 59) // 60
    return f"{m} minute" + ("" if m == 1 else "s")


def parse_bug_report_response(code: int, body: str, retry_after: str = "") -> dict:
    try:
        data = _json.loads(body) if body else {}
    except ValueError:
        data = {}
    if not isinstance(data, dict):
        data = {}
    server_msg = data.get("message") if isinstance(data.get("message"), str) else ""
    if code in (200, 201):
        rid = data.get("id") if isinstance(data.get("id"), str) else ""
        return {"ok": True, "code": code, "id": rid,
                "message": ("Report sent. Report id: " + rid) if rid else "Report sent."}
    try:
        wait = int(retry_after)
    except (TypeError, ValueError):
        wait = 0
    if code == 0:
        msg = "Could not reach the Soulwarden server."
    elif code == 400:
        msg = "The server did not accept this report." + (f" {server_msg}" if server_msg else "")
    elif code == 401:
        msg = "Your sign-in has expired. Please sign in again."
    elif code == 403:
        msg = "The server refused this report."
    elif code == 413:
        msg = "The screenshot is too large to send."
    elif code == 429:
        msg = "Too many bug reports (at most 3 in 10 minutes). " + (
            f"Try again in {_bug_wait_text(wait)}." if wait > 0 else "Please wait a few minutes and try again.")
    elif code == 507:
        msg = "Bug report storage on the server is full. Ask the server admin to delete old reports."
    else:
        msg = f"Sending the report failed (HTTP {code})."
    return {"ok": False, "code": code, "id": "", "message": msg}


def send_bug_report(req, timeout: float = 60.0) -> dict:
    try:
        opener = _urlrequest.build_opener(_urlrequest.ProxyHandler({}), _PvpNoRedirect())
        with opener.open(req, timeout=timeout) as resp:
            return parse_bug_report_response(resp.status, resp.read().decode("utf-8", errors="replace"))
    except _urlerror.HTTPError as ex:
        try:
            body = ex.read().decode("utf-8", errors="replace")
        except Exception:  # noqa: BLE001
            body = ""
        retry = ex.headers.get("Retry-After", "") if ex.headers else ""
        ex.close()
        return parse_bug_report_response(ex.code, body, retry)
    except Exception:  # noqa: BLE001
        return parse_bug_report_response(0, "")


def prepare_bug_screenshot(capture=None, from_hotkey: bool = False) -> tuple[tuple[bytes, str] | None, str]:
    """Capture and fit a screenshot. Returns ((image, mime) or None, note)."""
    if capture is not None:
        data, tool = capture()
    else:
        data, tool = capture_screenshot(from_hotkey=from_hotkey)
    if not data:
        return None, BUG_NO_SCREENSHOT
    fitted = fit_screenshot(data)
    if not fitted:
        return None, "The screenshot could not be made small enough to send (limit 2.5 MB)."
    return fitted, f"Screenshot attached ({tool}, {fitted[1].split('/')[1].upper()}, {len(fitted[0]) // 1024} KB)."


# ---------------------------------------------------------------- local IPC for --bug-report
def bug_ipc_path() -> str:
    return os.path.join(bug_temp_dir(), f"soulwarden-bug-report-{os.getuid()}.sock")


class BugIpcServer:
    """Listens on a user-only Unix socket so --bug-report can open the form in the running launcher."""

    def __init__(self, path: str | None = None):
        self.path = path or bug_ipc_path()
        self.sock = None
        self.pending = 0
        self._lock = threading.Lock()

    def start(self) -> bool:
        try:
            probe = _socket.socket(_socket.AF_UNIX, _socket.SOCK_STREAM)
            try:
                probe.settimeout(0.5)
                probe.connect(self.path)
                probe.close()
                return False  # another launcher instance already listens
            except OSError:
                probe.close()
            try:
                os.unlink(self.path)
            except OSError:
                pass
            s = _socket.socket(_socket.AF_UNIX, _socket.SOCK_STREAM)
            old = os.umask(0o077)
            try:
                s.bind(self.path)
            finally:
                os.umask(old)
            os.chmod(self.path, 0o600)
            s.listen(4)
            s.settimeout(0.5)
            self.sock = s
            threading.Thread(target=self._serve, daemon=True).start()
            return True
        except OSError:
            return False

    def _serve(self) -> None:
        while self.sock is not None:
            try:
                conn, _ = self.sock.accept()
            except _socket.timeout:
                continue
            except OSError:
                break
            try:
                conn.settimeout(1.0)
                msg = conn.recv(64)
                if msg.strip() == b"report":
                    with self._lock:
                        self.pending += 1
                    conn.sendall(b"ok\n")
                else:
                    conn.sendall(b"unknown\n")
            except OSError:
                pass
            finally:
                conn.close()

    def take(self) -> bool:
        with self._lock:
            if self.pending:
                self.pending -= 1
                return True
        return False

    def close(self) -> None:
        s, self.sock = self.sock, None
        if s is not None:
            try:
                s.close()
            except OSError:
                pass
            try:
                os.unlink(self.path)
            except OSError:
                pass


def bug_ipc_notify(path: str | None = None) -> bool:
    path = path or bug_ipc_path()
    try:
        c = _socket.socket(_socket.AF_UNIX, _socket.SOCK_STREAM)
        c.settimeout(2.0)
        c.connect(path)
        c.sendall(b"report\n")
        reply = c.recv(16)
        c.close()
        return reply.strip() == b"ok"
    except OSError:
        return False


class BugFormModel:
    """Shared behaviour of the Tk and GTK bug report forms. UI callbacks run on the main thread."""

    def __init__(self, get_server, get_session, default_username: str = "", transport=None, threaded: bool = True):
        self.get_server = get_server
        self.get_session = get_session  # () -> (token, base) from the launcher's in-memory PvP sign-in
        self.default_username = default_username
        self.transport = transport or send_bug_report
        self.login_transport = send_pvp_request
        self.threaded = threaded
        self._own_token = ""
        self._own_base = ""
        self.shot: tuple[bytes, str] | None = None
        self.shot_note = "Taking screenshot…"
        self.include_screenshot = True
        self.status = ""
        self.busy = False
        self.sent = False
        self.capture_done = False
        self.needs_signin = False
        self._events: queue.Queue = queue.Queue()
        self.render = lambda: None

    def __repr__(self) -> str:
        return "<BugFormModel>"

    def session(self) -> str:
        if self._own_token and self._own_base == self.get_server():
            return self._own_token
        token, base = self.get_session()
        if token and base == self.get_server():
            return token
        return ""

    @property
    def signed_in(self) -> bool:
        return bool(self.session()) and not self.needs_signin

    def _run(self, fn) -> None:
        if self.threaded:
            threading.Thread(target=fn, daemon=True).start()
        else:
            fn()

    def capture(self, prepare=None, from_hotkey: bool = False) -> None:
        def work():
            try:
                shot, note = prepare_bug_screenshot(prepare, from_hotkey=from_hotkey)
            except Exception:  # noqa: BLE001
                shot, note = None, BUG_NO_SCREENSHOT
            self._events.put(("capture", shot, note))
        self._run(work)

    def signin(self, username: str, password: str) -> None:
        if self.busy:
            return
        if not username.strip() or not password:
            self.status = "Enter both username and password."
            self.render()
            return
        base = self.get_server()
        req = build_pvp_request(base, "login", username=username, password=password)
        if req is None:
            self.status = "Set a valid server address first."
            self.render()
            return
        self.busy = True
        self.status = "Signing in…"
        self.render()

        def work():
            res = self.login_transport(req)
            self._events.put(("login", base, res))
        self._run(work)

    def send(self, category: str, description: str) -> None:
        if self.busy or self.sent:
            return
        token = self.session()
        if not token or self.needs_signin:
            self.needs_signin = True
            self.status = "Sign in with your guest account first."
            self.render()
            return
        if not (description or "").strip():
            self.status = "Describe the problem before sending."
            self.render()
            return
        if self.shot_note == "Taking screenshot…":
            self.status = "Wait for the screenshot."
            self.render()
            return
        include = bool(getattr(self, "include_screenshot", True)) and bool(self.shot)
        if include:
            body = build_bug_report_body(category, description, self.shot[0], self.shot[1])
        else:
            body = build_bug_report_body(category, description, None, "")
        req = build_bug_report_request(self.get_server(), token, body)
        if req is None:
            self.status = "Set a valid server address first."
            self.render()
            return
        self.busy = True
        self.status = "Sending report…"
        self.render()

        def work():
            self._events.put(("send", None, self.transport(req)))
        self._run(work)

    def pump(self) -> None:
        changed = False
        while True:
            try:
                ev = self._events.get_nowait()
            except queue.Empty:
                break
            changed = True
            if ev[0] == "capture":
                self.shot, self.shot_note = ev[1], ev[2]
                self.capture_done = True
            elif ev[0] == "login":
                self.busy = False
                res = ev[2]
                if res["ok"]:
                    tok = (res.get("data") or {}).get("sessionToken")
                    if isinstance(tok, str) and tok:
                        self._own_token, self._own_base = tok, ev[1]
                        self.needs_signin = False
                        self.status = "Signed in."
                    else:
                        self.status = "Server returned an incomplete login response."
                elif res["code"] == 401:
                    self.status = "Invalid username or password."
                else:
                    self.status = res["message"]
            elif ev[0] == "send":
                self.busy = False
                res = ev[2]
                self.status = res["message"] + ("  Thank you!" if res["ok"] else "")
                if res["ok"]:
                    self.sent = True
                    self.shot = None
                elif res["code"] == 401:
                    self.needs_signin = True
                    self._own_token = ""
        if changed:
            self.render()


def _bug_context_text() -> str:
    return (f"Attached: launcher version {BUG_LAUNCHER_VERSION} (Linux guest) · client build {BUG_CLIENT_BUILD}.\n"
            "The server adds your character, zone and the time.")


def open_bug_form_tk(parent, get_server, get_session, default_username: str = "", from_hotkey: bool = False):
    import tkinter as tk
    from tkinter import ttk

    model = BugFormModel(get_server, get_session, default_username)
    win = tk.Toplevel(parent) if parent is not None else tk.Tk()
    win.title("Soulwarden Bug Report")
    win.configure(bg=BG)
    win.attributes("-topmost", True)
    win.resizable(False, False)
    frame = tk.Frame(win, bg=CARD, padx=16, pady=14)
    frame.pack(fill="both", expand=True)

    top = tk.Frame(frame, bg=CARD)
    top.pack(fill="x")
    thumb = tk.Label(top, bg=CARD2, fg=MUTED, text="…", width=30, height=8)
    thumb.pack(side="left", padx=(0, 12))
    info = tk.Frame(top, bg=CARD)
    info.pack(side="left", fill="x", expand=True)
    tk.Label(info, text="Report a problem", bg=CARD, fg=GOLD_HI, font=("Noto Sans", 14, "bold")).pack(anchor="w")
    shot_note = tk.Label(info, text=model.shot_note, bg=CARD, fg=MUTED, wraplength=280, justify="left")
    shot_note.pack(anchor="w", pady=(4, 0))
    include_var = tk.BooleanVar(value=True)
    include_box = ttk.Checkbutton(info, text="Include screenshot", variable=include_var,
                                  command=lambda: setattr(model, "include_screenshot", bool(include_var.get())))
    include_box.pack(anchor="w", pady=(4, 0))
    tk.Label(info, text=_bug_context_text(), bg=CARD, fg=MUTED, wraplength=280, justify="left").pack(anchor="w", pady=(4, 0))

    signin = tk.Frame(frame, bg=CARD)
    tk.Label(signin, text="Sign in with your guest account to send a report:", bg=CARD, fg=WARN).pack(anchor="w")
    srow = tk.Frame(signin, bg=CARD)
    srow.pack(fill="x", pady=(4, 0))
    user_var = tk.StringVar(value=default_username)
    pass_var = tk.StringVar(value="")
    tk.Label(srow, text="Username", bg=CARD, fg=MUTED).pack(side="left")
    ttk.Entry(srow, textvariable=user_var, width=14).pack(side="left", padx=(4, 8))
    tk.Label(srow, text="Password", bg=CARD, fg=MUTED).pack(side="left")
    pass_entry = ttk.Entry(srow, textvariable=pass_var, show="•", width=14)
    pass_entry.pack(side="left", padx=(4, 8))

    def do_signin(_event=None):
        model.signin(user_var.get(), pass_var.get())
        pass_var.set("")

    ttk.Button(srow, text="Sign In", command=do_signin).pack(side="left")
    pass_entry.bind("<Return>", do_signin)

    crow = tk.Frame(frame, bg=CARD)
    crow.pack(fill="x", pady=(10, 6))
    tk.Label(crow, text="Category", bg=CARD, fg=TEXT).pack(side="left", padx=(0, 8))
    cat = ttk.Combobox(crow, state="readonly", width=16, values=[label for _k, label in BUG_CATEGORIES])
    cat.current(0)
    cat.pack(side="left")
    tk.Label(frame, text="What happened?", bg=CARD, fg=TEXT).pack(anchor="w")
    desc = tk.Text(frame, width=60, height=7, wrap="word", bg=CARD2, fg=TEXT, insertbackground=GOLD)
    desc.pack(fill="x")
    counter = tk.Label(frame, text=f"0 / {BUG_MAX_DESCRIPTION}", bg=CARD, fg=MUTED)
    counter.pack(anchor="e")
    status = tk.Label(frame, text="", bg=CARD, fg=TEXT, wraplength=500, justify="left")
    status.pack(anchor="w", pady=(4, 6))
    brow = tk.Frame(frame, bg=CARD)
    brow.pack(anchor="e")
    send_btn = ttk.Button(brow, text="Send")
    send_btn.pack(side="left", padx=(0, 8))
    cancel_btn = ttk.Button(brow, text="Cancel", command=win.destroy)
    cancel_btn.pack(side="left")

    def on_desc(_event=None):
        if not desc.edit_modified():
            return
        desc.edit_modified(False)
        text = desc.get("1.0", "end-1c")
        if len(text) > BUG_MAX_DESCRIPTION:
            desc.delete(f"1.0+{BUG_MAX_DESCRIPTION}c", "end-1c")
            text = text[:BUG_MAX_DESCRIPTION]
        counter.configure(text=f"{len(text)} / {BUG_MAX_DESCRIPTION}")

    desc.bind("<<Modified>>", on_desc)

    def render():
        shot_note.configure(text=model.shot_note)
        status.configure(text=model.status, fg=OK if model.sent else TEXT)
        if model.signed_in:
            signin.pack_forget()
        elif not signin.winfo_ismapped():
            signin.pack(fill="x", pady=(10, 0), after=top)
        if model.shot and not getattr(thumb, "image", None):
            try:
                if model.shot[1] == "image/png":
                    img = tk.PhotoImage(data=_b64.b64encode(model.shot[0]).decode("ascii"))
                    factor = max(1, img.width() // 220)
                    if factor > 1:
                        img = img.subsample(factor, factor)
                    thumb.configure(image=img, text="", width=img.width(), height=img.height())
                    thumb.image = img
                else:
                    thumb.configure(text="Screenshot\nattached")
            except tk.TclError:
                thumb.configure(text="Screenshot\nattached")
        if model.sent:
            send_btn.configure(state="disabled")
            cancel_btn.configure(text="Close")
            desc.configure(state="disabled")
        else:
            send_btn.configure(state="normal" if model.signed_in and not model.busy and model.shot else "disabled")

    model.render = render
    send_btn.configure(command=lambda: model.send(BUG_CATEGORIES[max(0, cat.current())][0], desc.get("1.0", "end-1c")))

    alive = {"on": True}

    def pump():
        if not alive["on"]:
            return
        model.pump()
        win.after(150, pump)

    def closed(event):
        if event.widget is win:
            alive["on"] = False
            model.shot = None

    win.bind("<Destroy>", closed, add="+")
    win.bind("<Escape>", lambda _e: win.destroy())
    win.withdraw()
    render()

    def render_capture(initial=render):
        initial()
        if alive["on"] and model.capture_done and not revealed["on"]:
            revealed["on"] = True
            win.deiconify()
            win.attributes("-topmost", True)
            win.lift()
            desc.focus_set()

    revealed = {"on": False}
    model.render = render_capture
    model.capture(from_hotkey=from_hotkey)
    win.after(150, pump)
    return win, model


def open_bug_form_gtk(parent, get_server, get_session, default_username: str = "", from_hotkey: bool = False):
    import gi
    gi.require_version("Gtk", "3.0")
    gi.require_version("GdkPixbuf", "2.0")
    from gi.repository import Gtk, GdkPixbuf, GLib

    model = BugFormModel(get_server, get_session, default_username)
    win = Gtk.Window(title="Soulwarden Bug Report")
    win.set_keep_above(True)
    win.set_resizable(False)
    win.set_position(Gtk.WindowPosition.CENTER)
    if parent is not None:
        win.set_transient_for(parent)
    frame = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=8, margin=14)
    win.add(frame)
    top = Gtk.Box(orientation=Gtk.Orientation.HORIZONTAL, spacing=12)
    thumb = Gtk.Image()
    thumb.set_size_request(220, 124)
    top.pack_start(thumb, False, False, 0)
    info = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=4)
    title = Gtk.Label(xalign=0)
    title.set_markup('<span size="large" weight="bold">Report a problem</span>')
    shot_note = Gtk.Label(label=model.shot_note, xalign=0)
    shot_note.set_line_wrap(True)
    ctx = Gtk.Label(label=_bug_context_text(), xalign=0)
    include_box = Gtk.CheckButton(label="Include screenshot")
    include_box.set_active(True)
    include_box.connect("toggled", lambda btn: setattr(model, "include_screenshot", bool(btn.get_active())))
    for w in (title, shot_note, include_box, ctx):
        info.pack_start(w, False, False, 0)
    top.pack_start(info, True, True, 0)
    frame.pack_start(top, False, False, 0)

    signin = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=4)
    signin.pack_start(Gtk.Label(label="Sign in with your guest account to send a report:", xalign=0), False, False, 0)
    srow = Gtk.Box(orientation=Gtk.Orientation.HORIZONTAL, spacing=6)
    user_entry = Gtk.Entry()
    user_entry.set_placeholder_text("Username")
    user_entry.set_text(default_username)
    pass_entry = Gtk.Entry()
    pass_entry.set_placeholder_text("Password")
    pass_entry.set_visibility(False)
    signin_btn = Gtk.Button(label="Sign In")
    for w in (user_entry, pass_entry, signin_btn):
        srow.pack_start(w, False, False, 0)
    signin.pack_start(srow, False, False, 0)
    frame.pack_start(signin, False, False, 0)

    def do_signin(*_):
        model.signin(user_entry.get_text(), pass_entry.get_text())
        pass_entry.set_text("")

    signin_btn.connect("clicked", do_signin)
    pass_entry.connect("activate", do_signin)

    crow = Gtk.Box(orientation=Gtk.Orientation.HORIZONTAL, spacing=8)
    crow.pack_start(Gtk.Label(label="Category"), False, False, 0)
    cat = Gtk.ComboBoxText()
    for key, label in BUG_CATEGORIES:
        cat.append(key, label)
    cat.set_active(0)
    crow.pack_start(cat, False, False, 0)
    frame.pack_start(crow, False, False, 0)
    frame.pack_start(Gtk.Label(label="What happened?", xalign=0), False, False, 0)
    scroll = Gtk.ScrolledWindow()
    scroll.set_min_content_height(120)
    scroll.set_min_content_width(520)
    view = Gtk.TextView()
    view.set_wrap_mode(Gtk.WrapMode.WORD_CHAR)
    scroll.add(view)
    frame.pack_start(scroll, True, True, 0)
    buf = view.get_buffer()
    counter = Gtk.Label(label=f"0 / {BUG_MAX_DESCRIPTION}", xalign=1)
    frame.pack_start(counter, False, False, 0)
    status = Gtk.Label(label="", xalign=0)
    status.set_line_wrap(True)
    frame.pack_start(status, False, False, 0)
    brow = Gtk.Box(orientation=Gtk.Orientation.HORIZONTAL, spacing=8)
    send_btn = Gtk.Button(label="Send")
    cancel_btn = Gtk.Button(label="Cancel")
    brow.pack_end(cancel_btn, False, False, 0)
    brow.pack_end(send_btn, False, False, 0)
    frame.pack_start(brow, False, False, 0)

    def on_changed(_buf):
        start, end = buf.get_bounds()
        text = buf.get_text(start, end, True)
        if len(text) > BUG_MAX_DESCRIPTION:
            buf.set_text(text[:BUG_MAX_DESCRIPTION])
            text = text[:BUG_MAX_DESCRIPTION]
        counter.set_text(f"{len(text)} / {BUG_MAX_DESCRIPTION}")

    buf.connect("changed", on_changed)
    shown = {"thumb": False}

    def render():
        shot_note.set_text(model.shot_note)
        status.set_text(model.status)
        signin.set_visible(not model.signed_in)
        signin.set_no_show_all(model.signed_in)
        if model.shot and not shown["thumb"]:
            try:
                loader = GdkPixbuf.PixbufLoader()
                loader.write(model.shot[0])
                loader.close()
                pb = loader.get_pixbuf()
                scale = min(220 / pb.get_width(), 124 / pb.get_height(), 1.0)
                thumb.set_from_pixbuf(pb.scale_simple(max(1, int(pb.get_width() * scale)),
                                                      max(1, int(pb.get_height() * scale)),
                                                      GdkPixbuf.InterpType.BILINEAR))
                shown["thumb"] = True
            except Exception:  # noqa: BLE001
                pass
        if model.sent:
            send_btn.set_sensitive(False)
            cancel_btn.set_label("Close")
            view.set_editable(False)
        else:
            send_btn.set_sensitive(model.signed_in and not model.busy and bool(model.shot))

    model.render = render

    def do_send(*_):
        start, end = buf.get_bounds()
        model.send(cat.get_active_id() or "bug", buf.get_text(start, end, True))

    send_btn.connect("clicked", do_send)
    cancel_btn.connect("clicked", lambda *_: win.destroy())
    alive = {"on": True}

    def pump():
        if not alive["on"]:
            return False
        model.pump()
        return True

    def destroyed(*_):
        alive["on"] = False
        model.shot = None

    win.connect("destroy", destroyed)
    render()
    revealed = {"on": False}

    def render_capture(initial=render):
        initial()
        if alive["on"] and model.capture_done and not revealed["on"]:
            revealed["on"] = True
            win.show_all()
            signin.set_visible(not model.signed_in)
            win.set_keep_above(True)
            win.present()

    model.render = render_capture
    model.capture(from_hotkey=from_hotkey)
    GLib.timeout_add(150, pump)
    return win, model


class BugLauncherLink:
    """Connects the launcher window (Tk or GTK) to the hotkey monitor, the IPC socket and the bug form."""

    def __init__(self, toolkit: str, window, schedule, get_server, pvp, default_username: str = ""):
        self.toolkit = toolkit
        self.window = window
        self.schedule = schedule  # schedule(ms, fn): call fn on the UI thread after ms
        self.get_server = get_server
        self.pvp = pvp
        self.default_username = default_username
        self.monitor = BugHotkeyMonitor(read_bug_key())
        self.ipc = BugIpcServer()
        self.ipc_ok = self.ipc.start()
        self.form = None
        self.status_label = None
        self.closed = False
        self.open_on_start = False

    def session(self):
        ctl = self.pvp
        if ctl is not None and getattr(ctl, "_token", ""):
            return ctl._token, ctl._base
        return "", ""

    def set_status(self, widget) -> None:
        self.status_label = widget
        self.refresh_status()

    def _set_text(self, text: str) -> None:
        if self.status_label is None:
            return
        if self.toolkit == "tk":
            self.status_label.configure(text=text)
        else:
            self.status_label.set_text(text)

    def refresh_status(self) -> None:
        self._set_text(self.monitor.describe())

    def set_key(self, key: str) -> None:
        if key in BUG_KEYS:
            write_bug_key(key)
            self.monitor.set_key(key)
            self.refresh_status()

    def open_form(self, *, from_hotkey: bool = False) -> None:
        if self.form is not None:
            try:
                if self.toolkit == "tk":
                    if self.form.winfo_exists():
                        self.form.lift()
                        self.form.attributes("-topmost", True)
                        return
                else:
                    self.form.present()
                    return
            except Exception:  # noqa: BLE001
                pass
            self.form = None
        try:
            if self.toolkit == "tk":
                win, _model = open_bug_form_tk(self.window, self.get_server, self.session, self.default_username,
                                         from_hotkey=from_hotkey)
            else:
                win, _model = open_bug_form_gtk(self.window, self.get_server, self.session, self.default_username,
                                         from_hotkey=from_hotkey)
        except Exception:  # noqa: BLE001
            return
        self.form = win

        def gone(*args):
            if args and self.toolkit == "tk" and args[0].widget is not win:
                return
            if self.form is win:
                self.form = None

        if self.toolkit == "tk":
            win.bind("<Destroy>", gone, add="+")
        else:
            win.connect("destroy", gone)

    def tick(self) -> None:
        if self.closed:
            return
        try:
            if self.monitor.tick():
                self.open_form(from_hotkey=True)
            while self.ipc.take():
                self.open_form()
            self.refresh_status()
        except Exception:  # noqa: BLE001
            pass
        self.schedule(700, self.tick)

    def start(self) -> None:
        self.schedule(700, self.tick)
        if self.open_on_start:
            self.schedule(300, self.open_form)

    def close(self) -> None:
        self.closed = True
        self.monitor.close()
        self.ipc.close()


def run_bug_report_command() -> int:
    """--bug-report: ask the running launcher to open the form, otherwise open a standalone form."""
    if bug_ipc_notify():
        return 0
    server = configured_server_base()
    username = read_config().get("USERNAME", "")
    try:
        import tkinter  # noqa: F401
        win, _model = open_bug_form_tk(None, lambda: server, lambda: ("", ""), username)
        win.mainloop()
        return 0
    except ImportError:
        pass
    try:
        import gi
        gi.require_version("Gtk", "3.0")
        from gi.repository import Gtk
        win, _model = open_bug_form_gtk(None, lambda: server, lambda: ("", ""), username)
        win.connect("destroy", lambda *_: Gtk.main_quit())
        Gtk.main()
        return 0
    except Exception as ex:  # noqa: BLE001
        print(f"Cannot open the bug report form: {ex}", file=sys.stderr)
        return 1


def bug_selftest() -> list[str]:
    """Offline checks for bug reports: body, size cap, paths, replies, IPC, screenshot tool choice."""
    failures: list[str] = []

    def check(cond, name: str) -> None:
        print(("PASS" if cond else "FAIL") + " bug " + name)
        if not cond:
            failures.append(name)

    png = encode_png_rgb(4, 3, [bytes([255, 0, 0] * 4)] * 3)
    body = build_bug_report_body("quest", "  Door stuck  ", png, "image/png")
    doc = _json.loads(body)
    check(sorted(doc) == ["category", "client", "description", "screenshot"], "body has exactly the accepted keys")
    check(doc["category"] == "quest" and doc["description"] == "Door stuck", "category and trimmed description")
    check(doc["screenshot"] == {"mime": "image/png", "data": _b64.b64encode(png).decode("ascii")}, "screenshot mime and base64")
    check(doc["client"] == {"launcherVersion": "1.0.0", "launcherKind": "linux-guest", "clientBuild": "22469132"},
          "client context with launcherKind linux-guest")
    check(_json.loads(build_bug_report_body("nope", "x", png, "image/png"))["category"] == "other", "unknown category becomes other")
    check(len(_json.loads(build_bug_report_body("bug", "a" * 4500, png, "image/png"))["description"]) == 4000,
          "description capped at 4000")
    check(not bug_looks_like_path(body.decode("utf-8")), "body contains no file path")
    check(bug_looks_like_path("see C:\\Games\\x") and bug_looks_like_path("\\\\srv\\share") and not bug_looks_like_path("ratio 3:4"),
          "path detection")
    req = build_bug_report_request("http://127.0.0.1:32200", "tok", body)
    hdrs = {k.lower(): v for k, v in req.header_items()} if req else {}
    check(req is not None and req.get_method() == "POST" and req.full_url.endswith("/v1/bugreports")
          and hdrs.get("x-soulwarden-session") == "tok", "request uses POST /v1/bugreports with the session header")
    check(build_bug_report_request("http://127.0.0.1:32200", "", body) is None, "no request without a session")

    # Size cap.
    small = fit_screenshot(png)
    check(small is not None and small[0] == png and small[1] == "image/png", "small PNG kept as is")
    import random
    rnd = random.Random(19)
    w, h = 3840, 2160
    rows = [bytes(rnd.getrandbits(8) for _ in range(w * 3)) for _ in range(h)]
    big = encode_png_rgb(w, h, rows)
    check(len(big) > BUG_TARGET_BYTES, "test 4K noise PNG is over 2.5 MiB")
    fitted = fit_screenshot(big, convert=lambda *a: None)
    dec = decode_png(fitted[0]) if fitted else None
    check(fitted is not None and len(fitted[0]) <= BUG_TARGET_BYTES and dec is not None and dec[0] <= BUG_MAX_WIDTH,
          f"4K noise capped without ImageMagick: {dec[0] if dec else '?'} px, {len(fitted[0]) if fitted else '?'} bytes")
    calls = []

    def fake_convert(data, width, quality):
        calls.append((width, quality))
        return b"\xff\xd8" + b"j" * (3_000_000 if quality > 75 else 900_000)

    fitted2 = fit_screenshot(big, convert=fake_convert)
    check(fitted2 is not None and fitted2[1] == "image/jpeg" and len(fitted2[0]) <= BUG_TARGET_BYTES
          and calls[:2] == [(2560, 85), (2560, 75)], "ImageMagick path lowers quality from 85 until under the cap")
    check(decode_png(png) == (4, 3, [bytes([255, 0, 0] * 4)] * 3), "PNG decoder round trip")

    # Replies.
    r = parse_bug_report_response(201, '{"ok":true,"id":"20261229-010203-abc123"}')
    check(r["ok"] and "20261229-010203-abc123" in r["message"], "201 shows report id")
    check("sign in again" in parse_bug_report_response(401, "")["message"], "401 asks to sign in again")
    check("too large" in parse_bug_report_response(413, "")["message"], "413 too large")
    check("3 minutes" in parse_bug_report_response(429, "", "125")["message"], "429 shows wait time from Retry-After")
    check("storage" in parse_bug_report_response(507, "")["message"], "507 storage full")
    shot, note = prepare_bug_screenshot(capture=lambda: (None, ""))
    check(shot is None and "text-only" in note, "no screenshot: text-only report is allowed")
    text_body = _json.loads(build_bug_report_body("bug", "Door stuck", None, ""))
    check("screenshot" not in text_body and sorted(text_body) == ["category", "client", "description"], "text-only body omits screenshot")
    check("--bug-report" in bug_report_command() and bug_report_command().startswith("python3 "), "fallback command is exact")

    # Screenshot tool selection (mocked).
    check(screenshot_tools(which=lambda n: "/usr/bin/" + n if n in ("scrot", "import") else None)
          == ["scrot", "import", "xgetimage"], "tool order keeps grim first when present, XGetImage last")
    check(screenshot_tools(which=lambda n: None) == ["xgetimage"], "XGetImage fallback when no tool is installed")
    tried = []

    def runner(cmd, out):
        tried.append(cmd[0])
        if cmd[0] == "scrot":
            with open(out, "wb") as f:
                f.write(png)
            return True
        return False

    data, tool = capture_screenshot(tools=["grim", "scrot", "xgetimage"], runner=runner,
                                    xget=lambda w: None, game_window=lambda: (0, None))
    check(data == png and tool == "scrot" and tried == ["grim", "scrot"], "falls through failing tools to the next")
    data, tool = capture_screenshot(tools=["grim", "xgetimage"], runner=lambda c, o: False,
                                    xget=lambda w: png, game_window=lambda: (0, None))
    check(data == png and tool == "xgetimage", "XGetImage used when tools fail")
    data, tool = capture_screenshot(tools=["grim"], runner=lambda c, o: False, xget=lambda w: None,
                                    game_window=lambda: (0, None))
    check(data is None, "no capture returns nothing")
    def scrot_commands(hotkey, window, fail_targeted=False):
        cmds = []

        def record(cmd, out):
            cmds.append(cmd[:-1])
            if fail_targeted and cmd[:-1] != ["scrot", "-o"]:
                return False
            with open(out, "wb") as f:
                f.write(png)
            return True

        g = globals()
        original = g["capture_screenshot"]

        def mocked(from_hotkey=False):
            return original(tools=["scrot"], runner=record, xget=lambda w: None, game_window=lambda: window,
                            from_hotkey=from_hotkey)

        g["capture_screenshot"] = mocked
        try:
            model = BugFormModel(lambda: "", lambda: ("", ""), threaded=False)
            if hotkey:
                model.capture(from_hotkey=True)
            else:
                model.capture()
        finally:
            g["capture_screenshot"] = original
        return cmds

    game = (12345, (10, 20, 640, 480))
    full = [["scrot", "-o"]]
    check(scrot_commands(True, game) == [["scrot", "-o", "-u"]], "hotkey capture uses scrot -u (focused window)")
    check(scrot_commands(False, game) == [["scrot", "-o", "-a", "10,20,640,480"]],
          "button and --bug-report capture the matched game window, never the focused launcher")
    check(scrot_commands(False, (0, None)) == full and scrot_commands(False, (12345, None)) == full
          and scrot_commands(False, game, fail_targeted=True)[-1] == full[0],
          "button and --bug-report fall back to full screen without using the focused window")

    triggers = []

    class FakeMonitor:
        def tick(self):
            return True

    class FakeIpc:
        def __init__(self):
            self.pending = 0

        def take(self):
            if self.pending:
                self.pending = 0
                return True
            return False

    g = globals()
    opened = []
    saved = {name: g[name] for name in ("open_bug_form_tk", "open_bug_form_gtk")}

    class FakeWindow:
        def bind(self, *_a, **_k):
            pass

        def connect(self, *_a, **_k):
            pass

    def fake_open(*_a, **kw):
        opened.append(kw.get("from_hotkey", False))
        return FakeWindow(), None

    try:
        for toolkit in ("tk", "gtk"):
            g["open_bug_form_tk"] = g["open_bug_form_gtk"] = fake_open
            link = BugLauncherLink.__new__(BugLauncherLink)
            link.toolkit = toolkit
            link.closed = False
            link.form = None
            link.window = None
            link.get_server = lambda: ""
            link.pvp = None
            link.default_username = ""
            link.monitor = FakeMonitor()
            link.ipc = FakeIpc()
            link.schedule = lambda *_a: None
            link.refresh_status = lambda: None
            opened.clear()
            link.tick()
            link.form = None
            link.open_form()
            link.form = None
            link.monitor = type("NoKey", (), {"tick": lambda self: False})()
            link.ipc.pending = 1
            link.tick()
            triggers.append(list(opened))
    finally:
        g.update(saved)
    check(triggers == [[True, False, False], [True, False, False]],
          "Tk and GTK mark only the hotkey capture as hotkey-triggered (button and IPC do not)")
    leftovers = [n for n in os.listdir(bug_temp_dir()) if n.startswith("soulwarden-bug-")]
    check(not leftovers, "temporary capture folders deleted")

    # Game detection from a fake /proc.
    with _tempfile.TemporaryDirectory() as proc:
        for pid, cmd in (("101", b"Z:\\games\\Bin64\\NewWorld.exe\x00-foo"), ("102", b"/usr/bin/bash\x00"), ("abc", b"x")):
            os.makedirs(os.path.join(proc, pid))
            with open(os.path.join(proc, pid, "cmdline"), "wb") as f:
                f.write(cmd)
        check(find_game_processes(proc) == [101], "game detected by NewWorld.exe in /proc cmdline")

    # Hotkey monitor grabs only while the game runs.
    class FakeHotkey:
        error = ""
        def __init__(self, ok=True):
            self.ok, self.grabbed, self.press = ok, False, False
        def grab(self, key):
            self.grabbed = self.ok
            return self.ok
        def ungrab(self):
            self.grabbed = False
        def pressed(self):
            p, self.press = self.press, False
            return p
        def close(self):
            self.grabbed = False

    state = {"game": False}
    fk = FakeHotkey()
    mon = BugHotkeyMonitor("F12", hotkey=fk, game_check=lambda: state["game"])
    mon.tick()
    check(not fk.grabbed, "no grab while the game is not running")
    state["game"] = True
    mon.tick()
    fk.press = True
    check(fk.grabbed and mon.tick(), "grab while the game runs, key press reported")
    state["game"] = False
    mon.tick()
    check(not fk.grabbed, "ungrab when the game exits")
    bad = BugHotkeyMonitor("F12", hotkey=FakeHotkey(ok=False), game_check=lambda: True)
    bad.tick()
    check(bad.failed and "unavailable" in bad.describe() and "--bug-report" in bad.describe(), "failed grab shows fallback hint")

    # IPC for --bug-report.
    with _tempfile.TemporaryDirectory() as d:
        path = os.path.join(d, "bug.sock")
        srv = BugIpcServer(path)
        started = srv.start()
        mode = os.stat(path).st_mode & 0o777 if started else 0
        notified = bug_ipc_notify(path)
        _time.sleep(0.2)
        check(started and notified and srv.take() and not srv.take(), "IPC delivers --bug-report to the running launcher")
        check(mode == 0o600, "IPC socket is user-only (0600)")
        second = BugIpcServer(path)
        check(not second.start(), "second launcher does not take over the IPC socket")
        srv.close()
        check(not os.path.exists(path) and not bug_ipc_notify(path), "IPC socket removed on close; notify fails when none runs")
    return failures


def run_tk() -> None:
    import tkinter as tk
    from tkinter import filedialog, ttk

    cfg = read_config()

    root = tk.Tk()
    root.title(APP_TITLE)
    root.configure(bg=BG)
    # HiDPI: scale fonts/padding from the reported DPI (4K friendly).
    try:
        dpi = root.winfo_fpixels("1i")
    except tk.TclError:
        dpi = 96.0
    scale = max(1.0, min(3.0, dpi / 96.0))
    root.tk.call("tk", "scaling", dpi / 72.0)
    px = lambda n: int(round(n * scale))
    root.geometry(f"{px(980)}x{px(760)}")
    root.minsize(px(820), px(640))
    # Open maximized / fit to screen; the geometry above is the restore size.
    def _maximize_tk() -> None:
        try:
            root.state("zoomed")  # Windows, and Tk on X11 that supports it
            return
        except tk.TclError:
            pass
        try:
            root.attributes("-zoomed", True)  # X11 window managers
            return
        except tk.TclError:
            pass
        try:  # last resort: fill the screen work area
            root.geometry(f"{root.winfo_screenwidth()}x{root.winfo_screenheight()}+0+0")
        except tk.TclError:
            pass
    root.after_idle(_maximize_tk)

    base_font = ("Noto Sans", 11)
    title_font = ("Noto Sans", 20, "bold")
    head_font = ("Noto Sans", 10, "bold")

    style = ttk.Style(root)
    try:
        style.theme_use("clam")
    except tk.TclError:
        pass
    style.configure(".", background=BG, foreground=TEXT, fieldbackground=CARD2, font=base_font)
    style.configure("TFrame", background=BG)
    style.configure("Card.TFrame", background=CARD)
    style.configure("TLabel", background=CARD, foreground=TEXT)
    style.configure("Muted.TLabel", background=CARD, foreground=MUTED)
    style.configure("Head.TLabel", background=CARD, foreground=GOLD, font=head_font)
    style.configure("Bg.TLabel", background=BG, foreground=TEXT)
    style.configure("Title.TLabel", background=BG, foreground=GOLD, font=title_font)
    style.configure("Sub.TLabel", background=BG, foreground=MUTED)
    style.configure("TEntry", fieldbackground=CARD2, foreground=TEXT, insertcolor=GOLD, bordercolor=BORDER, padding=px(6))
    style.configure("TCombobox", fieldbackground=CARD2, foreground=TEXT, background=CARD2, arrowcolor=GOLD, padding=px(4))
    style.map("TCombobox", fieldbackground=[("readonly", CARD2)], foreground=[("readonly", TEXT)])
    style.configure("TRadiobutton", background=CARD, foreground=TEXT, indicatorcolor=CARD2)
    style.map("TRadiobutton", background=[("active", CARD)], indicatorcolor=[("selected", GOLD)])
    style.configure("TCheckbutton", background=CARD, foreground=TEXT, indicatorcolor=CARD2)
    style.map("TCheckbutton", background=[("active", CARD)], indicatorcolor=[("selected", GOLD)])
    style.configure("Gold.TButton", background=GOLD, foreground="#14110A", font=("Noto Sans", 12, "bold"), padding=(px(18), px(10)), borderwidth=0)
    style.map("Gold.TButton", background=[("active", GOLD_HI), ("pressed", "#B8962E"), ("disabled", "#5A5236")])
    style.configure("Ghost.TButton", background=CARD2, foreground=TEXT, padding=(px(12), px(8)), borderwidth=1, bordercolor=BORDER)
    style.map("Ghost.TButton", background=[("active", "#252C3D"), ("pressed", "#202636")])

    log_q: queue.Queue[str] = queue.Queue()

    def log(msg: str) -> None:
        log_q.put(msg)

    engine = Engine(log)

    # Full-window canvas carries the Aeternum background; the UI sections are
    # placed on it as separate windows so the artwork shows between the cards.
    canvas = tk.Canvas(root, bg=BG, highlightthickness=0, bd=0)
    canvas.pack(fill="both", expand=True)
    bg_state: dict = {"photo": None, "item": None, "size": (0, 0), "native": None, "after": None}

    def _native_png():
        if bg_state["native"] is not None:
            return bg_state["native"]
        path = hero_image_path()
        if path is None or path.suffix.lower() != ".png":
            return None
        try:
            bg_state["native"] = tk.PhotoImage(file=str(path))
        except tk.TclError:
            bg_state["native"] = None
        return bg_state["native"]

    def paint_background(width: int, height: int) -> None:
        photo = None
        rgb = render_hero_rgb(width, height)
        if rgb is not None:
            try:
                from PIL import Image, ImageTk
                photo = ImageTk.PhotoImage(Image.frombytes("RGB", (width, height), rgb))
            except Exception:  # noqa: BLE001
                photo = None
        if photo is None:
            native = _native_png()
            if native is not None:
                # No Pillow: integer zoom/subsample only, centered crop.
                iw, ih = native.width(), native.height()
                if iw * height >= ih * width:  # image relatively wider -> fit height
                    if ih >= height:
                        photo = native.subsample(max(1, ih // height))
                    else:
                        photo = native.zoom(max(1, height // ih))
                else:
                    if iw >= width:
                        photo = native.subsample(max(1, iw // width))
                    else:
                        photo = native.zoom(max(1, width // iw))
        bg_state["photo"] = photo  # keep a reference
        if photo is None:
            canvas.configure(bg=BG)
            if bg_state["item"] is not None:
                canvas.delete(bg_state["item"])
                bg_state["item"] = None
            return
        if bg_state["item"] is None:
            bg_state["item"] = canvas.create_image(width // 2, height // 2, image=photo, anchor="center")
            canvas.tag_lower(bg_state["item"])
        else:
            canvas.itemconfigure(bg_state["item"], image=photo)
            canvas.coords(bg_state["item"], width // 2, height // 2)
            canvas.tag_lower(bg_state["item"])

    header = tk.Frame(canvas, bg=BG)
    tk.Label(header, text="SOULWARDEN", bg=BG, fg=GOLD, font=title_font).pack(side="left")
    tk.Label(header, text="   COMMUNITY EDITION", bg=BG, fg=GOLD_HI, font=("Noto Sans", 11, "bold")).pack(side="left", pady=(px(10), 0))
    tk.Label(header, text="    ·    Linux · Steam-free · New World build 22469132", bg=BG, fg="#C3C8D2", font=base_font).pack(side="left", pady=(px(10), 0))
    status_pill = tk.Label(header, text="  Checking…  ", bg=CARD2, fg=MUTED, font=("Noto Sans", 10, "bold"), padx=px(10), pady=px(4))
    status_pill.pack(side="right")

    def card(title):
        f = tk.Frame(canvas, bg=CARD, highlightbackground=BORDER, highlightthickness=1, padx=px(14), pady=px(12))
        ttk.Label(f, text=title, style="Head.TLabel").pack(anchor="w", pady=(0, px(8)))
        return f

    # Server
    c_server = card("SERVER")
    mode_var = tk.StringVar(value=cfg.get("MODE", "lan") if cfg.get("MODE", "lan") in ("lan", "tailscale", "custom") else "lan")
    custom_var = tk.StringVar(value=cfg.get("SERVER", ""))
    row = ttk.Frame(c_server, style="Card.TFrame"); row.pack(fill="x")
    for label, val in (("LAN  " + LAN, "lan"), ("Tailscale  " + TAILSCALE, "tailscale"), ("Custom", "custom")):
        ttk.Radiobutton(row, text=label, value=val, variable=mode_var).pack(anchor="w", pady=px(2))
    crow = ttk.Frame(c_server, style="Card.TFrame"); crow.pack(fill="x", pady=(px(6), 0))
    ttk.Label(crow, text="Custom URL / host:port", style="Muted.TLabel").pack(anchor="w")
    custom_entry = ttk.Entry(crow, textvariable=custom_var)
    custom_entry.pack(fill="x", pady=(px(2), px(6)))
    ttk.Button(crow, text="Check Server", style="Ghost.TButton", command=lambda: check_server()).pack(anchor="e")

    # Account
    c_acct = card("ACCOUNT")
    acct_mode = tk.StringVar(value="guest" if cfg.get("USERNAME") else "local")
    ttk.Radiobutton(c_acct, text="Guest Sign-In", value="guest", variable=acct_mode).pack(anchor="w")
    user_var = tk.StringVar(value=cfg.get("USERNAME", ""))
    pass_var = tk.StringVar(value="")
    name_var = tk.StringVar(value=cfg.get("DISPLAY_NAME", ""))
    grid = ttk.Frame(c_acct, style="Card.TFrame"); grid.pack(fill="x", pady=(px(4), px(6)))
    grid.columnconfigure(1, weight=1)
    ttk.Label(grid, text="Username", style="Muted.TLabel").grid(row=0, column=0, sticky="w", padx=(0, px(8)))
    ttk.Entry(grid, textvariable=user_var).grid(row=0, column=1, sticky="ew", pady=px(2))
    ttk.Label(grid, text="Password", style="Muted.TLabel").grid(row=1, column=0, sticky="w", padx=(0, px(8)))
    ttk.Entry(grid, textvariable=pass_var, show="•").grid(row=1, column=1, sticky="ew", pady=px(2))
    signin_status = ttk.Label(c_acct, text="Password is never saved.", style="Muted.TLabel")
    signin_status.pack(anchor="w")
    ttk.Button(c_acct, text="Sign In", style="Ghost.TButton", command=lambda: sign_in()).pack(anchor="e", pady=(px(4), px(8)))
    ttk.Radiobutton(c_acct, text="Local display name (no sign-in)", value="local", variable=acct_mode).pack(anchor="w")
    nrow = ttk.Frame(c_acct, style="Card.TFrame"); nrow.pack(fill="x", pady=(px(4), 0))
    ttk.Label(nrow, text="Display name", style="Muted.TLabel").pack(anchor="w")
    ttk.Entry(nrow, textvariable=name_var).pack(fill="x")

    # PvP Match (Phase 18C)
    c_pvp = card("PVP MATCH")
    pvp_row = ttk.Frame(c_pvp, style="Card.TFrame")
    pvp_row.pack(fill="x")
    pvp_user = tk.StringVar(value=cfg.get("USERNAME", ""))
    pvp_pass = tk.StringVar(value="")
    pvp_mode = tk.StringVar(value=PVP_MODES[0][1])
    ttk.Label(pvp_row, text="Username", style="Muted.TLabel").pack(side="left", padx=(0, px(6)))
    pvp_user_entry = ttk.Entry(pvp_row, textvariable=pvp_user, width=16)
    pvp_user_entry.pack(side="left", padx=(0, px(10)))
    ttk.Label(pvp_row, text="Password", style="Muted.TLabel").pack(side="left", padx=(0, px(6)))
    pvp_pass_entry = ttk.Entry(pvp_row, textvariable=pvp_pass, show="•", width=16)
    pvp_pass_entry.pack(side="left", padx=(0, px(10)))
    pvp_signin = ttk.Button(pvp_row, text="Sign In", style="Ghost.TButton", command=lambda: pvp_toggle_signin())
    pvp_signin.pack(side="left", padx=(0, px(10)))
    pvp_account = ttk.Label(pvp_row, text="", style="Muted.TLabel")
    pvp_account.pack(side="left")

    pvp_actions = ttk.Frame(c_pvp, style="Card.TFrame")
    pvp_actions.pack(fill="x", pady=(px(8), 0))
    ttk.Label(pvp_actions, text="Mode", style="Muted.TLabel").pack(side="left", padx=(0, px(6)))
    pvp_mode_combo = ttk.Combobox(pvp_actions, textvariable=pvp_mode, state="readonly", width=20,
                                  values=[label for _key, label in PVP_MODES])
    pvp_mode_combo.current(0)
    pvp_mode_combo.pack(side="left", padx=(0, px(10)))
    pvp_join = ttk.Button(pvp_actions, text="Join match", style="Ghost.TButton",
                          command=lambda: pvp_ctl.request("join", PVP_MODES[max(0, pvp_mode_combo.current())][0]))
    pvp_join.pack(side="left", padx=(0, px(8)))
    pvp_leave = ttk.Button(pvp_actions, text="Leave", style="Ghost.TButton",
                           command=lambda: pvp_ctl.request("leave"))
    pvp_leave.pack(side="left", padx=(0, px(12)))
    pvp_flag = tk.BooleanVar(value=False)
    pvp_flag_box = ttk.Checkbutton(pvp_actions, text="PvP flag", variable=pvp_flag,
                                   command=lambda: pvp_ctl.request("flag_on" if pvp_flag.get() else "flag_off"))
    pvp_flag_box.pack(side="left")
    pvp_status = ttk.Label(c_pvp, text=PVP_SIGNED_OUT, style="TLabel", wraplength=px(740), justify="left")
    pvp_status.pack(anchor="w", fill="x", pady=(px(8), 0))

    def pvp_render():
        signed = pvp_ctl.signed_in
        pvp_status.configure(text=pvp_ctl.status)
        pvp_account.configure(text=("Signed in as " + pvp_ctl.username) if signed else "")
        pvp_signin.configure(text="Sign Out" if signed else "Sign In",
                             state="normal" if signed or not pvp_ctl.busy else "disabled")
        for entry in (pvp_user_entry, pvp_pass_entry):
            entry.configure(state="disabled" if signed else "normal")
        for b in (pvp_join, pvp_leave):
            b.configure(state="normal" if signed and not pvp_ctl.busy else "disabled")
        pvp_flag.set(bool(getattr(pvp_ctl, "flag_on", False)) if signed else False)
        pvp_flag_box.configure(state="normal" if signed and not pvp_ctl.busy else "disabled")

    def pvp_tk_visible() -> bool:
        return (root.state() not in ("iconic", "withdrawn") and bool(root.winfo_viewable())
                and bool(c_pvp.winfo_viewable()))

    pvp_ctl = PvpController(lambda: server_base_from(mode_var.get(), custom_var.get()), pvp_render, pvp_tk_visible)

    def pvp_toggle_signin():
        if pvp_ctl.signed_in:
            pvp_ctl.logout()
            return
        username = pvp_user.get().strip() or user_var.get().strip()
        if username and not pvp_user.get().strip():
            pvp_user.set(username)
        password = pvp_pass.get()
        if pvp_ctl.login(username, password):
            pvp_pass.set("")

    pvp_render()

    # Trading Post & Storage (Phase 20C)
    c_trade = card("TRADING POST & STORAGE")
    trade_row = ttk.Frame(c_trade, style="Card.TFrame")
    trade_row.pack(fill="x")
    ttk.Button(trade_row, text="Open Trading Post & Storage", style="Ghost.TButton",
               command=lambda: open_trade_window_tk(root, TradeSession(pvp_ctl))).pack(side="left", padx=(0, px(12)))
    ttk.Label(trade_row, text="Buy and sell on the Trading Post, and deposit or withdraw storage, for your own character. "
              "Sign in with the PvP MATCH panel and log into the game world first.",
              style="Muted.TLabel", wraplength=px(740), justify="left").pack(side="left", fill="x", expand=True)

    # Bug report (Phase 19C)
    c_bug = card("BUG REPORT")
    bug_row = ttk.Frame(c_bug, style="Card.TFrame")
    bug_row.pack(fill="x")
    ttk.Button(bug_row, text="Report a bug", style="Ghost.TButton",
               command=lambda: bug_link_tk.open_form()).pack(side="left", padx=(0, px(12)))
    ttk.Label(bug_row, text="Hotkey", style="Muted.TLabel").pack(side="left", padx=(0, px(6)))
    bug_key_var = tk.StringVar(value=read_bug_key())
    bug_key_combo = ttk.Combobox(bug_row, textvariable=bug_key_var, state="readonly", width=10, values=list(BUG_KEYS))
    bug_key_combo.pack(side="left")
    bug_status = ttk.Label(c_bug, text="", style="TLabel", wraplength=px(740), justify="left")
    bug_status.pack(anchor="w", fill="x", pady=(px(6), 0))
    ttk.Label(c_bug, text="The hotkey works while the game is running. On pure Wayland without an XWayland grab it cannot be captured. Use Report a bug, or bind "
              "" + bug_report_command() + " to a desktop shortcut key.",
              style="Muted.TLabel", wraplength=px(740), justify="left").pack(anchor="w", fill="x")
    bug_link_tk = BugLauncherLink("tk", root, lambda ms, fn: root.after(ms, fn),
                                  lambda: server_base_from(mode_var.get(), custom_var.get()), pvp_ctl,
                                  cfg.get("USERNAME", ""))
    bug_link_tk.set_status(bug_status)
    bug_link_tk.open_on_start = "--bug-report" in sys.argv
    bug_key_combo.bind("<<ComboboxSelected>>", lambda _e: bug_link_tk.set_key(bug_key_var.get()))

    # Game folder
    c_game = card("GAME FOLDER")
    game_var = tk.StringVar(value=default_game_dir(cfg))
    game_status = ttk.Label(c_game, text="", style="Muted.TLabel")
    grow = ttk.Frame(c_game, style="Card.TFrame"); grow.pack(fill="x")
    ttk.Entry(grow, textvariable=game_var).pack(side="left", fill="x", expand=True)
    def browse_game():
        d = filedialog.askdirectory(title="Select the New World build 22469132 folder", initialdir=game_var.get() or str(HERE))
        if d:
            game_var.set(d)
    ttk.Button(grow, text="Browse…", style="Ghost.TButton", command=browse_game).pack(side="left", padx=(px(6), 0))
    game_status.pack(anchor="w", pady=(px(6), 0))

    def refresh_game(*_):
        p = Path(game_var.get()) / "Bin64" / "NewWorld.exe" if game_var.get() else None
        if p and p.is_file():
            hook = Path(game_var.get()) / "Bin64" / "steam_api64.dll"
            game_status.configure(text="Bin64/NewWorld.exe found" + ("  ·  steam_api64.dll present" if hook.is_file() else ""), foreground=OK)
        else:
            game_status.configure(text="Bin64/NewWorld.exe not found in this folder", foreground=BAD)
    game_var.trace_add("write", refresh_game)
    refresh_game()

    # Runtime
    c_rt = card("PROTON RUNTIME")
    runtimes = detect_runtimes()
    labels = [l for l, _ in runtimes]
    rt_var = tk.StringVar()
    saved_proton = cfg.get("PROTON", "auto") or "auto"
    chosen = next((l for l, v in runtimes if v == saved_proton), labels[0])
    rt_var.set(chosen)
    rt_combo = ttk.Combobox(c_rt, textvariable=rt_var, values=labels, state="readonly")
    rt_combo.pack(fill="x")
    custom_rt = tk.StringVar(value=saved_proton if saved_proton not in ("auto", "bundled", "cachyos") and not any(v == saved_proton for _, v in runtimes) else "")
    if saved_proton not in ("auto", "bundled") and any(v == saved_proton for _, v in runtimes):
        pass
    elif saved_proton not in ("auto", "bundled", "cachyos", ""):
        rt_var.set("Custom folder...")
        custom_rt.set(saved_proton)
    ttk.Label(c_rt, text="Custom Proton folder (contains 'proton')", style="Muted.TLabel").pack(anchor="w", pady=(px(8), 0))
    rrow = ttk.Frame(c_rt, style="Card.TFrame"); rrow.pack(fill="x")
    ttk.Entry(rrow, textvariable=custom_rt).pack(side="left", fill="x", expand=True)
    def browse_rt():
        d = filedialog.askdirectory(title="Select a Proton folder")
        if d:
            custom_rt.set(d)
            rt_var.set("Custom folder...")
    ttk.Button(rrow, text="Browse…", style="Ghost.TButton", command=browse_rt).pack(side="left", padx=(px(6), 0))
    opts = ttk.Frame(c_rt, style="Card.TFrame"); opts.pack(fill="x", pady=(px(8), 0))
    gamemode = tk.BooleanVar(value=False)
    mangohud = tk.BooleanVar(value=False)
    gamescope = tk.BooleanVar(value=False)
    ttk.Checkbutton(opts, text="GameMode", variable=gamemode).pack(side="left", padx=(0, px(10)))
    ttk.Checkbutton(opts, text="MangoHud", variable=mangohud).pack(side="left", padx=(0, px(10)))
    ttk.Checkbutton(opts, text="Gamescope", variable=gamescope).pack(side="left")

    def proton_value() -> str:
        label = rt_var.get()
        val = next((v for l, v in runtimes if l == label), "auto")
        if val == "custom":
            return custom_rt.get().strip() or "auto"
        if label.startswith("System proton-cachyos") and val in ("auto",):
            return "cachyos"
        return val

    def common_args(include_password: bool) -> tuple[list[str], str | None]:
        args = ["--mode", mode_var.get()]
        if mode_var.get() == "custom":
            args += ["--server", custom_var.get().strip()]
        if game_var.get().strip():
            args += ["--game-dir", game_var.get().strip()]
        args += ["--proton", proton_value()]
        if name_var.get().strip():
            args += ["--display-name", name_var.get().strip()]
        pw = None
        if include_password and acct_mode.get() == "guest" and user_var.get().strip():
            args += ["--username", user_var.get().strip(), "--password-stdin"]
            pw = pass_var.get()
        elif acct_mode.get() == "local":
            args += ["--username", ""]
        if gamemode.get():
            args.append("--gamemode")
        if mangohud.get():
            args.append("--mangohud")
        if gamescope.get():
            args.append("--gamescope")
        return args, pw

    busy = {"on": False}

    def set_busy(on: bool):
        busy["on"] = on
        state = "disabled" if on else "normal"
        for b in (btn_launch, btn_stage):
            b.configure(state=state)

    def run_async(args, pw, done=None):
        if busy["on"]:
            return
        set_busy(True)
        def work():
            try:
                proc, out = engine.run(args, password=pw)
                rc = proc.returncode
            except Exception as ex:  # noqa: BLE001
                log(f"ERROR: {ex}")
                rc, out = 1, ""
            root.after(0, lambda: finish(rc, out, done))
        threading.Thread(target=work, daemon=True).start()

    def finish(rc, out, done):
        set_busy(False)
        if done:
            done(rc, out)

    def check_server():
        args = ["--check", "--no-save", "--mode", mode_var.get()]
        if mode_var.get() == "custom":
            args += ["--server", custom_var.get().strip()]
        def done(rc, out):
            if rc == 0:
                status_pill.configure(text="  ● Online  ", fg=OK)
            else:
                status_pill.configure(text="  ● Offline  ", fg=BAD)
        status_pill.configure(text="  Checking…  ", fg=MUTED)
        # status check should not be blocked by busy flag of launch; run directly
        def work():
            proc, out = engine.run(args)
            root.after(0, lambda: done(proc.returncode, out))
        threading.Thread(target=work, daemon=True).start()

    def sign_in():
        if not user_var.get().strip() or not pass_var.get():
            signin_status.configure(text="Enter both username and password.", foreground=WARN)
            return
        acct_mode.set("guest")
        args, pw = common_args(True)
        args = ["--dry-run", "--no-save", *args]
        def done(rc, out):
            if "Signed in as" in out:
                line = next((l for l in out.splitlines() if l.startswith("Signed in as")), "Signed in.")
                signin_status.configure(text=line, foreground=OK)
            elif "Guest sign-in failed" in out or rc != 0:
                line = next((l for l in out.splitlines() if "sign-in" in l.lower() or l.startswith("ERROR")), "Sign-in failed.")
                signin_status.configure(text=line, foreground=BAD)
            else:
                signin_status.configure(text="Sign-in did not complete.", foreground=WARN)
            if "Signed in as" in out:
                auto_update("after sign-in")
        signin_status.configure(text="Signing in…", foreground=MUTED)
        run_async(args, pw, done)

    def stage():
        args, pw = common_args(True)
        run_async(["--stage-only", *args], pw)

    def launch():
        args, pw = common_args(True)
        if busy["on"]:
            return
        set_busy(True)
        def work():
            # Stage + validate first (dry run), then start the game detached.
            proc, out = engine.run(["--dry-run", *args], password=pw)
            if proc.returncode != 0:
                root.after(0, lambda: set_busy(False))
                return
            launch_args, pw2 = common_args(True)
            engine.run(launch_args, password=pw2, wait=False)
            root.after(0, lambda: set_busy(False))
        threading.Thread(target=work, daemon=True).start()

    def open_prefix():
        game = game_var.get().strip()
        prefix = os.environ.get("SOULWARDEN_WINEPREFIX") or (str(Path(game) / ".soulwarden-wineprefix") if game else "")
        target = prefix if prefix and Path(prefix).exists() else str(LOG_DIR)
        Path(target).mkdir(parents=True, exist_ok=True)
        opener = shutil.which("xdg-open")
        if opener:
            subprocess.Popen([opener, target])
            log(f"Opened {target}")
        else:
            log(f"Folder: {target}")

    actions = tk.Frame(canvas, bg=BG)
    btn_launch = ttk.Button(actions, text="Launch Soulwarden", style="Gold.TButton", command=launch)
    btn_launch.pack(side="left")
    btn_stage = ttk.Button(actions, text="Verify & Stage Files", style="Ghost.TButton", command=stage)
    btn_stage.pack(side="left", padx=(px(10), 0))
    ttk.Button(actions, text="Open Wine Prefix / Logs", style="Ghost.TButton", command=open_prefix).pack(side="left", padx=(px(10), 0))
    btn_prereq = ttk.Button(actions, text="Install Prerequisites", style="Ghost.TButton", command=lambda: prereqs())
    btn_prereq.pack(side="left", padx=(px(10), 0))

    prereq_busy = {"on": False}

    def prereqs():
        if prereq_busy["on"]:
            return
        prereq_busy["on"] = True
        btn_prereq.configure(state="disabled")
        def work():
            try:
                install_prereqs(log)
            except Exception as ex:  # noqa: BLE001
                log(f"ERROR: {ex}")
            def done():
                prereq_busy["on"] = False
                btn_prereq.configure(state="normal")
            root.after(0, done)
        threading.Thread(target=work, daemon=True).start()

    log_frame = tk.Frame(canvas, bg=CARD, highlightbackground=BORDER, highlightthickness=1)
    text = tk.Text(log_frame, bg="#0A0C10", fg=TEXT, insertbackground=GOLD, relief="flat", height=10,
                   font=("Noto Sans Mono", 10), wrap="word", padx=px(10), pady=px(8))
    scroll = ttk.Scrollbar(log_frame, command=text.yview)
    text.configure(yscrollcommand=scroll.set)
    scroll.pack(side="right", fill="y")
    text.pack(side="left", fill="both", expand=True)
    text.configure(state="disabled")

    def drain():
        try:
            while True:
                line = log_q.get_nowait()
                text.configure(state="normal")
                text.insert("end", line + "\n")
                text.see("end")
                text.configure(state="disabled")
        except queue.Empty:
            pass
        root.after(120, drain)

    placed = {
        "header": canvas.create_window(0, 0, window=header, anchor="nw"),
        "server": canvas.create_window(0, 0, window=c_server, anchor="nw"),
        "acct": canvas.create_window(0, 0, window=c_acct, anchor="nw"),
        "game": canvas.create_window(0, 0, window=c_game, anchor="nw"),
        "rt": canvas.create_window(0, 0, window=c_rt, anchor="nw"),
        "pvp": canvas.create_window(0, 0, window=c_pvp, anchor="nw"),
        "trade": canvas.create_window(0, 0, window=c_trade, anchor="nw"),
        "bug": canvas.create_window(0, 0, window=c_bug, anchor="nw"),
        "actions": canvas.create_window(0, 0, window=actions, anchor="nw"),
        "log": canvas.create_window(0, 0, window=log_frame, anchor="nw"),
    }

    def layout(_event=None) -> None:
        width = max(1, canvas.winfo_width())
        height = max(1, canvas.winfo_height())
        if bg_state["size"] != (width, height):
            bg_state["size"] = (width, height)
            paint_background(width, height)
        margin = px(24)
        gap = px(14)
        content_w = min(width - 2 * margin, px(1320))
        content_w = max(content_w, px(400))
        x0 = (width - content_w) // 2
        col_w = (content_w - gap) // 2

        header.update_idletasks()
        actions.update_idletasks()
        head_h = header.winfo_reqheight()
        act_h = actions.winfo_reqheight()
        y = margin
        canvas.coords(placed["header"], x0, y)
        canvas.itemconfigure(placed["header"], width=content_w, height=head_h)
        y += head_h + px(14)

        row1_h = max(c_server.winfo_reqheight(), c_acct.winfo_reqheight())
        row2_h = max(c_game.winfo_reqheight(), c_rt.winfo_reqheight())
        canvas.coords(placed["server"], x0, y)
        canvas.itemconfigure(placed["server"], width=col_w, height=row1_h)
        canvas.coords(placed["acct"], x0 + col_w + gap, y)
        canvas.itemconfigure(placed["acct"], width=col_w, height=row1_h)
        y += row1_h + gap
        canvas.coords(placed["game"], x0, y)
        canvas.itemconfigure(placed["game"], width=col_w, height=row2_h)
        canvas.coords(placed["rt"], x0 + col_w + gap, y)
        canvas.itemconfigure(placed["rt"], width=col_w, height=row2_h)
        y += row2_h + gap

        c_pvp.update_idletasks()
        pvp_status.configure(wraplength=max(px(300), content_w - px(32)))
        canvas.coords(placed["pvp"], x0, y)
        pvp_h = c_pvp.winfo_reqheight()
        canvas.itemconfigure(placed["pvp"], width=content_w, height=pvp_h)
        y += pvp_h + gap

        c_trade.update_idletasks()
        canvas.coords(placed["trade"], x0, y)
        trade_h = c_trade.winfo_reqheight()
        canvas.itemconfigure(placed["trade"], width=content_w, height=trade_h)
        y += trade_h + gap

        c_bug.update_idletasks()
        bug_status.configure(wraplength=max(px(300), content_w - px(32)))
        canvas.coords(placed["bug"], x0, y)
        bug_h = c_bug.winfo_reqheight()
        canvas.itemconfigure(placed["bug"], width=content_w, height=bug_h)
        y += bug_h + gap

        canvas.coords(placed["actions"], x0, y)
        canvas.itemconfigure(placed["actions"], width=content_w, height=act_h)
        y += act_h + gap

        log_h = max(px(120), height - y - margin)
        canvas.coords(placed["log"], x0, y)
        canvas.itemconfigure(placed["log"], width=content_w, height=log_h)
        if bg_state["item"] is not None:
            canvas.tag_lower(bg_state["item"])

    def on_canvas_resize(event) -> None:
        if bg_state["after"] is not None:
            root.after_cancel(bg_state["after"])
        bg_state["after"] = root.after(40, layout)

    canvas.bind("<Configure>", on_canvas_resize)
    root.after(80, layout)
    root.after(400, layout)

    def current_server_base() -> str:
        return server_base_from(mode_var.get(), custom_var.get())

    def offer_restart_tk():
        from tkinter import messagebox
        log("The launcher window was updated from the server. Restart to use the new version.")
        if messagebox.askyesno(APP_TITLE, "The launcher was updated from the server.\n\nRestart the launcher now to use the new version?"):
            restart_launcher()

    def auto_update(reason: str):
        base = current_server_base()
        game = game_var.get().strip()
        def work():
            res = sync_client_updates(base, game, log=lambda m: log_q.put(f"Update check ({reason}): {m}"))
            if res["gui_updated"]:
                root.after(0, offer_restart_tk)
        threading.Thread(target=work, daemon=True).start()

    log(APP_TITLE + " (Linux, Steam-free) ready. Settings: " + str(CONFIG_FILE))
    drain()
    root.after(300, check_server)
    root.after(900, lambda: auto_update("startup"))
    def pvp_pump_tk():
        if pvp_ctl.closed:
            return
        pvp_ctl.pump()
        root.after(150, pvp_pump_tk)

    def pvp_poll_tk():
        if pvp_ctl.closed:
            return
        pvp_ctl.poll()
        root.after(PVP_POLL_MS, pvp_poll_tk)

    def pvp_destroyed_tk(event):
        if event.widget is root:
            pvp_pass.set("")
            pvp_ctl.close()
            bug_link_tk.close()

    root.bind("<Destroy>", pvp_destroyed_tk, add="+")
    root.after(150, pvp_pump_tk)
    root.after(PVP_POLL_MS, pvp_poll_tk)
    bug_link_tk.start()

    root.mainloop()


def run_gtk() -> None:
    import gi
    gi.require_version("Gtk", "3.0")
    from gi.repository import Gtk, Gdk, GLib

    cfg = read_config()
    css = f"""
    window, .bg {{ background-color: {BG}; color: {TEXT}; }}
    .clear, .clear > box, box.clear {{ background-color: transparent; background-image: none; }}
    .scrim {{ background-color: rgba(8, 11, 16, 0.28); }}
    #sw-log-scroll, #sw-log-scroll viewport {{ background-color: transparent; background-image: none; border: 1px solid rgba(70, 80, 100, 0.7); }}
    #sw-log, #sw-log text {{ background-color: rgba(8, 10, 14, 0.55); }}
    .card {{ background-color: rgba(21, 25, 34, 0.86); border: 1px solid rgba(70, 80, 100, 0.85); border-radius: 10px; padding: 12px; }}
    .badge {{ color: {GOLD_HI}; font-weight: bold; font-size: 12px; }}
    .title {{ color: {GOLD}; font-size: 26px; font-weight: bold; }}
    .head {{ color: {GOLD}; font-weight: bold; font-size: 12px; }}
    .muted {{ color: {MUTED}; }}
    entry, combobox {{ background-color: {CARD2}; color: {TEXT}; border: 1px solid {BORDER}; border-radius: 6px; }}
    button {{ background-image: none; background-color: {CARD2}; color: {TEXT}; border: 1px solid {BORDER}; border-radius: 8px; padding: 8px 14px; }}
    button:hover {{ background-color: #252C3D; }}
    button.gold {{ background-color: {GOLD}; color: #14110A; font-weight: bold; border: none; padding: 10px 20px; }}
    button.gold:hover {{ background-color: {GOLD_HI}; }}
    scrolledwindow, scrolledwindow viewport, viewport, scrolledwindow > viewport {{ background-color: transparent; background-image: none; }}
    textview, textview text {{ background-color: rgba(8, 10, 14, 0.55); color: {TEXT}; font-family: monospace; }}
    radiobutton, checkbutton {{ color: {TEXT}; }}
    label {{ color: {TEXT}; }}
    """.encode()
    provider = Gtk.CssProvider()
    provider.load_from_data(css)
    Gtk.StyleContext.add_provider_for_screen(Gdk.Screen.get_default(), provider, Gtk.STYLE_PROVIDER_PRIORITY_APPLICATION)

    win = Gtk.Window(title=APP_TITLE)
    win.set_default_size(1000, 780)
    win.maximize()  # open maximized / fit to screen; default size is the restore size
    win.connect("destroy", Gtk.main_quit)

    overlay = Gtk.Overlay()
    win.add(overlay)
    # Gtk.Image + GdkPixbuf scaling: no pycairo / cairo foreign-struct dependency.
    hero_area = Gtk.Image()
    hero_area.set_halign(Gtk.Align.FILL)
    hero_area.set_valign(Gtk.Align.FILL)
    overlay.add(hero_area)
    hero_pix = {"pb": None, "size": (0, 0)}
    hero_file = hero_image_path()
    if hero_file is not None:
        try:
            from gi.repository import GdkPixbuf
            hero_pix["pb"] = GdkPixbuf.Pixbuf.new_from_file(str(hero_file))
        except Exception:  # noqa: BLE001
            hero_pix["pb"] = None  # graceful dark fallback

    def refresh_hero(widget, allocation):
        pb = hero_pix["pb"]
        w, h = int(allocation.width), int(allocation.height)
        if pb is None or w < 2 or h < 2 or hero_pix["size"] == (w, h):
            return
        hero_pix["size"] = (w, h)
        try:
            from gi.repository import GdkPixbuf
            left, top, crop_w, crop_h = _cover_box(pb.get_width(), pb.get_height(), w, h)
            scale = w / crop_w
            scaled_w = max(w, int(round(pb.get_width() * scale)))
            scaled_h = max(h, int(round(pb.get_height() * scale)))
            scaled = pb.scale_simple(scaled_w, scaled_h, GdkPixbuf.InterpType.BILINEAR)
            x = max(0, min(scaled_w - w, int(round(left * scale))))
            y = max(0, min(scaled_h - h, int(round(top * scale))))
            cropped = scaled.new_subpixbuf(x, y, w, h).copy()
            shade = GdkPixbuf.Pixbuf.new(GdkPixbuf.Colorspace.RGB, False, 8, w, h)
            shade.fill(0x0A0D13FF)
            # Dark atmospheric scrim (~45%) so text stays sharp over the art.
            shade.composite(cropped, 0, 0, w, h, 0, 0, 1.0, 1.0, GdkPixbuf.InterpType.NEAREST, 78)
            hero_area.set_from_pixbuf(cropped)
        except Exception:  # noqa: BLE001
            hero_pix["pb"] = None

    hero_area.connect("size-allocate", refresh_hero)
    scrim = Gtk.Box()
    scrim.get_style_context().add_class("scrim")
    overlay.add_overlay(scrim)

    outer = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=10, margin=18)
    outer.get_style_context().add_class("clear")
    overlay.add_overlay(outer)

    header = Gtk.Box(spacing=8)
    title = Gtk.Label(label="SOULWARDEN", xalign=0)
    title.get_style_context().add_class("title")
    badge = Gtk.Label(label="COMMUNITY EDITION", xalign=0)
    badge.get_style_context().add_class("badge")
    sub = Gtk.Label(label="  ·  Linux · Steam-free · New World build 22469132", xalign=0)
    sub.get_style_context().add_class("muted")
    pill = Gtk.Label(label="Checking…")
    header.pack_start(title, False, False, 0)
    header.pack_start(badge, False, False, 6)
    header.pack_start(sub, False, False, 0)
    header.pack_end(pill, False, False, 0)
    outer.pack_start(header, False, False, 0)

    grid = Gtk.Grid(column_spacing=12, row_spacing=12, column_homogeneous=True)
    outer.pack_start(grid, False, False, 0)

    def make_card(title_text):
        box = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=6)
        box.get_style_context().add_class("card")
        h = Gtk.Label(label=title_text, xalign=0)
        h.get_style_context().add_class("head")
        box.pack_start(h, False, False, 0)
        return box

    # Server
    c_server = make_card("SERVER")
    mode_lan = Gtk.RadioButton.new_with_label_from_widget(None, "LAN  " + LAN)
    mode_ts = Gtk.RadioButton.new_with_label_from_widget(mode_lan, "Tailscale  " + TAILSCALE)
    mode_cu = Gtk.RadioButton.new_with_label_from_widget(mode_lan, "Custom")
    saved_mode = cfg.get("MODE", "lan")
    {"lan": mode_lan, "tailscale": mode_ts, "custom": mode_cu}.get(saved_mode, mode_lan).set_active(True)
    for w in (mode_lan, mode_ts, mode_cu):
        c_server.pack_start(w, False, False, 0)
    custom_entry = Gtk.Entry()
    custom_entry.set_placeholder_text("Custom URL or host:port")
    custom_entry.set_text(cfg.get("SERVER", ""))
    c_server.pack_start(custom_entry, False, False, 0)
    btn_check = Gtk.Button(label="Check Server")
    c_server.pack_start(btn_check, False, False, 0)
    grid.attach(c_server, 0, 0, 1, 1)

    # Account
    c_acct = make_card("ACCOUNT")
    acct_guest = Gtk.RadioButton.new_with_label_from_widget(None, "Guest Sign-In")
    acct_local = Gtk.RadioButton.new_with_label_from_widget(acct_guest, "Local display name (no sign-in)")
    if cfg.get("USERNAME"):
        acct_guest.set_active(True)
    else:
        acct_local.set_active(True)
    c_acct.pack_start(acct_guest, False, False, 0)
    user_entry = Gtk.Entry(); user_entry.set_placeholder_text("Username"); user_entry.set_text(cfg.get("USERNAME", ""))
    pass_entry = Gtk.Entry(); pass_entry.set_placeholder_text("Password"); pass_entry.set_visibility(False)
    c_acct.pack_start(user_entry, False, False, 0)
    c_acct.pack_start(pass_entry, False, False, 0)
    signin_status = Gtk.Label(label="Password is never saved.", xalign=0)
    signin_status.get_style_context().add_class("muted")
    btn_signin = Gtk.Button(label="Sign In")
    c_acct.pack_start(btn_signin, False, False, 0)
    c_acct.pack_start(signin_status, False, False, 0)
    c_acct.pack_start(acct_local, False, False, 0)
    name_entry = Gtk.Entry(); name_entry.set_placeholder_text("Display name"); name_entry.set_text(cfg.get("DISPLAY_NAME", ""))
    c_acct.pack_start(name_entry, False, False, 0)
    grid.attach(c_acct, 1, 0, 1, 1)

    # Game
    c_game = make_card("GAME FOLDER")
    game_box = Gtk.Box(spacing=6)
    game_entry = Gtk.Entry(); game_entry.set_text(default_game_dir(cfg)); game_entry.set_hexpand(True)
    btn_browse = Gtk.Button(label="Browse…")
    game_box.pack_start(game_entry, True, True, 0)
    game_box.pack_start(btn_browse, False, False, 0)
    c_game.pack_start(game_box, False, False, 0)
    game_status = Gtk.Label(label="", xalign=0)
    c_game.pack_start(game_status, False, False, 0)
    grid.attach(c_game, 0, 1, 1, 1)

    # Runtime
    c_rt = make_card("PROTON RUNTIME")
    runtimes = detect_runtimes()
    combo = Gtk.ComboBoxText()
    for label, _ in runtimes:
        combo.append_text(label)
    saved_proton = cfg.get("PROTON", "auto") or "auto"
    idx = next((i for i, (_, v) in enumerate(runtimes) if v == saved_proton), 0)
    custom_rt = Gtk.Entry(); custom_rt.set_placeholder_text("Custom Proton folder")
    if saved_proton not in [v for _, v in runtimes] and saved_proton not in ("",):
        idx = next(i for i, (_, v) in enumerate(runtimes) if v == "custom")
        custom_rt.set_text(saved_proton)
    combo.set_active(idx)
    c_rt.pack_start(combo, False, False, 0)
    rt_box = Gtk.Box(spacing=6)
    btn_rt = Gtk.Button(label="Browse…")
    rt_box.pack_start(custom_rt, True, True, 0)
    rt_box.pack_start(btn_rt, False, False, 0)
    c_rt.pack_start(rt_box, False, False, 0)
    opt_box = Gtk.Box(spacing=12)
    chk_gm = Gtk.CheckButton(label="GameMode")
    chk_mh = Gtk.CheckButton(label="MangoHud")
    chk_gs = Gtk.CheckButton(label="Gamescope")
    for c in (chk_gm, chk_mh, chk_gs):
        opt_box.pack_start(c, False, False, 0)
    c_rt.pack_start(opt_box, False, False, 0)
    grid.attach(c_rt, 1, 1, 1, 1)

    # PvP Match (Phase 18C)
    c_pvp = make_card("PVP MATCH")
    pvp_row = Gtk.Box(orientation=Gtk.Orientation.HORIZONTAL, spacing=8)
    pvp_user = Gtk.Entry()
    pvp_user.set_placeholder_text("Username")
    pvp_user.set_text(cfg.get("USERNAME", ""))
    pvp_pass = Gtk.Entry()
    pvp_pass.set_placeholder_text("Password")
    pvp_pass.set_visibility(False)
    pvp_pass.set_input_purpose(Gtk.InputPurpose.PASSWORD)
    pvp_signin = Gtk.Button(label="Sign In")
    pvp_account = Gtk.Label(label="", xalign=0)
    pvp_account.get_style_context().add_class("muted")
    for w in (pvp_user, pvp_pass, pvp_signin, pvp_account):
        pvp_row.pack_start(w, False, False, 0)
    c_pvp.pack_start(pvp_row, False, False, 0)

    pvp_actions = Gtk.Box(orientation=Gtk.Orientation.HORIZONTAL, spacing=8)
    pvp_actions.pack_start(Gtk.Label(label="Mode", xalign=0), False, False, 0)
    pvp_mode_combo = Gtk.ComboBoxText()
    for pvp_key, pvp_label in PVP_MODES:
        pvp_mode_combo.append(pvp_key, pvp_label)
    pvp_mode_combo.set_active(0)
    pvp_join = Gtk.Button(label="Join match")
    pvp_leave = Gtk.Button(label="Leave")
    pvp_flag_box = Gtk.CheckButton(label="PvP flag")
    pvp_flag_sync = {"on": False}
    for w in (pvp_mode_combo, pvp_join, pvp_leave, pvp_flag_box):
        pvp_actions.pack_start(w, False, False, 0)
    c_pvp.pack_start(pvp_actions, False, False, 0)
    pvp_status = Gtk.Label(label=PVP_SIGNED_OUT, xalign=0)
    pvp_status.set_line_wrap(True)
    c_pvp.pack_start(pvp_status, False, False, 0)
    grid.attach(c_pvp, 0, 2, 2, 1)

    # Bug report (Phase 19C)
    # Trading Post & Storage (Phase 20C)
    c_trade = make_card("TRADING POST & STORAGE")
    trade_row = Gtk.Box(orientation=Gtk.Orientation.HORIZONTAL, spacing=8)
    trade_btn = Gtk.Button(label="Open Trading Post & Storage")
    trade_row.pack_start(trade_btn, False, False, 0)
    trade_hint = Gtk.Label(label="Buy and sell on the Trading Post, and deposit or withdraw storage, for your own character. Sign in with the PvP MATCH panel and log into the game world first.", xalign=0)
    trade_hint.set_line_wrap(True)
    trade_row.pack_start(trade_hint, True, True, 0)
    c_trade.pack_start(trade_row, False, False, 0)
    grid.attach(c_trade, 0, 4, 2, 1)
    trade_btn.connect("clicked", lambda *_: open_trade_window_gtk(win, TradeSession(pvp_gtk)))

    c_bug = make_card("BUG REPORT")
    bug_row = Gtk.Box(orientation=Gtk.Orientation.HORIZONTAL, spacing=8)
    bug_report_btn = Gtk.Button(label="Report a bug")
    bug_key_combo = Gtk.ComboBoxText()
    for bug_key in BUG_KEYS:
        bug_key_combo.append(bug_key, bug_key)
    bug_key_combo.set_active_id(read_bug_key())
    bug_row.pack_start(bug_report_btn, False, False, 0)
    bug_row.pack_start(Gtk.Label(label="Hotkey"), False, False, 0)
    bug_row.pack_start(bug_key_combo, False, False, 0)
    c_bug.pack_start(bug_row, False, False, 0)
    bug_status = Gtk.Label(label="", xalign=0)
    bug_status.set_line_wrap(True)
    c_bug.pack_start(bug_status, False, False, 0)
    bug_hint = Gtk.Label(label="The hotkey works while the game is running. On pure Wayland without an XWayland grab it cannot be captured. Use Report a bug, or bind " + bug_report_command() + " to a desktop shortcut key.", xalign=0)
    bug_hint.set_line_wrap(True)
    bug_hint.get_style_context().add_class("muted")
    c_bug.pack_start(bug_hint, False, False, 0)
    grid.attach(c_bug, 0, 3, 2, 1)

    actions = Gtk.Box(spacing=10)
    btn_launch = Gtk.Button(label="Launch Soulwarden")
    btn_launch.get_style_context().add_class("gold")
    btn_stage = Gtk.Button(label="Verify & Stage Files")
    btn_open = Gtk.Button(label="Open Wine Prefix / Logs")
    btn_prereq = Gtk.Button(label="Install Prerequisites")
    actions.pack_start(btn_launch, False, False, 0)
    actions.pack_start(btn_stage, False, False, 0)
    actions.pack_start(btn_open, False, False, 0)
    actions.pack_start(btn_prereq, False, False, 0)
    outer.pack_start(actions, False, False, 0)

    scroll = Gtk.ScrolledWindow()
    scroll.set_name("sw-log-scroll")
    scroll.set_min_content_height(180)
    view = Gtk.TextView(); view.set_name("sw-log"); view.set_editable(False); view.set_cursor_visible(False); view.set_wrap_mode(Gtk.WrapMode.WORD_CHAR)
    scroll.add(view)
    outer.pack_start(scroll, True, True, 0)
    buf = view.get_buffer()

    log_q: queue.Queue[str] = queue.Queue()

    def log(msg: str) -> None:
        log_q.put(msg)

    engine = Engine(log)

    def drain():
        try:
            while True:
                line = log_q.get_nowait()
                end = buf.get_end_iter()
                buf.insert(end, line + "\n")
                view.scroll_to_iter(buf.get_end_iter(), 0, False, 0, 0)
        except queue.Empty:
            pass
        return True
    GLib.timeout_add(120, drain)

    def refresh_game(*_):
        g = game_entry.get_text().strip()
        if g and (Path(g) / "Bin64" / "NewWorld.exe").is_file():
            game_status.set_markup(f'<span foreground="{OK}">Bin64/NewWorld.exe found</span>')
        else:
            game_status.set_markup(f'<span foreground="{BAD}">Bin64/NewWorld.exe not found in this folder</span>')
    game_entry.connect("changed", refresh_game)
    refresh_game()

    def choose_dir(entry, title):
        dlg = Gtk.FileChooserDialog(title=title, parent=win, action=Gtk.FileChooserAction.SELECT_FOLDER)
        dlg.add_buttons("Cancel", Gtk.ResponseType.CANCEL, "Select", Gtk.ResponseType.OK)
        if entry.get_text():
            dlg.set_current_folder(entry.get_text())
        if dlg.run() == Gtk.ResponseType.OK:
            entry.set_text(dlg.get_filename() or "")
        dlg.destroy()
    btn_browse.connect("clicked", lambda *_: choose_dir(game_entry, "Select the New World build 22469132 folder"))
    def browse_rt(*_):
        choose_dir(custom_rt, "Select a Proton folder")
        custom_rt_index = next(i for i, (_, v) in enumerate(runtimes) if v == "custom")
        combo.set_active(custom_rt_index)
    btn_rt.connect("clicked", browse_rt)

    def mode_value():
        if mode_ts.get_active():
            return "tailscale"
        if mode_cu.get_active():
            return "custom"
        return "lan"

    def proton_value():
        i = combo.get_active()
        val = runtimes[i][1] if i >= 0 else "auto"
        if val == "custom":
            return custom_rt.get_text().strip() or "auto"
        return val

    def common_args(include_password: bool):
        args = ["--mode", mode_value()]
        if mode_value() == "custom":
            args += ["--server", custom_entry.get_text().strip()]
        if game_entry.get_text().strip():
            args += ["--game-dir", game_entry.get_text().strip()]
        args += ["--proton", proton_value()]
        if name_entry.get_text().strip():
            args += ["--display-name", name_entry.get_text().strip()]
        pw = None
        if include_password and acct_guest.get_active() and user_entry.get_text().strip():
            args += ["--username", user_entry.get_text().strip(), "--password-stdin"]
            pw = pass_entry.get_text()
        if chk_gm.get_active():
            args.append("--gamemode")
        if chk_mh.get_active():
            args.append("--mangohud")
        if chk_gs.get_active():
            args.append("--gamescope")
        return args, pw

    busy = {"on": False}

    def set_busy(on):
        busy["on"] = on
        btn_launch.set_sensitive(not on)
        btn_stage.set_sensitive(not on)

    def run_async(args, pw, done=None):
        if busy["on"]:
            return
        set_busy(True)
        def work():
            try:
                proc, out = engine.run(args, password=pw)
                rc = proc.returncode
            except Exception as ex:  # noqa: BLE001
                log(f"ERROR: {ex}")
                rc, out = 1, ""
            GLib.idle_add(finish, rc, out, done)
        threading.Thread(target=work, daemon=True).start()

    def finish(rc, out, done):
        set_busy(False)
        if done:
            done(rc, out)
        return False

    def check_server(*_):
        args = ["--check", "--no-save", "--mode", mode_value()]
        if mode_value() == "custom":
            args += ["--server", custom_entry.get_text().strip()]
        pill.set_text("Checking…")
        def work():
            proc, _ = engine.run(args)
            def ui():
                if proc.returncode == 0:
                    pill.set_markup(f'<span foreground="{OK}">● Online</span>')
                else:
                    pill.set_markup(f'<span foreground="{BAD}">● Offline</span>')
                return False
            GLib.idle_add(ui)
        threading.Thread(target=work, daemon=True).start()
    btn_check.connect("clicked", check_server)

    def sign_in(*_):
        if not user_entry.get_text().strip() or not pass_entry.get_text():
            signin_status.set_text("Enter both username and password.")
            return
        acct_guest.set_active(True)
        args, pw = common_args(True)
        def done(rc, out):
            if "Signed in as" in out:
                line = next((l for l in out.splitlines() if l.startswith("Signed in as")), "Signed in.")
                signin_status.set_markup(f'<span foreground="{OK}">{GLib.markup_escape_text(line)}</span>')
            else:
                line = next((l for l in out.splitlines() if "sign-in" in l.lower() or l.startswith("ERROR")), "Sign-in failed.")
                signin_status.set_markup(f'<span foreground="{BAD}">{GLib.markup_escape_text(line)}</span>')
            if "Signed in as" in out:
                auto_update("after sign-in")
        signin_status.set_text("Signing in…")
        run_async(["--dry-run", "--no-save", *args], pw, done)
    btn_signin.connect("clicked", sign_in)

    def stage(*_):
        args, pw = common_args(True)
        run_async(["--stage-only", *args], pw)
    btn_stage.connect("clicked", stage)

    def launch(*_):
        if busy["on"]:
            return
        args, pw = common_args(True)
        set_busy(True)
        def work():
            proc, out = engine.run(["--dry-run", *args], password=pw)
            if proc.returncode == 0:
                launch_args, pw2 = common_args(True)
                engine.run(launch_args, password=pw2, wait=False)
            GLib.idle_add(lambda: (set_busy(False), False)[1])
        threading.Thread(target=work, daemon=True).start()
    btn_launch.connect("clicked", launch)

    def open_prefix(*_):
        game = game_entry.get_text().strip()
        prefix = os.environ.get("SOULWARDEN_WINEPREFIX") or (str(Path(game) / ".soulwarden-wineprefix") if game else "")
        target = prefix if prefix and Path(prefix).exists() else str(LOG_DIR)
        Path(target).mkdir(parents=True, exist_ok=True)
        opener = shutil.which("xdg-open")
        if opener:
            subprocess.Popen([opener, target])
        log(f"Folder: {target}")
    btn_open.connect("clicked", open_prefix)

    prereq_busy = {"on": False}

    def prereqs(*_):
        if prereq_busy["on"]:
            return
        prereq_busy["on"] = True
        btn_prereq.set_sensitive(False)
        def work():
            try:
                install_prereqs(log)
            except Exception as ex:  # noqa: BLE001
                log(f"ERROR: {ex}")
            def done():
                prereq_busy["on"] = False
                btn_prereq.set_sensitive(True)
                return False
            GLib.idle_add(done)
        threading.Thread(target=work, daemon=True).start()
    btn_prereq.connect("clicked", prereqs)

    def auto_update(reason: str):
        base = server_base_from(mode_value(), custom_entry.get_text())
        game = game_entry.get_text().strip()
        def offer_restart():
            log("The launcher window was updated from the server. Restart to use the new version.")
            dlg = Gtk.MessageDialog(transient_for=win, modal=True, message_type=Gtk.MessageType.QUESTION,
                                    buttons=Gtk.ButtonsType.YES_NO,
                                    text="The launcher was updated from the server.")
            dlg.format_secondary_text("Restart the launcher now to use the new version?")
            answer = dlg.run()
            dlg.destroy()
            if answer == Gtk.ResponseType.YES:
                restart_launcher()
            return False
        def work():
            res = sync_client_updates(base, game, log=lambda m: log_q.put(f"Update check ({reason}): {m}"))
            if res["gui_updated"]:
                GLib.idle_add(offer_restart)
        threading.Thread(target=work, daemon=True).start()

    def pvp_gtk_render():
        signed = pvp_gtk.signed_in
        pvp_status.set_text(pvp_gtk.status)
        pvp_account.set_text(("Signed in as " + pvp_gtk.username) if signed else "")
        pvp_signin.set_label("Sign Out" if signed else "Sign In")
        pvp_signin.set_sensitive(signed or not pvp_gtk.busy)
        pvp_user.set_sensitive(not signed)
        pvp_pass.set_sensitive(not signed)
        pvp_join.set_sensitive(signed and not pvp_gtk.busy)
        pvp_flag_sync["on"] = True
        pvp_flag_box.set_active(bool(getattr(pvp_gtk, "flag_on", False)) if signed else False)
        pvp_flag_sync["on"] = False
        pvp_flag_box.set_sensitive(signed and not pvp_gtk.busy)
        pvp_leave.set_sensitive(signed and not pvp_gtk.busy)

    def pvp_gtk_visible() -> bool:
        if not win.get_visible() or not win.get_mapped() or not c_pvp.get_mapped():
            return False
        gdk_win = win.get_window()
        if gdk_win is None:
            return False
        return not bool(gdk_win.get_state() & (Gdk.WindowState.ICONIFIED | Gdk.WindowState.WITHDRAWN))

    pvp_gtk = PvpController(lambda: server_base_from(mode_value(), custom_entry.get_text()),
                            pvp_gtk_render, pvp_gtk_visible)
    bug_link_gtk = BugLauncherLink("gtk", win, lambda ms, fn: GLib.timeout_add(ms, lambda: (fn(), False)[1]),
                                   lambda: server_base_from(mode_value(), custom_entry.get_text()), pvp_gtk,
                                   cfg.get("USERNAME", ""))
    bug_link_gtk.set_status(bug_status)
    bug_link_gtk.open_on_start = "--bug-report" in sys.argv
    bug_report_btn.connect("clicked", lambda *_: bug_link_gtk.open_form())
    bug_key_combo.connect("changed", lambda combo: bug_link_gtk.set_key(combo.get_active_id() or "F12"))

    def pvp_gtk_toggle_signin(*_):
        if pvp_gtk.signed_in:
            pvp_gtk.logout()
            return
        username = pvp_user.get_text().strip() or user_entry.get_text().strip()
        if username and not pvp_user.get_text().strip():
            pvp_user.set_text(username)
        if pvp_gtk.login(username, pvp_pass.get_text()):
            pvp_pass.set_text("")

    def pvp_gtk_pump():
        if pvp_gtk.closed:
            return False
        pvp_gtk.pump()
        return True

    def pvp_gtk_poll():
        if pvp_gtk.closed:
            return False
        pvp_gtk.poll()
        return True

    def pvp_gtk_destroyed(*_):
        pvp_pass.set_text("")
        pvp_gtk.close()
        bug_link_gtk.close()

    pvp_signin.connect("clicked", pvp_gtk_toggle_signin)
    pvp_join.connect("clicked", lambda *_: pvp_gtk.request("join", pvp_mode_combo.get_active_id() or ""))

    def pvp_flag_toggled(_btn):
        if pvp_flag_sync["on"]:
            return
        pvp_gtk.request("flag_on" if pvp_flag_box.get_active() else "flag_off")

    pvp_flag_box.connect("toggled", pvp_flag_toggled)
    pvp_leave.connect("clicked", lambda *_: pvp_gtk.request("leave"))
    win.connect("destroy", pvp_gtk_destroyed)
    pvp_gtk_render()
    GLib.timeout_add(150, pvp_gtk_pump)
    GLib.timeout_add(PVP_POLL_MS, pvp_gtk_poll)
    bug_link_gtk.start()

    log("Soulwarden Linux launcher ready. Settings: " + str(CONFIG_FILE))
    win.show_all()
    GLib.idle_add(lambda: (check_server(), False)[1])
    GLib.timeout_add(900, lambda: (auto_update("startup"), False)[1])
    Gtk.main()



# ------------------------------------------------- guest Trading Post and storage
# Phase 20C: friend-safe guest routes /v1/market and /v1/storage. They reuse the guest
# session of the PvP panel (kept in memory only) and act only on the signed-in guest's
# own in-world character. No character, Steam id or account is ever sent.
TRADE_DURATIONS = (1, 3, 7, 14, 28)
TRADE_SIGNED_OUT = "Sign in with the PvP MATCH panel above to use the Trading Post and storage."
TRADE_BAG_NOTE = ("Enter the bag slot number shown by your in-game bag. Slots start at 0. "
                  "This launcher cannot list your bag.")


def trade_parse_coins(text):
    """Coin amount such as '12', '12.5' or '12,50' to cents, or None."""
    t = str(text or "").strip().replace(",", ".")
    if not t or t.count(".") > 1 or not t.replace(".", "").isdigit():
        return None
    try:
        coins = float(t)
    except ValueError:
        return None
    if coins <= 0 or coins > 100000000:
        return None
    cents = int(coins * 100 + 0.5)
    return cents if cents >= 1 else None


def trade_coins(cents) -> str:
    try:
        return f"{int(cents) / 100:.2f}"
    except (TypeError, ValueError):
        return "0.00"


def trade_whole(text, minimum: int):
    t = str(text or "").strip()
    if not t.isdigit():
        return None
    v = int(t)
    return v if v >= minimum else None


def build_trade_request(base: str, token: str, method: str, path: str, body=None):
    if not base or not base.startswith(("http://", "https://")) or not token:
        return None
    headers = {"Accept": "application/json", "X-Soulwarden-Session": token}
    data = None
    if body is not None:
        for key in ("character", "characterId", "steamId", "steam_id", "account"):
            if key in body:
                return None
        data = _json.dumps(body, separators=(",", ":")).encode("utf-8")
        headers["Content-Type"] = "application/json"
    return _urlrequest.Request(base.rstrip("/") + path, data=data, headers=headers, method=method)


def parse_trade_response(code: int, body: str, detail: str = "", retry_after: str = "") -> dict:
    """Return {"ok", "code", "data", "message", "retry"}; message is friendly text for failures."""
    try:
        data = _json.loads(body) if body else {}
    except (ValueError, TypeError):
        data = None
    valid = isinstance(data, dict)
    retry = 10
    if isinstance(retry_after, str) and retry_after.strip().isdigit() and int(retry_after.strip()) > 0:
        retry = min(int(retry_after.strip()), 600)
    if 200 <= code < 300:
        if not valid:
            return {"ok": False, "code": code, "data": {}, "message": "Unexpected reply from the server.", "retry": retry}
        return {"ok": True, "code": code, "data": data, "message": "", "retry": retry}
    data = data if valid else {}
    server_msg = data.get("message") or data.get("error") or ""
    if not isinstance(server_msg, str):
        server_msg = ""
    if code == 0:
        message = f"Could not reach the Soulwarden server ({detail or 'connection failed'})."
    elif code == 401:
        message = "Your sign-in has expired. Please sign in again."
    elif code == 403:
        message = "The server refused this request."
    elif code == 409:
        message = "Your character is not in the game world. Log into the game, then try again."
    elif code == 429:
        message = f"Too many Trading Post or storage requests. Wait {retry} seconds and try again."
    else:
        message = server_msg or f"Request failed (HTTP {code})."
    return {"ok": False, "code": code, "data": data, "message": message, "retry": retry}


def send_trade_request(req, timeout: float = 8.0) -> dict:
    try:
        opener = _urlrequest.build_opener(_urlrequest.ProxyHandler({}), _PvpNoRedirect())
        with opener.open(req, timeout=timeout) as resp:
            return parse_trade_response(resp.status, resp.read().decode("utf-8", errors="replace"),
                                        retry_after=resp.headers.get("Retry-After", "") or "")
    except _urlerror.HTTPError as ex:
        try:
            body = ex.read().decode("utf-8", errors="replace")
        except Exception:  # noqa: BLE001
            body = ""
        finally:
            ex.close()
        try:
            retry = ex.headers.get("Retry-After", "") or ""
        except Exception:  # noqa: BLE001
            retry = ""
        return parse_trade_response(ex.code, body, retry_after=retry)
    except Exception as ex:  # noqa: BLE001
        if isinstance(ex, TimeoutError) or isinstance(getattr(ex, "reason", None), TimeoutError):
            return parse_trade_response(0, "", "timed out")
        return parse_trade_response(0, "", "connection failed")


def _trade_int(obj, key) -> int:
    v = obj.get(key) if isinstance(obj, dict) else None
    if isinstance(v, bool):
        return 0
    if isinstance(v, (int, float)):
        return int(round(v))
    return 0


def _trade_num(obj, key) -> float:
    v = obj.get(key) if isinstance(obj, dict) else None
    return float(v) if isinstance(v, (int, float)) and not isinstance(v, bool) else 0.0


def _trade_str(obj, key) -> str:
    v = obj.get(key) if isinstance(obj, dict) else None
    if isinstance(v, str):
        return v
    if isinstance(v, (int, float)) and not isinstance(v, bool):
        return str(v)
    return ""


def trade_market_rows(data) -> list:
    rows = []
    orders = data.get("orders") if isinstance(data, dict) else None
    for o in orders if isinstance(orders, list) else []:
        if not isinstance(o, dict):
            continue
        unit = _trade_int(o, "unitPriceCents")
        with_tax = _trade_int(o, "buyPriceWithTaxCents") if "buyPriceWithTaxCents" in o else unit
        rows.append({
            "orderId": _trade_int(o, "orderId"),
            "name": _trade_str(o, "name") or _trade_str(o, "itemId"),
            "quantity": _trade_int(o, "quantity"),
            "price": trade_coins(unit),
            "withTax": trade_coins(with_tax),
            "gearScore": _trade_int(o, "gearScore"),
            "status": _trade_str(o, "status"),
            "seller": "Trading Post" if o.get("isSynthetic") is True else "Player",
        })
    return rows


def trade_rates_text(data) -> str:
    if not isinstance(data, dict) or not isinstance(data.get("taxRate"), (int, float)):
        return ""
    text = f"Trading tax {data['taxRate'] * 100:g}%"
    if isinstance(data.get("listingFeeRate"), (int, float)):
        text += f" · listing fee {data['listingFeeRate'] * 100:g}%"
    return text


def trade_sheds(data) -> list:
    sheds = data.get("sheds") if isinstance(data, dict) else None
    out = []
    for s in sheds if isinstance(sheds, list) else []:
        if isinstance(s, dict):
            out.append({"settlementId": _trade_int(s, "settlementId"), "name": _trade_str(s, "settlementName"),
                        "itemCount": _trade_int(s, "itemCount")})
    return out


def trade_storage_rows(items, names=None, settlement_name: str = "") -> list:
    out = []
    for i in items if isinstance(items, list) else []:
        if not isinstance(i, dict):
            continue
        sid = _trade_int(i, "settlementId")
        name = settlement_name or ((names or {}).get(sid)) or str(sid)
        out.append({"storageItemId": _trade_int(i, "storageItemId"), "itemId": _trade_str(i, "itemId"),
                    "quantity": _trade_int(i, "quantity"), "gearScore": _trade_int(i, "gearScore"),
                    "weight": f"{_trade_num(i, 'weight'):.1f}" if "weight" in i else "", "settlement": name})
    return out


def trade_balance_text(data) -> str:
    if isinstance(data, dict) and isinstance(data.get("newBalanceCents"), (int, float)):
        return f" Your balance: {trade_coins(data['newBalanceCents'])} coins."
    return ""


class TradeSession:
    """Reads the in-memory guest session of the PvP panel."""

    def __init__(self, pvp):
        self.pvp = pvp

    def get(self):
        ctl = self.pvp
        token = getattr(ctl, "_token", "") if ctl is not None else ""
        base = getattr(ctl, "_base", "") if ctl is not None else ""
        if token and base and ctl.get_server() != base:
            return "", ""
        return token or "", base or ""


def trade_selftest() -> list:
    failures = []

    def check(cond, name):
        if not cond:
            failures.append(name)

    check(trade_parse_coins("12.50") == 1250 and trade_parse_coins("7") == 700 and trade_parse_coins("0,25") == 25, "coins")
    check(all(trade_parse_coins(x) is None for x in ("0", "-3", "abc", "", "1.2.3")), "bad coins")
    req = build_trade_request("http://127.0.0.1:32200/", "tok", "POST", "/v1/market",
                              {"action": "sell", "bagSlot": 3, "quantity": 2, "unitPriceCents": 1250, "durationDays": 14})
    check(req is not None and req.get_header("X-soulwarden-session") == "tok" and req.get_method() == "POST", "request header")
    check(req is not None and req.full_url == "http://127.0.0.1:32200/v1/market", "request url")
    check(req is not None and _json.loads(req.data.decode()) == {"action": "sell", "bagSlot": 3, "quantity": 2,
                                                                 "unitPriceCents": 1250, "durationDays": 14}, "request body")
    check(build_trade_request("http://x", "tok", "POST", "/v1/market", {"action": "buy", "character": "a"}) is None, "no character field")
    check(build_trade_request("http://x", "", "GET", "/v1/market") is None, "no token")
    r = parse_trade_response(409, '{"ok":false,"error":"not_in_world","message":"x"}')
    check(not r["ok"] and "not in the game world" in r["message"], "409 hint")
    r = parse_trade_response(429, "{}", retry_after="7")
    check(r["retry"] == 7 and "7 seconds" in r["message"], "429 retry-after")
    r = parse_trade_response(400, '{"ok":false,"error":"market_refused","message":"cannot buy your own trading post order"}')
    check(r["message"] == "cannot buy your own trading post order", "refusal message")
    rows = trade_market_rows({"orders": [{"orderId": 4, "itemId": "iron_ingot", "name": "Iron Ingot", "quantity": 10,
                                          "unitPriceCents": 150, "buyPriceWithTaxCents": 158, "isSynthetic": True}]})
    check(len(rows) == 1 and rows[0]["price"] == "1.50" and rows[0]["withTax"] == "1.58" and rows[0]["seller"] == "Trading Post", "orders")
    sheds = trade_sheds({"sheds": [{"settlementId": 12, "settlementName": "Windsward", "itemCount": 2}]})
    check(sheds == [{"settlementId": 12, "name": "Windsward", "itemCount": 2}], "sheds")
    srows = trade_storage_rows([{"storageItemId": 7, "settlementId": 12, "itemId": "iron_ore", "quantity": 4}], {12: "Windsward"})
    check(len(srows) == 1 and srows[0]["settlement"] == "Windsward" and srows[0]["storageItemId"] == 7, "storage rows")
    return failures


_TRADE_USER_ACTIONS = ("market_load", "market_buy", "market_cancel", "market_sell", "storage_refresh",
                       "storage_load_shed", "storage_search", "storage_withdraw", "storage_deposit")


def _trade_user_action(fn):
    def wrapper(self, *args, **kwargs):
        if self.a.busy:
            return None
        if not self._auto:
            self.notice = None
        return fn(self, *args, **kwargs)
    wrapper.__name__ = fn.__name__
    wrapper.__doc__ = fn.__doc__
    return wrapper


class TradeActions:
    """Runs Trading Post / storage calls on a worker thread and delivers results on the UI thread."""

    def __init__(self, session: "TradeSession", schedule, transport=None):
        self.session = session
        self.schedule = schedule  # schedule(fn): run fn on the UI thread soon
        self.transport = transport or send_trade_request
        self.busy = False
        self.blocked_until = 0.0
        self.events: queue.Queue = queue.Queue()
        self.on_state = lambda: None
        self.model = None

    def signed_in(self) -> bool:
        return bool(self.session.get()[0])

    def cooldown_left(self) -> int:
        left = self.blocked_until - _time.monotonic()
        return int(left + 0.999) if left > 0 else 0

    def call(self, method, path, body, done, status) -> bool:
        """done(data) on success; status(text) shows progress and errors. Returns False if not started."""
        if self.busy:
            return False
        token, base = self.session.get()
        if not token:
            status(TRADE_SIGNED_OUT)
            return False
        left = self.cooldown_left()
        if left:
            status(f"Too many Trading Post or storage requests. Wait {left} seconds and try again.")
            return False
        req = build_trade_request(base, token, method, path, body)
        if req is None:
            status("Set a valid server address first.")
            return False
        self.busy = True
        auto = bool(self.model is not None and self.model._auto)
        self.on_state()

        def work():
            try:
                res = self.transport(req)
            except Exception:  # noqa: BLE001
                res = parse_trade_response(0, "")
            self.events.put((token, res, done, status, auto))

        threading.Thread(target=work, daemon=True).start()
        return True

    def pump(self) -> None:
        while True:
            try:
                token, res, done, status, auto = self.events.get_nowait()
            except queue.Empty:
                return
            self.busy = False
            previous = self.model._auto if self.model is not None else False
            if self.model is not None:
                self.model._auto = auto
            try:
                if self.session.get()[0] != token:
                    status(TRADE_SIGNED_OUT)
                elif res["ok"]:
                    try:
                        done(res["data"])
                    except Exception as ex:  # noqa: BLE001
                        status("Could not show the reply: " + str(ex))
                else:
                    if res["code"] == 429:
                        self.blocked_until = _time.monotonic() + res["retry"]
                    status(res["message"])
            finally:
                if self.model is not None:
                    self.model._auto = previous
            self.on_state()


def _trade_quote(text: str) -> str:
    import urllib.parse
    return urllib.parse.quote(text, safe="")


class _TradeResultView:
    """View wrapper that keeps the result of a completed action in front of later reload messages."""

    def __init__(self, view, model):
        self._view = view
        self._model = model

    def __getattr__(self, name):
        return getattr(self._view, name)

    def _combine(self, text, market):
        notice = self._model.notice
        if not notice or notice[0] != market or not text or text == TRADE_SIGNED_OUT:
            return text
        return notice[1] + "  " + text

    def market_status(self, text):
        self._view.market_status(self._combine(text, True))

    def storage_status(self, text):
        self._view.storage_status(self._combine(text, False))

    def __setattr__(self, name, value):
        object.__setattr__(self, name, value)


class TradeModel:
    """Toolkit-neutral state and actions of the Trading Post and Storage tabs. The view supplies widgets."""

    def __init__(self, actions: TradeActions, view):
        self.a = actions
        self.notice = None
        self._auto = False
        self.v = _TradeResultView(view, self)
        actions.model = self
        self.sheds = []
        self.showing_search = False
        self.market_rows = []
        self.mine_rows = []
        self.storage_rows = []

    def _reload_keeping(self, message: str, reload, market: bool = False) -> None:
        self.notice = (market, message)
        self._auto = True
        try:
            show = self.v._view.market_status if market else self.v._view.storage_status
            show(message)
            reload()
        finally:
            self._auto = False

    # ---- Trading Post
    def market_load(self, mine: bool) -> None:
        if mine:
            path = "/v1/market?mine=1"
        else:
            q = self.v.market_query().strip()
            path = "/v1/market?limit=200" + ("&query=" + _trade_quote(q) if q else "")

        def done(data):
            rows = trade_market_rows(data)
            if mine:
                self.mine_rows = rows
                self.v.show_mine(rows)
            else:
                self.market_rows = rows
                self.v.show_market(rows)
            rates = trade_rates_text(data)
            self.v.market_status((f"Your orders: {len(rows)}." if mine else f"Listings: {len(rows)}.") + ("  " + rates if rates else ""))

        self.a.call("GET", path, None, done, self.v.market_status)

    def market_buy(self) -> None:
        row = self.v.selected_market()
        if row is None:
            self.v.market_status("Select a listing first.")
            return
        qty = trade_whole(self.v.buy_qty(), 1)
        if qty is None:
            self.v.market_status("Enter a buy quantity of 1 or more.")
            return
        if qty > row["quantity"]:
            self.v.market_status(f"That listing has only {row['quantity']}.")
            return

        def done(data):
            bought = _trade_int(data, "quantity") or qty
            cost = f" for {trade_coins(data['totalCostCents'])} coins" if isinstance(data.get("totalCostCents"), (int, float)) else ""
            text = f"Bought {bought} × {row['name']}{cost}." + trade_balance_text(data)
            self._reload_keeping(text, lambda: self.market_load(False), market=True)

        self.a.call("POST", "/v1/market", {"action": "buy", "orderId": row["orderId"], "quantity": qty}, done, self.v.market_status)

    def market_cancel(self) -> None:
        row = self.v.selected_mine()
        if row is None:
            self.v.market_status("Open My Orders and select one of your orders first.")
            return

        def done(data):
            where = " to your storage" if data.get("returnedToStorage") is True else ""
            text = f"Cancelled order {row['orderId']}: {_trade_int(data, 'returnedQuantity')} × {row['name']} returned{where}."

            self._reload_keeping(text, lambda: self.market_load(True), market=True)

        self.a.call("POST", "/v1/market", {"action": "cancel", "orderId": row["orderId"]}, done, self.v.market_status)

    def market_sell(self) -> None:
        slot = trade_whole(self.v.sell_slot(), 0)
        if slot is None:
            self.v.market_status("Enter the bag slot number of the item (slots start at 0).")
            return
        qty = trade_whole(self.v.sell_qty(), 1)
        if qty is None:
            self.v.market_status("Enter a sell quantity of 1 or more.")
            return
        cents = trade_parse_coins(self.v.sell_price())
        if cents is None:
            self.v.market_status("Enter a price per unit in coins, for example 12.50.")
            return
        days = self.v.sell_days()
        if days not in TRADE_DURATIONS:
            days = 14
        body = {"action": "sell", "bagSlot": slot, "quantity": qty, "unitPriceCents": cents, "durationDays": days}
        settle = self.v.sell_settlement().strip()
        if settle:
            sid = trade_whole(settle, 0)
            if sid is None:
                self.v.market_status("Settlement must be a number, or leave it blank for the default.")
                return
            body["settlementId"] = sid

        def done(data):
            fee = f" Listing fee {trade_coins(data['listingFeeCents'])} coins." if isinstance(data.get("listingFeeCents"), (int, float)) else ""
            earn = (f" You earn {trade_coins(data['earningPerUnitCents'])} coins per unit when it sells."
                    if isinstance(data.get("earningPerUnitCents"), (int, float)) else "")
            self.v.market_status(f"Listed {qty} from bag slot {slot} at {trade_coins(cents)} coins each for {days} days."
                                 + fee + earn + trade_balance_text(data))

        self.a.call("POST", "/v1/market", body, done, self.v.market_status)

    # ---- Storage
    def storage_refresh(self) -> None:
        keep = self.v.selected_shed()

        def done(data):
            self.sheds = trade_sheds(data)
            self.v.show_sheds(self.sheds, keep)
            self.storage_load_shed()

        self.a.call("GET", "/v1/storage", None, done, self.v.storage_status)

    def storage_load_shed(self) -> None:
        sid = self.v.selected_shed()
        if sid is None:
            self.v.storage_status("No storage sheds were returned." if not self.sheds else "Pick a settlement.")
            return

        def done(data):
            name = _trade_str(data, "settlementName")
            rows = trade_storage_rows(data.get("items"), settlement_name=name)
            self.storage_rows = rows
            self.showing_search = False
            self.v.show_storage(rows)
            self.v.storage_status(f"{name}: {len(rows)} item(s), weight {_trade_num(data, 'currentWeight'):.1f} / {_trade_num(data, 'maxWeight'):.1f}.")

        self.a.call("GET", f"/v1/storage?settlement={sid}", None, done, self.v.storage_status)

    def storage_search(self) -> None:
        q = self.v.storage_query().strip()

        def done(data):
            names = {s["settlementId"]: s["name"] for s in self.sheds}
            rows = trade_storage_rows(data.get("items"), names)
            self.storage_rows = rows
            self.showing_search = True
            self.v.show_storage(rows)
            self.v.storage_status(f'Search "{q}": {len(rows)} match(es) across your sheds. Pick a settlement to go back to one shed.')

        self.a.call("POST", "/v1/storage", {"action": "search", "query": q}, done, self.v.storage_status)

    def storage_refresh_keep(self) -> None:
        keep = self.v.selected_shed()

        def done(data):
            self.sheds = trade_sheds(data)
            self.v.show_sheds(self.sheds, keep)
            self.storage_load_shed()

        if not self.a.call("GET", "/v1/storage", None, done, self.v.storage_status):
            self.storage_load_shed()

    def storage_withdraw(self) -> None:
        row = self.v.selected_storage()
        if row is None:
            self.v.storage_status("Select a stored item first.")
            return
        text = self.v.withdraw_qty().strip()
        body = {"action": "withdraw", "storageItemId": row["storageItemId"]}
        if text:
            qty = trade_whole(text, 1)
            if qty is None:
                self.v.storage_status("Withdraw quantity must be 1 or more, or blank for the whole stack.")
                return
            body["quantity"] = qty

        def done(data):
            left = _trade_int(data, "remainingQuantity")
            msg = f"Withdrew {row['itemId']} ({text or 'whole stack'}); {left} left in storage."
            self._reload_keeping(msg, self.storage_search if self.showing_search else self.storage_refresh_keep)

        self.a.call("POST", "/v1/storage", body, done, self.v.storage_status)

    def storage_deposit(self) -> None:
        sid = self.v.selected_shed()
        if sid is None:
            self.v.storage_status("Click Refresh and pick a settlement first.")
            return
        slot = trade_whole(self.v.deposit_slot(), 0)
        if slot is None:
            self.v.storage_status("Enter the bag slot number of the item (slots start at 0).")
            return
        body = {"action": "deposit", "settlementId": sid, "bagSlot": slot}
        text = self.v.deposit_qty().strip()
        if text:
            qty = trade_whole(text, 1)
            if qty is None:
                self.v.storage_status("Deposit quantity must be 1 or more, or blank for the whole stack.")
                return
            body["quantity"] = qty

        def done(data):
            item = _trade_str(data, "itemId")
            msg = f"Deposited bag slot {slot}" + (f" ({item})" if item else "") + f"; the stack in storage now holds {_trade_int(data, 'quantity')}."
            self._reload_keeping(msg, self.storage_refresh_keep)

        self.a.call("POST", "/v1/storage", body, done, self.v.storage_status)


for _name in _TRADE_USER_ACTIONS:
    setattr(TradeModel, _name, _trade_user_action(getattr(TradeModel, _name)))


MARKET_COLS = (("orderId", "Order", 70), ("name", "Item", 260), ("quantity", "Qty", 60), ("price", "Price", 80),
               ("withTax", "With tax", 80), ("gearScore", "Gear score", 80), ("seller", "Seller", 90))
MINE_COLS = (("orderId", "Order", 70), ("name", "Item", 260), ("quantity", "Qty", 60), ("price", "Price", 80),
             ("status", "Status", 90), ("gearScore", "Gear score", 80))
STORAGE_COLS = (("storageItemId", "Storage id", 80), ("itemId", "Item", 260), ("quantity", "Qty", 60),
                ("gearScore", "Gear score", 80), ("weight", "Weight", 70), ("settlement", "Settlement", 140))


class _TkTradeView:
    def __init__(self, w):
        self.w = w

    def market_query(self): return self.w["mq"].get()
    def buy_qty(self): return self.w["buyqty"].get()
    def sell_slot(self): return self.w["sellslot"].get()
    def sell_qty(self): return self.w["sellqty"].get()
    def sell_price(self): return self.w["sellprice"].get()
    def sell_settlement(self): return self.w["sellsettle"].get()
    def storage_query(self): return self.w["sq"].get()
    def withdraw_qty(self): return self.w["wdqty"].get()
    def deposit_slot(self): return self.w["depslot"].get()
    def deposit_qty(self): return self.w["depqty"].get()

    def sell_days(self):
        try:
            return TRADE_DURATIONS[max(0, self.w["days"].current())]
        except Exception:  # noqa: BLE001
            return 14

    def market_status(self, text): self.w["mstatus"].configure(text=text)
    def storage_status(self, text): self.w["sstatus"].configure(text=text)

    @staticmethod
    def _fill(tree, rows, cols):
        tree.delete(*tree.get_children())
        for idx, r in enumerate(rows):
            tree.insert("", "end", iid=str(idx), values=[r.get(c[0], "") for c in cols])

    @staticmethod
    def _sel(tree, rows):
        sel = tree.selection()
        if not sel:
            return None
        try:
            i = int(sel[0])
        except ValueError:
            return None
        return rows[i] if 0 <= i < len(rows) else None

    def show_market(self, rows):
        self._fill(self.w["mtree"], rows, MARKET_COLS)
        self.w["mtabs"].select(0)

    def show_mine(self, rows):
        self._fill(self.w["otree"], rows, MINE_COLS)
        self.w["mtabs"].select(1)

    def selected_market(self): return self._sel(self.w["mtree"], self.w["model"].market_rows)
    def selected_mine(self): return self._sel(self.w["otree"], self.w["model"].mine_rows)
    def selected_storage(self): return self._sel(self.w["stree"], self.w["model"].storage_rows)

    def show_storage(self, rows):
        self._fill(self.w["stree"], rows, STORAGE_COLS)

    def show_sheds(self, sheds, keep):
        combo = self.w["shed"]
        labels = [f"{s['name']} ({s['itemCount']})" for s in sheds]
        combo.configure(values=labels)
        self.w["shed_ids"] = [s["settlementId"] for s in sheds]
        if sheds:
            idx = self.w["shed_ids"].index(keep) if keep in self.w["shed_ids"] else 0
            combo.current(idx)
        else:
            combo.set("")

    def selected_shed(self):
        ids = self.w.get("shed_ids") or []
        i = self.w["shed"].current()
        return ids[i] if 0 <= i < len(ids) else None


def open_trade_window_tk(parent, session: "TradeSession"):
    import tkinter as tk
    from tkinter import ttk

    win = tk.Toplevel(parent)
    win.title("Soulwarden Community Edition · Trading Post & Storage")
    win.configure(bg=BG)
    try:
        win.state("zoomed")
    except tk.TclError:
        try:
            win.attributes("-zoomed", True)
        except tk.TclError:
            pass
    w: dict = {"shed_ids": []}

    def tree(parent_, cols, height=10):
        frame = ttk.Frame(parent_)
        t = ttk.Treeview(frame, columns=[c[0] for c in cols], show="headings", height=height, selectmode="browse")
        for key, label, width in cols:
            t.heading(key, text=label)
            t.column(key, width=width, anchor="w")
        sb = ttk.Scrollbar(frame, orient="vertical", command=t.yview)
        t.configure(yscrollcommand=sb.set)
        t.pack(side="left", fill="both", expand=True)
        sb.pack(side="right", fill="y")
        return frame, t

    outer = ttk.Frame(win, padding=14)
    outer.pack(fill="both", expand=True)
    ttk.Label(outer, text="TRADING POST & STORAGE", style="TLabel").pack(anchor="w")
    ttk.Label(outer, text="Buy, sell and manage storage for your own character. Sign in with the PvP MATCH panel and log into the game world first.",
              style="Muted.TLabel").pack(anchor="w", pady=(2, 8))
    nb = ttk.Notebook(outer)
    nb.pack(fill="both", expand=True)

    # Trading Post tab
    mt = ttk.Frame(nb, padding=10)
    nb.add(mt, text="Trading Post")
    row = ttk.Frame(mt); row.pack(fill="x")
    w["mq"] = tk.StringVar()
    mqe = ttk.Entry(row, textvariable=w["mq"])
    mqe.pack(side="left", fill="x", expand=True)
    buttons = []
    b = ttk.Button(row, text="Search", command=lambda: model.market_load(False)); b.pack(side="left", padx=(6, 0)); buttons.append(b)
    b = ttk.Button(row, text="Refresh", command=lambda: model.market_load(False)); b.pack(side="left", padx=(6, 0)); buttons.append(b)
    b = ttk.Button(row, text="My Orders", command=lambda: model.market_load(True)); b.pack(side="left", padx=(6, 0)); buttons.append(b)
    mqe.bind("<Return>", lambda _e: model.market_load(False))
    mtabs = ttk.Notebook(mt)
    mtabs.pack(fill="both", expand=True, pady=(8, 0))
    w["mtabs"] = mtabs
    f1, w["mtree"] = tree(mtabs, MARKET_COLS)
    mtabs.add(f1, text="Listings")
    f2, w["otree"] = tree(mtabs, MINE_COLS)
    mtabs.add(f2, text="My Orders")
    row = ttk.Frame(mt); row.pack(fill="x", pady=(8, 0))
    ttk.Label(row, text="Buy quantity").pack(side="left")
    w["buyqty"] = tk.StringVar(value="1")
    ttk.Entry(row, textvariable=w["buyqty"], width=6).pack(side="left", padx=(6, 8))
    b = ttk.Button(row, text="Buy selected", command=lambda: model.market_buy()); b.pack(side="left", padx=(0, 16)); buttons.append(b)
    b = ttk.Button(row, text="Cancel selected order", command=lambda: model.market_cancel()); b.pack(side="left"); buttons.append(b)
    ttk.Label(mt, text="SELL FROM YOUR BAG").pack(anchor="w", pady=(10, 0))
    ttk.Label(mt, text=TRADE_BAG_NOTE, style="Muted.TLabel").pack(anchor="w")
    row = ttk.Frame(mt); row.pack(fill="x", pady=(4, 0))
    for label, key, default, width in (("Bag slot", "sellslot", "", 6), ("Quantity", "sellqty", "1", 6),
                                       ("Price each (coins)", "sellprice", "", 10)):
        ttk.Label(row, text=label).pack(side="left", padx=(0, 4))
        w[key] = tk.StringVar(value=default)
        ttk.Entry(row, textvariable=w[key], width=width).pack(side="left", padx=(0, 10))
    ttk.Label(row, text="Duration").pack(side="left", padx=(0, 4))
    w["days"] = ttk.Combobox(row, state="readonly", width=9, values=[f"{d} day" + ("" if d == 1 else "s") for d in TRADE_DURATIONS])
    w["days"].current(TRADE_DURATIONS.index(14))
    w["days"].pack(side="left", padx=(0, 10))
    ttk.Label(row, text="Settlement (optional)").pack(side="left", padx=(0, 4))
    w["sellsettle"] = tk.StringVar()
    ttk.Entry(row, textvariable=w["sellsettle"], width=8).pack(side="left", padx=(0, 10))
    b = ttk.Button(row, text="Sell", command=lambda: model.market_sell()); b.pack(side="left"); buttons.append(b)
    w["mstatus"] = ttk.Label(mt, text="", wraplength=1100, justify="left")
    w["mstatus"].pack(anchor="w", pady=(8, 0))

    # Storage tab
    st = ttk.Frame(nb, padding=10)
    nb.add(st, text="Storage")
    row = ttk.Frame(st); row.pack(fill="x")
    ttk.Label(row, text="Settlement").pack(side="left", padx=(0, 6))
    w["shed"] = ttk.Combobox(row, state="readonly", width=36)
    w["shed"].pack(side="left", fill="x", expand=True)
    b = ttk.Button(row, text="Refresh", command=lambda: model.storage_refresh()); b.pack(side="left", padx=(6, 0)); buttons.append(b)
    f3, w["stree"] = tree(st, STORAGE_COLS, height=12)
    f3.pack(fill="both", expand=True, pady=(8, 0))
    row = ttk.Frame(st); row.pack(fill="x", pady=(8, 0))
    ttk.Label(row, text="Withdraw quantity (blank = all)").pack(side="left", padx=(0, 4))
    w["wdqty"] = tk.StringVar()
    ttk.Entry(row, textvariable=w["wdqty"], width=8).pack(side="left", padx=(0, 8))
    b = ttk.Button(row, text="Withdraw selected", command=lambda: model.storage_withdraw()); b.pack(side="left", padx=(0, 20)); buttons.append(b)
    ttk.Label(row, text="Search storage").pack(side="left", padx=(0, 4))
    w["sq"] = tk.StringVar()
    sqe = ttk.Entry(row, textvariable=w["sq"], width=22)
    sqe.pack(side="left", padx=(0, 6))
    sqe.bind("<Return>", lambda _e: model.storage_search())
    b = ttk.Button(row, text="Search", command=lambda: model.storage_search()); b.pack(side="left"); buttons.append(b)
    ttk.Label(st, text="DEPOSIT FROM YOUR BAG").pack(anchor="w", pady=(10, 0))
    ttk.Label(st, text="Deposits into the settlement picked above. " + TRADE_BAG_NOTE, style="Muted.TLabel").pack(anchor="w")
    row = ttk.Frame(st); row.pack(fill="x", pady=(4, 0))
    ttk.Label(row, text="Bag slot").pack(side="left", padx=(0, 4))
    w["depslot"] = tk.StringVar()
    ttk.Entry(row, textvariable=w["depslot"], width=6).pack(side="left", padx=(0, 10))
    ttk.Label(row, text="Quantity (blank = all)").pack(side="left", padx=(0, 4))
    w["depqty"] = tk.StringVar()
    ttk.Entry(row, textvariable=w["depqty"], width=8).pack(side="left", padx=(0, 10))
    b = ttk.Button(row, text="Deposit", command=lambda: model.storage_deposit()); b.pack(side="left"); buttons.append(b)
    w["sstatus"] = ttk.Label(st, text="", wraplength=1100, justify="left")
    w["sstatus"].pack(anchor="w", pady=(8, 0))

    view = _TkTradeView(w)
    actions = TradeActions(session, lambda fn: win.after(0, fn))
    model = TradeModel(actions, view)
    w["model"] = model

    state = {"closed": False, "was_signed": None}

    def refresh_state():
        if state["closed"]:
            return
        signed = actions.signed_in()
        enabled = signed and not actions.busy and not actions.cooldown_left()
        for btn in buttons:
            btn.configure(state="normal" if enabled else "disabled")
        if not signed and state["was_signed"] is not False:
            for t in (w["mtree"], w["otree"], w["stree"]):
                t.delete(*t.get_children())
            w["mstatus"].configure(text=TRADE_SIGNED_OUT)
            w["sstatus"].configure(text=TRADE_SIGNED_OUT)
        state["was_signed"] = signed

    actions.on_state = refresh_state

    def tick():
        if state["closed"]:
            return
        actions.pump()
        refresh_state()
        win.after(200, tick)

    def on_shed(_e=None):
        if not actions.busy:
            model.storage_load_shed()

    w["shed"].bind("<<ComboboxSelected>>", on_shed)

    def closed():
        state["closed"] = True
        win.destroy()

    win.protocol("WM_DELETE_WINDOW", closed)
    refresh_state()
    tick()
    return win


class _GtkTradeView:
    def __init__(self, w):
        self.w = w

    def market_query(self): return self.w["mq"].get_text()
    def buy_qty(self): return self.w["buyqty"].get_text()
    def sell_slot(self): return self.w["sellslot"].get_text()
    def sell_qty(self): return self.w["sellqty"].get_text()
    def sell_price(self): return self.w["sellprice"].get_text()
    def sell_settlement(self): return self.w["sellsettle"].get_text()
    def storage_query(self): return self.w["sq"].get_text()
    def withdraw_qty(self): return self.w["wdqty"].get_text()
    def deposit_slot(self): return self.w["depslot"].get_text()
    def deposit_qty(self): return self.w["depqty"].get_text()

    def sell_days(self):
        i = self.w["days"].get_active()
        return TRADE_DURATIONS[i] if 0 <= i < len(TRADE_DURATIONS) else 14

    def market_status(self, text): self.w["mstatus"].set_text(text)
    def storage_status(self, text): self.w["sstatus"].set_text(text)

    @staticmethod
    def _fill(store, rows, cols):
        store.clear()
        for idx, r in enumerate(rows):
            store.append([str(idx)] + [str(r.get(c[0], "")) for c in cols])

    @staticmethod
    def _sel(tree, rows):
        model, it = tree.get_selection().get_selected()
        if it is None:
            return None
        try:
            i = int(model[it][0])
        except (ValueError, TypeError):
            return None
        return rows[i] if 0 <= i < len(rows) else None

    def show_market(self, rows):
        self._fill(self.w["mstore"], rows, MARKET_COLS)
        self.w["mtabs"].set_current_page(0)

    def show_mine(self, rows):
        self._fill(self.w["ostore"], rows, MINE_COLS)
        self.w["mtabs"].set_current_page(1)

    def selected_market(self): return self._sel(self.w["mtree"], self.w["model"].market_rows)
    def selected_mine(self): return self._sel(self.w["otree"], self.w["model"].mine_rows)
    def selected_storage(self): return self._sel(self.w["stree"], self.w["model"].storage_rows)

    def show_storage(self, rows):
        self._fill(self.w["sstore"], rows, STORAGE_COLS)

    def show_sheds(self, sheds, keep):
        combo = self.w["shed"]
        self.w["shed_sync"] = True
        combo.remove_all()
        self.w["shed_ids"] = [s["settlementId"] for s in sheds]
        for s in sheds:
            combo.append_text(f"{s['name']} ({s['itemCount']})")
        if sheds:
            combo.set_active(self.w["shed_ids"].index(keep) if keep in self.w["shed_ids"] else 0)
        self.w["shed_sync"] = False

    def selected_shed(self):
        ids = self.w.get("shed_ids") or []
        i = self.w["shed"].get_active()
        return ids[i] if 0 <= i < len(ids) else None


def open_trade_window_gtk(parent, session: "TradeSession"):
    import gi
    gi.require_version("Gtk", "3.0")
    from gi.repository import Gtk, GLib

    win = Gtk.Window(title="Soulwarden Community Edition · Trading Post & Storage")
    win.set_default_size(1100, 760)
    if parent is not None:
        win.set_transient_for(parent)
    win.maximize()
    w: dict = {"shed_ids": [], "shed_sync": False}

    def tree(cols):
        store = Gtk.ListStore(*([str] * (len(cols) + 1)))
        tv = Gtk.TreeView(model=store)
        for i, (_key, label, width) in enumerate(cols):
            col = Gtk.TreeViewColumn(label, Gtk.CellRendererText(), text=i + 1)
            col.set_resizable(True)
            col.set_min_width(width)
            tv.append_column(col)
        tv.get_selection().set_mode(Gtk.SelectionMode.SINGLE)
        scroll = Gtk.ScrolledWindow()
        scroll.set_min_content_height(220)
        scroll.add(tv)
        return scroll, tv, store

    def hbox(*items):
        b = Gtk.Box(orientation=Gtk.Orientation.HORIZONTAL, spacing=6)
        for it in items:
            b.pack_start(it, False, False, 0)
        return b

    def entry(width=8, text=""):
        e = Gtk.Entry()
        e.set_width_chars(width)
        e.set_text(text)
        return e

    outer = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=8, margin=14)
    win.add(outer)
    outer.pack_start(Gtk.Label(label="TRADING POST & STORAGE", xalign=0), False, False, 0)
    outer.pack_start(Gtk.Label(label="Buy, sell and manage storage for your own character. Sign in with the PvP MATCH panel and log into the game world first.",
                               xalign=0), False, False, 0)
    nb = Gtk.Notebook()
    outer.pack_start(nb, True, True, 0)
    buttons = []

    def button(text, fn):
        b = Gtk.Button(label=text)
        b.connect("clicked", lambda *_: fn())
        buttons.append(b)
        return b

    # Trading Post
    mt = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=6, margin=10)
    nb.append_page(mt, Gtk.Label(label="Trading Post"))
    w["mq"] = Gtk.Entry()
    w["mq"].set_placeholder_text("Item name (blank lists everything)")
    search_row = Gtk.Box(orientation=Gtk.Orientation.HORIZONTAL, spacing=6)
    search_row.pack_start(w["mq"], True, True, 0)
    search_row.pack_start(button("Search", lambda: model.market_load(False)), False, False, 0)
    search_row.pack_start(button("Refresh", lambda: model.market_load(False)), False, False, 0)
    search_row.pack_start(button("My Orders", lambda: model.market_load(True)), False, False, 0)
    w["mq"].connect("activate", lambda *_: model.market_load(False))
    mt.pack_start(search_row, False, False, 0)
    mtabs = Gtk.Notebook()
    w["mtabs"] = mtabs
    s1, w["mtree"], w["mstore"] = tree(MARKET_COLS)
    mtabs.append_page(s1, Gtk.Label(label="Listings"))
    s2, w["otree"], w["ostore"] = tree(MINE_COLS)
    mtabs.append_page(s2, Gtk.Label(label="My Orders"))
    mt.pack_start(mtabs, True, True, 0)
    w["buyqty"] = entry(6, "1")
    mt.pack_start(hbox(Gtk.Label(label="Buy quantity"), w["buyqty"], button("Buy selected", lambda: model.market_buy()),
                       button("Cancel selected order", lambda: model.market_cancel())), False, False, 0)
    mt.pack_start(Gtk.Label(label="SELL FROM YOUR BAG", xalign=0), False, False, 0)
    mt.pack_start(Gtk.Label(label=TRADE_BAG_NOTE, xalign=0), False, False, 0)
    w["sellslot"] = entry(6)
    w["sellqty"] = entry(6, "1")
    w["sellprice"] = entry(10)
    w["days"] = Gtk.ComboBoxText()
    for d in TRADE_DURATIONS:
        w["days"].append_text(f"{d} day" + ("" if d == 1 else "s"))
    w["days"].set_active(TRADE_DURATIONS.index(14))
    w["sellsettle"] = entry(8)
    mt.pack_start(hbox(Gtk.Label(label="Bag slot"), w["sellslot"], Gtk.Label(label="Quantity"), w["sellqty"],
                       Gtk.Label(label="Price each (coins)"), w["sellprice"], Gtk.Label(label="Duration"), w["days"],
                       Gtk.Label(label="Settlement (optional)"), w["sellsettle"], button("Sell", lambda: model.market_sell())),
                  False, False, 0)
    w["mstatus"] = Gtk.Label(label="", xalign=0)
    w["mstatus"].set_line_wrap(True)
    mt.pack_start(w["mstatus"], False, False, 0)

    # Storage
    st = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=6, margin=10)
    nb.append_page(st, Gtk.Label(label="Storage"))
    w["shed"] = Gtk.ComboBoxText()
    shed_row = Gtk.Box(orientation=Gtk.Orientation.HORIZONTAL, spacing=6)
    shed_row.pack_start(Gtk.Label(label="Settlement"), False, False, 0)
    shed_row.pack_start(w["shed"], True, True, 0)
    shed_row.pack_start(button("Refresh", lambda: model.storage_refresh()), False, False, 0)
    st.pack_start(shed_row, False, False, 0)
    s3, w["stree"], w["sstore"] = tree(STORAGE_COLS)
    st.pack_start(s3, True, True, 0)
    w["wdqty"] = entry(8)
    w["sq"] = entry(22)
    w["sq"].connect("activate", lambda *_: model.storage_search())
    st.pack_start(hbox(Gtk.Label(label="Withdraw quantity (blank = all)"), w["wdqty"],
                       button("Withdraw selected", lambda: model.storage_withdraw()),
                       Gtk.Label(label="Search storage"), w["sq"], button("Search", lambda: model.storage_search())),
                  False, False, 0)
    st.pack_start(Gtk.Label(label="DEPOSIT FROM YOUR BAG", xalign=0), False, False, 0)
    st.pack_start(Gtk.Label(label="Deposits into the settlement picked above. " + TRADE_BAG_NOTE, xalign=0), False, False, 0)
    w["depslot"] = entry(6)
    w["depqty"] = entry(8)
    st.pack_start(hbox(Gtk.Label(label="Bag slot"), w["depslot"], Gtk.Label(label="Quantity (blank = all)"), w["depqty"],
                       button("Deposit", lambda: model.storage_deposit())), False, False, 0)
    w["sstatus"] = Gtk.Label(label="", xalign=0)
    w["sstatus"].set_line_wrap(True)
    st.pack_start(w["sstatus"], False, False, 0)

    view = _GtkTradeView(w)
    actions = TradeActions(session, lambda fn: GLib.idle_add(lambda: (fn(), False)[1]))
    model = TradeModel(actions, view)
    w["model"] = model
    state = {"closed": False, "was_signed": None}

    def refresh_state():
        if state["closed"]:
            return
        signed = actions.signed_in()
        enabled = signed and not actions.busy and not actions.cooldown_left()
        for btn in buttons:
            btn.set_sensitive(enabled)
        if not signed and state["was_signed"] is not False:
            for key in ("mstore", "ostore", "sstore"):
                w[key].clear()
            w["mstatus"].set_text(TRADE_SIGNED_OUT)
            w["sstatus"].set_text(TRADE_SIGNED_OUT)
        state["was_signed"] = signed

    actions.on_state = refresh_state

    def tick():
        if state["closed"]:
            return False
        actions.pump()
        refresh_state()
        return True

    def on_shed(_combo):
        if not w["shed_sync"] and not actions.busy:
            model.storage_load_shed()

    w["shed"].connect("changed", on_shed)

    def destroyed(*_):
        state["closed"] = True

    win.connect("destroy", destroyed)
    win.show_all()
    refresh_state()
    GLib.timeout_add(200, tick)
    return win

def restart_launcher() -> None:
    """Re-exec this GUI so the freshly downloaded soulwarden-launcher-gui.py is loaded."""
    script = str(Path(__file__).resolve())
    args = [a for a in sys.argv[1:] if a != "--sync-updates"]
    try:
        sys.stdout.flush()
    except Exception:  # noqa: BLE001
        pass
    os.execv(sys.executable, [sys.executable, script, *args])


def main() -> int:
    if not ENGINE.is_file():
        print(f"Missing launch engine: {ENGINE}", file=sys.stderr)
        return 1
    if "--sync-updates" in sys.argv:
        # Used by play-soulwarden-linux.sh (startup and after guest sign-in).
        args = sys.argv[1:]
        base = ""
        game = ""
        if "--server-base" in args and args.index("--server-base") + 1 < len(args):
            base = args[args.index("--server-base") + 1].rstrip("/")
        if "--game-dir" in args and args.index("--game-dir") + 1 < len(args):
            game = args[args.index("--game-dir") + 1]
        if not base:
            base = configured_server_base()
        if not game:
            game = default_game_dir(read_config())
        res = sync_client_updates(base, game, log=lambda m: print(m, flush=True))
        if res["gui_updated"]:
            print("GUI_UPDATED=1")
        return 0
    if "--bug-report" in sys.argv and bug_ipc_notify():
        return 0
    if "--selftest" in sys.argv:
        rts = detect_runtimes()
        print(f"engine={ENGINE}")
        print(f"config={CONFIG_FILE}")
        print(f"default_game_dir={default_game_dir(read_config())}")
        print("runtimes=" + "; ".join(f"{l}=>{v}" for l, v in rts))
        try:
            import tkinter  # noqa: F401
            print("tkinter=yes")
        except Exception:
            print("tkinter=no")
        try:
            import gi  # noqa: F401
            gi.require_version("Gtk", "3.0")
            from gi.repository import Gtk  # noqa: F401
            print("gtk3=yes")
        except Exception:
            print("gtk3=no")
        print("auto_update_files=" + ",".join(("steam_api64.dll",) + LINUX_UPDATE_FILES))
        if pvp_selftest() or bug_selftest() or trade_selftest():
            print("selftest=failed")
            return 1
        print("selftest=ok")
        return 0
    if "--bug-report" in sys.argv:
        return run_bug_report_command()
    try:
        import tkinter  # noqa: F401
        run_tk()
        return 0
    except ImportError:
        pass
    try:
        import gi  # noqa: F401
        run_gtk()
        return 0
    except Exception as ex:  # noqa: BLE001
        print("No GUI toolkit available (install python-tk, or python-gobject + gtk3).", file=sys.stderr)
        print(f"Details: {ex}", file=sys.stderr)
        print("Falling back to the command-line launcher.", file=sys.stderr)
        os.execvp("bash", ["bash", str(ENGINE), "--help"])
    return 1


if __name__ == "__main__":
    sys.exit(main())
