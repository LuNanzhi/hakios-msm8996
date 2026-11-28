#!/bin/bash
# Build boot/fbdiag/fbdiag-boot.img: the fbdiag probe packed as the phone's boot image, for
# `fastboot boot`. Reuses xiaomi-natrium-arch's mk_bootimg.py (byte-accurate for this phone) and
# its exact parameters: page 4096, kernel 0x80008000, ramdisk 0x81000000, tags 0x80000100, the
# natrium DTB appended after the gzipped Image (the "Image.gz-dtb" form this bootloader takes).
set -e
HERE="$(cd "$(dirname "$0")" && pwd)"

"$HERE/build.sh"                        # fbdiag.bin (the raw arm64 Image)
gzip -9 -c "$HERE/fbdiag.bin" > "$HERE/fbdiag.gz"
: > "$HERE/empty.ramdisk"

python3 "$HERE/../mk_bootimg.py" \
    --kernel "$HERE/fbdiag.gz" \
    --dtb "$HERE/natrium.dtb" \
    --ramdisk "$HERE/empty.ramdisk" \
    --ramdisk-compress none \
    --cmdline "" \
    --page-size 4096 \
    --kernel-addr 0x80008000 \
    --ramdisk-addr 0x81000000 \
    --tags-addr 0x80000100 \
    --out "$HERE/fbdiag-boot.img"

echo "fbdiag-boot.img is ready for: fastboot boot $HERE/fbdiag-boot.img"
