#!/bin/bash
# Build boot/qcomloader/qcomloader-boot.img with the XNU payload packed in: qcomloader.bin at
# 0x80080000, padding to PAYLOAD_OFFSET (0x40000), then the payload ("XNUP"). aboot unpacks the
# whole gzip at 0x80080000, so qcomloader reads the payload at 0x80080000 + 0x40000.
#
# usage: make-boot-payload.sh PAYLOAD_FILE
set -e
HERE="$(cd "$(dirname "$0")" && pwd)"
PAYLOAD="$1"
[ -n "$PAYLOAD" ] && [ -f "$PAYLOAD" ] || { echo "usage: $0 PAYLOAD_FILE (from mkpayload.py)" >&2; exit 1; }

# build qcomloader.bin only when it is not there: the caller (the workflow) builds it with
# EXTRA_CFLAGS=-DQCOMLOADER_BOOT_XNU=1 when it wants stage D, and that build must not be replaced
[ -f "$HERE/qcomloader.bin" ] || "$HERE/build.sh"

# compose: qcomloader.bin, padded to PAYLOAD_OFFSET, then the payload
python3 - "$HERE/qcomloader.bin" "$PAYLOAD" "$HERE/composed.bin" <<'EOF'
import sys
qcom, payload, out = sys.argv[1], sys.argv[2], sys.argv[3]
data = open(qcom, 'rb').read()
target = 0x40000
if len(data) > target:
    raise SystemExit(f'qcomloader.bin is {len(data)} bytes, past the 0x{target:x} payload offset')
data += b'\0' * (target - len(data))
data += open(payload, 'rb').read()
open(out, 'wb').write(data)
print(f'composed: {len(data)} bytes (loader {target} + payload {len(data) - target})')
EOF

gzip -9 -c "$HERE/composed.bin" > "$HERE/composed.gz"
: > "$HERE/empty.ramdisk"

python3 "$HERE/../mk_bootimg.py" \
    --kernel "$HERE/composed.gz" \
    --dtb "$HERE/natrium.dtb" \
    --ramdisk "$HERE/empty.ramdisk" \
    --ramdisk-compress none \
    --cmdline "" \
    --page-size 4096 \
    --kernel-addr 0x80008000 \
    --ramdisk-addr 0x81000000 \
    --tags-addr 0x80000100 \
    --out "$HERE/qcomloader-boot.img"

echo "qcomloader-boot.img ready (with the XNU payload): $HERE/qcomloader-boot.img"
