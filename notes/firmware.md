# The firmware

The phone's own vendor firmware is never committed; `pull-firmware.sh` takes it off the phone into
`firmware/natrium/` (git-ignored). The names below are the mainline device tree's `firmware-name` for this phone
(`qcom/msm8996/natrium/*.mbn`), and what each is for:

| File | For | Needed when |
| --- | --- | --- |
| `a530_zap.mbn` | the Adreno 530's zap shader, into `gpu_mem` (0x92300000/0x2000 on this phone) | a GPU driver exists (it does not yet: the A660 driver is not for the A530) |
| `adsp.mbn` | the audio DSP | the `adsp` feature, which needs `ipc { }` this SoC does not have yet |
| `mba.mbn` + `modem.mbn` | the modem's bootloader and image | a modem driver (none for this SoC yet) |
| `slpi.mbn` | the sensor/low-power DSP | a driver for it |
| `venus.mbn` | the video codec's firmware | video decode |

For the first boot — nothing but the display, drawn in software — **none of these are needed**: the loader and the
kernel run from RAM, and the panel's picture comes through the firmware's framebuffer. They are listed so that the
port has them the day the drivers exist.
