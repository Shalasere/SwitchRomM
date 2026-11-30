#!/usr/bin/env sh
# Format project-owned C/C++ sources with clang-format (vendored code excluded).
# Usage: tools/format.sh [--check]
set -eu
cd "$(dirname "$0")/.."
CF="${CLANG_FORMAT:-clang-format}"
MODE="-i"
[ "${1:-}" = "--check" ] && MODE="--dry-run --Werror"
find romm-switch-client/source romm-switch-client/include romm-switch-client/tests \
    -type f \( -name '*.c' -o -name '*.cpp' -o -name '*.h' -o -name '*.hpp' \) \
    ! -name 'stb_image*.h' ! -name 'qrcodegen.*' ! -name 'yyjson.*' ! -name 'md5.*' ! -name 'catch.hpp' -print0 |
    xargs -0 "$CF" $MODE
