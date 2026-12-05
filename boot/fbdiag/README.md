# fbdiag — natrium display register probe

On natrium, the preceding splash test wrote four black and white bands at `0x83401000` and read them
back successfully while the screen remained black. This probe records the display hardware state
directly after aboot has handed over.

The probe arms the APPS watchdog and reads the GCC upstream clock, MMCC power domains and branches,
then the DSI0 controller. An unavailable upstream clock or power domain stops reads farther down the
chain. Each register address is recorded in ramoops before the read, and an exception logs ESR and FAR.
The only hardware register writes are to the APPS watchdog, which returns the phone to Android.

## Build

```sh
boot/fbdiag/build.sh        # needs clang and lld (aarch64); writes boot/fbdiag/fbdiag.bin
```

`fbdiag.bin` is a raw Linux arm64 Image, linked for aboot's load address 0x80080000 (the arm64 Image base
0x80000000 plus the standard text_offset 0x80000: this bootloader ignores the boot image's own addresses,
`ABOOT_IGNORE_BOOT_HEADER_ADDRS`). The check in `.github/workflows/fbdiag.yml` builds it on every push.

## Run it

`boot/fbdiag/make-boot.sh` packs the probe, and the `fbdiag` GitHub workflow uploads the boot image.
Run `fastboot boot fbdiag-boot.img` and read
`/sys/fs/pstore/console-ramoops-0` after Android has restarted.
