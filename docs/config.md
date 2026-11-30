# Config

Settings live in one file, `sdmc:/config/romm_switch_client/config.json`. Pairing on the console writes the login separately to `auth.json` in the same folder (see below); you never need to edit that file. Comments (`//`, `/* */`) and trailing commas are allowed, so the file can be annotated by hand. A starting point is [`config.sample.json`](../romm-switch-client/config.sample.json).

## Keys (with defaults)
- `server_url` (required unless paired): Base RomM URL. **Supports `http://` and `https://`.** Example: `https://192.168.1.10:8080`.
- `username`, `password`: Basic auth credentials. Leave empty if your server does not require them.
- `api_token`: RomM bearer token (OAuth access token or Client API Token on servers supporting them). Takes precedence over `username`/`password`. Set the raw token without the `Bearer` prefix. Credentials are sent only to the configured server origin (same scheme, host and port), including downloads, covers and speed tests. External signed download URLs are requested without RomM credentials.
- `platform` (optional): Platform slug to list; leave empty to browse/select in the UI.
- `download_dir` (`sdmc:/romm_cache`): SD base cache. Platform/ROM subfolders are created automatically; temps under `<download_dir>/temp/`.
- `http_timeout_seconds` (`30`): HTTP connect timeout and stall detection, 1–3600. Invalid values (including `0`) are ignored with a log line.
- `fat32_safe` (`true`): If true, split into FAT32/DBI-sized parts (`0xFFFF0000`). If false, keep as a single file (no splitting).
- `log_level` (`info`): `debug|info|warn|error`.
- `speed_test_url` (blank): Optional URL to fetch ~40MB (Range) for a quick throughput estimate. If set, runs once at startup; if blank, only in-download speeds are shown.
- `platform_prefs_mode` (`auto`), `platform_prefs_sd`, `platform_prefs_romfs`: where per-platform download rules are read from.

These are also on the Settings screen (ZR on the platform list), which writes them back into `config.json` and keeps every other key. Saving rewrites the file, so comments in it are not kept.
- `swap_ab` (`false`): B confirms and A goes back; on-screen hints follow.
- `download_mode` (blank): which of a ROM's files to download. Blank follows `platform_prefs.json`; `single_best` (one best file), `bundle_best` (every file the game needs together, such as all discs and the `.m3u`) or `all_files` apply to every platform.
- `burn_in_minutes` (`3`): while downloading, blank the screen after this many minutes without input; `0` never does. 0–60.
- `speed_test_on_start` (`true`): run the speed test at launch when `speed_test_url` is set.
- Save sync (experimental, off by default): `save_sync`, `save_sync_conflict`, `retroarch_saves_dir`, `save_versions_kept`. See [saves.md](saves.md).

## Schema version and older files
- `schema_version`: the current version is `1`. A file without it is read as version `0`, which accepts older key names: upper-case `.env`-style keys (`SERVER_URL`), camel case (`serverUrl`), and `platform_id`, `download_path`, `timeout_seconds` and `fat32_split`.
- Releases before 0.3.5 also read `sdmc:/config/romm_switch_client/.env`. On the first launch of 0.3.5 its keys are folded into `config.json`, with `config.json` winning where both set a key as before; the previous `config.json` is kept as `config.json.bak` and the `.env` is renamed `.env.migrated`. If `config.json` cannot be read or written, nothing is changed and both files are read the old way.

## Files created by the client
- Downloads: `<DOWNLOAD_DIR>/<Title or fsName>_<id>.<ext>` (single file, ID-suffixed for collisions) or `<DOWNLOAD_DIR>/<Title or fsName>_<id>.<ext>/00 01 ...` (multi-part DBI layout).
- Temps: `<DOWNLOAD_DIR>/temp/<safe-12>.tmp/*.part` and `manifest.json` (safe to delete after failures/stops).
- Log: `sdmc:/config/romm_switch_client/log.txt`.
- Queue snapshot: `sdmc:/config/romm_switch_client/queue_state.json` (pending/running queue items restored on restart; completed items are skipped).

## Pairing and saved accounts (0.3.0)

A first launch without configuration opens Account. Enter the RomM server URL with A, then scan the QR or open the displayed URL on a phone/computer and approve the Switch. Only `platforms.read` and `roms.read` are requested. Server polling intervals, slowdown responses, denial, expiry and cancellation are handled by the account controller.

Minus opens Account from Platforms, Diagnostics or Error when no download worker is active. In Account: A starts pairing (or retries saving an already-issued token), Y enters an 8-digit token pairing code, X signs out locally, L edits the server URL, and B cancels/returns. A configured public server with no credentials can still be browsed anonymously.

Y is the alternate `/api/client-tokens/exchange` flow. Create a **dedicated SwitchRomM token** in RomM and generate its pairing code. Exchanging a code rotates that token's secret; avoid reusing a token shared by other clients.

The account is stored separately at `sdmc:/config/romm_switch_client/auth.json`, with a random stable installation identifier, exact normalized server URL, access token, device ID and optional expiry. This is one active account, not a multi-profile manager. A saved token only applies to its recorded server. Editing the server in the app persists that server selection and clears the local login; explicit app server selection takes precedence over `server_url` in `config.json`. Otherwise the configured server remains authoritative. Changing servers is blocked while the download queue contains pending work.

Saved pairing credentials override a manual `api_token` for the same server. A stored signed-out flag suppresses both manual tokens and legacy username/password so restart cannot silently sign back in. The account file contains a usable token; it is written with private host permissions where supported, but SD/FAT32 has no equivalent access-control guarantee. Do not share it.

Credential writes flush/close an exclusive temporary file, journal the previous file as `auth.json.bak`, and rename the new file into place. Startup can complete an interrupted staged commit or restore its backup. This avoids relying on overwrite-rename on Switch. A failed save keeps the previous account. The newly issued token remains private in controller memory so A can retry saving without consuming another pairing code. A pre-existing `auth.json.tmp` blocks a running save attempt; startup recovery validates committed/staged records and removes stale recovery files only once a valid account is available. Preserve `auth.json.bak` if manual recovery is needed.

X forgets the local login; it does not revoke a token or delete a device from RomM. Manage revocation in RomM's web UI. A revoked/expired token returns the app to Account after the connection check fails. `config.json` is left as it is.
