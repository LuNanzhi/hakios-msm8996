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

## Next

- The report channel becomes the **UART**: BLSP2 UART2 at 0x75B0000, TLMM GPIO 4/5 (TX/RX), which needs
  the GCC clocks (BLSP2 AHB 0x325004, UART2 apps 0x329004) and a UART-DM init (registers in
  `platform/msm_shared/uart_dm.c` of lk2nd). A USB-TTL on the phone's GPIO 4/5 reads the log.
- Or drive the MDSS/DSI before writing the framebuffer (the larger path).
