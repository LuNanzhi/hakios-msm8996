# qcomloader — the bare-metal loader, stage by stage

The port's boot path runs the QCOM side's UEFI loader on bare metal (see [boot-path.md](boot-path.md)).
This is what of it is built, and what it proves on the phone.

## What is built

| Stage | What | Proves |
| --- | --- | --- |
| **A** | read aboot's FDT at 0x82800000; build XNU's `struct boot_args` (revision 2, version 2, deviceTreeP/Length, cmdline) | the hand-over and the log channel |
| **B1** | the Apple device tree writer (from the UEFI loader's `devicetree.c`) and a minimal tree: the root's identity-shaped properties and `/chosen/darwin-board` | the tree format and writer |
| **B2** | platform nodes: `cpus` (the boot core, MPIDR timebase/frequency) and `arm-io` with the **GICv3** (dist 0x9bc0000, redist 0x9c00000, stride 0x40000, relative to the 0x400000 io window) | the kernel's hardware description |
| **C probe** | read the XNUP payload at 0x80080000+0x40000 (header + entries), find the kernel, walk its Mach-O load commands (segments → vm_lo/vm_hi, LC_UNIXTHREAD → entry_va) | the payload format and XNU's image layout |
| **D** | load the segments at `vmaddr + slide` (slide = phys_base − KERNEL_VIRT_BASE), put the tree and the boot_args, patch XNU's `XNULDRST` slot (return stub, checkpoint, slide), jump `entry_va + slide` with x0 = the boot_args | jumps; XNU returns at the checkpoint (50, past the first kprintf) or on a panic, and the log lands in the ramoops console |

## Boot facts, measured on the phone (ramoops log)

- aboot hands over in **EL1**, on **CPU0** (MPIDR_EL1 0x80000000), `x0` = device tree at **0x82800000**;
- CNTFRQ = **0x124f800** (19.2 MHz);
- the log channel is the **ramoops console at 0x92920000** (console_size 0x80000, `DBGC` layout); the
  watchdog reset keeps DRAM, and LineageOS's pstore reads it out of `/sys/fs/pstore/console-ramoops-0`.

## Constants the loader needs (from the UEFI loader)

- `KERNEL_VIRT_BASE = 0xFFFFFFF004000000` — boot_args.virtBase;
- `slide = phys_base − KERNEL_VIRT_BASE`, so `pa = va + slide`;
- the kernel's segments are copied with `memset(vmaddr+slide, 0, vmsize)` then
  `memcpy(vmaddr+slide, kernel+fileoff, filesize)`;
- the tree sits at `rd_pa+rd_size`, boot_args after it (`+0x10000`), `topOfKernelData` after those.

## Building and running

```sh
boot/qcomloader/build.sh                  # qcomloader.bin
boot/qcomloader/make-boot.sh              # the boot image (no payload: stages A+B2)
boot/qcomloader/make-boot-payload.sh P    # the boot image with the XNU payload P
```

`make-boot-payload.sh` composes qcomloader.bin at 0x80080000, pads to 0x40000, then the XNUP payload;
the qcomloader-payload workflow builds the XNU kernel (msm8996-support branch), packs the payload and the
boot image.
