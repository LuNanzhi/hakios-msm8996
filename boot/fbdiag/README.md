# fbdiag — the msm8996 first-boot probe

The first thing a port runs ([boot-path.md](../../notes/boot-path.md), phase 1): does code aboot boots run,
and is the framebuffer it left writable? A bare-metal arm64 program, started by aboot as a Linux Image
(MMU and caches off, `x0` = aboot's device tree), which paints the panel and idles. Nothing is read from
or written to the phone's storage.

## The picture is the report

| What you see | Meaning |
| --- | --- |
| The whole panel green | the code ran, and `MIPI_FB_ADDR` (0x83400000) is writable |
| Red, green, blue, white, black bars | each 32-bpp write works |
| A row of dark blocks at the top | the boot row: EL, MPIDR, CNTFRQ, one hex digit per strip |
| The whole panel red | an exception: the fault handler took over (the boot row's first strip shows the vector) |

If the bars show but the colours are swapped or the panel is dark, the pixel order or an alpha/byte-order
mismatch is the cause: change `FB_BPP_ORDER` in `fbdiag.c` and rebuild. Text and UART output are the next
phase; this one proves the hand-over and the display.

## Build

```sh
boot/fbdiag/build.sh        # needs clang and lld (aarch64); writes boot/fbdiag/fbdiag.bin
```

`fbdiag.bin` is a raw Linux arm64 Image, linked for aboot's load address 0x80080000 (the arm64 Image base
0x80000000 plus the standard text_offset 0x80000: this bootloader ignores the boot image's own addresses,
`ABOOT_IGNORE_BOOT_HEADER_ADDRS`). The check in `.github/workflows/fbdiag.yml` builds it on every push.

## Run it

`fbdiag.bin` needs to be packed as a boot image for `fastboot boot`. This project's sibling
`xiaomi-natrium-arch` already has a byte-accurate `mk_bootimg.py`; its boot-image parameters for this phone
(page 4096, kernel 0x80008000, ramdisk 0x81000000, tags 0x80000100, `append_dtb=true`) are the ones to use,
with `fbdiag.bin` as the kernel and an empty ramdisk. **This has not been run on the phone yet** — the first
run is to be done with the phone present, and a power cycle (or `fastboot reboot`) brings Android back.
