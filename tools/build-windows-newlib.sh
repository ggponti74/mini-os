#!/usr/bin/env bash
set -euo pipefail

: "${MINIOS_NEWLIB_SOURCE:?MINIOS_NEWLIB_SOURCE is required}"
: "${MINIOS_NEWLIB_PREFIX:?MINIOS_NEWLIB_PREFIX is required}"

if ! command -v cygpath >/dev/null 2>&1; then
    echo "cygpath is required to translate Windows installation paths." >&2
    exit 1
fi

SOURCE_DIR="$(cygpath -u "$MINIOS_NEWLIB_SOURCE")"
PREFIX="$(cygpath -u "$MINIOS_NEWLIB_PREFIX")"
JOBS="${MINIOS_NEWLIB_JOBS:-2}"
BUILD_DIR="$(dirname "$SOURCE_DIR")/build"
mkdir -p "$BUILD_DIR"
cd "$BUILD_DIR"

if [[ ! -f Makefile ]]; then
    bash "$SOURCE_DIR/configure" \
        --target=i686-elf \
        "--prefix=$PREFIX" \
        --disable-nls \
        --disable-newlib-supplied-syscalls \
        --enable-newlib-io-c99-formats \
        --enable-newlib-io-long-long
fi

if command -v make >/dev/null 2>&1; then
    MAKE_CMD=make
elif command -v mingw32-make >/dev/null 2>&1; then
    MAKE_CMD=mingw32-make
else
    echo "GNU Make (make or mingw32-make) is required on PATH." >&2
    exit 1
fi

"$MAKE_CMD" -j"$JOBS"
"$MAKE_CMD" install

test -f "$PREFIX/i686-elf/include/time.h"
test -f "$PREFIX/i686-elf/lib/libc.a"
