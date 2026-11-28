#!/bin/bash
# Build boot/qcomloader/qcomloader-boot.img: the qcomloader probe packed as the phone's boot
# image, for `fastboot boot`. Same parameters as fbdiag (byte-accurate for this phone): page
# 4096, kernel 0x80008000, ramdisk 0x81000000, tags 0x80000100, the natrium DTB appended after
# the gzipped Image.
set -e
HERE="$(cd "$(dirname "$0")" && pwd)"

"$HERE/build.sh"                        # qcomloader.bin (the raw arm64 Image)
gzip -9 -c "$HERE/qcomloader.bin" > "$HERE/qcomloader.gz"
: > "$HERE/empty.ramdisk"

python3 "$HERE/../mk_bootimg.py" \
    --kernel "$HERE/qcomloader.gz" \
    --dtb "$HERE/natrium.dtb" \
    --ramdisk "$HERE/empty.ramdisk" \
    --ramdisk-compress none \
    --cmdline "" \
    --page-size 4096 \
    --kernel-addr 0x80008000 \
    --ramdisk-addr 0x81000000 \
    --tags-addr 0x80000100 \
    --out "$HERE/qcomloader-boot.img"

echo "qcomloader-boot.img is ready for: fastboot boot $HERE/qcomloader-boot.img"
