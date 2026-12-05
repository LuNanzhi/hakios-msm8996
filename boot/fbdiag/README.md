# fbdiag — natrium continuous-splash probe

The probe boots directly from aboot with the MMU and caches off. It arms the APPS watchdog, then writes
four alternating white and black bands to the first 6,220,800 bytes of the splash buffer at `0x83401000`.
The watchdog returns the phone to Android. The DFPS parameter page at `0x83400000` belongs to a separate
reserved-memory node. The original board test used that address ([boot test](../../notes/boot-test.md)).

A visible pattern demonstrates scanout during `fastboot boot`. Successful memory readback with no
visible pattern establishes only that the buffer is accessible. The probe leaves MDSS and DSI registers
alone. Its ramoops log records the initial word, each band, readback, and any exception syndrome.

## Build

```sh
boot/fbdiag/build.sh        # needs clang and lld (aarch64); writes boot/fbdiag/fbdiag.bin
```

`fbdiag.bin` is a raw Linux arm64 Image, linked for aboot's load address 0x80080000 (the arm64 Image base
0x80000000 plus the standard text_offset 0x80000: this bootloader ignores the boot image's own addresses,
`ABOOT_IGNORE_BOOT_HEADER_ADDRS`). The check in `.github/workflows/fbdiag.yml` builds it on every push.

## Run it

`boot/fbdiag/make-boot.sh` packs the probe, and the `fbdiag` GitHub workflow uploads the boot image.
Run `fastboot boot fbdiag-boot.img`, watch for the pattern, and read
`/sys/fs/pstore/console-ramoops-0` after Android has restarted.
