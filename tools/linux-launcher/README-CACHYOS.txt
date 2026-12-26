SOULWARDEN - CACHYOS / LINUX STEAM-FREE OFFLINE PACKAGE
=========================================================

Step-by-step guide to run New World build 22469132 against your Soulwarden
server on CachyOS (or another Arch-based / Linux desktop) without Steam
installed or running. You need your own legitimately owned copy of New World
build 22469132 (the portable client folder).


WHAT IS IN THIS PACKAGE
-----------------------
  linux-cachyos/
    Soulwarden-Linux-Launcher.sh   Starts the GUI if a desktop session exists, else the CLI
    play-soulwarden-linux.sh       Command-line launcher and shared launch engine
    soulwarden-launcher-gui.py     Dark, gold-accented GUI (Tk, or GTK 3 fallback)
    Install-Desktop-Shortcut.sh    Adds a "Soulwarden" entry to your app menu
    soulwarden-icon.svg            Icon used by the desktop entry
    steam_api64.dll                Soulwarden game hook (SHA-256 verified when staged)
    README-CACHYOS.txt             This guide
    SHA256SUMS.txt                 Checksums of every file in this folder
    runtime/
      GE-Proton11-19-x86_64.tar.gz       Bundled Proton (Steam-free)
      GE-Proton11-19-x86_64.sha512sum    Upstream checksum for the GE-Proton tarball
      umu-launcher-1.4.4-zipapp.tar      Bundled umu-launcher (runs Proton without Steam)
      SteamLinuxRuntime_4.tar.xz         Steam Linux Runtime 4 container GE-Proton 11 needs
      steamrt4-SHA256SUMS, steamrt4-VERSION.txt
      extracted/                         Created on first launch

The package does NOT contain the game. The ~76 GB client is kept once, beside
this folder or wherever you choose.

The Soulwarden Community source repository has the launcher scripts of this
folder only. steam_api64.dll, SHA256SUMS.txt, and the runtime/ archives come
with the offline package; from a source checkout, build the hook with
tools/build-soulwarden-game-hook.sh or let the launcher download it from your
server, and use a system proton-cachyos / umu-run or put the runtime archives
in runtime/ yourself.


STEP 1 - UNZIP linux-cachyos.zip
--------------------------------
Copy linux-cachyos.zip from your archive/backup drive (22469132-portable/linux-cachyos.zip) or
from the release folder to your CachyOS machine, then:

  cd ~/Downloads
  unzip linux-cachyos.zip

This creates ./linux-cachyos/. Info-ZIP's unzip restores the Unix executable
bits stored in the archive, so the .sh and .py launchers should already be
executable. If a file manager or another unzip tool dropped those bits
(you see "Permission denied" when running a script), restore them:

  cd linux-cachyos
  chmod +x *.sh soulwarden-launcher-gui.py

Optional integrity check:

  cd linux-cachyos
  sha256sum -c SHA256SUMS.txt        # every line should say OK

If "unzip" is missing:  sudo pacman -S unzip


STEP 2 - PUT THE PACKAGE NEXT TO THE GAME (OR POINT AT IT)
----------------------------------------------------------
Option A - run straight from the portable archive layout (simplest):

  22469132-portable/
    client/              <- New World build 22469132 (Bin64/NewWorld.exe)
    linux-cachyos/       <- this package

  The launcher automatically uses ../client when it contains Bin64/NewWorld.exe.
  Running over the network share works but loads slowly.

Option B - copy to a local SSD for the fastest load times (recommended):

  mkdir -p ~/Games/Soulwarden
  cp -a /path/to/22469132-portable/client       ~/Games/Soulwarden/
  cp -a /path/to/linux-cachyos                  ~/Games/Soulwarden/
  # or unzip linux-cachyos.zip inside ~/Games/Soulwarden

  Result:
    ~/Games/Soulwarden/
      client/
      linux-cachyos/

  If you keep the client somewhere else, choose it with the GUI "Browse..."
  button under GAME FOLDER, or on the CLI:
    ./play-soulwarden-linux.sh --game-dir /path/to/client

The game folder must contain Bin64/NewWorld.exe. The launcher stages the hook,
ca.pem reference copy and soulwarden.ini into <game>/Bin64, and creates its
isolated Wine prefix at <game>/.soulwarden-wineprefix.


STEP 3 - CHOOSE THE PROTON RUNTIME
----------------------------------
Bundled offline runtime (default, no Steam, no internet needed):
  - GE-Proton 11-19, umu-launcher 1.4.4 and Steam Linux Runtime 4 are bundled
    as archives.
  - On the first real launch the launcher extracts GE-Proton and umu into
    runtime/extracted/, and installs Steam Linux Runtime 4 into
    ~/.local/share/umu/steamrt4 (only if it is not already installed there).
  - To extract ahead of time:  ./play-soulwarden-linux.sh --extract-runtime

