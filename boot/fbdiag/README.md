# fbdiag — natrium command-mode refresh probe

On natrium, the splash test wrote and read back four bands at `0x83401000` while the screen remained
black. A register snapshot showed the MDSS power domain and clock branches on, DSI0 in command mode,
and its lanes in stop state when idle.

This probe arms the APPS watchdog, checks the clock gates, and looks for a single MDP5 command-mode
controller feeding DSI0. With a single active pipe sourcing a 1080×1920 packed image from the verified
splash address, it draws four bands and signals that controller's `START` register once. The log
records the route, source geometry and the DSI status before and after the refresh attempt.

The phone reported `CTL OP=0x00021f20` for DSI0. The route check matches the documented mode and
interface fields and accepts the additional firmware-set bits seen in that value.

On the phone, VIG0 sourced the splash at `0x83401000` with a 3240-byte stride. The MDP start
signal produced a new DSI0 command-frame completion. After that completion, the probe rearms
the watchdog for an approximately 30-second window to observe the panel.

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
