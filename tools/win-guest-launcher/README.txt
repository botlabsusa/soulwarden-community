SOULWARDEN GUEST LAUNCHER
=========================

Play on a Soulwarden Community server for solo and small-group co-op play (New World build 22469132).
This launcher is for friends playing as guests. It has no admin controls or server tools.


STEP 1 — CONNECT TO THE SERVER (LOCAL / LAN / TAILSCALE)
--------------------------------------------------------
- Local / LAN: Choose "LAN" (127.0.0.1) or "Custom" and enter your server's LAN IP.
- Remote via Tailscale (Node Sharing):
  1. Install Tailscale on Windows: https://tailscale.com/download
  2. Sign in to Tailscale, then accept the server node-share link from your host.
  3. Verify Tailscale shows Connected, then select "Tailscale" (or "Custom") and
     enter your server's Tailscale IP (<your-tailscale-ip>) or MagicDNS name
     (your-server.tailnet.ts.net).


STEP 2 — GET NEW WORLD BUILD 22469132 (FIRST-TIME SETUP)
--------------------------------------------------------
If you already have a portable New World build 22469132 folder, skip to Step 3 and
pick it under GAME FOLDER & LOGS.

If this is your first time:
1. Double-click SoulwardenGuestLauncher.exe.
   The "FIRST-TIME STEAM DEPOT SETUP ASSISTANT" panel opens automatically when
   build 22469132 is not detected yet (or click "First-Time Setup" at the top right).
2. Click "Open Steam Console" (uses your already signed-in Steam client — never asks
   for your Steam password or 2FA).
3. Copy and paste both commands into the Steam Console tab and let both finish:
     download_depot 1063730 1063731 5202358862838894766
     download_depot 1063730 1063732 5672526915328587099
4. Click "Rescan" (or "Browse Depot Folder...") and verify both depots show ready,
   pick your target folder (e.g. C:\Games\Soulwarden), and click
   "Assemble & Verify Client".
   The launcher merges both depots, downloads & SHA-256-verifies steam_api64.dll,
   and verifies your Bin64\NewWorld.exe matches build 22469132.


STEP 3 — GUEST SIGN IN
----------------------
1. In the "GUEST SIGN IN" card, enter the Username and Password your server host
   gave you and click "Sign In".
2. Your server-assigned SteamID64 and display name are applied automatically.
   Your password is NEVER saved to disk.


STEP 4 — VERIFY & PLAY
----------------------
1. Check the "LAUNCH READINESS" panel:
   - Client Build (22469132): Verified (green)
   - Soulwarden Hook: Up to date (green) — if an update is available, click "Update Hook"
   - Server & Sign-In: Online (green)
   (If a newer launcher is available on the server, click "Update Launcher" for a
   one-click SHA-256-verified self-update.)
2. Click "PLAY SOULWARDEN"!


TROUBLESHOOTING
---------------
- Offline status: Make sure the server is running (and Tailscale is Connected if
  playing remotely), then click "Verify & Sync".
- "Sign-in required": Sign in with your guest username & password in the GUEST SIGN IN card.
- "Game folder not found": Use First-Time Setup above, or open GAME FOLDER & LOGS -> Browse
  and pick the folder containing Bin64\NewWorld.exe.
- "New World is already running": Close NewWorld.exe, then click Play again.

Settings are saved in soulwarden.ini next to this launcher (passwords are never saved).
