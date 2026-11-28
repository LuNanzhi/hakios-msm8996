#!/bin/bash
# Build boot/qcomloader/qcomloader.bin: the bare-metal loader, booted by aboot as a Linux
# arm64 Image. Needs clang and lld (aarch64). Nothing here needs a phone or a board package.
#
# EXTRA_CFLAGS=-DQCOMLOADER_BOOT_XNU=1 turns on stage D (load the XNU segments and jump).
set -e
HERE="$(cd "$(dirname "$0")" && pwd)"
OUT="$HERE"

CFLAGS=(--target=aarch64-none-elf -ffreestanding -nostdlib -fno-builtin -fno-stack-protector
	-mgeneral-regs-only -mstrict-align -O2 -Wall -Wextra)
[ -n "${EXTRA_CFLAGS:-}" ] && CFLAGS+=($EXTRA_CFLAGS)

clang "${CFLAGS[@]}" -c "$HERE/start.S" -o "$OUT/start.o"
clang "${CFLAGS[@]}" -c "$HERE/qcomloader.c" -o "$OUT/qcomloader.o"
ld.lld -T "$HERE/link.ld" --oformat binary "$OUT/start.o" "$OUT/qcomloader.o" -o "$OUT/qcomloader.bin"
echo "qcomloader.bin: $(stat -c%s "$OUT/qcomloader.bin") bytes (the arm64 Image to boot with fastboot boot)"
