# Where every value comes from, and what is left out on purpose

`board.dts` and `soc.dtsi` were started by `tools/boards.py new natrium --soc msm8996 --dts` over the phone's
mainline device tree source (`msm8996pro-xiaomi-natrium.dts` with its includes merged), then finished by hand.
Linux's tree is torvalds/linux, `arch/arm64/boot/dts/qcom/`.

## soc.dtsi

| Section | Value | From |
| --- | --- | --- |
| `clocks { gcc }` | 0x300000 | `clock-controller@300000` (`qcom,gcc-msm8996`) |
| `clocks { gcc-disp-ahb-cbcr }` | 0x9008 | `gcc_mmss_noc_cfg_ahb_clk`, `drivers/clk/qcom/gcc-msm8996.c`. The msm8996 has no `gcc_disp_ahb_clk`; this is the GCC clock on the display block's path |
| `clocks { dispcc }` | 0x8c0000 | the MMCC (`qcom,mmcc-msm8996`). The msm8996 has no dispcc: the display's clocks live in the MMCC, so its address goes in the `dispcc` key |
| `clocks { dispcc-mdss-gdscr }` | 0x2304 | `mmss_mdss_core_gdsc` (`.gdscr`), `drivers/clk/qcom/mmcc-msm8996.c` |
| `clocks { dispcc-mdss-ahb-cbcr }` | 0x2308 | `mmss_mdss_ahb_clk` |
| `clocks { dispcc-mdss-pclk0-cbcr }` / `mdp-cbcr` | 0x2314 / 0x231c | `mmss_mdss_pclk0_clk` / `mmss_mdss_mdp_clk` (only looked at, by `display_probe=1`) |
| `display { dsi0 }` | 0x994000 | `mdss_dsi0`, `reg-names = "dsi_ctrl"`. A DSI 6G controller: one generation before the 2.2 the backlight driver knows, which is why the panel's light is `soft` for now |
| `pins { tlmm }` | 0x1010000 | `pinctrl@1010000` (150 GPIOs) |
| `spmi { }` | core 0x400f000, cnfg 0x400a000, obsrvr 0x4c00000, chnls 0x4400000, ee 0 | `spmi@400f000`, by reg-names. Version 5 (the version the keys' driver knows) |
| `thermal { tsens }` | 0x4a9000, 0x4ad000 | `tsens0` (13 sensors) and `tsens1` (8), their `tsens_tm_physical` blocks: TSENS version 2 |
| `platform { }` | | |
| `io-base` / `io-size` | 0x400000 / 0x3fc00000 | one window over the SoC's peripherals (the same as the 7-series ports); the GCC at 0x300000 is outside it, and is not needed inside: the clocks' driver maps it by its physical address |
| `ufs` | 0x624000 | `ufshc@624000` (`jedec,ufs-2.0`) |
| `gic-dist` / `gic-redist` / stride | 0x9bc0000 / 0x9c00000 / 0x40000 | `interrupt-controller@9bc0000` (`arm,gic-v3`) |
| `cores` / `core-shift` / `core-mpidrs` | 4 / 8 / 0x0 0x1 0x100 0x101 | `cpu@0`, `cpu@1`, `cpu@100`, `cpu@101`: two cores map to one core number by `core-shift`, so the loader enumerates from the explicit list |
| `psci` | smc | `arm,psci-1.0` |

## board.dts

| Section | Value | From |
| --- | --- | --- |
| `features` | `<>` | nothing is listed until its driver has been seen to work on the phone |
| `backlight` | `type = "soft"` | the panel (Sharp TD4722 command-mode DSI on this unit; JDI r63452 on others) hangs on a DSI 6G controller, a generation before the 2.2 the DCS driver knows; software dimming works anywhere |
| `boot { }` | cpus 4, `loader_return_after=0` | four Kryo cores; a plain run returns to the loader |

## What is left out on purpose

- **`ipc { }`**: the msm8996 has no IPCC and no AOSS QMP mailbox (both arrived with the SDM845); SMP2P/SMD is its
  IPC, and the features that need `ipc { }` (`adsp`, `wifi-wcn6750`) do not apply to this phone's parts anyway.
- **`rpmh { }`**: there is no RPMh. The memory vote (`ddr-rpmh`) cannot exist on this chip.
- **`cpufreq { }`**: the cores' speed is the kryocc (APCC at 0x6400000) and RPM SMD, not an EPSS or OSM block:
  neither `cpufreq-epss` nor `cpufreq-scmi` applies, and a Kryo frequency driver is work of its own.
- **`adreno { }` / `gpu { }`**: the Adreno 530 is not of the A660 family the GPU driver knows; no values are
  written for a driver that does not exist yet. (Its zap shader's memory is 0x92300000/0x2000 on this phone,
  firmware `a530_zap.mbn`, for when the driver comes.)
- **`loader { }` / `uefi { }`**: not written until the boot path is decided — see [boot-path.md](boot-path.md).
- **The panel's DCS values**: not written while the light is `soft`; the vendor's TD4722 node has them
  (`qcom,mdss-dsi-bl-min-level` and friends) when the 6G DSI is driven.
- **Buttons / RTC**: the PM8994's power-on block (slave 0, `pon@800`: power on KPDPWR_N, volume down on
  RESIN_N — the gen-1 block the keys' driver reads), volume up on the PM8994's GPIO 2, and the PM8994's
  `rtc@6000`: all three are written in `board.dts`, but the feature `buttons-pmic` stays unlisted (and the
  clock unread) until seen on the phone.
