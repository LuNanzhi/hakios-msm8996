#!/bin/bash
# Build boot/fbdiag/fbdiag.bin: the bare-metal msm8996 display probe, booted by aboot as a Linux
# arm64 Image. Needs clang and lld (aarch64). Nothing here needs a phone or a board package.
set -e
HERE="$(cd "$(dirname "$0")" && pwd)"
OUT="$HERE"

CFLAGS=(--target=aarch64-none-elf -ffreestanding -nostdlib -fno-builtin -fno-stack-protector
	-mgeneral-regs-only -mstrict-align -O2 -Wall -Wextra)

clang "${CFLAGS[@]}" -c "$HERE/start.S" -o "$OUT/start.o"
clang "${CFLAGS[@]}" -c "$HERE/fbdiag.c" -o "$OUT/fbdiag.o"
ld.lld -T "$HERE/link.ld" --oformat binary "$OUT/start.o" "$OUT/fbdiag.o" -o "$OUT/fbdiag.bin"
echo "fbdiag.bin: $(stat -c%s "$OUT/fbdiag.bin") bytes (the arm64 Image to boot with fastboot boot)"
