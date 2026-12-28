#!/usr/bin/env python3
"""Soulwarden Linux launcher GUI (Steam-free).

Dark, gold-accented desktop launcher for CachyOS / Linux. All staging, INI,
runtime and launch logic is delegated to play-soulwarden-linux.sh so the GUI
and CLI behave identically.

Toolkit: Tkinter when available (python-tk), otherwise GTK 3 via PyGObject.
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

    log("Soulwarden Linux launcher ready. Settings: " + str(CONFIG_FILE))
    win.show_all()
    GLib.idle_add(lambda: (check_server(), False)[1])
    GLib.timeout_add(900, lambda: (auto_update("startup"), False)[1])
    Gtk.main()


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
        print("selftest=ok")
        return 0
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
