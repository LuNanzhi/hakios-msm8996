# Boot test — 2026-11-28 (the phone, LineageOS 22.2)

The bare-metal `fbdiag` probe was run on the phone with `fastboot boot`, three builds. This is the first
on-phone run of the port's own code, and it proves the boot chain.

## Result

| Build | What it did | Seen |
| --- | --- | --- |
| write the panel + arm the watchdog | fill 0x83400000, then arm the watchdog | nothing; no reset (the panel write hangs) |
| write the panel, then arm the watchdog | same, watchdog after the write | nothing; no reset (the panel write hangs before the watchdog) |
| **arm the watchdog only** | nothing but the APPS watchdog | **the phone reset itself after ~2 s and booted LineageOS** |

## What this proves

- **The boot chain works.** `aboot` (through `scm_elexec_call`) loads and executes our bare-metal arm64
  code, linked for 0x80080000 (the ABOOT_FORCE_KERNEL64_ADDR), from a `fastboot boot` image packed as
  gzip Image + appended natrium DTB (page 4096). The `core-mpidrs`/platform work and the fbdiag image
  build are all consistent with the loader's actual behaviour.
- **The APPS watchdog can be driven** (0x9830000) — a reset a few seconds after `fastboot boot` is the
  "the code ran" signal, and it fired.
- **Writing the framebuffer 0x83400000 hangs the CPU.** The first two builds died there, before the
  watchdog. `aboot` calls `target_display_shutdown()` before entering the kernel, and the write to
  0x83400000 with the MMU off does not complete. The panel cannot be used as the report channel without
  driving the display controller first.

## The ramoops log channel — proven, 2026-11-28

With no UART and no panel, the report channel is Android's **ramoops console**. This phone's LineageOS
ramoops (from `/sys/module/ramoops/parameters/`): mem_address 0x92900000, mem_size 0x100000,
record_size 0x8000, console_size 0x80000, pmsg_size 0x40000, ftrace_size 0x20000. Linux's ramoops lays
the zones out records-first: the **console zone is at 0x92920000**, size 0x80000, in
`persistent_ram_buffer` layout (sig "DBGC", start, size, then the data ring).

fbdiag writes the log there (plog_*, the mtk-helio format), arms the APPS watchdog, and the reset
brings LineageOS back. The log read out:

```
HAKIOS fbdiag: natrium, the code runs
dtb=0082800000
el=1 mpidr=80000000 cntfrq=0124f800
arming the watchdog; read /sys/fs/pstore/console-ramoops-0 after the reboot
```

What that proves, beyond the earlier watchdog test:

- **The log channel works end to end**: code runs, writes ramoops, the watchdog reset preserves DRAM,
  and LineageOS's pstore reads it out. This is now the debug channel for everything that follows.
- **The boot facts**: `dtb` is passed at **0x82800000** (the loader must keep that), the kernel enters
  in **EL1**, on **CPU0** (MPIDR_EL1 0x80000000), with CNTFRQ **0x124f800** (19.2 MHz).

## Next

- Build the real loader (the mtkloader port): keep x0 = dtb @ 0x82800000, build the Apple device tree
  and boot_args, load the XNU payload, hand off. Every step can now be logged through ramoops.
- The panel, the A530 GPU, the RMI4 touch and the WCD9335/Slimbus audio are later drivers; none is
  needed for the loader and the first XNU boot.
