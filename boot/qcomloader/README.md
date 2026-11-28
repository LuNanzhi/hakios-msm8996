# qcomloader — the bare-metal loader for the msm8996

What the port's boot path needs: the QCOM side's UEFI loader (`arch/arm64/boot/` of
[hakios-xnu-kernel](https://github.com/oosexgang/hakios-xnu-kernel)) ported to bare metal, started by aboot
through `fastboot boot`. This is the probe, in stages.

## Stage A (this one)

The bare-metal program reads aboot's device tree and builds XNU's `boot_args`, and reports both through the
ramoops console — no UART, no panel. It proves:

- the FDT aboot hands over at **0x82800000** is readable (magic `d00dfeed`, total size);
- a `struct boot_args` (revision 2, version 2, `deviceTreeP`/`deviceTreeLength`/`cmdline`) can be built in
  place, at the physical address the next stage will point XNU at;
- the ramoops log channel (0x92920000) reads back out of LineageOS's pstore.

## The chain it is part of

```
aboot (fastboot boot) -> this program, EL1, x0 = FDT @ 0x82800000
   -> read the FDT, build the Apple device tree and boot_args (stage B)
   -> load the XNU payload (stage C)
   -> hand off to XNU; the log comes back through ramoops
```

## Build and run

```sh
boot/qcomloader/build.sh            # qcomloader.bin (needs clang and lld)
boot/qcomloader/make-boot.sh        # qcomloader-boot.img (page 4096, kernel 0x80008000, natrium DTB)
fastboot boot boot/qcomloader/qcomloader-boot.img
```

After the watchdog reset brings LineageOS back:

```sh
cat /sys/fs/pstore/console-ramoops-0
```

The check in `.github/workflows/qcomloader.yml` builds and packs it on every push.
