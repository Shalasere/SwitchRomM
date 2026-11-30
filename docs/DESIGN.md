# Design

How `romm-switch-client/` is put together, for someone about to change it. The [November 2026 architecture review](ARCHITECTURE-REVIEW-2026-11.md) (a dated record, not kept current) explains why it looks this way.

## Threads and state

- **The UI thread** runs the main loop in `source/main.cpp`: poll background jobs, handle input, draw a frame. It alone owns `Status` (`include/romm/status.hpp`): the current view, the platform and ROM lists, selections, and the diagnostics and updater screens. `Status` has no lock.
- **Background jobs** use `LatestJobWorker` (`include/romm/latest_job_worker.hpp`): a request goes in, a result comes out, and the UI thread applies it. ROM pages, remote search, file-list enrichment, the server probe, pairing, the updater and cover loading all work this way. A newer request replaces an older one still waiting, and a generation number lets the UI ignore results it no longer wants.
- **Downloads** belong to `DownloadManager` (`include/romm/download_manager.hpp`): the queue, its history, the run's progress and the one worker thread, behind the manager's own lock. The UI sends commands (enqueue, remove, reorder, start, stop) and reads copies (`DownloadProgress`, `QueueSnapshot`, per-ROM states). The manager never touches `Status`.
- **Drawing** copies what a frame needs into a `ScreenSnapshot` (`include/romm/ui/views.hpp`) and draws from that; each view is one file in `source/ui/`.

## Layers

| Area | Where | Notes |
|---|---|---|
| App wiring | `source/app/` | One module per area: startup, ROM browsing (`rom_browser`, `rom_fetch`, `rom_search`, `rom_list`), download queue, updater, diagnostics, account, input routing. |
| Drawing | `source/ui/` | One file per view. Text uses the console's shared fonts (system UI font, then Chinese and Korean) through SDL2_ttf in `font.cpp`; glyphs are cached as textures and layout measures real widths. |
| HTTP | `http_common.cpp`, `http_headers.cpp` | libcurl, HTTP and HTTPS. Timeouts double as stall detection; responses are size-bounded; a same-host http→https redirect is followed once, nothing else. Errors are typed at the source (`errors.hpp`). |
| RomM API | `api.cpp`, `api_json.cpp`, `rom_detail_json.cpp` | Requests, then parsing: platforms, ROM pages and identifier digests in `api_json`, a ROM's file list in `rom_detail_json`. |
| JSON | `json.hpp`, `json.cpp` | Read-only views and a builder over the vendored yyjson. Every file the app writes goes through the builder. |
| Downloads | `download_manager.cpp`, `file_download.cpp`, `download_transfer.cpp`, `download_storage.cpp` | Queue and run bookkeeping; one bundle's files (preflight, resume, retries, finalize); the streaming GET into part files; temp parts, manifests and finalizing on the SD card. |
| Persistence | `queue_store.cpp`, `manifest.cpp`, `account_store.cpp`, `config.cpp` | Queue snapshot, per-file temp manifests, the paired login, and settings. All take and return plain values. |

## Principles

- One HTTP stack, used by the API, covers, downloads, the speed test and the updater.
- Background work returns values; only the UI thread changes UI state, and only the manager changes download state.
- Downloads are transactional: temp folder, expected size from the server, finalize only when the bytes on disk match, and a manifest so an interrupted file resumes.
- Controls, on-screen hints and `docs/controls.md` agree.
- Logs are levelled (`WARN:` and `ERROR:` are marked) and the file rotates at about 512 KB.

## Files on the SD card

- Settings: `sdmc:/config/romm_switch_client/config.json`; the paired login in `auth.json` beside it; the queue in `queue_state.json`; the log in `log.txt`.
- Downloads: `<download_dir>/<platform>/<Title>_<romId>/<file>`, with FAT32/DBI split folders (`00`, `01`, …, archive bit set) for files over 4 GiB when `fat32_safe` is on. Temps under `<download_dir>/temp/<platform>/<romId>/`.

## Names

The repository and release zip are **SwitchRomM**; the build target and `.nro` are **romm-switch-client**; the SD folders are **romm_switch_client** (`/switch/` for the `.nro`, `/config/` for its files); the title shown by hbmenu is **RomM Switch Client**. These are settled: the SD folder moved once (0.3.0 → 0.3.1) and will not move again.

## Known gaps

- Resume trusts sizes and the server's ETag/Last-Modified; RomM provides no hashes to check parts against.
- Streaming needs a Content-Length; chunked responses are refused.
- Japanese, Chinese and Korean titles use the system's fonts but have not been seen on hardware with real library data.
