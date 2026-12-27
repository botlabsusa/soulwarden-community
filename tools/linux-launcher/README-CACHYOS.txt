SOULWARDEN COMMUNITY EDITION - CACHYOS / LINUX
================================================

Play New World build 22469132 on a private Soulwarden server from CachyOS
or another Linux desktop, without Steam installed or running.

You need the portable New World build 22469132 client folder
(the folder that contains Bin64/NewWorld.exe). This package does not
include the game.


WHAT IS IN THIS FOLDER
----------------------
  Soulwarden-Linux-Launcher.sh   Opens the launcher window (or the command line if there is no desktop)
  soulwarden-launcher-gui.py     "Soulwarden Community Edition" window (Tk, or GTK 3 if Tk is missing)
  hero-aeternum.png              Background image used by the launcher window
  play-soulwarden-linux.sh       Command-line launcher and the launch engine used by the window
  Install-Desktop-Shortcut.sh    Adds "Soulwarden" to your app menu
  soulwarden-icon.svg            Icon for the desktop entry
  steam_api64.dll                Soulwarden game hook
  SHA256SUMS.txt                 Checksums for the files in this folder
  runtime/                       Bundled GE-Proton 11, umu-launcher, and Steam Linux Runtime 4


SETUP
-----
1. Copy this linux-cachyos folder to your Linux machine.

2. If a script says "Permission denied", restore the executable bits:
     chmod +x *.sh soulwarden-launcher-gui.py

3. Optional check:
     sha256sum -c SHA256SUMS.txt

4. Put the game client next to this folder, for example:
     ~/Games/Soulwarden/client/          <- contains Bin64/NewWorld.exe
     ~/Games/Soulwarden/linux-cachyos/   <- this folder
   The launcher uses ../client automatically. If the client is somewhere
   else, pick it with Browse under GAME FOLDER.

5. The window needs Tk or GTK 3:
     sudo pacman -S tk
     sudo pacman -S gtk3 python-gobject


PLAY
----
1. Start the launcher:
     ./Soulwarden-Linux-Launcher.sh
   It opens maximized as "Soulwarden Community Edition".

2. SERVER: choose LAN (home network) or Tailscale (away from home),
   or Custom and type the server address. Click Check Server and wait
   for Online.

3. ACCOUNT: sign in with the guest username and password you were given,
   or choose "Local display name" and type a name.
   Passwords are never saved.

4. GAME FOLDER: confirm it says Bin64/NewWorld.exe was found.

5. PROTON RUNTIME: leave "Auto". Auto uses the bundled GE-Proton 11
   through umu-launcher, so Steam is not needed. The first launch
   unpacks the bundled runtime and can take a minute or two.

6. Click "Launch Soulwarden".
   The first start can stutter while DirectX 12 shaders compile.
   Later starts are smoother.

Desktop shortcut:
  ./Install-Desktop-Shortcut.sh


COMMAND LINE
------------
  ./play-soulwarden-linux.sh --mode lan
  ./play-soulwarden-linux.sh --mode tailscale
  ./play-soulwarden-linux.sh --game-dir /path/to/client
  ./play-soulwarden-linux.sh --dry-run --mode lan
  ./play-soulwarden-linux.sh --help

Force the command-line launcher:
  ./Soulwarden-Linux-Launcher.sh --cli --mode lan


IF SOMETHING GOES WRONG
-----------------------
- Server Offline: check that you are on the home network, or that
  Tailscale is connected (tailscale status). The server uses TCP 32200
  and UDP 32210.
- Game folder not found: use Browse and pick the folder that contains
  Bin64/NewWorld.exe.
- Graphics look broken after a runtime change: close the game, move
  <game>/.soulwarden-wineprefix aside, and launch again.
- Logs: ~/.local/state/soulwarden/logs/
- Settings: ~/.config/soulwarden/linux-launcher.conf