System runtime (if you already have it installed):
  - proton-cachyos is detected in:
      /usr/share/steam/compatibilitytools.d/proton-cachyos*
      ~/.local/share/Steam/compatibilitytools.d/proton-cachyos*
      ~/.steam/root/compatibilitytools.d/proton-cachyos*
      /opt/proton-cachyos*
  - system umu-run (/usr/bin/umu-run) is used only if the bundled umu is absent.
  - Install on CachyOS if desired:  sudo pacman -S proton-cachyos umu-launcher

Picking in the GUI: PROTON RUNTIME drop-down ->
  "Auto (bundled GE-Proton, else proton-cachyos)", "Bundled GE-Proton...",
  "System proton-cachyos...", another detected Proton, or "Custom folder..."
  plus Browse.

Picking on the CLI:
  ./play-soulwarden-linux.sh --proton auto        # default
  ./play-soulwarden-linux.sh --proton bundled
  ./play-soulwarden-linux.sh --proton cachyos
  ./play-soulwarden-linux.sh --proton /path/to/proton-folder
  ./play-soulwarden-linux.sh --list-runtimes      # show what was detected


STEP 4 - CHOOSE THE SERVER (LAN OR TAILSCALE)
---------------------------------------------
  LAN (same home network):   http://127.0.0.1:32200 (same machine), or your server's LAN address
                             as a custom address, for example http://198.51.100.10:32200
  Tailscale:                 http://100.64.0.10:32200 (example Tailscale address)
                             (or soulwarden-host.ts.net:32200 as a custom MagicDNS address)
  The LAN and Tailscale presets are placeholders. Enter your own server address
  with Custom (GUI) or --server (CLI).
  Custom:                    any http://host:port

GUI: SERVER card -> select LAN, Tailscale or Custom (type the custom URL),
then "Check Server". The status pill shows Online or Offline.

CLI:
  ./play-soulwarden-linux.sh --mode lan
  ./play-soulwarden-linux.sh --mode tailscale
  ./play-soulwarden-linux.sh --server http://100.64.0.10:32200
  ./play-soulwarden-linux.sh --check --mode tailscale     # only test reachability

For Tailscale, make sure Tailscale is connected first:  tailscale status
The server needs TCP 32200 (HTTP) and UDP 32210 (DTLS game traffic).


STEP 5 - GUEST SIGN-IN OR LOCAL DISPLAY NAME
--------------------------------------------
Guest Sign-In (when the server owner gave you a guest username and password):
  GUI: ACCOUNT card -> "Guest Sign-In", enter Username and Password, click
       "Sign In". On success the server-assigned SteamID64 and display name
       are used.
  CLI: printf '%s\n' 'your-password' | ./play-soulwarden-linux.sh --username your-name --password-stdin
       (--password is also accepted but is visible in the process list.)
  The password is sent only to POST <server>/v1/auth/login and is never saved.

Local display name (no account):
  GUI: ACCOUNT card -> "Local display name (no sign-in)", type a Display name.
  CLI: ./play-soulwarden-linux.sh --display-name "Adventurer"
  A unique 17-digit SteamID64 is generated once and reused on later launches,
  so your character stays the same.

Settings are remembered in ~/.config/soulwarden/linux-launcher.conf.
Passwords and session tokens are never written to disk.


STEP 6 - LAUNCH
---------------
GUI:
  ./Soulwarden-Linux-Launcher.sh
  1. Confirm SERVER is Online.
  2. Confirm GAME FOLDER shows "Bin64/NewWorld.exe found".
  3. Click "Verify & Stage Files" to stage steam_api64.dll, save the server
     certificate reference copy and write soulwarden.ini without launching.
  4. Click "Launch Soulwarden".
  "Open Wine Prefix / Logs" opens the prefix (or log) folder.

CLI:
  ./play-soulwarden-linux.sh                       # uses saved settings / defaults
  ./play-soulwarden-linux.sh --mode lan --display-name "Adventurer"
  ./play-soulwarden-linux.sh --dry-run --mode lan  # stage + print launch plan, do not start the game
  ./play-soulwarden-linux.sh --stage-only          # only stage files
  ./play-soulwarden-linux.sh --help

Desktop shortcut:
  ./Install-Desktop-Shortcut.sh
  Creates ~/.local/share/applications/soulwarden-linux.desktop (shows up as
  "Soulwarden" in the application menu) and ~/Desktop/Soulwarden.desktop if
  ~/Desktop exists. Re-run it if you move the linux-cachyos folder.

Optional performance / overlay wrappers (if installed):
  ./play-soulwarden-linux.sh --gamemode --mangohud
  ./play-soulwarden-linux.sh --gamescope
  or tick GameMode / MangoHud / Gamescope in the GUI.


