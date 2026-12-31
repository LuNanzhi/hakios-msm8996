# Xiaomi Mi 5s Plus (`natrium`)

> 中文版：[README.zh-CN.md](README.zh-CN.md)

| | |
| --- | --- |
| Device | Xiaomi Mi 5s Plus, codename `natrium` |
| SoC | Qualcomm Snapdragon 821 (MSM8996Pro); `soc.dtsi` |
| State | **Experimental.** SpringBoard reached lock-screen initialization on the phone. A visible iOS lock screen, a usable home screen and built-in app launches remain unverified. |

## iOS 16.5 runtime (2026-12-31)

Use the [runtime branch](https://github.com/LuNanzhi/hakios-msm8996/tree/natrium/xnu-ufs-runtime) for the loader, probes and [host tools](https://github.com/LuNanzhi/hakios-msm8996/tree/natrium/xnu-ufs-runtime/tools/runtime).
`main` retains the earlier board bring-up. See the [hardware test notes](notes/runtime.md) for build IDs, observations and remaining issues.

**Latest device test `5296814397201`** ([CI build 52968143972](https://github.com/LuNanzhi/hakios-msm8996/actions/runs/52968143972)): BackBoard loaded the AttentionAwareness filter. SpringBoard reported `displayState: on` and `digitizerEnabled: YES`. Both framebuffer swaps contained only zero surface IDs. No iOS frame was confirmed on the panel.

**Open issues:** SpringBoard aborted twice when it could not find the CoreEmoji bundle. The PNG probe passed. Encoding a generated bitmap produced no data with either the default encoder or a software HEVC encoder registered in a separate probe. The renderer dropped four image requests. Android was restored and the temporary file removed.

**Display:** A direct framebuffer test showed a ring, check mark and colour bars on the panel.
Two processes independently verified 8,192 shared pixels each. These tests exercise different
paths from the SpringBoard compositor. Touch control of the iOS interface remains unverified.

**Storage:** The test uses an unlocked bootloader and temporary `fastboot boot`.
Android writes a temporary 2,726,297,600-byte file to `/data`. The host verifies every byte
against raw UFS reads and checks that the extent map stayed unchanged. The file must be
removed after log capture. Keep a verified Android recovery image and a backup before testing.
CI artifacts alone cannot boot this userland. Apple binaries and device images are excluded.

## State

| What | Feature / boot argument | State |
| --- | --- | --- |
| The package, checked as the kernel's build reads it | — | ✅ in CI (`tools/boards.py check`) |
| Boot path on the phone | qcomloader | Runtime branch: NVRAM, APFS, launchd, BackBoard, RunningBoard and SpringBoard reached |
| Kernel log out of a boot | — | ✅ via the ramoops console (`/sys/fs/pstore/console-ramoops-0` after `fastboot boot`) |
| Storage, read | UFS | Verified read-only access to the staged cryptex on the test phone |
| Buttons | `buttons-pmic` / `buttons=1` | data present (PMIC arbiter v5, PM8994 PON gen 1); not listed, not tried |
| The PMIC's clock | `rtc { }` | PM8994 `rtc@6000`; section not written yet |
| Temperature | `thermal { }` / `thermal=1` | data present (two TSENS v2 controllers); not listed, not tried |
| Brightness | `backlight { }` / `backlight=` | `soft` for now: the panel's DSI 6G controller is a generation before the 2.2 the DCS driver knows |
| CPU frequency | `cpufreq-epss` / `cpufreq=1` | ❌ the SoC has no EPSS/OSM block (kryocc + RPM SMD instead) |
| Memory bandwidth vote | `ddr-rpmh` / `ddr=` | ❌ the SoC has no RPMh |
| GPU | `gpu-a660` / `gpu=1` | ❌ Adreno 530, not of the A660 family |
| Touch | Synaptics RMI4 | HID initialization observed; touch delivery to the iOS UI remains unverified |
| Sound, camera, Wi-Fi | WCD9xxx/Slimbus, IMX258, QCA6174 | No end-to-end hardware validation |

`tools/boards.py status natrium` on a checkout with this package lists every feature with what it still needs.

## Boot progress on the phone (qcomloader)

This SoC has no UEFI port, so the kernel's own loader is replaced by `boot/qcomloader`
([notes/qcomloader.md](notes/qcomloader.md) goes through it stage by stage):

- **aboot** hands over on EL1, CPU0, with the FDT at `0x82800000`; `fastboot boot qcomloader-boot.img`
  loads the composed image (qcomloader + the XNUP payload with XNU) at `0x80080000`.
- **stage A/B** read aboot's FDT, build XNU's `boot_args` and a small Apple-style device tree
  (`/chosen`, `/defaults`, `/options`, `/cpus`, `/arm-io` with the GICv3, `/pram`).
- **stage C/D** read the XNUP payload, place XNU's segments at `vmaddr + slide`
  (slide from `physBase - KERNEL_VIRT_BASE`), patch XNU's `XNULDRST` return slot, and jump into it
  with `x0 = boot_args`.
- The return path: a checkpoint (or a panic) makes XNU jump back into qcomloader's stub, which
  writes the kernel log into the ramoops console and resets the phone, so the log survives.

Earlier checkpoint workflow on `main` (for the runtime, see [test notes](notes/runtime.md)):

1. CI: `.github/workflows/qcomloader-payload.yml` (`workflow_dispatch`, input `checkpoint`) builds the
   XNU kernel from the `msm8996-support` branch, packs the payload and produces
   `qcomloader-boot.img` (checkpoint `0` = no stop, let the kernel boot on).
2. On the phone: `fastboot boot qcomloader-boot.img`. A reset may enter recovery; verify Android startup separately.
3. Read the log: `cat /sys/fs/pstore/console-ramoops-0` after the phone comes back.

Early checkpoints: `1` (entry) → `7`/`8` (MMU on) → `11` (common_start done) →
`30` (arm_init, C code) → `50` (past the first kprintf). Checkpoint `0` removes the stop.
The runtime branch progressed past the original IOKit NVRAM panic.

### MSM8996 vs. what XNU expects (fixed so far)

The Kryo is ARMv8.0 (no LSE, no PAC/BTI, no PAN) and the device tree is much thinner than Apple's.
Each of these stopped the boot until fixed (patches in the kernel repo's `kernel/patches`):

| Symptom | Cause | Fix |
| --- | --- | --- |
| spins right after the MMU is on (checkpoint 8) | SCTLR read-back vs. `SCTLR_EL1_DEFAULT` mismatches on Apple-private bits → `bne .` | `bne` → `nop` |
| `ret` into `arm_init` faults (checkpoint 30) | bootstrap block mappings are XN; Kryo honours XN | drop the `orr` that sets `ARM_TTE_BOOT_BLOCK_UPPER` |
| checkpoint 30 returns nothing | the C `loader_jump()` keeps the MMU on, stub writes physical ramoops | stub clears MMU/D-cache/I-cache itself |
| checkpoint 30 still hangs | `loader_jump()` parses a boot-arg before `const_boot_args` exists | guard it |
| panic `cpu_id <= ml_get_max_cpu_number()` | DT cpu `reg` had the whole MPIDR; XNU compares the Aff0-2 mask | write the Aff0-2 part |
| undefined instruction `d500419f` | writing `PSTATE.PAN` (ARMv8.1) | runtime check `ID_AA64MMFR1_EL1` |
| `pmap_bootstrap` faults reading the DT (`far = dt_pa+4`) | `deviceTreeP` was physical; XNU expects the KVA | `deviceTreeP = dt_pa - slide` |
| `pmap.c:2132` assert | DT has no `/defaults` node | add an empty `/defaults` |
| undefined instruction `d5384268` on every context switch | reading `PSTATE.PAN` (ARMv8.1) | `__ARM_PAN_AVAILABLE__ = 0` |
| `IOPlatformExpert.cpp:1741` assert | DT has no `/options` node (NVRAM object) | add an empty `/options` |
| `IONVRAMCHRPHandler creation failed` | `/chosen` lacked NVRAM properties | Runtime loader provides an 8 KiB CHRP bank and NVRAM properties |

## Where the values come from

- `soc.dtsi`: Linux's `arch/arm64/boot/dts/qcom/msm8996.dtsi` and `msm8996pro.dtsi` (torvalds/linux), which the
  package was started from with `tools/boards.py new natrium --soc msm8996 --dts` over the merged source. The clock
  offsets that are not in any tree are from the same tree's `drivers/clk/qcom/mmcc-msm8996.c` and `gcc-msm8996.c`
  (`mmss_mdss_core_gdsc` 0x2304, `mmss_mdss_ahb_clk` 0x2308, `mmss_mdss_pclk0_clk` 0x2314,
  `mmss_mdss_mdp_clk` 0x231c in the MMCC at 0x8c0000, which stands in for a dispcc this SoC does not have;
  `gcc_mmss_noc_cfg_ahb_clk` 0x9008 in the GCC at 0x300000, which stands in for a `gcc_disp_ahb_clk` it does not
  have).
- `board.dts`: the phone's mainline device tree `msm8996pro-xiaomi-natrium.dts` (xiaomi,natrium; msm-id 305/0x10000,
  board-id 47/0). The unit's panel is a Sharp TD4722 (command-mode DSI; other units carry a JDI r63452). The device
  tree itself is never committed.

## What a boot needs besides this package

The early board workflow uses `msm8996-support`. The runtime workflow pins a separate
[kernel revision](https://github.com/LuNanzhi/hakios-xnu-kernel/tree/c62056ce1b01540a4eb90c21655788bdc5056475).
Runtime packaging requires local resources and a fresh device-specific extent map.

## Notes

- [notes/porting-handoff.md](notes/porting-handoff.md) — historical bring-up notes.
- [notes/qcomloader.md](notes/qcomloader.md) — the bare-metal loader, stage by stage.
- [notes/boot-path.md](notes/boot-path.md) — the boot options for the MSM8996 and what each takes.
- [notes/values.md](notes/values.md) — where every value comes from, and what is left out on purpose
  (RPMh, EPSS/OSM, the A660 GPU, the DSI 6G backlight).
- [notes/panel.md](notes/panel.md) — the two panels this phone was fitted with, and what the Sharp
  TD4722's backlight will need once the DSI 6G controller is driven.
- [notes/firmware.md](notes/firmware.md) — the vendor firmware, and `pull-firmware.sh` to take it off the
  phone.
