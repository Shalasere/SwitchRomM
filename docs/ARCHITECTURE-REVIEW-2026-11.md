# Architecture review, November 2026

A skeptical review of the architecture, code layout and project practices of SwitchRomM. It is not a bug hunt. It asks whether the project is structured the way an experienced maintainer of Switch homebrew and C++ applications would structure it, and says where it is not.

| | |
|---|---|
| Reviewed commit | `a6434d1191f28ec7460a3564a374ec4b2110718d` (branch `update/romm-downloads-and-progress`) |
| Review date | 2026-11-29 |
| Scope | The whole repository |
| Method | Read-only. Builds and tests ran in an export of the commit (`git archive`), not in the checkout. |

This is a point-in-time record. Every `path:line` below refers to the reviewed commit; read it with `git show a6434d1:<path>`. Function names are given alongside line numbers so the references survive later edits. When a finding is fixed, tick it in [Tracking](#9-tracking) rather than rewriting the finding.

## Contents

1. [Verdict](#1-verdict)
2. [What was checked, and what was not](#2-what-was-checked-and-what-was-not)
3. [Dependency sketch](#3-dependency-sketch)
4. [Findings](#4-findings)
5. [Bespoke versus conventional: the verdict per component](#5-bespoke-versus-conventional-the-verdict-per-component)
6. [Decisions worth keeping](#6-decisions-worth-keeping)
7. [Suggested order of work](#7-suggested-order-of-work)
8. [Reference projects](#8-reference-projects)
9. [Tracking](#9-tracking)

## 1. Verdict

The split of the old ~4,700-line `main.cpp` landed in the right places for the UI and the app flow. `source/ui` is clean: one drawer per view, and drawing never holds a lock. Functions are short (median 13 lines; 8 of 464 are over 100 lines). The fixture-server integration tests are above the norm for Switch homebrew, where the reference projects have no host tests at all.

The split moved code without changing the model underneath it. One `Status` struct with 67 members behind one mutex is still shared by every layer, including the downloader, the storage code and the API client. The remaining debt is concentrated in four places:

- the download worker's state model, which duplicates itself (F2);
- errors that are classified by substring-matching their own message text (F3);
- leftovers from the removed socket transport inside the libcurl layer (F4);
- a JSON parser written for a config file that now parses the whole API (F5).

The most serious hygiene gap is that the repository has no LICENSE file (F7).

## 2. What was checked, and what was not

Run from an export of the reviewed commit:

| Check | Command | Result |
|---|---|---|
| Host unit tests | `make -C romm-switch-client/tests && (cd romm-switch-client/tests && ./romm_tests)` | Pass: 685 assertions in 149 test cases. Zero warnings with `-Wall -Wextra`. The build is one compiler invocation and takes 33 s. |
| Download integration | `make -C romm-switch-client/tests integration` | Pass, all scenarios. |
| Pairing integration | `make -C romm-switch-client/tests integration-pairing` | Pass. |
| Switch build | `DEVKITPRO=/opt/devkitpro make -C romm-switch-client` | Pass: 8.6 MB `.nro`, zero warnings. |
| JSON parser probe | A small host program against `include/mini/json.hpp` | See F5. |

Not checked:

- **The format check.** `clang-format` was not installed on the review machine, so `tools/format.sh --check` was not run.
- **Anything on a console.** No claim here rests on running the app on a Switch.
- **The queue-total over-count in F2.** It comes from reading the code and was not reproduced.
- **The licence of the HD44780 font data.** The file cites a URL only; the terms at that URL were not looked up.

Host toolchain: g++ 16.2.1, devkitA64 with libnx, portlib libcurl 7.69.1.

## 3. Dependency sketch

As it is at the reviewed commit:

```
main.cpp ─► app/startup (libnx, SDL)      ui/render ─► ui/*_view ─► bitmap_font, text
   │                                          │  └► cover_cache ─► api (network)
   ▼                                          └► filesystem (on-disk checks while drawing)
app/app.hpp  = App{Config, SessionConfig, Status, RenderState, workers…}
   ▲ every app/*.cpp takes App& and calls its siblings
   │ (rom_browser ↔ rom_list ↔ download_queue)
   ▼
Status (status.hpp: View enum, selections, ROM lists, queue, progress, updater, diagnostics; 1 mutex)
   ▲ written by: downloader, download_transfer, download_storage (loadLocalManifests),
   │             queue_store, speed_test, api (fetchPlatforms), queue_policy
downloader ─► api, auth, download_transfer ─► http_common ─► libcurl
           └► download_storage ─► manifest, planner, filesystem
api ─► api_json ─► mini/json        auth.hpp ─► api.hpp (only for parseHttpUrl)
config, manifest, queue_store, platform_prefs, update, account_store, pairing ─► mini/json
```

There are no header cycles; area headers forward-declare `App`. The problem is that nearly every arrow ends at `Status`: 79 lock sites on `Status::mutex` across 16 files.

Host-testable core (the sources `tests/Makefile` compiles): `api`, `api_json`, `account`, `account_store`, `pairing`, `server_url`, `planner`, `platform_prefs`, `config`, `filesystem`, `manifest`, `http_common`, `http_headers`, `update`, `self_update`, `queue_store`, `cover_loader`, `download_storage`, `text`. Nothing under `source/app` or `source/ui` is compiled into the tests.

## 4. Findings

Most impactful first. Cost is S (hours), M (days) or L (a week or more).

### F1. `Status` is a god object shared by every layer

- **Area:** boundaries, state
- **Evidence:**
  - `include/romm/status.hpp`, `struct Status`: the current view, selection indices, ROM lists, the download queue and history, six progress atomics, updater state and diagnostics state, all behind one mutex.
  - `include/romm/download_storage.hpp:3-6` describes the unit as SD-card files only, yet it defines `loadLocalManifests(Status&, …)` (`source/download_storage.cpp`), which is declared in `downloader.hpp`.
  - `source/api.cpp`, `fetchPlatforms`: the API client writes `status.platforms`. Its own comment calls it a compatibility adapter; the only caller is `tests/live_server.cpp`.
  - `source/speed_test.cpp`, `source/queue_store.cpp` and `include/romm/queue_policy.hpp` also take `Status`.
- **Why it matters:** the downloader cannot be reasoned about or tested without the UI's state. Every new field is added in three places: `Status`, `ui::ScreenSnapshot` (`include/romm/ui/views.hpp:33`) and `captureSnapshot` (`source/ui/render.cpp:114`).
- **Conventional alternative:** state that only the UI thread touches (view, selection, lists) lives in `App` with no lock. The download worker owns its queue and progress and publishes one small snapshot struct. Storage and API functions take and return plain values.
- **Cost and risk:** L, medium risk.
- **Recommendation:** change later, in slices. F2 is the first slice.

### F2. Two concurrency models, and the older one duplicates itself

- **Area:** state
- **Evidence:**
  - `include/romm/job_manager.hpp`, `LatestJobWorker`: jobs take a value and return a value, and the UI thread polls for the result. Platform lists, ROM pages, remote search, file-list enrichment, the server probe, the updater, pairing and cover loading all use it (nine instances). This model is good.
  - The download worker uses a different one: a file-global context (`source/downloader.cpp:45`, `gCtx`), shared mutable `Status`, atomics and an event vector. `stopDownloadWorker()` and `reapDownloadWorkerIfDone()` take no arguments because of the global.
  - The failure state is published twice. `setDownloadFailureState` (`downloader.cpp:72`) writes `lastDownloadFailed` and `lastDownloadError` under the lock and also posts a `WorkerEvent` carrying the same values; `applyWorkerEvents` (`source/app/download_queue.cpp:171`) then writes the same fields again on the UI thread.
  - A run is initialised twice: `prepareProgressForNewRunLocked` (`download_queue.cpp:89`) and the start of `workerLoop` (`downloader.cpp:586`) both reset the totals and set item states. The UI marks the first item Downloading, the worker resets every item to Pending, then marks the first one Downloading again.
  - Queue totals have three formulas: `recomputeTotals` (`downloader.cpp:60`), `recomputeQueueTotals` (`download_queue.cpp:332`) and the loop in `copyVisibleQueueRows` (`source/ui/render.cpp:86`). The second adds the remaining bytes of the current file and then also sums the full size of the in-progress item, which is still at the front of the queue. That looks like an over-count while a download is running. Not reproduced.
  - `ScreenSnapshot::overallDownloadedBytes` (`views.hpp:96`) takes the larger of two counters to hide the drift between them.
  - The "bundle size, else the game's size" rule is written out five times (`download_queue.cpp:25`, `downloader.cpp:62`, `:600`, `:628`, `render.cpp:87`).
- **Why it matters:** this is where regressions will come from. A newcomer has to learn which fields are atomics, which need the lock, which arrive by event, and which of two initialisers wins.
- **Conventional alternative:** a `DownloadManager` class owned by `App` like the other workers. Commands go in (enqueue, remove, reorder, start, stop); one progress snapshot comes out. One function computes totals.
- **Cost and risk:** M, medium risk. The download integration suite covers the transfer behaviour.
- **Recommendation:** change now for the cheap parts (delete the redundant event channel, one totals function, one initialiser). Move to the owned class next.

### F3. Errors are classified by substring-matching their own messages

- **Area:** readability, error handling
- **Evidence:**
  - `include/romm/errors.hpp:138`, `classifyError`: lower-cases the message and tests it against 31 substrings to choose a category, a user message and whether the error is retryable.
  - `source/api.cpp`, `buildHttpFailure`: the API client holds the status code as an integer, formats it as `"HTTP 404 …"`, and `parseHttpStatusFromMessage` (`errors.hpp:115`) parses it back out.
  - A bare `"not supported"` match (`errors.hpp:173-176`) is tested before the HTTP status checks.
  - Keywords for the deleted socket transport remain: `"https:// not supported"`, `"tls not implemented"`, `"recv failed"`, `"send failed"`, `"socket"`.
  - `isHttpStatusError(err, 404)` (`include/romm/download_transfer.hpp`) drives the downloader's retry and metadata-refresh logic from the same strings.
- **Why it matters:** rewording a log message changes what the user sees and whether a download retries. Nothing ties the message text to the tests.
- **Conventional alternative:** fill `ErrorInfo` where the error happens, from the `CURLcode` and the integer status. Keep `classifyError` only for strings that have no better source.
- **Cost and risk:** M, low risk.
- **Recommendation:** change now for the HTTP and API path.

### F4. Socket-transport leftovers inside the libcurl layer

- **Area:** bespoke versus conventional
- **Evidence:**
  - `source/api.cpp:86`, `decodeChunkedBody`: a 57-line chunked decoder in production code. libcurl decodes chunked bodies itself; only tests call this.
  - `source/api.cpp:38`, `parseHttpUrl`: a hand-written URL parser. `include/romm/auth.hpp` includes `api.hpp` to reach it.
  - Three header parsers: `source/http_headers.cpp`, `headerValue` in `api.cpp`, and the one inside `httpRequestStreamMock` (`api.cpp:179`).
  - `source/http_common.cpp:249` and `:468`: streamed downloads are refused when the response is chunked, a limitation of the old transport that libcurl does not have.
  - `HttpRequestOptions::decodeChunked` and `ParsedHttpResponse::connectionClose` (`include/romm/http_common.hpp`) no longer control anything meaningful.
  - `http_common.cpp:117`, `ensureCurlGlobalInit`: `curl_global_init` runs lazily from whichever worker thread makes the first request, behind an unguarded static. A mutex exists (`gCurlGlobalMutex`) but only shutdown takes it.
- **Why it matters:** the HTTP layer is twice the size it needs to be, and half of it describes a transport that is gone.
- **Conventional alternative:** keep the thin easy-handle wrapper; every reference project has one. Take the status from `CURLINFO_RESPONSE_CODE` and the length from `CURLINFO_CONTENT_LENGTH_DOWNLOAD_T`. Parse URLs with `curl_url` (available since 7.62). Call `curl_global_init` once in `startSystemServices`.
- **Constraint:** the portlib ships libcurl 7.69.1, which predates `curl_easy_header` (7.83). A small header callback is still needed for `Content-Range`, `Accept-Ranges` and `Location`. So `http_headers.cpp` shrinks to one case-insensitive header lookup; it does not disappear.
- **Cost and risk:** S to M, low risk. The integration suites exercise the real transport.
- **Recommendation:** change now.

### F5. `mini/json.hpp` is a config-file parser carrying the whole API

- **Area:** bespoke versus conventional
- **Evidence:**
  - `include/romm/mini/json.hpp:2-4`: "This is not a full JSON implementation… Good enough for config.json shape." It now parses every API response (`source/api_json.cpp`, 675 lines) and seven other units.
  - Probe results against the reviewed header:
    - `2e3` parses as 2 and `1.9` as 1: numbers are `strtoll` on the token.
    - `[1 2 3,]` is accepted: commas are optional and trailing commas pass.
    - Text after the closing brace is ignored.
    - 200,000 nested `[` crashes with a segfault: recursion has no depth limit.
    - `sizeof(mini::Value)` is 136 bytes; every scalar carries a string, a map and a vector.
  - There is no writer, so JSON is emitted by hand with three separate escapers: `source/queue_store.cpp:18`, `source/manifest.cpp:13` and `jsonQuote` in `include/romm/json_helpers.hpp`. The first two escape only `\` and `"`, so a control character in a title is written raw. `source/pairing.cpp` builds request bodies by string concatenation.
- **Why it matters:** the parser accepts malformed input silently, and a hostile or broken server response can crash the app. Memory use per parsed page matters in applet mode.
- **Conventional alternative:** `switch-jansson` is a devkitPro portlib (NX-Shell and Moonlight-Switch use it). A vendored yyjson is the other common choice (sphaira). Both are C APIs and work under `-fno-exceptions`. nlohmann/json is common too but needs care without exceptions.
- **Cost and risk:** M across eight units, low risk: the parsing tests are fixture-based and will catch behaviour changes. The host test build gains a dependency on the same library.
- **Recommendation:** replace, after F4.

### F6. `UNIT_TEST` builds a different program, and some tests check stubs

- **Area:** build, test, CI
- **Evidence:**
  - `source/api.cpp:170-250`: under `UNIT_TEST`, `httpRequest` is a stub and `httpRequestStreamMock`, a hand-written raw-response parser, is compiled into the production source file. `tests/test_api_http.cpp` and `tests/test_downloader_plan.cpp` test that mock, not the transport.
  - `source/config.cpp:380` and after, `parseEnvString` and `parseJsonString`: test-only copies of `loadConfig`'s validation, commented "mimic normal flow". `loadConfig` itself (`config.cpp:342`) hard-codes its SD paths and is not tested.
  - `tests/test_worker_reap.cpp` asserts on `tests/downloader_stubs.cpp`, whose `startDownloadWorker` only sets a flag. `tests/test_thread_safety.cpp` tests that `std::mutex` works.
  - `UNIT_TEST` or `__SWITCH__` appears in 11 project files.
  - Nothing in `source/app` or `source/ui` is tested: no test includes `romm/app/` or `romm/ui/`.
  - `tests/Makefile`: one compiler invocation for 46 sources, so any edit costs a full 33 s rebuild. The header dependency list covers `include/romm/*.hpp` only, not `app/`, `ui/` or `mini/`. `CXXFLAGS ?=` means an exported `CXXFLAGS` silently drops `-DUNIT_TEST` and the include paths.
  - The host tests build with exceptions and RTTI on; the Switch build has both off.
- **Why it matters:** green tests say less than they appear to. Some of the 149 cases exercise code that never ships.
- **Conventional alternative:** link the real code and inject the seam. The pattern is already in the repository: `PairingTransport` in `include/romm/pairing.hpp`, and the path parameters on `saveQueueState` and `loadQueueState`. The `host_download` and `host_pairing` binaries already build the real sources with no `UNIT_TEST`.
- **Cost and risk:** M.
- **Recommendation:** change now for the placebo tests, the mock and the Makefile. Make `app/` logic testable as F1 proceeds.

### F7. No LICENSE, and font data of unknown terms

- **Area:** hygiene
- **Evidence:**
  - No LICENSE or COPYING file anywhere in the repository. All six reference projects ship one at the root.
  - `romfs/HD44780_font.txt:2` cites `http://eleif.net/HD44780.html` and nothing else.
  - `include/mini/json.hpp` has no origin or licence note.
  - Properly marked: `source/qrcodegen.c` (MIT, Project Nayuki), `include/stb_image_full.h` (stb's dual licence), `tests/include/catch.hpp` (BSL-1.0).
- **Why it matters:** without a licence nobody else may legally use, modify or redistribute the code, and the release zip redistributes third-party work without stating its terms.
- **Conventional alternative:** a root LICENSE, a Credits section in the README naming qrcodegen, stb_image, Catch2 and the font, and a one-line origin note in `mini/json.hpp` while it exists.
- **Cost and risk:** S.
- **Recommendation:** change now.

### F8. Documentation contradicts the code

- **Area:** hygiene
- **Evidence:**
  - `README.md`, Toolchain: the install line is `pacman -S devkitA64 switch-dev switch-tools switch-curl`. The Makefile links `-lSDL2`, and the `switch-dev` group does not contain SDL2 (checked with `pacman -Sg switch-dev`). A new contributor following the README cannot build.
  - `README.md`, Tests: says the tests "cover URL parsing… and strict chunked decoding" and are in `tests/`. There are 149 cases in `romm-switch-client/tests/`.
  - `README.md`, Repo layout: omits `docs/`, `tools/` and `.github/`. The title is "Switch Homebrew Starter + RomM Switch Client" and `hello-switch` is described first.
  - `romm-switch-client/config.sample.env`: `FAT32_SAFE` is described as "default true; downloader always splits large files". `include/romm/config.hpp:30` defaults it to false, and `partSizeFor` writes one file when it is off.
  - Speed test size: "~10MB" in `config.hpp:33`, 40 MB in `source/app/app.cpp:20`.
  - `romm-switch-client/docs/REVIEW.md`: dated 2026-02-11. Still says "apiToken unused; assumes http://", "Raw sockets/files; manual close" and "Concurrency: Needs synchronization".
  - `include/romm/planner.hpp:34`: "Stage 1: trivial plan builder (single file)" sits above a 186-line multi-file planner.
  - `source/app/app.cpp:50` refers to "the pre-0.3.1 location" and `include/romm/config.hpp:8-9` to "releases up to 0.3.0", while `APP_VERSION` is 0.3.0: the comments describe the current release as the legacy one.
- **Why it matters:** onboarding. The first thing a contributor does fails, and the documents that look most authoritative are the stalest.
- **Conventional alternative:** one README for the product, one `docs/` folder, and no hand-maintained review document that restates the code.
- **Cost and risk:** S.
- **Recommendation:** change now. Delete `REVIEW.md`; this dated review replaces it as a record and is not meant to be kept current.

### F9. The bitmap font cannot show non-Latin titles

- **Area:** bespoke versus conventional
- **Evidence:**
  - `include/romm/ui/bitmap_font.hpp:28`: text is folded to ASCII and anything else is drawn as `?`. A Japanese title renders as a row of question marks.
  - `source/ui/bitmap_font.cpp`: two glyph sets (a built-in fallback and the romfs file), a runtime parser for the romfs text file, and a special case for O with a macron. `source/text.cpp` holds a 254-line hand-written transliteration switch.
  - Layout uses guessed widths: `kHeaderCharWidth = 12` (`source/ui/render.cpp:23`), `fitTextTight` counting a space as half a character.
  - `drawText` issues one `SDL_RenderFillRect` per lit pixel.
- **Steelman:** no dependencies, a tiny binary cost, and it works identically in applet mode. For a first version it was a reasonable choice.
- **Why it matters:** a ROM library is exactly where non-Latin titles appear. Every layout constant is tied to a fixed-width assumption.
- **Conventional alternative:** the console's shared font through `plGetSharedFontByType`, rasterised with FreeType or SDL2_ttf (both are portlibs). The switchbrew `graphics/shared_font` example shows the pattern; nx-hbmenu, JKSV, NX-Shell and Plutonium all do this.
- **Cost and risk:** M to L. It touches every drawer's layout and needs a glyph cache.
- **Recommendation:** change later. It is the largest user-visible gain on this list.

### F10. Layout, naming and duplicated helpers

- **Area:** layout, readability
- **Evidence:**
  - `hello-switch/` (a 29-line sample and two Makefiles) lives in the product repository and leads the README.
  - Two documentation folders: `docs/` and `romm-switch-client/docs/`.
  - `include/romm/account_screen.hpp` and `source/account_screen.cpp` are an SDL drawer outside `ui/`. The account feature spans six units across three directories.
  - `include/romm/job_manager.hpp` defines `LatestJobWorker`; there is no job manager.
  - `include/romm/raii.hpp` (115 lines) is included by nothing.
  - ASCII lower-casing is implemented seven times: `source/http_headers.cpp:22`, `include/romm/errors.hpp:108`, `source/config.cpp:38`, `source/planner.cpp:10`, `source/platform_prefs.cpp:11`, `source/api_json.cpp:110`, and a lambda in `include/romm/auth.hpp:29`. `planner.cpp` defines its helper and then writes the same transform inline twice more. Trimming is implemented four times.
  - Logging: 161 calls to `logLine`, 14 to `logDebug`, 4 to `logInfo`, none to `logWarn` or `logError`. Failures and warnings are logged at Info with the word "warning" in the text.
  - Magic values: the speed test result is a `double` where -1 means running and -2 means failed. The constants are named in `source/app/app.cpp:25-26` and repeated as literals in `source/ui/render.cpp:260`. The fallback output name is hard-coded as `.nsp` (`source/downloader.cpp`, `outputRelativePath`).
  - Four structs describe a downloadable file: `RomFile`, `DownloadFileSpec`, `Manifest`, and the file fields on `Game`. `downloadBundle` builds a `Game` per file to pass a file around.
  - Three names for the app: the repository and release zip are `SwitchRomM`, the build target and `.nro` are `romm-switch-client`, the SD folder is `romm_switch_client`, and the NACP title is "RomM Switch Client". The SD folder has already migrated once, from `SwitchRomM` (`kLegacyPlatformPrefsPathSd`). Downloads default to `sdmc:/romm_cache` at the root of the card.
- **Why it matters:** each item is small. Together they make it unclear where a new feature goes and which helper to call.
- **Conventional alternative:** one `strings` utility unit; drawers under `ui/`; file names that match the type they define; levelled logging used as levelled. For the name, pick one mapping, write it down once, and do not move the SD folder a second time.
- **Cost and risk:** S each.
- **Recommendation:** change now for dead and duplicated code. Reconsider the names once, then leave them.

### F11. Two config formats plus `auth.json`

- **Area:** bespoke versus conventional
- **Evidence:**
  - `source/config.cpp`, `loadConfig`: reads `.env` and then `config.json`, and merges them, with JSON winning on shared keys.
  - The `.env` reader is hand-written: `export` prefixes, inline comments, quoting.
  - Pairing writes credentials to a third file, `auth.json` (`source/account_store.cpp`), and the server URL is editable on the device.
- **Steelman:** `.env` was friendly to edit by hand before on-device pairing existed.
- **Why it matters:** three sources of truth for the server and credentials, with precedence rules a user has to read the README to learn.
- **Conventional alternative:** one file. The reference projects use a JSON or ini file, the newer ones under `sdmc:/config/<app>/`.
- **Cost and risk:** S to M, with one release that still reads the old files.
- **Recommendation:** reconsider. Deprecate `.env`.

## 5. Bespoke versus conventional: the verdict per component

| Component | Verdict | Reason | Cost |
|---|---|---|---|
| Hand-rolled JSON parser (`mini/json.hpp`) | Replace | Lenient, crashes on deep input, no writer (F5). Use jansson or yyjson. | M |
| HTTP layer around libcurl | Keep the wrapper, delete the leftovers | A thin easy-handle wrapper is what every reference project has. Half of this one describes the removed socket transport (F4). | S to M |
| Header parsing (`http_headers.cpp`) | Shrink | libcurl 7.69.1 has no `curl_easy_header`, so one header lookup is needed. Status and length should come from `curl_easy_getinfo`. | S |
| HD44780 bitmap font | Reconsider | Cannot show non-Latin titles (F9). Use the shared font with FreeType or SDL2_ttf. | M to L |
| Software renderer | Keep for now | It works and keeps applet mode simple. Revisit with the font work, since a TTF glyph cache changes the cost picture. The reason for choosing it over the accelerated renderer is not written down; write it down. | n/a |
| Custom job workers (`LatestJobWorker`) | Keep | 166 lines of standard primitives with the right latest-wins semantics. Rename the file. Put the downloader on the same footing (F2). | S |
| `.env` plus JSON config | Reconsider | Two formats and a third file for credentials (F11). | S to M |
| Queue, manifest and account formats | Keep the formats, replace the emitters | Versioned JSON with atomic replace is right. The hand-written writers and three escapers go when F5 lands. | with F5 |
| Catch2 single header | Keep | Standard, and more than the reference projects have. Compile it once into an object. | S |
| `UNIT_TEST` stubs and ifdefs | Replace | They fork the program under test (F6). Use injected seams. | M |
| stb_image, qrcodegen | Keep | Standard vendoring, correctly attributed. | n/a |

## 6. Decisions worth keeping

- **`LatestJobWorker`.** Value in, value out, polled on the UI thread. It is the model the rest of the app should converge on.
- **`ScreenSnapshot` and one drawer per view.** State is copied under the lock and drawing runs unlocked, so a slow frame never blocks a worker.
- **The Makefile.** It is the devkitPro application template with subdirectories listed in `SOURCES`, exactly as JKSV and Goldleaf do. The added rule that rebuilds objects when `APP_VERSION` changes is a real improvement.
- **Host tests and Python fixture servers.** None of the six reference projects has host-side tests. The download integration scenarios (resume, 404 refresh, stale manifest, disconnect) test the right things against the real transport.
- **The on-disk formats.** Queue, manifest and account files are versioned and replaced atomically.
- **CI.** The devkitA64 image is pinned by digest, the release job checks that the tag equals `APP_VERSION`, and the release publishes the artifact that the test jobs built.
- **`FileDownload` and the storage/transfer split.** The responsibilities are divided in the right places; only the coupling to `Status` is wrong.
- **Credential scoping.** `authorizationForUrl` sends credentials only to the configured server's origin, and redirects are off by default.
- **Comments.** Most explain why, not what; for example the TCP receive-buffer note in `source/app/startup.cpp:26-31`.

## 7. Suggested order of work

Each step is small enough to land as its own reviewable change.

1. **Hygiene.** Add LICENSE and a Credits section. Fix the README install line and test section. Delete `docs/REVIEW.md` under `romm-switch-client`, `raii.hpp` and `hello-switch/`. Merge the two docs folders.
2. **HTTP leftovers.** Remove `decodeChunkedBody`, the chunked rejection and the dead options. Reduce `http_headers.cpp` to one header lookup. Take status and length from `curl_easy_getinfo`. Initialise curl at startup.
3. **Typed errors.** Fill `ErrorInfo` from the `CURLcode` and status in the HTTP and API layer. Shrink `classifyError`.
4. **Honest tests.** Delete the placebo tests, the in-source mock and the `UNIT_TEST` config copies. Build tests as objects with full header dependencies.
5. **One download state.** One totals function, one run initialiser, no duplicate event channel.
6. **`DownloadManager`.** An owned class with commands in and a snapshot out. Move the queue and progress out of `Status`.
7. **JSON library.** Replace `mini/json` with jansson or yyjson, including the three writers.
8. **Config and text.** Collapse config to one file, then move text rendering to the shared font.

Steps 1 to 4 are independent of each other. Step 5 should precede step 6. Step 7 is easier after step 2.

## 8. Reference projects

Compared on 2026-11-29. These are what "conventional" means in this document.

| Project | Build | UI | JSON | HTTP | Config location | Host tests |
|---|---|---|---|---|---|---|
| [switch-examples](https://github.com/switchbrew/switch-examples) `templates/application`, `graphics/shared_font`, `graphics/sdl2` | Makefile template | n/a | n/a | n/a | n/a | n/a |
| [sphaira](https://github.com/ITotalJustice/sphaira) | CMake | nanovg on deko3d | yyjson | curl easy | ini in `/config/sphaira/` | none |
| [JKSV](https://github.com/J-D-K/JKSV) | Makefile template | own SDL2 wrapper, FreeType | json-c | curl easy | JSON in `/config/JKSV/` | none |
| [aio-switch-updater](https://github.com/HamletDuFromage/aio-switch-updater) | Makefile template | borealis | nlohmann | curl easy | JSON in `/config/aio-switch-updater/` | none |
| [NX-Shell](https://github.com/joel16/NX-Shell) | Makefile template | Dear ImGui | jansson | curl easy | JSON in `/switch/NX-Shell/` | none |
| [Goldleaf](https://github.com/XorTroll/Goldleaf) | Makefiles | Plutonium (SDL2, SDL2_ttf) | glaze | curl easy | JSON in `/switch/Goldleaf/` | none |
| [Moonlight-Switch](https://github.com/XITRIX/Moonlight-Switch) | CMake | borealis | jansson | curl | not checked | none |

Points taken from the comparison:

- All six ship a root LICENSE and a README credits section.
- All render text with the console's shared font or a TTF; none uses a bitmap font.
- All wrap libcurl's easy interface directly; none parses HTTP itself.
- The template Makefile does not recurse, so listing `source/app` and `source/ui` in `SOURCES` is the normal way to add directories.
- devkitPro portlibs include `switch-jansson`, `switch-libjson-c`, `switch-sdl2_ttf`, `switch-freetype`, `switch-harfbuzz` and `switch-sdl2_image`. nlohmann/json and yyjson are not packaged; projects vendor them.
- `std::thread`, `std::mutex` and `std::condition_variable` have been supported since libnx 2.1.0, and the reference projects mix them freely with libnx primitives. Using the standard ones here is fine.
- Both SD layouts are in use: everything under `/switch/<App>/`, or the `.nro` there and settings under `/config/<app>/`. The newer projects use the split form.

## 9. Tracking

Tick a finding when the change lands, and note the commit.

- [x] F1. `Status` split into UI state and worker-owned state (#9 moved downloads out; #12: `Status` is UI-thread only and has no lock)
- [x] F2. One download state model (#9: `DownloadManager`; totals computed on read; event channel and second initialiser removed)
- [x] F3. Typed errors at the source (#8, `2af6aa3`)
- [x] F4. HTTP leftovers removed (#8, `2af6aa3`)
- [x] F5. JSON library replaced (#10, yyjson behind `romm/json.hpp`)
- [x] F6. Tests exercise shipped code (#8, `2af6aa3`)
- [x] F7. LICENSE and credits (`8ebf9a7`)
- [x] F8. Documentation matches the code (#12: DESIGN.md rewritten, downloads/config/logging/README audited)
- [x] F9. Shared-font text rendering (#11)
- [x] F10. Layout, naming and duplicated helpers (#12: shared case/trim helpers, account view under `ui/`, `latest_job_worker.hpp`, levelled logging, speed-test state, names written down in DESIGN.md)
- [x] F11. One config format (#11: `config.json`; `.env` folded in once; `auth.json` stays the login file)
