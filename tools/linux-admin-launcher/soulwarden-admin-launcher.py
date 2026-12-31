#!/usr/bin/env python3
"""Soulwarden Community Edition — Linux Admin Launcher GUI.

Dark, gold-accented 8-section left-nav admin console for Soulwarden servers.
Pure Python 3 standard library + Tkinter (opens maximized, zero pip packages).

First-run: prompts for your server address and admin token and stores them
locally in ~/.config/soulwarden/admin-launcher.conf (mode 0600).
Nothing is baked into this script.
"""
from __future__ import annotations

import configparser
import json
import os
import stat
import sys
import threading
import urllib.error
import urllib.parse
import urllib.request
from datetime import datetime
from pathlib import Path

APP_TITLE = "Soulwarden Community Edition — Admin Launcher"
APP_VERSION = "1.2.0"

CONFIG_FILE = Path(
    os.environ.get("SOULWARDEN_ADMIN_CONFIG")
    or Path(os.environ.get("XDG_CONFIG_HOME", Path.home() / ".config"))
    / "soulwarden"
    / "admin-launcher.conf"
)

SECTIONS = [
    ("dashboard", "Dashboard", "Status, sessions & quick actions"),
    ("players", "Players", "Characters, guests, mounts & gear"),
    ("world", "World & Events", "World state, clock, territory & mutators"),
    ("economy", "Economy", "Trading Post, storage & Solo Exchange"),
    ("pvp", "PvP", "Queues, solo practice & PvP flag"),
    ("content", "Content & Quests", "Solo tuning, shrines, lore & presets"),
    ("server", "Server & Backups", "Snapshots, bug reports & safety"),
    ("settings", "Settings", "Server address, token & paths"),
]

# Theme palette matching the Windows WPF Admin Launcher
BG = "#0F141B"
SIDEBAR_BG = "#121821"
CARD_BG = "#171E28"
INSET_BG = "#11171F"
BORDER = "#263140"
GOLD = "#D4A44C"
GOLD_LIGHT = "#F1D38E"
TEXT = "#E6E1D6"
MUTED = "#8D98A8"
FAINT = "#5F6B7A"
OK_COLOR = "#4CC38A"
WARN_COLOR = "#E0A93B"
ERR_COLOR = "#D9534F"


class AdminConfig:
    """Local INI config for server address and admin token."""

    def __init__(self, path: Path = CONFIG_FILE) -> None:
        self.path = path
        self.host = ""
        self.http_port = "32200"
        self.dtls_port = "32210"
        self.admin_token = ""
        self.game_dir = ""

    def load(self) -> "AdminConfig":
        if not self.path.is_file():
            return self
        cp = configparser.ConfigParser(interpolation=None)
        cp.read(self.path, encoding="utf-8")
        if cp.has_section("SoulwardenAdmin"):
            sec = cp["SoulwardenAdmin"]
            self.host = sec.get("BackendHost", "").strip()
            self.http_port = sec.get("HttpPort", "32200").strip() or "32200"
            self.dtls_port = sec.get("DtlsPort", "32210").strip() or "32210"
            self.admin_token = sec.get("AdminToken", "").strip()
            self.game_dir = sec.get("GameDir", "").strip()
        return self

    def save(self) -> None:
        self.path.parent.mkdir(parents=True, exist_ok=True)
        cp = configparser.ConfigParser(interpolation=None)
        cp["SoulwardenAdmin"] = {
            "BackendHost": self.host,
            "HttpPort": self.http_port,
            "DtlsPort": self.dtls_port,
            "AdminToken": self.admin_token,
            "GameDir": self.game_dir,
        }
        tmp = self.path.with_suffix(".conf.tmp")
        with tmp.open("w", encoding="utf-8") as fh:
            cp.write(fh)
        os.chmod(tmp, stat.S_IRUSR | stat.S_IWUSR)
        tmp.replace(self.path)

    @property
    def needs_first_run(self) -> bool:
        return not self.host.strip() or not self.admin_token.strip()


class _NoRedirect(urllib.request.HTTPRedirectHandler):
    def redirect_request(self, req, fp, code, msg, headers, newurl):
        return None


_OPENER = urllib.request.build_opener(_NoRedirect())


