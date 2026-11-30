# Save sync (experimental)

Save sync keeps RetroArch's in-game saves for games this app downloaded in step with the saves RomM holds. It is **off by default** and still being tested: keep your own backups of saves that matter.

## What it syncs

- RetroArch battery saves (`.srm`, `.sav`) for games downloaded by this app into `<download_dir>/<platform>/<Title>_<romId>/`.
- Not save states, and not native Switch games (the `switch` download folder is left out).
- A game's save is the file RetroArch names after what it loads: the `.m3u` playlist if the game has one, else its `.cue` or `.gdi` sheet, else its only (or largest) file. `Pokemon Emerald.gba` has the save `Pokemon Emerald.srm`. A game with several `.cue` sheets and no playlist is skipped, since which one RetroArch loads is unknown.
- Only RomM saves uploaded from RetroArch are used (RomM's `emulator` is `retroarch`); saves from other emulators, and saves RomM lists but can no longer find on disk, are ignored.
- The save is looked for in RetroArch's save folder and one folder below it (RetroArch's per-core folders). The folder comes from `savefile_directory` in `sdmc:/retroarch/retroarch.cfg` (default `sdmc:/retroarch/cores/savefiles`), or from `retroarch_saves_dir` in `config.json`. If two saves have the game's name, the game is skipped until only one remains.

Games are skipped, with the reason shown, when:
- the game's folder is not the same game on the current server (its RomM id belongs to another game, for example after switching servers);
- another downloaded game has the same save name (the same game on two platforms), since their saves cannot be told apart.

## Turning it on

1. Settings (ZR on the platform list), Save sync: On.
2. Pair again (Minus, then A) and approve the console in RomM. Save sync needs RomM's `assets.read`, `assets.write`, `devices.read` and `devices.write` permissions, which pairing only requests while save sync is on.

## Syncing

Nothing happens on its own. Either press **X** on a downloaded game's detail page, or choose **Sync all saves** in Settings. For each game:

| Console save | RomM's newest save | Since the last sync | Result |
|---|---|---|---|
| none | none | | nothing to do |
| present | none | | uploaded |
| none | present | | downloaded (see below) |
| same bytes | same bytes | | in sync |
| changed | unchanged | | uploaded |
| unchanged | changed | | downloaded |
| changed | changed | | conflict |
| differs | differs | never synced | conflict |

A conflict follows the **When both saves changed** setting:
- **Ask** (default): syncing one game shows both saves' size and time and lets you keep either; during "Sync all" conflicts are listed for you to settle one game at a time.
- **Keep the newer**: compares the console file's time with RomM's upload time, and decides only when they are more than 10 minutes apart; closer calls are asked about. The console's clock and file times may not be accurate, so this can pick the wrong one.
- **Keep RomM's** or **Keep the console's**.

A choice is applied only to the two saves it showed: if either changed in the meantime, the conflict is shown again. Keeping the console's save replaces RomM's newer one (earlier uploads stay in RomM's history).

Downloads:
- The console's save is copied to `sdmc:/config/romm_switch_client/save_backups/<romId>/` first; if that copy fails, nothing is changed.
- The new save is written beside the old one and only then swapped in.
- A download whose checksum or size does not match RomM's is discarded, as is a save RomM gives no checksum for.
- While it is swapped in, the old save is briefly named `<save>.romm-old`. If the console stops at that moment, the next sync puts it back; if a save has also appeared in its place, the game is skipped until you keep one and delete the other.
- If a game has never been played in RetroArch and RetroArch keeps saves per core, the save is not downloaded: start the game once in RetroArch so its folder exists, then sync again.

Uploads go to RomM's `autosave` slot for the game, which keeps the last 10 uploads (`save_versions_kept` in `config.json`, 1–50).

## Files

- `sdmc:/config/romm_switch_client/save_sync.json`: for each game, the console's and RomM's checksums at the last sync. Deleting it is safe: the next sync treats differing saves as conflicts. It is also started over when the server changes. If it cannot be read, sync stops and says so rather than replace it.
- `sdmc:/config/romm_switch_client/save_backups/`: every save replaced by a download, named with the time it was replaced.

## Settings in config.json

- `save_sync` (`false`), `save_sync_conflict` (`ask`, `newest`, `server`, `console`), `retroarch_saves_dir` (blank reads `retroarch.cfg`), `save_versions_kept` (`10`).
