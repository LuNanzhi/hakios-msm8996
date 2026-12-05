# Xiaomi Mi 5s Plus (`natrium`)

> 中文版：[README.zh-CN.md](README.zh-CN.md)

| | |
| --- | --- |
| Device | Xiaomi Mi 5s Plus, codename `natrium` |
| SoC | Qualcomm Snapdragon 821 (MSM8996Pro); `soc.dtsi` |
| State | The package passes the kernel's checks (`tools/boards.py check`, in CI on every push). The boot path is **qcomloader** (`boot/qcomloader`), a bare-metal loader started from `fastboot boot`: on the phone it builds the Apple device tree and the boot arguments, loads XNU, jumps into it, and **XNU runs through its early init (VM, scheduler, IOKit, power management) up to the NVRAM stage**. See [Boot progress](#boot-progress-on-the-phone-qcomloader). |

Nothing in the procedure writes to the phone's storage. It is started with `fastboot boot` and runs
from RAM; a reboot brings Android back. It needs an unlocked bootloader.

## State

| What | Feature / boot argument | State |
| --- | --- | --- |
| The package, checked as the kernel's build reads it | — | ✅ in CI (`tools/boards.py check`) |
| Boot path on the phone | — | ✅ qcomloader runs, XNU reaches IOKit NVRAM init (see below) |
| Kernel log out of a boot | — | ✅ via the ramoops console (`/sys/fs/pstore/console-ramoops-0` after `fastboot boot`) |
| Storage, read | `platform { ufs }` | data in `soc.dtsi` (JEDEC UFS 2.0); not tried |
| Buttons | `buttons-pmic` / `buttons=1` | data present (PMIC arbiter v5, PM8994 PON gen 1); not listed, not tried |
| The PMIC's clock | `rtc { }` | PM8994 `rtc@6000`; section not written yet |
| Temperature | `thermal { }` / `thermal=1` | data present (two TSENS v2 controllers); not listed, not tried |
| Brightness | `backlight { }` / `backlight=` | `soft` for now: the panel's DSI 6G controller is a generation before the 2.2 the DCS driver knows |
| CPU frequency | `cpufreq-epss` / `cpufreq=1` | ❌ the SoC has no EPSS/OSM block (kryocc + RPM SMD instead) |
| Memory bandwidth vote | `ddr-rpmh` / `ddr=` | ❌ the SoC has no RPMh |
| GPU | `gpu-a660` / `gpu=1` | ❌ Adreno 530, not of the A660 family |
| Touch, sound, camera, Wi-Fi | | ❌ no drivers yet (Synaptics RMI4 touch, WCD9xxx/Slimbus audio, QCA6174 Wi-Fi, IMX258 cameras) |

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

Build and test:

1. CI: `.github/workflows/qcomloader-payload.yml` (`workflow_dispatch`, input `checkpoint`) builds the
   XNU kernel from the `msm8996-support` branch, packs the payload and produces
   `qcomloader-boot.img` (checkpoint `0` = no stop, let the kernel boot on).
2. On the phone: `fastboot boot qcomloader-boot.img`; a reboot brings Android back.
3. Read the log: `cat /sys/fs/pstore/console-ramoops-0` after the phone comes back.

Progress, checkpoint by checkpoint: `1` (entry) → `7`/`8` (MMU on) → `11` (common_start done) →
`30` (arm_init, C code) → `50` (past the first kprintf) → **`0`: XNU runs its early init and
panics at IOKit's NVRAM init** with the full kernel log (VM bootstrap, scheduler, IOKit, PMRD, AMFI
and Sandbox policies) — about 20 s of kernel work.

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
| **`IONVRAMCHRPHandler creation failed`** (current) | `/chosen` has no NVRAM properties | **next**: `nvram-bank-size`/`-count`/`-current-bank` + `nvram-proxy-data` (CHRP image, as in hackios' `nvram.c`) |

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

A build of the kernel's repository at the `msm8996-support` branch, and the firmware files taken from the
same phone (none are needed for the loader to run). The boot image is composed in CI; nothing on the
phone is written.

## Notes

- [notes/porting-handoff.md](notes/porting-handoff.md) - handoff: status, GitHub API usage, fixes and next steps.
- [notes/qcomloader.md](notes/qcomloader.md) — the bare-metal loader, stage by stage.
- [notes/boot-path.md](notes/boot-path.md) — the boot options for the MSM8996 and what each takes.
- [notes/values.md](notes/values.md) — where every value comes from, and what is left out on purpose
  (RPMh, EPSS/OSM, the A660 GPU, the DSI 6G backlight).
- [notes/panel.md](notes/panel.md) — the two panels this phone was fitted with, and what the Sharp
  TD4722's backlight will need once the DSI 6G controller is driven.
- [notes/firmware.md](notes/firmware.md) — the vendor firmware, and `pull-firmware.sh` to take it off the
  phone.
