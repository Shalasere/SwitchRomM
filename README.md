# SwitchRomM

A Nintendo Switch homebrew client for [RomM](https://github.com/rommapp/romm), the self-hosted ROM library manager. Browse your RomM library on the console and download games straight to the SD card.

- **Browse:** platforms, ROM lists with covers, search (on the server for large platforms), filters and sorting, and badges showing what is queued, downloaded, resumable or failed.
- **Download:** a queue you can reorder; downloads resume after a stop, a lost connection or a restart; multi-file games (every disc plus its `.cue`/`.m3u`) come down together; files over 4 GB are split for FAT32 so DBI can install them.
- **Pair:** approve the console from RomM's web page (scan the QR code) or enter a token pairing code. Only read access to your library is requested.
- **Update:** the in-app updater installs new releases after checking GitHub's SHA-256.
- **Settings** on the console, including swapping A and B.

Titles in any script the console's own fonts cover (accented Latin, Japanese, Chinese, Korean) display as they are. The app is written in C++17 with libnx, SDL2 and libcurl, lives in `romm-switch-client/`, and is licensed under the [GNU GPL v3](LICENSE).

## Install on a Switch

Download `SwitchRomM-vX.Y.Z.zip` from the [latest release](https://github.com/Shalasere/SwitchRomM/releases/latest) and extract it to the root of the SD card. It places the app at `switch/romm_switch_client/romm-switch-client.nro`. Launch it from hbmenu, ideally over a game while holding R for full memory, and pair it with RomM from the account screen (Minus). Later versions can be installed from the in-app updater (L).

Settings and state live in `sdmc:/config/romm_switch_client/`; downloads default to `sdmc:/romm_cache/`. Releases up to 0.3.0 kept settings beside the `.nro`; they are moved to the new folder on first launch.

### Configuration (optional)

Pairing on the console is enough. To configure by hand instead, put `config.json` in `sdmc:/config/romm_switch_client/` (a starting point is [`config.sample.json`](romm-switch-client/config.sample.json)):

```json
{
  "schema_version": 1,
  "server_url": "https://YOUR_ROMM_HOST:PORT",
  "api_token": "",
  "download_dir": "sdmc:/romm_cache",
  "fat32_safe": true,
  "log_level": "info"
}
```

`http://` and `https://` both work; `username` and `password` can replace `api_token`. Comments (`//`) and trailing commas are allowed. A device paired on the console overrides a manual `api_token` for the same server. All keys are in [docs/config.md](docs/config.md).

Older releases also read a `.env` file. The first launch of 0.3.5 folds it into `config.json` (`config.json` wins where both set a key) and renames it `.env.migrated`.

### Controls

| Button | Action |
|---|---|
| D-Pad | Navigate lists; Left/Right cycle filter and sort in the ROM list |
| A | Select; on a ROM's detail page, add it to the queue |
| B | Back |
| Y | Open the queue |
| X | Start downloads (queue) |
| Minus | Search (ROM list); account (platform list) |
| R | Diagnostics (platform list); burn-in screen (downloading) |
| L | Updater (platform list) |
| ZR | Settings (platform list) |
| Plus | Quit |

Settings can swap A and B; the on-screen hints follow. More in [docs/controls.md](docs/controls.md).

### Settings

ZR on the platform list opens Settings: swap A and B, split files over 4 GB (turn off on exFAT cards), the download folder, which of a ROM's files to download, the burn-in screen delay, the log level, and the startup speed test. Changes apply at once (the download folder after a restart) and are saved to `config.json`.

## Build

Install [devkitPro](https://devkitpro.org/wiki/Getting_Started), then the Switch toolchain and the libraries the app links:

```sh
pacman -Syu
pacman -S devkitA64 switch-dev switch-tools switch-sdl2 switch-sdl2_ttf switch-curl
```

`switch-sdl2` and `switch-curl` pull in mesa, mbedTLS and zlib. Then:

```sh
cd romm-switch-client
make                  # produces romm-switch-client.nro
make run              # sends it with nxlink to a Switch in hbmenu's netloader (Y)
```

If `DEVKITPRO` is empty, run `source /etc/profile.d/devkit-env.sh` or restart the devkitPro shell. On Windows use the "MSYS2 / MinGW 64-bit for devkitPro" shell.

## Tests

Host tests need a host C++17 compiler, `make`, Python 3, pkg-config and libcurl development files; no Switch libraries:

```sh
cd romm-switch-client/tests
make && ./romm_tests          # Catch2 unit tests
make integration              # downloads against a local fixture server
make integration-pairing      # device pairing against a fixture server
make integration-saves        # save sync against a fixture server
```

CI runs these, a `clang-format` check (`tools/format.sh --check`, clang-format 23.1.5) and a pinned devkitPro build on every push.

## Releasing

Bump `APP_VERSION` in `romm-switch-client/Makefile`, commit, then push a matching tag (`git tag v0.3.1 && git push origin v0.3.1`). CI runs every check, then publishes the release with the SD-card zip and the bare `.nro` that the in-app updater downloads, with GitHub's SHA-256 for each.

## Documentation

- [docs/config.md](docs/config.md): config keys, defaults, SD paths.
- [docs/controls.md](docs/controls.md): controller mapping.
- [docs/downloads.md](docs/downloads.md): download pipeline, resume and retry rules, badges.
- [docs/logging.md](docs/logging.md): logging behaviour and levels.
- [docs/DESIGN.md](docs/DESIGN.md): threads, layers, files on the SD card and the app's names. [docs/ACCOUNT-ARCHITECTURE.md](docs/ACCOUNT-ARCHITECTURE.md): pairing and the saved login.
- [docs/UPDATE-2026-11.md](docs/UPDATE-2026-11.md): the November 2026 update and its hardware validation.

## Troubleshooting

- `switch_rules` missing or link errors: make sure `DEVKITPRO` is set and the packages above are installed and current.
- `make run` fails: install `switch-tools` (`nxlink`), open hbmenu's netloader (Y) and check the Switch is on the same network.
- Nothing in the log: check `log_level` in `config.json` and that `sdmc:/config/romm_switch_client/` is writable. The log is `log.txt` there.
- A file fails with HTTP 404: RomM could not find it on disk; rescan the library in RomM.

## AI disclosure

This project is developed with AI assistance. Since November 2026 most of the code, tests and documentation have been written with Claude (Anthropic's AI model) under the maintainer's direction: the maintainer decides what to build, reviews the changes, and tests releases on real Switch hardware. Commits written this way carry a `Co-Authored-By: Claude` trailer, so `git log --grep "Co-Authored-By: Claude"` lists them. Review contributions and reports with that in mind, and please report anything that looks wrong.

## Credits

- [libnx](https://github.com/switchbrew/libnx), [SDL2](https://www.libsdl.org/) and [libcurl](https://curl.se/) through devkitPro's portlibs.
- [QR Code generator library](https://www.nayuki.io/page/qr-code-generator-library) by Project Nayuki (MIT), `source/qrcodegen.c`.
- [stb_image](https://github.com/nothings/stb) by Sean Barrett (public domain or MIT), `include/stb_image_full.h`.
- [Catch2](https://github.com/catchorg/Catch2) (Boost Software License 1.0), host tests only, `tests/include/catch.hpp`.
- [SDL_ttf](https://github.com/libsdl-org/SDL_ttf), [FreeType](https://freetype.org/) and [HarfBuzz](https://harfbuzz.github.io/) through devkitPro's portlibs; text is drawn with the console's own system fonts.
- [yyjson](https://github.com/ibireme/yyjson) 0.13.0 by YaoYuan (MIT), `source/yyjson.c` and `include/yyjson.h`, for all JSON.
