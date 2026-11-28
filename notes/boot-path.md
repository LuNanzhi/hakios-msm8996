# The boot path for the MSM8996

The kernel's loader ([arch/arm64/boot](https://github.com/oosexgang/hakios-xnu-kernel/tree/common/arch/arm64/boot)
of the kernel's repository) runs under a UEFI. The phones the project runs on boot it with `fastboot boot` of a
`boot.img` that packs their UEFI build plus the loader-and-kernel payload. For this SoC there is no UEFI yet;
these are the options, best first.

## 1. Port Mu-Silicium to the msm8996

What the project's phones use: [Mu-Silicium](https://github.com/Project-Silicium/Mu-Silicium) (Project Mu/EDK2).
Its [Status.md](https://github.com/Project-Silicium/Mu-Silicium/blob/main/Status.md) covers only modern
Snapdragons (SD8 Elite, 8 Gen 1, 888, 7s Gen 2 ...); the msm8996 is not there, so a port means its platform package:
the memory map, the UEFI drivers (storage, display/GOP, the keys, the charger protocols), and the boot shim
described in the kernel's `Documentation/porting.md` step 2. The abandoned
[EFIDroid](https://github.com/EFIDroid/projectmanagement) (LK-based UEFI) is the closest reference for this SoC,
but it was discontinued and its 64-bit support never left the ground. Largest amount of work; gives the exact
environment the loader was written for.

## 2. lk2nd as the second stage

[lk2nd](https://github.com/msm8916-mainline/lk2nd) supports the msm8996 target and has a device tree for this
phone (`msm8996-xiaomi-mi5s-plus.dts`, board-id 47/0). It runs from `fastboot boot` (or from the boot partition),
presents its own fastboot with DT and cmdline controls, and can chain-load. It does not give the loader a UEFI;
either the loader gains a bare-metal start (work), or lk2nd loads a small UEFI core, or the payload runs from a
minimal EFI shim. Least new code, but furthest from the loader's assumptions.

## 3. The MT6768 way: the phone's own loader, chained

The project's other no-UEFI port ([xnu-kernel-mtk-helio](https://github.com/oosexgang/xnu-kernel-mtk-helio),
Helio G85) keeps the stock boot chain (`boot ROM → preloader → the stock LK`) and puts its own loader where the
Android kernel would be, in `boot_a`; the LK's framebuffer is the display, the chain returns to Android on a
reboot, and `boot_b` is never written. On this phone that plays on top of the stock aboot and its
`fastboot boot` (which this unit is known to take: it boots mainline Linux that way), with no UEFI anywhere.
This is the fallback when the two above are not taken.

## What each needs

| Path | New code | Display | Storage | Return to Android |
| --- | --- | --- | --- | --- |
| Mu-Silicium port | a platform package + UEFI drivers | the firmware's own panel driver (TD4722 command mode) | UFS 2.0 driver in UEFI | `fastboot boot` from RAM |
| lk2nd | a UEFI core or a bare-metal loader | LK's own (needs the panel driver) | lk2nd's UFS | reboot |
| MT6768 way | the loader on bare metal, much of `efi.h` replaced | the stock LK's framebuffer | the stock LK's UFS | reboot |

## Boot data for whichever path, from the mainline tree

- RAM: from `0x80000000` (4 or 6 GB on this phone; the bootloader fills the size).
- The panel: Sharp TD4722, command-mode DSI, 1080x1920, reset on TLMM GPIO 8, TE on GPIO 10, backlight on the
  PMI8996's WLED (`qcom,enabled-strings = <0 1>`); JDI r63452 on some units.
- PSCI 1.0, method `smc`; the four Kryo cores' MPIDRs are `0x000`, `0x001`, `0x100`, `0x101` (two clusters of
  two), which is why `soc.dtsi` gives `core-mpidrs` (the loader enumerates from that list).
- The GIC is a GICv3 (dist 0x9bc0000, redist 0x9c00000, stride 0x40000): the kernel's GICv3 driver is used as is.
