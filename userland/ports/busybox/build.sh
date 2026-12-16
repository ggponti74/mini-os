#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)"
PORT_DIR="$ROOT_DIR/userland/ports/busybox"
BUILD_DIR="$ROOT_DIR/build"
VERSION=1.37.0
ARCHIVE="busybox-$VERSION.tar.bz2"
SHA256=3311dff32e746499f4df0d5df04d7eb396382d7e108bb9250e7b519b837043a4
SOURCE_DIR="$BUILD_DIR/busybox-$VERSION"
CROSS_COMPILE="${CROSS_COMPILE:-i686-elf-}"
JOBS="${JOBS:-2}"

mkdir -p "$BUILD_DIR"
if [[ ! -f "$BUILD_DIR/$ARCHIVE" ]]; then
    curl -fL "https://www.busybox.net/downloads/$ARCHIVE" -o "$BUILD_DIR/$ARCHIVE"
fi
echo "$SHA256  $BUILD_DIR/$ARCHIVE" | sha256sum -c -

if [[ ! -f "$SOURCE_DIR/Makefile" ]]; then
    rm -rf "$SOURCE_DIR"
    tar -xjf "$BUILD_DIR/$ARCHIVE" -C "$BUILD_DIR"
fi

"${CROSS_COMPILE}gcc" -m32 -mno-mmx -mno-sse -mno-sse2 \
    -ffreestanding -fno-pic -fno-pie -fno-stack-protector -fno-builtin \
    -c "$PORT_DIR/busybox_start.S" -o "$BUILD_DIR/busybox_start.o"

"${CROSS_COMPILE}gcc" -m32 -mno-mmx -mno-sse -mno-sse2 \
    -ffreestanding -fno-pic -fno-pie -fno-stack-protector -fno-builtin \
    -O2 -I"$ROOT_DIR/kernel" -c "$ROOT_DIR/userland/libsys/stubs.c" \
    -o "$BUILD_DIR/busybox_libsys.o"

(
    cd "$SOURCE_DIR"
    KCONFIG_ALLCONFIG="$PORT_DIR/mini-os.config" make allnoconfig
    for applet in BUSYBOX BASENAME CAT CP DIRNAME ECHO FALSE GREP HEAD LS MKDIR MV PWD RM RMDIR TAIL TRUE UNAME WC; do
        grep -qx "CONFIG_$applet=y" .config || {
            echo "BusyBox configuration did not enable required applet: $applet" >&2
            exit 1
        }
    done
    make -j"$JOBS" CROSS_COMPILE="$CROSS_COMPILE" \\
        LDLIBS="-Wl,--start-group -lc -lm -lgcc -Wl,--end-group" busybox
    "${CROSS_COMPILE}objcopy" -O binary busybox busybox.flat
)

python3 "$PORT_DIR/verify_image.py" "$SOURCE_DIR/busybox.flat" "$BUILD_DIR/busybox"