STEP 7 - FIRST-LAUNCH EXPECTATIONS
----------------------------------
1. Runtime extraction: the first launch extracts GE-Proton (~1.5 GB extracted)
   and installs Steam Linux Runtime 4. This takes a minute or two and needs
   free disk space next to the package and in ~/.local/share.

2. VKD3D-Proton / DX12 shader compilation: New World uses DirectX 12.
   On the first boot, expect a noticeable wait and stutter while shaders are
   compiled and cached inside the isolated prefix
   (<game>/.soulwarden-wineprefix). Later launches should be much smoother.

3. Wine TLS / ca.pem verification: the Soulwarden hook downloads the server
   certificate from http://<server>:32200/v1/tls/ca.pem at startup and uses it
   as the game's trust anchor. The launcher also saves a reference copy to
   <game>/Bin64/soulwarden-ca.pem and only reports Online when that endpoint
   returns a PEM certificate. On the first live run, confirm you reach the
   character screen over LAN and over Tailscale. If the game cannot connect,
   check that Bin64/soulwarden-ca.pem exists and begins with
   "-----BEGIN CERTIFICATE-----", and look at the logs listed below.


WHAT THE LAUNCHER DOES AUTOMATICALLY
------------------------------------
  - Checks GET <server>/v1/tls/ca.pem.
  - Optionally signs in with POST <server>/v1/auth/login.
  - Stages steam_api64.dll into Bin64 (SHA-256 verified). An existing,
    different Bin64/steam_api64.dll is backed up once as steam_api64.dll.orig
    (same name the Windows launchers use). If the bundled hook is missing it
    is downloaded from <server>/v1/client/files/steam_api64.dll.
  - Writes a guest soulwarden.ini into Bin64 (BackendHost, HttpPort, DtlsPort,
    SteamId, SteamName). Administration keys are removed.
  - Uses WINEPREFIX=<game>/.soulwarden-wineprefix (override with
    SOULWARDEN_WINEPREFIX), never ~/.wine or a Steam prefix.
  - Starts Bin64/NewWorld.exe through umu-run (or "proton run" if umu is
    unavailable) with PROTONPATH, GAMEID=umu-0, WINEDLLOVERRIDES=steam_api64=n,b,
    SteamAppId=1063730 and the SOULWARDEN_* settings. Steam is not required.


TROUBLESHOOTING
---------------
GUI does not open / missing python-tk:
  The wrapper falls back to the command-line launcher automatically.
  For the GUI install Tk:        sudo pacman -S tk
  or GTK 3 + PyGObject:          sudo pacman -S gtk3 python-gobject
  Force CLI:  ./Soulwarden-Linux-Launcher.sh --cli --mode lan

"Permission denied" running a script:
  chmod +x *.sh soulwarden-launcher-gui.py

Server Offline / unreachable:
  - LAN: confirm you are on the home network and can reach your server's LAN address.
  - Tailscale: run "tailscale status" and make sure it is connected; try
    --server http://soulwarden-host.ts.net:32200 (your server's MagicDNS name) as a custom address.
  - Test: curl -v http://<your-server>:32200/v1/tls/ca.pem
  - Check the server is running and TCP 32200 / UDP 32210 are allowed.

"Game folder not found" / "Bin64/NewWorld.exe not found":
  Point --game-dir (or the GUI Browse button) at the folder that contains
  Bin64/NewWorld.exe.

Hook problems (game starts but does not use Soulwarden):
  Re-stage:  ./play-soulwarden-linux.sh --stage-only
  Verify:    sha256sum <game>/Bin64/steam_api64.dll
             should be 6347a3efc04284f2e7be9df5c60aa9dee3c36b8da54646d4f7ee0c6e898c455d
  To restore the original Steam DLL: copy Bin64/steam_api64.dll.orig back to
  Bin64/steam_api64.dll.

Shader cache / prefix reset (broken graphics, crash after a runtime change):
  Close the game, then move the prefix aside and launch again (it is rebuilt;
  shaders recompile on the next start):
    mv <game>/.soulwarden-wineprefix <game>/.soulwarden-wineprefix.old

Runtime extraction problems:
  ./play-soulwarden-linux.sh --list-runtimes
  Delete runtime/extracted/ and run --extract-runtime again.
  Check archives:  sha256sum -c SHA256SUMS.txt

Logs and files:
  Launcher / Proton logs:   ~/.local/state/soulwarden/logs/
  Saved settings:           ~/.config/soulwarden/linux-launcher.conf
  Wine prefix:              <game>/.soulwarden-wineprefix/
  Game config for the hook: <game>/Bin64/soulwarden.ini
  Server certificate copy:  <game>/Bin64/soulwarden-ca.pem
  Hook log (if written by the hook): look in <game>/Bin64/ for a Soulwarden log.
  Proton debug log:         PROTON_LOG=1 ./play-soulwarden-linux.sh
