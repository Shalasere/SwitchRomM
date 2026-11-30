# Downloads

### How it works
- One streaming HTTP GET per ROM over `http://` or `https://` (libcurl transport). We stop at Content-Length. If preflight sees `Accept-Ranges: bytes`, we resume partial data (including one partial part); otherwise the ROM restarts.
- Chunked transfer is not supported for streaming downloads; servers/proxies must send Content-Length.
- A redirect from `http://` to `https://` on the same host is followed once (credentials stay with that host). Any other redirect fails with its `Location` in the error.
- Client-side split into FAT32/DBI parts: `0xFFFF0000` (00, 01, 02 ...) inside a temp dir when `fat32_safe=true`. If `fat32_safe=false`, the ROM stays as a single part. Each temp dir has a `manifest.json` with expected part sizes and which parts/partials are complete.
- Temps live under `<download_dir>/temp/<platform>/<romId>/<fileId>/<short title>_<id>.tmp/00.part`. After a full download each file moves into the ROM's folder, `<download_dir>/<platform>/<Title>_<romId>/`:
  - **Single part**: `00.part` is renamed (or copied) to the file's name, keeping the server's relative path for multi-file ROMs.
  - **Multi part**: the parts become `00`, `01`, … inside a folder named like the file, with the archive bit set so DBI treats it as one title.
  - The temp folder and manifest are removed.
- File selection: fetch `/api/roms/{id}`, read `files[]`, and plan which to download from the platform's rules (`platform_prefs.json`: one best file, a bundle such as every disc plus its `.m3u`, or all files). Use the server's `download_url` when present, otherwise `/api/roms/{file_id}/files/content/{encoded_file_name}` (the file's ID, not the ROM's). Files RomM flags as missing from its library stop the download with a message to rescan.

### HUD / badges
- The bouncing download block centers its progress/connection text beneath the title.
- Shows Current and Overall progress. Multi-file bundles show file progress (`N/M`). When all files are finalized, HUD switches to "Downloads complete".
- Badges per ROM: hollow (not queued), grey (queued), white (downloading), green (completed on disk), orange (resumable), red (failed).
- On startup, manifests in `temp/` load as Resumable (so you can retry), and final files on disk mark as Completed.
- Failures show a red "Failed: <reason>" line. Short reads trigger a retry; if Range isn't supported that retry restarts the current ROM.
- Adding items while downloading recalculates overall bytes immediately; the overall % can dip when you enqueue mid-run (queue is not locked).
- Queue view surfaces a retained "Recent failures" summary even when active queue items are empty.
- Queue state is persisted to `sdmc:/config/romm_switch_client/queue_state.json` so pending items survive restarts (deduped against completed-on-disk entries). Saves write `queue_state.json.tmp` and swap it in; if a swap is interrupted the `.tmp` is loaded.
- A ROM counts as completed only when its folder has output **and** `<download_dir>/temp/<platform>/<romId>/` is empty or absent. Multi-file downloads write `temp/.../in_progress` when they start and clear it after the last file, so a partly downloaded multi-disc game shows as Resumable, not Completed.
- Retrying a multi-file ROM skips files already finished (regular files or FAT32 split folders whose `00`, `01`, ... parts add up to the expected size). An older copy with the same name in the ROM's folder is replaced, not renamed.
- If temp data no longer matches the server file (size, part layout, IDs, or its ETag/Last-Modified, which the manifest records), it is discarded before downloading. If every byte is already in temp, the file is finalized without another request.
- A file is finalized only when the bytes on disk equal its size; a response that stops short (a truncated 200 or an early-ending 206) is an error, not a finished file.
- Output names keep their extension and any non-ASCII characters; names over 160 bytes are shortened from the stem. A ROM whose files would be saved under the same name (ignoring case, as FAT32/exFAT do) is refused rather than overwritten.
- After a run, a failure is reported even if later items succeeded ("N downloads failed").
- HTTP 404 on a file means RomM's web server could not find it on disk; rescan the library in RomM.

### Logging (see `logging.md`)
- Info: start/finish per ROM, finalize path, queue actions, failures.
- Debug: download heartbeats (every 100 MB or 10 s), render traces. Enable with `"log_level": "debug"`.
- Warnings and errors are marked `WARN:` and `ERROR:`.

### Config knobs
- `download_dir` (default `sdmc:/romm_cache`)
- `http_timeout_seconds` (default 30)
- `log_level` (`debug|info|warn|error`)

### Failure/cleanup
- Temp folders remain on failure/stop; safe to delete manually from `<download_dir>/temp/`.
- On restart, the app reuses complete parts and a single partial part using `manifest.json`. Resume is enforced to contiguous parts only; any gap invalidates later parts. If Range is unavailable, the ROM restarts from zero.
- Preflight logs HTTP status; on tiny Content-Length or 404 we refresh metadata once, then fail fast.
- Free-space is checked up front and re-checked when rotating to each part file; failures are surfaced to UI/error diagnostics.
- Finalize logs the SD error string; single-part finalize falls back to copy-on-write if a rename fails.
- Slow WAN links: timeouts are bounded by `http_timeout_seconds` (also applied as stall detection during stream). Increase cautiously; too low can abort on jitter, too high can hang on dead links.

### TODO (known gaps)
- Resume checks sizes and the server's ETag/Last-Modified; RomM provides no hashes to verify parts.
- TLS uses libcurl's default verification and trust store; there is no pinning option.
