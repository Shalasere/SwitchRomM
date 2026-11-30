# RomM Switch Client – Design Notes

Audience: senior C++ devs working on `romm-switch-client/`. Snapshot of constraints, principles, and near-term plan.

## Goals
- Stable SDL2/libnx client for RomM: browse platforms/ROMs, queue downloads, split for FAT32/DBI, show progress, stay responsive.
- Network is `http://` only (no TLS); intended for trusted LAN or TLS terminated upstream.
 - Controls follow standard Nintendo layout: A = confirm/select, B = back, Y = queue view/add to queue, X = start/downloads, Plus = quit.

## Current Shape
- UI: `source/main.cpp` only wires the app together. `source/app/` holds the `App` state and one module per area (startup, ROM browsing, ROM list, download queue, updater, diagnostics, account, input routing). `source/ui/` draws one view per file and loads covers asynchronously. Text uses the console's shared fonts (system UI font, then Chinese and Korean) through SDL2_ttf (`ui/font.cpp`), with glyphs cached as textures; layout measures real text widths.
- State: `include/romm/status.hpp` holds the UI's state (view, platform/ROM lists, selections, diagnostics and updater fields) behind one mutex. Downloads are separate: `DownloadManager` (`include/romm/download_manager.hpp`) owns the queue, history, progress and worker thread behind its own lock, takes commands from the UI thread and hands out copies (`DownloadProgress`, `QueueSnapshot`). It never touches `Status`, so its lock cannot deadlock with the UI's.
- Input: `source/input.cpp` maps standard layout (A=Select/confirm, B=Back, Y=Queue view/add, X=Start downloads, Plus=Quit).
- HTTP/API: `source/http_common.cpp` (libcurl transport) and `http_headers.cpp`; `source/api.cpp` makes the RomM requests; `api_json.cpp` parses the platform, ROM-list and identifier responses and `rom_detail_json.cpp` a ROM's file list. Over libcurl (HTTP and HTTPS, timeouts with stall detection, bounded responses). JSON goes through `romm/json.hpp`, a small reading and writing layer over the vendored yyjson; every file the app writes (queue, manifests, account) is built with it rather than by string concatenation.
- Downloader: `source/download_manager.cpp` (queue, run bookkeeping, worker loop), `file_download.cpp` (one bundle: per-file `FileDownload` with preflight, resume, retries, finalize; reports through a `DownloadReporter`), `download_transfer.cpp` (preflight, streaming into a `TransferSink`) and `download_storage.cpp` (temp parts, manifests, finalize); split into 0xFFFF0000 parts; archive bit set. Run totals are computed from finished items, the current item and the waiting ones when read, not kept as counters.
- Config/logging: one `config.json` at `sdmc:/config/romm_switch_client/` (an old `.env` is folded into it once), the paired login in `auth.json` beside it; leveled logging to SD + stdout/nxlink.
- Tests (host): Catch2 for URL parsing and chunked decode.

## Principles
- Single HTTP behavior, reused by API, covers, downloader.
- UI thread owns UI state; workers use atomics + messages, not shared container mutation.
- Downloads are transactional: temp dir, expected size, atomic finalize, manifestable.
- Controls/hints must match.
- Logs are useful but bounded.
- Docs mirror reality (http-only, DBI layout, queue semantics).

## Risks / Gaps
- Shared state: mutex exists and render locks it, but access is inconsistent (strings/vectors raced); enforce single policy and snapshots.
- Resume correctness: planResume() accepts non-contiguous parts; temp dirs can collide (title-only) and final names can overwrite; size uses metadata vs server inconsistently.
- HTTP robustness: downloader short-writes (send once), no chunked detection for streaming, duplicate HTTP stacks, no redirects/TLS/IPv6.
- UI perf: per-frame filesystem exists checks for every ROM; blocking cover load on render thread.
- Cancellation: downloads, preflight and metadata refresh pass the worker's stop flag to curl, so stopping ends transfers promptly instead of waiting out timeouts.
- Queue UX: no per-item state or dedupe; failed items dropped; `navStack` unused.
- Logging: no rotation; debug can flood SD; logger not thread-safe.
- Config: `apiToken`/`fat32Safe` unused; fast-fail on `https://` now enforced.

## Plan (near-term)
P0 - correctness/safety (DONE)
- Status policy: non-trivial fields guarded via mutex/snapshots; racy reads curtailed; per-frame FS scans removed in favor of cached completion.
- Resume integrity: contiguous-only resume enforced; temp dirs keyed by rom/file IDs; collision-safe final naming; effective size prefers Content-Length when present (optional hashes still TODO).
- Networking: downloader send() loops; streaming detects chunked and fails loudly; server/metadata size alignment improved.
- Controls: canonical mapping A=Select, B=Back, Y=Queue, X=Download reflected in code, UI hints, docs; contradictory footers removed.

P1 - robustness/UX (active)
- Unify HTTP client (shared parse/connect/stream) to eliminate divergence; keep explicit chunked fail-fast for streaming unless adding support; structured errors; enforce http-only at config load; track active socket and `shutdown()` on stop.
- Logger hygiene: thread-safe sink, keep file handle open, add basic rotation/size cap to reduce SD wear.
- On-disk completion detection: account for ID-suffixed final filenames so badges stay accurate.
- Status locking audit: ensure all string/vector/error accesses are under mutex/snapshotted; consider event-queue model.
- Resume validation: strengthen beyond size-only when feasible (hash optional; server doesn’t provide).
- Queue/UI polish: async cover placeholder; consistent back-nav; keep failed/resumable visible; dedupe enqueues (already), ensure hints stay aligned.

P2 - quality
- Manifest + optional hashes; fsync temp/manifest; richer error codes.
- UI polish (paging/search optional), tidy navStack, config flag cleanup.
- Expand tests: URL builder, file selection, downloader segmentation/resume edge cases, input mapping, chunked detection/error, logger.
- Broader file support: make file selection heuristic extension-agnostic (allow emulator ROMs/zips), surface chosen filename in UI, and keep completion detection extension-agnostic while retaining human-readable fsName + ID suffix.
- HTTPS support: extend HTTP layer to optional TLS (currently http-only); design shared HTTP helpers with TLS-capable plumbing.

## Constraints / Deployment
- Network: http only; use on trusted LAN or behind TLS-terminating proxy.
- Output layout: FAT32/DBI splits (0xFFFF0000) in `<download_dir>/temp/<safe>.tmp/`, finalized to `<download_dir>/<fsName>` or `<fsName>/00 01 ...` with archive bit.
- Logging path: `sdmc:/config/romm_switch_client/log.txt`; keep `LOG_LEVEL=info` for normal use.
