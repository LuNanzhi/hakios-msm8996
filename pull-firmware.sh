#!/bin/bash
# Extract this phone's vendor firmware into the device repository's ignored local directory.
# The names are the mainline tree's firmware-name for this phone (msm8996pro-xiaomi-natrium.dts,
# the natrium-sharp variant): the GPU's zap shader and the remote processors' images. Nothing here
# is committed; the .gitignore keeps firmware/ out.
set -euo pipefail
HERE=$(cd "$(dirname "$0")" && pwd)
FW="$HERE/firmware/natrium"
mkdir -p "$FW"

pull() {
	local name=$1; shift
	for source in "$@"; do
		if adb pull "$source" "$FW/" >/dev/null 2>&1; then
			echo "pull-firmware.sh: $name: $source"
			return 0
		fi
	done
	echo "pull-firmware.sh: $name: not found (tried: $*)"
	return 0
}

adb get-state >/dev/null
pull a530_zap.mbn /vendor/firmware_mnt/image/a530_zap.mbn /vendor/firmware/a530_zap.mbn /system/etc/firmware/a530_zap.mbn
pull adsp.mbn     /vendor/firmware_mnt/image/adsp.mbn     /vendor/firmware/adsp.mbn     /system/etc/firmware/adsp.mbn
pull mba.mbn      /vendor/firmware_mnt/image/mba.mbn      /vendor/firmware/mba.mbn      /system/etc/firmware/mba.mbn
pull modem.mbn    /vendor/firmware_mnt/image/modem.mbn    /vendor/firmware/modem.mbn    /system/etc/firmware/modem.mbn
pull slpi.mbn     /vendor/firmware_mnt/image/slpi.mbn     /vendor/firmware/slpi.mbn     /system/etc/firmware/slpi.mbn
pull venus.mbn    /vendor/firmware_mnt/image/venus.mbn    /vendor/firmware/venus.mbn    /system/etc/firmware/venus.mbn
echo "pull-firmware.sh: done; firmware is local under firmware/natrium/ and excluded from Git"