class AdminApiClient:
    """HTTP client for Soulwarden /healthz and /admin/v1/* endpoints."""

    def __init__(self, host: str, port: str, token: str, timeout: float = 8.0) -> None:
        self.host = host.strip()
        self.port = port.strip() or "32200"
        self.token = token.strip()
        self.timeout = timeout

    @property
    def base_url(self) -> str:
        h = f"[{self.host}]" if (":" in self.host and not self.host.startswith("[")) else self.host
        return f"http://{h}:{self.port}"

    def probe(self) -> tuple[bool, str]:
        if not self.host:
            return False, "No server host configured"
        try:
            with _OPENER.open(self.base_url + "/healthz", timeout=self.timeout) as resp:
                body = resp.read().decode("utf-8", errors="replace")
                if resp.status != 200 or "ok" not in body.lower():
                    return False, f"/healthz HTTP {resp.status}"
            with _OPENER.open(self.base_url + "/v1/tls/ca.pem", timeout=self.timeout) as resp:
                pem = resp.read().decode("ascii", errors="replace")
                if resp.status != 200 or "BEGIN CERTIFICATE" not in pem:
                    return False, f"/v1/tls/ca.pem HTTP {resp.status}"
            return True, f"Online ({self.host}:{self.port})"
        except Exception as ex:
            return False, str(ex)

    def request(self, method: str, path: str, payload: dict | None = None) -> tuple[bool, dict | list | None, str]:
        if not self.host:
            return False, None, "Server host is not configured. Open Settings first."
        if not self.token:
            return False, None, "AdminToken is not configured. Open Settings first."
        url = self.base_url + path
        data = json.dumps(payload).encode("utf-8") if payload is not None else None
        headers = {"X-Soulwarden-Admin": self.token, "Accept": "application/json"}
        if data is not None:
            headers["Content-Type"] = "application/json"
        req = urllib.request.Request(url, data=data, headers=headers, method=method)
        try:
            with _OPENER.open(req, timeout=self.timeout) as resp:
                raw = resp.read().decode("utf-8", errors="replace")
                doc = json.loads(raw) if raw.strip() else {}
                return True, doc, f"HTTP {resp.status}"
        except urllib.error.HTTPError as ex:
            raw = ex.read().decode("utf-8", errors="replace")
            try:
                err_doc = json.loads(raw)
                msg = err_doc.get("error") or err_doc.get("message") or raw[:200]
            except Exception:
                msg = raw[:200] or str(ex)
            return False, None, f"HTTP {ex.code}: {msg}"
        except Exception as ex:
            return False, None, str(ex)


def format_size(n: int) -> str:
    if n >= 1024 * 1024:
        return f"{n / (1024 * 1024):.2f} MB"
    if n >= 1024:
        return f"{n / 1024:.1f} KB"
    return f"{n} B"


def format_epoch(ep: int) -> str:
    if not ep:
        return "—"
    return datetime.fromtimestamp(ep).strftime("%b %d, %Y %I:%M %p")


def run_selftest() -> int:
    import tempfile

    assert len(SECTIONS) == 8, f"expected 8 sections, got {len(SECTIONS)}"
    keys = [s[0] for s in SECTIONS]
    assert keys == ["dashboard", "players", "world", "economy", "pvp", "content", "server", "settings"]
    with tempfile.TemporaryDirectory() as td:
        cfg_path = Path(td) / "admin-launcher.conf"
        c = AdminConfig(cfg_path).load()
        assert c.needs_first_run is True
        c.host = "127.0.0.1"
        c.http_port = "32200"
        c.admin_token = "DEMO-KEY-12345"
        c.save()
        c2 = AdminConfig(cfg_path).load()
        assert c2.host == "127.0.0.1" and c2.http_port == "32200" and c2.admin_token == "DEMO-KEY-12345"
        assert c2.needs_first_run is False
        mode = stat.S_IMODE(os.stat(cfg_path).st_mode)
        assert mode == 0o600, f"expected 0600, got {oct(mode)}"
    client = AdminApiClient("127.0.0.1", "32200", "DEMO")
    assert client.base_url == "http://127.0.0.1:32200"
    assert format_size(2048) == "2.0 KB"
    assert format_size(2 * 1024 * 1024) == "2.00 MB"
    print("selftest=ok (8 sections, config round-trip 0600, client URL, formatters)")
    return 0


def run_smoke_test(host: str, port: str, token: str) -> int:
    """Read-only smoke test against a live Soulwarden backend (status + listings only)."""
    client = AdminApiClient(host, port, token)
    ok, msg = client.probe()
    print(f"probe: {'OK' if ok else 'FAIL'} ({msg})")
    if not ok:
        return 1
    endpoints = [
        "/admin/v1/state",
        "/admin/v1/tuning",
        "/admin/v1/backups",
        "/admin/v1/guests",
        "/admin/v1/market?limit=10",
        "/admin/v1/storage",
        "/admin/v1/territory",
        "/admin/v1/mutators",
        "/admin/v1/catalog/presets",
        "/admin/v1/exchange/catalog",
        "/admin/v1/bugreports?status=all",
    ]
    failures = 0
    for ep in endpoints:
        ok, doc, info = client.request("GET", ep)
        keys = list(doc.keys())[:6] if isinstance(doc, dict) else f"len={len(doc)}" if isinstance(doc, list) else "none"
        print(f"  GET {ep:32s} -> {'OK' if ok else 'FAIL'} ({info}) keys={keys}")
        if not ok:
            failures += 1
    return 0 if failures == 0 else 1


