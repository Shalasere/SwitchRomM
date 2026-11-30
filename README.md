# SwitchRomM

A Nintendo Switch homebrew client for [RomM](https://github.com/rommapp/romm), the self-hosted ROM library manager. Browse your RomM library on the console, queue games, and download them to the SD card with resume, multi-disc bundles and FAT32-safe splitting.

The app lives in `romm-switch-client/` (C++17, libnx, SDL2, libcurl). It is licensed under the [GNU GPL v3](LICENSE).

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
| Plus | Quit |

More in [docs/controls.md](docs/controls.md).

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

## Credits

- [libnx](https://github.com/switchbrew/libnx), [SDL2](https://www.libsdl.org/) and [libcurl](https://curl.se/) through devkitPro's portlibs.
- [QR Code generator library](https://www.nayuki.io/page/qr-code-generator-library) by Project Nayuki (MIT), `source/qrcodegen.c`.
- [stb_image](https://github.com/nothings/stb) by Sean Barrett (public domain or MIT), `include/stb_image_full.h`.
- [Catch2](https://github.com/catchorg/Catch2) (Boost Software License 1.0), host tests only, `tests/include/catch.hpp`.
- [SDL_ttf](https://github.com/libsdl-org/SDL_ttf), [FreeType](https://freetype.org/) and [HarfBuzz](https://harfbuzz.github.io/) through devkitPro's portlibs; text is drawn with the console's own system fonts.
- [yyjson](https://github.com/ibireme/yyjson) 0.13.0 by YaoYuan (MIT), `source/yyjson.c` and `include/yyjson.h`, for all JSON.
