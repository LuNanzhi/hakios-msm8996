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

## What the phone proved (checkpoint by checkpoint)

qcomloader patches XNU's `XNULDRST` slot with a checkpoint number and the return stub's
address; when the kernel reaches that checkpoint it returns to the stub, which writes
`--- XNU returned: reason=2 ---` into the ramoops (and `len=` of the kernel log).

| Checkpoint | Reached | What it proves |
| --- | --- | --- |
| 1 | yes | `start_first_cpu` entered (the `_start` trampoline ran) |
| 7 | yes | `common_start`, just before the MMU comes on |
| 8 | yes | MMU on, SCTLR read-back matched |
| 11 | yes | `common_start` done, about to `ret` into `arm_init` |
| 30 | yes | **`arm_init` entered (C code)** — log buffer ready, no kprintf yet |
| 50 | pending | past the first kprintf — the boot log itself |

Four bugs were found and fixed on the way (each hid the next):

1. **SCTLR read-back spin** — XNU compares SCTLR_EL1 with `SCTLR_EL1_DEFAULT` and spins
   (`bne .`) on a mismatch; MSM8996 ignores some Apple-private bits, so it spun right
   after the MMU came on (checkpoint 7 passed, 8 never). The patch turns that `bne` into
   a `nop`.
2. **Bootstrap mappings are XN** — `ARM_TTE_BOOT_BLOCK_UPPER` marks every bootstrap block
   execute-never. Apple's MMU lets the kernel run anyway; MSM8996 honours XN, so `ret`
   into the KVA `arm_init` address faulted (checkpoint 11 passed, 30 never). The `orr`
   that sets it is gone.
3. **The C return path kept the MMU on** — the assembly `LOADER_CHECKPOINT` macro clears
   SCTLR.M before branching to the stub; the C `loader_jump()` does not. The stub then
   wrote the ramoops (0x92920000, below XNU's 0x93000000+ mapping) with the MMU on and
   faulted. The stub now clears M/C/I itself.
4. **boot-arg parsing before `const_boot_args` exists** — `loader_jump()` calls
   `PE_parse_boot_argn("bootcpu")`, which reads `const_boot_args`; `arm_init` fills that
   only after its first checkpoints (30..32), so the parser read a null pointer. Guarded.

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

## The data checked against the UEFI loader (what qcomloader now matches)

- `/chosen/random-seed`: 256 bytes (4*SHA512), what Darwin 26's prng reads; `/chosen/embedded-panic-log-size`: 0x80000;
- `/chosen` NVRAM properties: IOKit reported `IONVRAMCHRPHandler creation failed` after it could not find `nvram-bank-size`. With an 8 KiB CHRP bank and an empty `common` partition, the natrium runs through NVRAM initialization.
- The kernel-only image then reached `Failed to mount root device` in BSD initialization. The workflow now packs the kernel repository's minimal APFS root, and stage D publishes the image as `RAMDisk` under `/chosen/memory-map` and selects `rd=md0`. The 90-second return timer is for collecting the next boot log. The minimal root has a test PID 1 and a console shell.
- On natrium, the [ramdisk build](https://github.com/LuNanzhi/hakios-msm8996/actions/runs/47527268103) mounted APFS volume `Root` from `md0`, finished `bsd_init`, ran the test `/sbin/launchd` as PID 1, and printed a shell prompt. The boot log ended with `loader_return_after expired`; the phone returned to Android as scheduled. The loader reported no usable boot framebuffer.
- The [display probe](https://github.com/LuNanzhi/hakios-msm8996/actions/runs/47532095144) showed bands on natrium by writing the 24-bit splash at `0x83401000` and triggering MDP CTL0. The console build gives XNU a separate, 16 KiB-aligned 32-bit buffer at `0x84000000`. An opt-in XNU thread packs its pixels into the firmware's RGB888 buffer and starts the observed command-mode route. The initial refresh runs after BSD driver startup.
- `/pram` — the panic log region: reg = { 0xFF000000, 0x80000 } (the last 1 MiB of the window);
- `boot_args.memSize` = win_size − 0x100000, so the panic region stays out of XNU's memory;
- the GIC addresses: XNU computes `soc_base + reg` with `soc_base = arm-io/ranges[1]`, so
  0x400000 + 0x97c0000 = 0x9bc0000 (distributor) and 0x400000 + 0x9800000 = 0x9c00000 (redistributors);
- The default boot uses `cpus=1`. The SMP build requests up to four processors using the natrium affinities `0x0`, `0x1`, `0x100`, and `0x101`. The loader logs PSCI affinity status, excludes cores already on or starting, and gives the kernel one `/cpus` node per eligible core. The XNU PSCI driver starts the secondaries.
- The first SMP run found all three secondaries off, passed `cpus=4`, and supplied no kernel return log. The APSS watchdog had been left armed by the loader even though XNU's pet callback services the hypervisor watchdog. The loader now restores the APSS enable state after the firmware queries return.
- The [watchdog-fixed SMP build](https://github.com/LuNanzhi/hakios-msm8996/actions/runs/47624645604) reported `GenericARMPE: 4 of 4 processors are running` on natrium. BSD mounted `md0`, the test `/sbin/launchd` ran as PID 1 and reported four processors, and the display driver submitted its first frame. The loader received the log after the 90-second return timer expired.

## Building and running

```sh
boot/qcomloader/build.sh                  # qcomloader.bin
boot/qcomloader/make-boot.sh              # the boot image (no payload: stages A+B2)
boot/qcomloader/make-boot-payload.sh P    # the boot image with the XNU payload P
```

`make-boot-payload.sh` composes qcomloader.bin at 0x80080000, pads to 0x40000, then the XNUP payload;
the qcomloader-payload workflow builds the XNU kernel (msm8996-support branch), packs the payload and the
boot image.
