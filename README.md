# Xiaomi Mi 5s Plus (`natrium`)

| | |
| --- | --- |
| Device | Xiaomi Mi 5s Plus, codename `natrium` |
| SoC | Qualcomm Snapdragon 821 (MSM8996Pro); `soc.dtsi` |
| State | The package passes the kernel's checks (`tools/boards.py check`, in CI on every push). Nothing has been booted on the phone yet: the boot path for this SoC is being worked out (see [notes/boot-path.md](notes/boot-path.md)). |

Nothing in the procedure writes to the phone's storage. It is started with `fastboot boot` and runs
from RAM; a reboot brings Android back. It needs an unlocked bootloader.

## State

| What | Feature / boot argument | State |
| --- | --- | --- |
| The package, checked as the kernel's build reads it | — | ✅ in CI (`tools/boards.py check`), 2026-11-28 |
| Boot to the home screen | — | ❌ no boot path yet (no UEFI for this SoC so far) |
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

## Where the values come from

- `soc.dtsi`: Linux's `arch/arm64/boot/dts/qcom/msm8996.dtsi` and `msm8996pro.dtsi` (torvalds/linux), which the
  package was started from with `tools/boards.py new natrium --soc msm8996 --dts` over the merged source. The clock
  offsets that are not in any tree are from the same tree's `drivers/clk/qcom/mmcc-msm8996.c` and
  `gcc-msm8996.c` (`mmss_mdss_core_gdsc` 0x2304, `mmss_mdss_ahb_clk` 0x2308, `mmss_mdss_pclk0_clk` 0x2314,
  `mmss_mdss_mdp_clk` 0x231c in the MMCC at 0x8c0000, which stands in for a dispcc this SoC does not have;
  `gcc_mmss_noc_cfg_ahb_clk` 0x9008 in the GCC at 0x300000, which stands in for a `gcc_disp_ahb_clk` it does not
  have).
- `board.dts`: the phone's mainline device tree `msm8996pro-xiaomi-natrium.dts` (xiaomi,natrium; msm-id 305/0x10000,
  board-id 47/0). The unit's panel is a Sharp TD4722 (command-mode DSI; other units carry a JDI r63452). The device
  tree itself is never committed.

## What a boot needs besides this package

The kernel's repository, plus for a boot on the phone: a way to start the loader (this SoC has no port in
Mu-Silicium, the UEFI the kernel's loader runs under; [notes/boot-path.md](notes/boot-path.md) has the options), and
the firmware files taken from the same phone. As it is, nobody can reproduce a boot from this package and the main
branch alone: the loader's board support (`loader { }`, `uefi { }`) is not written yet.

## Notes

- [notes/boot-path.md](notes/boot-path.md) — the boot options for the MSM8996 and what each takes.
- [notes/values.md](notes/values.md) — where every value comes from, and what is left out on purpose
  (RPMh, EPSS/OSM, the A660 GPU, the DSI 6G backlight).
- [notes/panel.md](notes/panel.md) — the two panels this phone was fitted with, and what the Sharp
  TD4722's backlight will need once the DSI 6G controller is driven.
- [notes/firmware.md](notes/firmware.md) — the vendor firmware, and `pull-firmware.sh` to take it off the
  phone (none of it is needed for a first boot, and none of it is committed).
