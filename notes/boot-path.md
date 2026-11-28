# The boot path for the MSM8996

The kernel's QCOM loader runs under a UEFI (Mu-Silicium), which does not support this SoC. The project's other
port — [xnu-kernel-mtk-helio](https://github.com/oosexgang/xnu-kernel-mtk-helio), Helio G85 — runs the same XNU
through **its own bare-metal loader** (`mtkloader`) chained by the phone's stock LK, no UEFI anywhere, and reaches
the home screen. The msm8996's stock bootloader (`aboot`) **is an LK**, so that path transfers to this phone, and
its `fastboot boot` (which this unit is known to take — it boots mainline Linux that way) makes it safer still:
the loader runs from RAM and nothing is written to the storage.

## Decision

**Port `mtkloader` to the QCOM msm8996, and start it with `fastboot boot`.** No UEFI, no Mu-Silicium port, no
write to the phone's storage (a reboot gives Android back). The two references are the QCOM side's UEFI loader
(`arch/arm64/boot/` of [hakios-xnu-kernel](https://github.com/oosexgang/hakios-xnu-kernel)) and the MTK side's
`mtkloader` (`loader/` of [xnu-kernel-mtk-helio](https://github.com/oosexgang/xnu-kernel-mtk-helio)); the kernel
underneath is the same in both.

```
boot ROM -> SBL/XBL -> aboot (the phone's own, untouched)
   `fastboot boot` (or a flashed boot image): aboot loads its "kernel" as a Linux arm64 Image, MMU off, x0 = DT
      the "kernel" is:  qcomloader | padding | the XNU payload ("XNUP": kernel + small root)
         qcomloader (ported mtkloader): framebuffer from aboot, builds the Apple DT and boot_args,
            names the board /chosen/darwin-board, hands off to XNU; a watcher resets if the kernel never returns
               XNU -> launchd -> backboardd -> SpringBoard
            ... the run ends -> back into the loader -> the log into ramoops -> warm reset -> Android
```

## What the port is, file by file

`mtkloader`'s platform-independent core (the hand-over, the payload, the Apple device tree and boot_args, the
ramoops log, the watcher) comes over as is. What is MediaTek-specific gets a QCOM msm8996 version:

| mtk-helio file | On this phone | Size of the change |
| --- | --- | --- |
| `start.S`, `link.ld` | the arm64 Image header aboot looks for; the entry and the secondary core's entry | small: the header is the Linux arm64 Image format aboot already loads (kernel 0x80008000, the DT in x0) |
| `mtkloader.c` | the choice, the payload, the DT, the log, the watcher | small: strip the MTK board probes, keep the core |
| `mtkdbg.h` | output with the MMU off | medium: text on aboot's framebuffer instead of LK's (the panel is a Sharp TD4722 1080x1920; see notes/panel.md) |
| `msdc.h` | the storage as LK left it (eMMC, PIO) | **large: becomes a UFS read** — the msm8996's UFS 2.0 host at 0x624000 (`jedec,ufs-2.0`), enough to read the XNU payload and, later, the root partition |
| `mtkspi.h`, `tcm.h` | the touch controller's bus and firmware | later: this phone's touch is a Synaptics RMI4 on I2C (blsp2_i2c6), not SPI — a new driver, not a port |
| `mtkpwrap.h`, `mtkmali.h`, `mtkcam.h`, `mtkconnsys.h` | probes that report and go back | drop for the first boot (the PMIC keys, the A530, the camera and Wi-Fi have no drivers yet anyway) |
| `chainboot.py` | the boot image | small: QCOM's boot.img format (page 4096, kernel 0x80008000, ramdisk 0x81000000, tags 0x80000100, append_dtb) instead of MTK's — this project already packs these in `xiaomi-natrium-arch` |
| `identity.h`, `mkidentity.py` | the device-tree identity user space sees | unchanged (the IPSW's identity, as the QCOM side makes it) |

The kernel needs nothing new for the boot itself: its GICv3, PSCI, board table and return-to-loader path are the
QCOM side's, already compiled for this package (`soc.dtsi`). A driver for the A530, the RMI4 touch and the
WCD9335/Slimbus audio are later work, not part of the boot path.

## Phases

1. **`fbdiag` on the phone.** The mtk-helio first step, ported: does our code run, and can it say so — text on
   aboot's framebuffer, the log in ramoops. Started with `fastboot boot`. This is the point where the port proves
   the hand-over, the framebuffer and the log channel, with nothing else.
2. **The loader, Android by default.** The qcomloader packed in front of nothing but the XNU payload (no Android
   image chained yet — `fastboot boot` gives the phone back on a reboot, so there is nothing to chain). The
   payload is read from RAM (packed into the boot image) before UFS reading is needed.
3. **UFS read, and the root.** Read the payload and then the small root from a partition, as the QCOM side does;
   this is where the UFS-read work of `msdc.h` → UFS lands.
4. **The XNU boot.** Build the Apple device tree, hand off, bring the log back through ramoops, and iterate on
   the kernel's first-boot log lines (`board: natrium ...`).

The trigger mtk-helio uses (a request written to ramoops' pmsg zone from Android) is optional here: `fastboot
boot` already starts the loader only when asked, so the loader can start XNU directly. It is kept only if the
chain-into-Android mode is wanted later.

## What each path would have cost

| Path | New code | Display | Storage | Writes to the phone | Verdict |
| --- | --- | --- | --- | --- | --- |
| Mu-Silicium port | a platform package + full UEFI drivers | the firmware's own panel driver | UFS 2.0 driver in UEFI | none (`fastboot boot`) | largest; closest to the loader's assumptions, but no reference for this SoC |
| **mtkloader port** | `msdc.h`→UFS, `mtkdbg.h`→aboot framebuffer, the rest unchanged | aboot's framebuffer (TD4722) | UFS 2.0 read | none (`fastboot boot`) | **chosen**: a verified architecture, a SoC whose aboot is an LK, and a safe RAM-only start |
| lk2nd second stage | a UEFI core or a bare-metal loader | lk2nd's own | lk2nd's UFS | none | useful later for DT/cmdline control; not needed to start |

## Boot data, from the mainline tree

- RAM from 0x80000000 (4 or 6 GB); the bootloader fills the size.
- The panel: Sharp TD4722 command-mode DSI, 1080x1920, reset TLMM GPIO 8, TE GPIO 10, backlight on the PMI8996's
  WLED (notes/panel.md).
- PSCI 1.0, method `smc`; the four Kryo cores' MPIDRs are 0x000, 0x001, 0x100, 0x101 — `soc.dtsi` carries
  `core-mpidrs` for that.
- The GIC is a GICv3 (dist 0x9bc0000, redist 0x9c00000, stride 0x40000): the kernel's GICv3 driver is used as is.
- UFS 2.0 host at 0x624000, `jedec,ufs-2.0`; the debug UART is BLSP2 UART2 (0x75b0000, TLMM GPIO 4/5).
- Android's ramoops zones on this phone's mainline tree: `ramoops@92900000` (the log's way back).

## What you need on the phone

- An unlocked bootloader, and `fastboot boot` working (both already used for this unit's Arch Linux work).
- A copy of the stock boot image to roll back to (the port never writes `boot`, so this is only insurance).
- Root under Android only if the chain-into-Android trigger is wanted later; the RAM-only start does not need it.