def run_gui() -> int:
    import tkinter as tk
    from tkinter import messagebox, ttk

    cfg = AdminConfig().load()
    root = tk.Tk()
    root.title(APP_TITLE)
    root.configure(bg=BG)
    root.minsize(960, 660)
    # Maximize window on launch (Linux X11/Wayland safe)
    try:
        root.attributes("-zoomed", True)
    except tk.TclError:
        try:
            root.state("zoomed")
        except tk.TclError:
            root.geometry("1280x820")

    style = ttk.Style(root)
    try:
        style.theme_use("clam")
    except tk.TclError:
        pass
    style.configure("TFrame", background=BG)
    style.configure("Card.TFrame", background=CARD_BG)
    style.configure("TLabel", background=CARD_BG, foreground=TEXT, font=("Sans", 10))
    style.configure("Muted.TLabel", background=CARD_BG, foreground=MUTED, font=("Sans", 9))
    style.configure("Gold.TLabel", background=CARD_BG, foreground=GOLD, font=("Sans", 9, "bold"))
    style.configure("TCheckbutton", background=CARD_BG, foreground=TEXT, font=("Sans", 10))

    state = {
        "section": "settings" if cfg.needs_first_run else "dashboard",
        "characters": [],
        "selected_char": tk.StringVar(value=""),
        "active_sessions": 0,
        "status_text": tk.StringVar(value="Ready."),
        "badge_text": tk.StringVar(value="Checking…"),
        "dash_sessions": tk.StringVar(value="—"),
        "dash_chars": tk.StringVar(value="—"),
        "dash_clock": tk.StringVar(value="—"),
        "server_sessions": tk.StringVar(value="Run Safety Check to inspect active sessions."),
        "world_summary": tk.StringVar(value="Click Refresh World to load live counts."),
        "pvp_mode": tk.StringVar(value="arena_3v3"),
        "pvp_solo": tk.BooleanVar(value=True),
        "pvp_status": tk.StringVar(value="Ready."),
        "tuning_preset": tk.StringVar(value="custom"),
        "tuning_xp": tk.DoubleVar(value=1.0),
        "tuning_coin": tk.DoubleVar(value=1.0),
        "tuning_loot": tk.DoubleVar(value=1.0),
        "tuning_cosmetics": tk.BooleanVar(value=False),
        "tuning_ftue": tk.BooleanVar(value=False),  # FTUE prologue off by default
        "tuning_status": tk.StringVar(value="Click Reload Tuning to fetch live values."),
        "host_var": tk.StringVar(value=cfg.host),
        "http_port_var": tk.StringVar(value=cfg.http_port),
        "dtls_port_var": tk.StringVar(value=cfg.dtls_port),
        "token_var": tk.StringVar(value=cfg.admin_token),
        "game_dir_var": tk.StringVar(value=cfg.game_dir),
        "show_token": tk.BooleanVar(value=False),
    }

    def api() -> AdminApiClient:
        return AdminApiClient(state["host_var"].get(), state["http_port_var"].get(), state["token_var"].get())

    def set_status(msg: str) -> None:
        root.after(0, lambda: state["status_text"].set(msg))

    def bg(fn):
        threading.Thread(target=fn, daemon=True).start()

    # Persistent bottom status bar
    bottom = tk.Frame(root, bg=SIDEBAR_BG, height=44, highlightbackground=BORDER, highlightthickness=1)
    bottom.pack(side="bottom", fill="x")
    tk.Label(bottom, textvariable=state["status_text"], bg=SIDEBAR_BG, fg=TEXT, anchor="w", font=("Sans", 10)).pack(
        side="left", padx=16, pady=10, fill="x", expand=True
    )
    tk.Label(bottom, text=f"v{APP_VERSION} · Config: {cfg.path}", bg=SIDEBAR_BG, fg=FAINT, font=("Sans", 9)).pack(
        side="right", padx=16
    )

    # Main layout: Left Sidebar + Right Content
    body = tk.Frame(root, bg=BG)
    body.pack(side="top", fill="both", expand=True)

    sidebar = tk.Frame(body, bg=SIDEBAR_BG, width=248, highlightbackground=BORDER, highlightthickness=1)
    sidebar.pack(side="left", fill="y")
    sidebar.pack_propagate(False)

    # Sidebar brand header
    brand = tk.Frame(sidebar, bg=SIDEBAR_BG)
    brand.pack(fill="x", padx=14, pady=(16, 12))
    tk.Label(brand, text="Soulwarden", bg=SIDEBAR_BG, fg=GOLD_LIGHT, font=("Sans", 15, "bold")).pack(anchor="w")
    tk.Label(brand, text="Community Edition · Admin", bg=SIDEBAR_BG, fg=MUTED, font=("Sans", 9)).pack(anchor="w")
    badge_lbl = tk.Label(brand, textvariable=state["badge_text"], bg="#1C2531", fg=GOLD_LIGHT, padx=8, pady=3, font=("Sans", 9, "bold"))
    badge_lbl.pack(anchor="w", pady=(8, 0))

    # Content pane with scroll
    right = tk.Frame(body, bg=BG)
    right.pack(side="left", fill="both", expand=True)

    header_bar = tk.Frame(right, bg=BG)
    header_bar.pack(fill="x", padx=24, pady=(18, 8))
    sec_title = tk.Label(header_bar, text="Dashboard", bg=BG, fg=TEXT, font=("Sans", 18, "bold"))
    sec_title.pack(anchor="w")
    sec_sub = tk.Label(header_bar, text="", bg=BG, fg=MUTED, font=("Sans", 10))
    sec_sub.pack(anchor="w")

    # Shared Character Selector bar
    char_bar = tk.Frame(right, bg=CARD_BG, highlightbackground=BORDER, highlightthickness=1, padx=12, pady=8)
    tk.Label(char_bar, text="ACTIVE CHARACTER", bg=CARD_BG, fg=GOLD, font=("Sans", 9, "bold")).pack(side="left", padx=(0, 10))
    char_combo = ttk.Combobox(char_bar, textvariable=state["selected_char"], width=36, state="readonly")
    char_combo.pack(side="left")

    canvas = tk.Canvas(right, bg=BG, highlightthickness=0)
    vbar = ttk.Scrollbar(right, orient="vertical", command=canvas.yview)
    content_holder = tk.Frame(canvas, bg=BG)
    content_holder.bind("<Configure>", lambda e: canvas.configure(scrollregion=canvas.bbox("all")))
    win_id = canvas.create_window((0, 0), window=content_holder, anchor="nw")
    canvas.bind("<Configure>", lambda e: canvas.itemconfigure(win_id, width=e.width))
    canvas.configure(yscrollcommand=vbar.set)
    vbar.pack(side="right", fill="y")
    canvas.pack(side="left", fill="both", expand=True, padx=24, pady=8)

    def make_card(parent, title: str) -> tk.Frame:
        card = tk.Frame(parent, bg=CARD_BG, highlightbackground=BORDER, highlightthickness=1, padx=16, pady=14)
        card.pack(fill="x", pady=(0, 14))
        tk.Label(card, text=title.upper(), bg=CARD_BG, fg=GOLD, font=("Sans", 9, "bold")).pack(anchor="w", pady=(0, 8))
        return card

    def make_btn(parent, text: str, cmd) -> tk.Button:
        return tk.Button(
            parent, text=text, command=cmd, bg="#1E2736", fg=TEXT, activebackground="#2A3649",
            activeforeground=GOLD_LIGHT, relief="flat", padx=12, pady=6, cursor="hand2", font=("Sans", 9, "bold")
        )

    def make_entry(parent, var=None, width=28, show="") -> tk.Entry:
        return tk.Entry(
            parent, textvariable=var, width=width, show=show, bg=INSET_BG, fg=TEXT,
            insertbackground=GOLD, relief="flat", highlightbackground=BORDER, highlightthickness=1
        )

    frames: dict[str, tk.Frame] = {}
    for key, _, _ in SECTIONS:
        frames[key] = tk.Frame(content_holder, bg=BG)

    # ---- 1. DASHBOARD ----
    f_dash = frames["dashboard"]
    c_ov = make_card(f_dash, "Server Overview")
    stat_row = tk.Frame(c_ov, bg=CARD_BG)
    stat_row.pack(fill="x", pady=(0, 10))
    for lbl, var in [("ACTIVE SESSIONS", state["dash_sessions"]), ("CHARACTERS", state["dash_chars"]), ("WORLD CLOCK", state["dash_clock"])]:
        box = tk.Frame(stat_row, bg=INSET_BG, highlightbackground=BORDER, highlightthickness=1, padx=14, pady=10)
        box.pack(side="left", fill="x", expand=True, padx=(0, 10))
        tk.Label(box, text=lbl, bg=INSET_BG, fg=MUTED, font=("Sans", 8, "bold")).pack(anchor="w")
        tk.Label(box, textvariable=var, bg=INSET_BG, fg=GOLD_LIGHT, font=("Sans", 18, "bold")).pack(anchor="w")

    dash_chars_box = tk.Listbox(make_card(f_dash, "Characters on Server"), bg=INSET_BG, fg=TEXT, height=7, relief="flat", highlightbackground=BORDER, highlightthickness=1)
    dash_chars_box.pack(fill="x")

    def refresh_dashboard():
        def work():
            c = api()
            ok_p, msg_p = c.probe()
            root.after(0, lambda: state["badge_text"].set("Online" if ok_p else "Offline"))
            if not ok_p:
                set_status(f"Server probe failed: {msg_p}")
                return
            ok, doc, info = c.request("GET", "/admin/v1/state")
            if not ok or not isinstance(doc, dict):
                set_status(f"/admin/v1/state: {info}")
                return
            sessions = int(doc.get("activeSessions", 0) or 0)
            chars = doc.get("characters", []) or []
            clock = (doc.get("worldClock") or {}).get("phase", "—")
            rows = []
            ids = []
            for ch in chars:
                cid = ch.get("characterId", "")
                nm = ch.get("name", "?")
                lv = ch.get("level", 0)
                on = " · ONLINE" if ch.get("online") else ""
                if ch.get("online") and sessions == 0:
                    sessions += 1
                rows.append(f"{nm} (Lv {lv}{on}) [{cid}]")
                ids.append(cid)
            state["active_sessions"] = sessions
            def ui():
                state["dash_sessions"].set(str(sessions))
                state["dash_chars"].set(str(len(rows)))
                state["dash_clock"].set(str(clock))
                state["server_sessions"].set(
                    "0 active sessions (safe for offline maintenance)" if sessions == 0
                    else f"{sessions} active session(s) — DO NOT restart without confirming"
                )
                dash_chars_box.delete(0, "end")
                for r in rows:
                    dash_chars_box.insert("end", r)
                char_combo["values"] = ids
                if ids and not state["selected_char"].get():
                    state["selected_char"].set(ids[0])
                set_status(f"Connected · {sessions} active session(s), {len(rows)} character(s).")
            root.after(0, ui)
        bg(work)

    def safe_maintenance_check():
        refresh_dashboard()
        n = state["active_sessions"]
        if n > 0:
            messagebox.showwarning("Server Safety Check", f"WARNING: {n} active player session(s) connected.\n\nDo not restart or restore while players are in game.")
        else:
            messagebox.showinfo("Server Safety Check", "0 active sessions connected.\n\nServer is safe for snapshot or maintenance.")

    c_qa = make_card(f_dash, "Quick Actions")
    qa_row = tk.Frame(c_qa, bg=CARD_BG)
    qa_row.pack(fill="x")
    make_btn(qa_row, "Refresh Live State", refresh_dashboard).pack(side="left", padx=(0, 8))
    make_btn(qa_row, "Safe Maintenance Check", safe_maintenance_check).pack(side="left", padx=(0, 8))

    # ---- 2. PLAYERS ----
    f_players = frames["players"]
    c_pgrant = make_card(f_players, "Player Grants, Flags & Admin Commands")
    p_row1 = tk.Frame(c_pgrant, bg=CARD_BG)
    p_row1.pack(fill="x", pady=(0, 8))
    tk.Label(p_row1, text="Coin:", bg=CARD_BG, fg=MUTED).pack(side="left", padx=(0, 6))
    gold_entry = make_entry(p_row1, width=12)
    gold_entry.insert(0, "1000")
    gold_entry.pack(side="left", padx=(0, 8))
    def grant_gold():
        cid = state["selected_char"].get()
        if not cid:
            messagebox.showwarning("No Character", "Select an active character first.")
            return
        try:
            amt = int(gold_entry.get().strip())
        except ValueError:
            messagebox.showwarning("Invalid Amount", "Enter a whole number.")
            return
        bg(lambda: set_status(str(api().request("POST", "/admin/v1/commands", {"command": "grant_gold", "characterId": cid, "amount": amt})[2])))
    make_btn(p_row1, "Grant Coin", grant_gold).pack(side="left", padx=(0, 14))
    make_btn(p_row1, "PvP Flag ON", lambda: bg(lambda: set_status(api().request("POST", "/admin/v1/commands", {"command": "set_pvp_flag", "characterId": state["selected_char"].get(), "flagged": True})[2]))).pack(side="left", padx=(0, 6))
    make_btn(p_row1, "PvP Flag OFF", lambda: bg(lambda: set_status(api().request("POST", "/admin/v1/commands", {"command": "set_pvp_flag", "characterId": state["selected_char"].get(), "flagged": False})[2]))).pack(side="left")

    p_row2 = tk.Frame(c_pgrant, bg=CARD_BG)
    p_row2.pack(fill="x")
    tk.Label(p_row2, text="Command:", bg=CARD_BG, fg=MUTED).pack(side="left", padx=(0, 6))
    cmd_entry = make_entry(p_row2, width=20)
    cmd_entry.pack(side="left", padx=(0, 8))
    tk.Label(p_row2, text="JSON Args:", bg=CARD_BG, fg=MUTED).pack(side="left", padx=(0, 6))
    args_entry = make_entry(p_row2, width=28)
    args_entry.pack(side="left", padx=(0, 8))
    def run_cmd():
        cmd = cmd_entry.get().strip()
        if not cmd:
            return
        if not messagebox.askyesno("Confirm Admin Command", f"Run command '{cmd}' on character '{state['selected_char'].get()}'?"):
            return
        payload = {"command": cmd}
        if state["selected_char"].get():
            payload["characterId"] = state["selected_char"].get()
        raw = args_entry.get().strip()
        if raw:
            try:
                payload.update(json.loads(raw))
            except Exception as ex:
                messagebox.showerror("Invalid JSON", str(ex))
                return
        bg(lambda: set_status(f"Command '{cmd}': " + api().request("POST", "/admin/v1/commands", payload)[2]))
    make_btn(p_row2, "Run Command", run_cmd).pack(side="left")

    c_guests = make_card(f_players, "Guest Accounts (/admin/v1/guests)")
    guests_list = tk.Listbox(c_guests, bg=INSET_BG, fg=TEXT, height=6, relief="flat", highlightbackground=BORDER, highlightthickness=1)
    guests_list.pack(fill="x", pady=(0, 8))
    def refresh_guests():
        def work():
            ok, doc, info = api().request("GET", "/admin/v1/guests")
            if not ok or not isinstance(doc, dict):
                set_status(f"Guests: {info}")
                return
            accts = doc.get("guests") or doc.get("accounts") or []
            def ui():
                guests_list.delete(0, "end")
                for a in accts:
                    st = "enabled" if a.get("enabled", True) else "disabled"
                    guests_list.insert("end", f"{a.get('username','?')}  [{st}]  id={a.get('accountId','')}")
                set_status(f"Loaded {len(accts)} guest account(s).")
            root.after(0, ui)
        bg(work)
    g_row = tk.Frame(c_guests, bg=CARD_BG)
    g_row.pack(fill="x")
    make_btn(g_row, "Refresh Guests", refresh_guests).pack(side="left", padx=(0, 8))

    # ---- 3. WORLD & EVENTS ----
    f_world = frames["world"]
    c_world = make_card(f_world, "Live World Summary & Territory")
    tk.Label(c_world, textvariable=state["world_summary"], bg=CARD_BG, fg=TEXT, justify="left").pack(anchor="w", pady=(0, 8))
    def refresh_world():
        def work():
            c = api()
            _, f_doc, _ = c.request("GET", "/admin/v1/fishing")
            _, h_doc, _ = c.request("GET", "/admin/v1/housing")
            _, t_doc, _ = c.request("GET", "/admin/v1/territory")
            _, m_doc, _ = c.request("GET", "/admin/v1/mutators")
            txt = (
                f"Fishing: {'loaded' if f_doc else '—'}   |   "
                f"Housing: {'loaded' if h_doc else '—'}   |   "
                f"Territory: {'loaded' if t_doc else '—'}   |   "
                f"Mutators: {'loaded' if m_doc else '—'}"
            )
            root.after(0, lambda: state["world_summary"].set(txt))
            set_status("World systems refreshed.")
        bg(work)
    w_row = tk.Frame(c_world, bg=CARD_BG)
    w_row.pack(fill="x")
    make_btn(w_row, "Refresh World", refresh_world).pack(side="left", padx=(0, 8))
    for phase in ("dawn", "day", "dusk", "night"):
        make_btn(w_row, f"Clock: {phase.title()}", lambda p=phase: bg(lambda: set_status(f"World clock -> {p}: " + api().request("POST", "/admin/v1/commands", {"command": "set_world_time", "phase": p})[2]))).pack(side="left", padx=(0, 6))

    # ---- 4. ECONOMY ----
    f_econ = frames["economy"]
    c_econ = make_card(f_econ, "Trading Post, Storage & Solo Exchange")
    econ_list = tk.Listbox(c_econ, bg=INSET_BG, fg=TEXT, height=8, relief="flat", highlightbackground=BORDER, highlightthickness=1)
    econ_list.pack(fill="x", pady=(0, 8))
    def refresh_econ():
        def work():
            ok, doc, info = api().request("GET", "/admin/v1/market?limit=100")
            if not ok or not isinstance(doc, dict):
                set_status(f"Market: {info}")
                return
            listings = doc.get("orders") or doc.get("listings") or []
            def ui():
                econ_list.delete(0, "end")
                for o in listings:
                    econ_list.insert("end", f"{o.get('itemId','?')} x{o.get('quantity',1)} · {o.get('unitPrice',0)} coin")
                set_status(f"Loaded {len(listings)} Trading Post listing(s).")
            root.after(0, ui)
        bg(work)
    e_row = tk.Frame(c_econ, bg=CARD_BG)
    e_row.pack(fill="x")
    make_btn(e_row, "Refresh Market", refresh_econ).pack(side="left", padx=(0, 8))
    make_btn(e_row, "Run Auto-Buyback Tick", lambda: bg(lambda: set_status("Auto-buyback: " + api().request("POST", "/admin/v1/market", {"action": "auto_buyback"})[2]))).pack(side="left")

    # ---- 5. PVP ----
    f_pvp = frames["pvp"]
    c_pvp = make_card(f_pvp, "Admin PvP Match Queues (Opt-In)")
    tk.Label(c_pvp, text="Unflagged players remain immune to PvP. Use Solo Practice for 1-player matches.", bg=CARD_BG, fg=MUTED).pack(anchor="w", pady=(0, 8))
    pvp_row = tk.Frame(c_pvp, bg=CARD_BG)
    pvp_row.pack(fill="x", pady=(0, 8))
    ttk.Combobox(pvp_row, textvariable=state["pvp_mode"], values=["arena_3v3", "outpost_rush", "war", "ctf"], state="readonly", width=18).pack(side="left", padx=(0, 10))
    ttk.Checkbutton(pvp_row, text="Solo practice (minPlayers=1)", variable=state["pvp_solo"]).pack(side="left", padx=(0, 10))
    def pvp_cmd(cmd: str):
        cid = state["selected_char"].get()
        if not cid:
            messagebox.showwarning("No Character", "Select a character first.")
            return
        payload = {"command": cmd, "characterId": cid, "mode": state["pvp_mode"].get()}
        if cmd == "join_pvp_mode" and state["pvp_solo"].get():
            payload["minPlayers"] = 1
        bg(lambda: set_status(f"PvP {cmd}: " + api().request("POST", "/admin/v1/commands", payload)[2]))
    make_btn(pvp_row, "Join", lambda: pvp_cmd("join_pvp_mode")).pack(side="left", padx=(0, 6))
    make_btn(pvp_row, "Leave", lambda: pvp_cmd("leave_pvp_mode")).pack(side="left", padx=(0, 6))
    make_btn(pvp_row, "Status", lambda: pvp_cmd("pvp_mode_status")).pack(side="left")

    # ---- 6. CONTENT & QUESTS ----
    f_content = frames["content"]
    c_tun = make_card(f_content, "Solo Tuning, Cosmetics & FTUE")
    tk.Label(c_tun, textvariable=state["tuning_status"], bg=CARD_BG, fg=MUTED).pack(anchor="w", pady=(0, 8))
    t_row = tk.Frame(c_tun, bg=CARD_BG)
    t_row.pack(fill="x", pady=(0, 8))
    ttk.Checkbutton(t_row, text="Unlock All Store Cosmetics", variable=state["tuning_cosmetics"]).pack(side="left", padx=(0, 16))
    ttk.Checkbutton(t_row, text="Enable FTUE Prologue (off by default)", variable=state["tuning_ftue"]).pack(side="left")
    def load_tuning():
        def work():
            ok, doc, info = api().request("GET", "/admin/v1/tuning")
            if not ok or not isinstance(doc, dict):
                root.after(0, lambda: state["tuning_status"].set(f"Tuning load failed: {info}"))
                return
            t = doc.get("tuning") or doc
            def ui():
                state["tuning_cosmetics"].set(bool(t.get("unlockAllStoreCosmetics", False)))
                state["tuning_ftue"].set(bool(t.get("enableFtuePrologue", False)))
                state["tuning_status"].set(f"Loaded tuning · XP {t.get('characterXpMultiplier', 1)}x · Coin {t.get('coinMultiplier', 1)}x · Loot {t.get('lootDropMultiplier', 1)}x")
            root.after(0, ui)
        bg(work)
    t_btn_row = tk.Frame(c_tun, bg=CARD_BG)
    t_btn_row.pack(fill="x")
    make_btn(t_btn_row, "Reload Tuning", load_tuning).pack(side="left", padx=(0, 8))
    make_btn(t_btn_row, "Apply Cosmetics/FTUE", lambda: bg(lambda: set_status("Tuning applied: " + api().request("POST", "/admin/v1/tuning", {"unlockAllStoreCosmetics": state["tuning_cosmetics"].get(), "enableFtuePrologue": state["tuning_ftue"].get()})[2]))).pack(side="left")

    # ---- 7. SERVER & BACKUPS ----
    f_srv = frames["server"]
    c_safe = make_card(f_srv, "Server Safety & Active Sessions")
    tk.Label(c_safe, textvariable=state["server_sessions"], bg=CARD_BG, fg=GOLD_LIGHT, font=("Sans", 10, "bold")).pack(anchor="w", pady=(0, 8))
    make_btn(c_safe, "Run Safety Check", safe_maintenance_check).pack(anchor="w")

    c_bkp = make_card(f_srv, "Database Backups & Snapshots (/admin/v1/backups)")
    bkp_list = tk.Listbox(c_bkp, bg=INSET_BG, fg=TEXT, height=6, relief="flat", highlightbackground=BORDER, highlightthickness=1)
    bkp_list.pack(fill="x", pady=(0, 8))
    def refresh_backups():
        def work():
            ok, doc, info = api().request("GET", "/admin/v1/backups")
            if not ok or not isinstance(doc, dict):
                set_status(f"Backups: {info}")
                return
            items = doc.get("backups", []) or []
            def ui():
                bkp_list.delete(0, "end")
                for b in items:
                    bkp_list.insert("end", f"{b.get('file','?')}  ·  {format_size(int(b.get('sizeBytes',0) or 0))}  ·  {format_epoch(int(b.get('modifiedEpoch',0) or 0))}")
                set_status(f"Loaded {len(items)} snapshot(s).")
            root.after(0, ui)
        bg(work)
    b_row = tk.Frame(c_bkp, bg=CARD_BG)
    b_row.pack(fill="x")
    make_btn(b_row, "Refresh Snapshots", refresh_backups).pack(side="left", padx=(0, 8))
    make_btn(b_row, "Create Snapshot Now", lambda: bg(lambda: (api().request("POST", "/admin/v1/backups", {"action": "create", "label": "manual"}), refresh_backups()))).pack(side="left")

    c_bug = make_card(f_srv, "Bug Reports Triage (/admin/v1/bugreports)")
    bug_list = tk.Listbox(c_bug, bg=INSET_BG, fg=TEXT, height=6, relief="flat", highlightbackground=BORDER, highlightthickness=1)
    bug_list.pack(fill="x", pady=(0, 8))
    def refresh_bugs():
        def work():
            ok, doc, info = api().request("GET", "/admin/v1/bugreports?status=all")
            if not ok or not isinstance(doc, dict):
                set_status(f"Bug reports: {info}")
                return
            reps = doc.get("reports", []) or []
            def ui():
                bug_list.delete(0, "end")
                for r in reps:
                    bug_list.insert("end", f"[{r.get('status','open')}] #{r.get('id','?')} · {r.get('category','')} · {str(r.get('description',''))[:80]}")
                set_status(f"Loaded {len(reps)} bug report(s).")
            root.after(0, ui)
        bg(work)
    make_btn(c_bug, "Refresh Bug Reports", refresh_bugs).pack(anchor="w")

    # ---- 8. SETTINGS ----
    f_set = frames["settings"]
    c_conn = make_card(f_set, "Server Connection & Admin Authentication")
    tk.Label(c_conn, text="Enter your Soulwarden server address (e.g. 127.0.0.1 or server.example.invalid) and AdminToken.\nSaved locally to " + str(cfg.path) + " (mode 0600).", bg=CARD_BG, fg=MUTED, justify="left").pack(anchor="w", pady=(0, 10))
    grid = tk.Frame(c_conn, bg=CARD_BG)
    grid.pack(fill="x", pady=(0, 10))
    tk.Label(grid, text="Server Host / IP", bg=CARD_BG, fg=MUTED).grid(row=0, column=0, sticky="w", pady=4)
    make_entry(grid, state["host_var"], width=36).grid(row=0, column=1, sticky="w", padx=10, pady=4)
    tk.Label(grid, text="HTTP Port", bg=CARD_BG, fg=MUTED).grid(row=1, column=0, sticky="w", pady=4)
    make_entry(grid, state["http_port_var"], width=12).grid(row=1, column=1, sticky="w", padx=10, pady=4)
    tk.Label(grid, text="DTLS Port", bg=CARD_BG, fg=MUTED).grid(row=2, column=0, sticky="w", pady=4)
    make_entry(grid, state["dtls_port_var"], width=12).grid(row=2, column=1, sticky="w", padx=10, pady=4)
    tk.Label(grid, text="Admin Token", bg=CARD_BG, fg=MUTED).grid(row=3, column=0, sticky="w", pady=4)
    tok_entry = make_entry(grid, state["token_var"], width=44, show="*")
    tok_entry.grid(row=3, column=1, sticky="w", padx=10, pady=4)
    def toggle_tok():
        tok_entry.configure(show="" if state["show_token"].get() else "*")
    ttk.Checkbutton(grid, text="Show token", variable=state["show_token"], command=toggle_tok).grid(row=3, column=2, padx=6)

    def save_and_test():
        cfg.host = state["host_var"].get().strip()
        cfg.http_port = state["http_port_var"].get().strip() or "32200"
        cfg.dtls_port = state["dtls_port_var"].get().strip() or "32210"
        cfg.admin_token = state["token_var"].get().strip()
        cfg.game_dir = state["game_dir_var"].get().strip()
        cfg.save()
        set_status(f"Saved settings to {cfg.path}. Testing connection…")
        refresh_dashboard()

    make_btn(c_conn, "Save & Test Connection", save_and_test).pack(anchor="w")

    # Sidebar nav buttons
    nav_btns: dict[str, tk.Button] = {}
    def show_section(key: str):
        state["section"] = key
        for k, fr in frames.items():
            fr.pack_forget()
        frames[key].pack(fill="both", expand=True)
        for k, title, sub in SECTIONS:
            if k == key:
                sec_title.configure(text=title)
                sec_sub.configure(text=sub)
        if key in ("players", "economy", "pvp", "content"):
            char_bar.pack(fill="x", padx=24, pady=(0, 6), before=canvas)
        else:
            char_bar.pack_forget()
        for k, b in nav_btns.items():
            b.configure(bg="#1E2634" if k == key else SIDEBAR_BG, fg=GOLD_LIGHT if k == key else "#B4BECC")
        if key == "dashboard":
            refresh_dashboard()
        elif key == "players":
            refresh_guests()
        elif key == "world":
            refresh_world()
        elif key == "economy":
            refresh_econ()
        elif key == "content":
            load_tuning()
        elif key == "server":
            refresh_backups()
            refresh_bugs()

    tk.Label(sidebar, text="ADMINISTRATION", bg=SIDEBAR_BG, fg=FAINT, font=("Sans", 8, "bold")).pack(anchor="w", padx=16, pady=(4, 6))
    for key, title, sub in SECTIONS:
        b = tk.Button(
            sidebar, text=f"{title}\n{sub}", anchor="w", justify="left", relief="flat",
            bg=SIDEBAR_BG, fg="#B4BECC", activebackground="#1A2230", activeforeground=TEXT,
            padx=14, pady=8, cursor="hand2", font=("Sans", 9, "bold"),
            command=lambda k=key: show_section(k)
        )
        b.pack(fill="x", padx=8, pady=2)
        nav_btns[key] = b

    show_section(state["section"])
    root.mainloop()
    return 0


def main() -> int:
    if "--selftest" in sys.argv:
        return run_selftest()
    if "--smoke-test" in sys.argv:
        host = os.environ.get("SOULWARDEN_HOST", "127.0.0.1")
        port = os.environ.get("SOULWARDEN_PORT", "32200")
        token = os.environ.get("SOULWARDEN_ADMIN_TOKEN", "")
        return run_smoke_test(host, port, token)
    return run_gui()


if __name__ == "__main__":
    sys.exit(main())
