# Config

 Put `.env` at `sdmc:/switch/romm_switch_client/.env`. `config.json` in the same directory is also read; current load order is `.env` then `config.json`, so JSON overrides `.env` on the same key. JSON supports schema migration (`schema_version`), and missing `schema_version` is treated as legacy schema and migrated to current keys.

## Keys (with defaults)
- `SERVER_URL` (required): Base RomM URL. **Supports `http://` and `https://`.** Example: `https://192.168.1.10:8080`.
- `USERNAME`, `PASSWORD`: Basic auth credentials. Leave empty if your server does not require them.
- `API_TOKEN`: RomM bearer token (OAuth access token or Client API Token on servers supporting them). Takes precedence over `USERNAME`/`PASSWORD`. Set the raw token without the `Bearer` prefix. Credentials are sent only to the configured server origin (same scheme, host and port), including downloads, covers and speed tests. External signed download URLs are requested without RomM credentials.
- `PLATFORM` (optional): Platform slug to list; leave empty to browse/select in the UI.
- `DOWNLOAD_DIR` (`sdmc:/romm_cache`): SD base cache. Platform/ROM subfolders are created automatically; temps under `<DOWNLOAD_DIR>/temp/`.
- `HTTP_TIMEOUT_SECONDS` (`30`): HTTP connect timeout and stall detection, 1–3600. Invalid values (including `0`) are ignored with a log line.
- `FAT32_SAFE` (`true`): If true, split into FAT32/DBI-sized parts (`0xFFFF0000`). If false, keep as a single file (no splitting). Multi-part handling still uses DBI archive bit when enabled.
- `LOG_LEVEL` (`info`): `debug|info|warn|error`.
- `SPEED_TEST_URL` (blank): Optional URL to fetch ~40MB (Range) for a quick throughput estimate. If set, runs once at startup; if blank, only in-download speeds are shown.

## `config.json` schema
- `schema_version` (optional, JSON only): Current supported version is `1`.
- If omitted, config is treated as legacy schema (`0`) and migrated in-memory.
- Legacy aliases accepted by migration include env-style uppercase keys (for example `SERVER_URL`) plus older aliases like `platform_id`, `download_path`, `timeout_seconds`, and `fat32_split`.

## Files created by the client
- Downloads: `<DOWNLOAD_DIR>/<Title or fsName>_<id>.<ext>` (single file, ID-suffixed for collisions) or `<DOWNLOAD_DIR>/<Title or fsName>_<id>.<ext>/00 01 ...` (multi-part DBI layout).
- Temps: `<DOWNLOAD_DIR>/temp/<safe-12>.tmp/*.part` and `manifest.json` (safe to delete after failures/stops).
- Log: `sdmc:/switch/romm_switch_client/log.txt`.
- Queue snapshot: `sdmc:/switch/romm_switch_client/queue_state.json` (pending/running queue items restored on restart; completed items are skipped).

## Pairing and saved accounts (0.3.0)

A first launch without configuration opens Account. Enter the RomM server URL with A, then scan the QR or open the displayed URL on a phone/computer and approve the Switch. Only `platforms.read` and `roms.read` are requested. Server polling intervals, slowdown responses, denial, expiry and cancellation are handled by the account controller.

Minus opens Account from Platforms, Diagnostics or Error when no download worker is active. In Account: A starts pairing (or retries saving an already-issued token), Y enters an 8-digit token pairing code, X signs out locally, L edits the server URL, and B cancels/returns. A configured public server with no credentials can still be browsed anonymously.

Y is the alternate `/api/client-tokens/exchange` flow. Create a **dedicated SwitchRomM token** in RomM and generate its pairing code. Exchanging a code rotates that token's secret; avoid reusing a token shared by other clients.

The account is stored separately at `sdmc:/switch/romm_switch_client/auth.json`, with a random stable installation identifier, exact normalized server URL, access token, device ID and optional expiry. This is one active account, not a multi-profile manager. A saved token only applies to its recorded server. Editing the server in the app persists that server selection and clears the local login; explicit app server selection takes precedence over the `.env`/JSON server URL. Otherwise the configured server remains authoritative. Changing servers is blocked while the download queue contains pending work.

Saved pairing credentials override a manual `API_TOKEN` for the same server. A stored signed-out flag suppresses both manual tokens and legacy username/password so restart cannot silently sign back in. The account file contains a usable token; it is written with private host permissions where supported, but SD/FAT32 has no equivalent access-control guarantee. Do not share it.

Credential writes flush/close an exclusive temporary file, journal the previous file as `auth.json.bak`, and rename the new file into place. Startup can complete an interrupted staged commit or restore its backup. This avoids relying on overwrite-rename on Switch. A failed save keeps the previous account. The newly issued token remains private in controller memory so A can retry saving without consuming another pairing code. A pre-existing `auth.json.tmp` blocks a running save attempt; startup recovery validates committed/staged records and removes stale recovery files only once a valid account is available. Preserve `auth.json.bak` if manual recovery is needed.

X forgets the local login; it does not revoke a token or delete a device from RomM. Manage revocation in RomM's web UI. A revoked/expired token returns the app to Account after the connection check fails. Existing `.env` and `config.json` files are preserved.
