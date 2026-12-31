# Bug Reports (Phases 19A–19D, 20A)

Players and hosts can file structured bug reports directly from the launchers or by pressing **F12** while playing. Reports are stored in the backend SQLite database so the host can review, resolve, reopen, or delete them from the Admin Launcher's **Bug Reports** tab.

## Submitting a Report

- **In-Game Hotkey (F12):** Both the Windows Guest Launcher, the Linux/CachyOS Guest Launcher, and the Windows Admin Launcher listen for **F12** (or provide a dedicated **Report Bug** button) to open the bug report dialog.
- **Screenshot Capture & Fallbacks (Phase 20A):**
  - On Windows and X11 Linux, the launcher captures a screenshot of the game window automatically and attaches it to the report.
  - On **Wayland** Linux sessions where window capture is restricted, or whenever the game window cannot be captured, the launcher falls back gracefully to a **text-only** bug report instead of failing.
- **Server-Filled Metadata:** The backend automatically populates the reporting account, active character, zone/territory, world coordinates, and timestamp on receipt. Session and admin tokens are never stored in report records.
- **Limits:** Description text is capped at 4,000 characters; admin resolution notes are capped at 1,000 characters.

## HTTP Endpoints

### Guest Endpoint (Guest Session Auth Only)
Authenticated with `X-Soulwarden-Session` or `Authorization: Bearer <token>` (never an admin token):
- `POST /v1/bugreports` — submit a bug report (JSON body with description and optional base64 screenshot).

### Admin Endpoints (`X-Soulwarden-Admin`)
Used exclusively by the host's Windows Admin Launcher:
- `POST /admin/v1/bugreports` — file a bug report as a character on the admin account (Phase 19D).
- `GET /admin/v1/bugreports?status=open|resolved|all` — list bug reports by status.
- `GET /admin/v1/bugreports/{id}` — fetch full report details.
- `GET /admin/v1/bugreports/{id}/screenshot` — download the attached screenshot image.
- `POST /admin/v1/bugreports/{id}/resolve` — mark a report resolved (optional `{"note": "..."}`).
- `POST /admin/v1/bugreports/{id}/reopen` — reopen a resolved report.
- `DELETE /admin/v1/bugreports/{id}` (also `POST /admin/v1/bugreports/{id}/delete`) — permanently delete a report.
