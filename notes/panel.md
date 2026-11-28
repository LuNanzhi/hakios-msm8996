# The panel

Two panels were fitted to this phone, and the stock bootloader's argument says which one a unit has
(`msm_drm.dsi_display0=...` in `/proc/cmdline`): this unit's is the Sharp one.

## Sharp TD4722 (this unit)

From the mainline tree's panel driver (`panel-sharp-td4722-xcmd.c`, written from the vendor's node) and the
phone's `natrium-sharp` device tree (`sharp,td4722-xcmd`):

- Command-mode DSI ("xcmd"), DSI0, **4 lanes**, RGB888, 1080x1920 at 60 Hz (H total 1210, V total 1930), the
  glass 71 x 126 mm.
- Reset: TLMM **GPIO 8**, active low. TE on **GPIO 10** (`mdss_te_default`).
- Backlight: the **PMI8996's WLED** (`pmi8994_wled`, strings 0 and 1, 600 kHz); the panel's brightness is
  MIPI DCS **0x51** (`mipi_dsi_dcs_set_display_brightness`, set to 0x00ff when it comes on). The vendor's
  brightness range (`qcom,mdss-dsi-bl-min-level` / `-max-level`) is what `backlight { min/max }` will take once
  the DSI 6G controller is driven.
- Power-on sequence, for when the controller is spoken to: reset low 160 ms, then DCS write-control-display
  0x24, power-save 0x00, set-display-on, exit-sleep-mode, and the vendor's 0xb0/0x84/0xc8/0xca/0xea
  initialization writes.

## JDI r63452 (other units)

From the mainline `msm8996pro-xiaomi-natrium.dts` (`jdi,fhd-r63452`): same wiring (reset GPIO 8, TE GPIO 10,
the PMI8996's WLED). A tree for the Sharp panel must not be booted on a JDI unit or the screen stays black,
and the other way round: the phone's own argument picks the right one.
