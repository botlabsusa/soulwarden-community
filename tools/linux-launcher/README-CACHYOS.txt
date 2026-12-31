SOULWARDEN COMMUNITY EDITION - LINUX LAUNCHER
=============================================

Play New World build 22469132 on a private Soulwarden server from CachyOS,
SteamOS, or another Linux desktop, without Steam installed or running.

You need the portable New World build 22469132 client folder
(the folder that contains Bin64/NewWorld.exe). This package does not
include the game.

GE-Proton 11, umu-launcher, and the Steam Linux Runtime are NOT included
in this zip. The "Install Prerequisites" button (or install-linux-prereqs.sh)
downloads GE-Proton 11 and umu-launcher from their official GitHub releases.


WHAT IS IN THIS ZIP
-------------------
  Soulwarden-Linux-Launcher.sh   Opens the launcher window (or the command line if there is no desktop)
  soulwarden-launcher-gui.py     "Soulwarden Community Edition" window (Tk, or GTK 3 if Tk is missing)
  play-soulwarden-linux.sh       Command-line launcher and the launch engine used by the window
  install-linux-prereqs.sh       Checks for and installs python3, umu-launcher, and GE-Proton 11
  hero-aeternum.png              Background image used by the launcher window
  README-CACHYOS.txt             This file


SETUP
-----
1. Copy the game client and this launcher folder to a Linux partition
   formatted as ext4 or btrfs. Do not run them from an NTFS drive
   (for example a Windows partition): Proton needs Linux file permissions
   and symbolic links, which NTFS does not provide reliably.

   A good layout:
     ~/Games/Soulwarden/client/           <- contains Bin64/NewWorld.exe
     ~/Games/Soulwarden/linux-launcher/   <- this folder
   The launcher finds ../client automatically. If the client is somewhere
   else, pick it with Browse under GAME FOLDER.

2. Open a terminal in this folder and make the scripts executable:
     chmod +x Soulwarden-Linux-Launcher.sh play-soulwarden-linux.sh install-linux-prereqs.sh soulwarden-launcher-gui.py

3. Install the prerequisites (internet needed, about 600 MB for GE-Proton 11).
   Either start the launcher and click "Install Prerequisites", or run:
     ./install-linux-prereqs.sh
   It detects CachyOS / Arch, Ubuntu / Debian, Fedora, or SteamOS, installs
   anything missing, and asks for your password when a system package is
   needed. On SteamOS it only installs into your home folder.

   To see what is installed without changing anything:
     ./install-linux-prereqs.sh --check
   To see what it would do without changing anything:
     ./install-linux-prereqs.sh --dry-run

   Manual alternative:
     CachyOS / Arch:   sudo pacman -S python tk umu-launcher curl
                       (umu-launcher may be in the AUR: paru -S umu-launcher)
     Ubuntu / Debian:  sudo apt install python3 python3-tk curl
                       then install umu-launcher from the Open-Wine-Components
                       umu-launcher releases on GitHub
     Fedora:           sudo dnf install python3 python3-tkinter curl umu-launcher
     Then extract the latest GE-Proton11 x86_64 tarball from the
     GloriousEggroll proton-ge-custom releases on GitHub into
     ~/.local/share/Steam/compatibilitytools.d/

   The launcher window needs Tk or GTK 3. Without either, the command-line
   launcher is used instead.


PLAY
----
1. Start the launcher:
     ./Soulwarden-Linux-Launcher.sh
   It opens as "Soulwarden Community Edition".

2. SERVER: choose Custom and type the server address you were given
   (host name or IP, optionally with :port) into the "Custom URL / host:port"
   field. Click Check Server and wait for Online.

3. ACCOUNT: sign in with the guest username and password you were given,
   or choose "Local display name" and type a name.
   Passwords are never saved.

4. GAME FOLDER: confirm it says Bin64/NewWorld.exe was found.

5. PROTON RUNTIME: leave "Auto". Auto uses GE-Proton 11 from your
   compatibility tools folder (installed in step 3), or proton-cachyos
   if that is what you have.

6. Click "Verify & Stage Files". This checks the game folder and server,
   stages the Soulwarden files, and writes your settings, without starting
   the game. Read the log at the bottom for any errors.

7. Click "Launch Soulwarden".
   The first start can take a few minutes: umu-launcher downloads the
   Steam Linux Runtime it needs (internet once), and DirectX 12 shaders
   compile. Later starts are smoother.


COMMAND LINE
------------
  ./play-soulwarden-linux.sh --mode custom --server HOST:PORT
  ./play-soulwarden-linux.sh --game-dir /path/to/client --mode custom --server HOST:PORT
  ./play-soulwarden-linux.sh --dry-run --mode custom --server HOST:PORT
  ./play-soulwarden-linux.sh --list-runtimes
  ./play-soulwarden-linux.sh --help

Force the command-line launcher:
  ./Soulwarden-Linux-Launcher.sh --cli --mode custom --server HOST:PORT


IF SOMETHING GOES WRONG
-----------------------
- "Permission denied": repeat the chmod +x step above.
- Server Offline: check the address in the Custom URL field, and that you
  can reach the server (same network, or your VPN / remote-access link is
  connected). The server uses TCP 32200 and UDP 32210.
- Game folder not found: use Browse and pick the folder that contains
  Bin64/NewWorld.exe.
- No Proton runtime found: run ./install-linux-prereqs.sh --check.
- Graphics look broken after a runtime change: close the game, move
  <game>/.soulwarden-wineprefix aside, and launch again.
- Logs: ~/.local/state/soulwarden/logs/
- Settings: ~/.config/soulwarden/linux-launcher.conf

Bug reports on Wayland
----------------------
If the F12 bug report hotkey cannot be captured (pure Wayland with no X11 or
XWayland key grab), bind this command to a desktop shortcut, replacing the path
with the location of your launcher:
    python3 /path/to/soulwarden-launcher-gui.py --bug-report
The launcher's Bug Report panel shows the exact command for your installation.
You can also use the Report a bug button. The launcher tries the existing
screenshot tools in order (grim, gnome-screenshot, spectacle, scrot, import,
then X11 XGetImage). If no screenshot can be taken, the report can be sent as
text only. Clear "Include screenshot" to send a text-only report by choice.

Trading Post and storage
------------------------
Sign in with the PvP MATCH panel and log into the game world, then click Open
Trading Post & Storage. The Trading Post tab searches, buys, sells and cancels
your own orders. The Storage tab shows each settlement, and searches, deposits
and withdraws items. To sell or deposit, check your in-game bag and enter the
bag slot number of the item (slots start at 0).
