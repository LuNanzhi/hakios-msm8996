# Building this phone

This repository describes one phone for the HakiOS kernel: `board.dts` (what the phone has and where), `soc.dtsi`
(where its chip's blocks are), and `README.md` (what works on it, and how that was seen). The kernel, the loader and
every driver are in the kernel's repository; nothing of them is copied here. Every file and directory of a
repository like this one, who writes it and whether it is committed: the kernel's Documentation/porting.md, "Or keep
it in a repository of your own".

In a checkout of the kernel's repository (this phone is built against the `msm8996-support` branch until the two
keys it needs — `core-mpidrs` and the MMCC-as-dispcc clocks — are on the main branch):

```sh
make phone FROM=https://github.com/LuNanzhi/hakios-msm8996.git DEVICE=natrium   # package in, kernel and loader built, one image
tools/device.py add --from https://github.com/LuNanzhi/hakios-msm8996.git       # or only bring the package in
```

`FROM=` also takes the directory of a checkout of this repository, for work that is not pushed yet. The image is
`build/images/natrium/` of the kernel's checkout; it has a `boot.img` for `fastboot boot` when the phone's UEFI
build is in `firmware/natrium/uefi/` there and `board.dts` has a `uefi { }` section — see
[notes/boot-path.md](notes/boot-path.md), neither is ready yet.

`tools/boards.py check` says what is not right in the package yet and `tools/boards.py status natrium` what the
phone can turn on next. The kernel's Documentation/porting.md goes through a port step by step, and
Documentation/images.md through images.

## What is not here, and never is

- Apple's files: no IPSW, no system image, no identity made from one. An image published in `images/` carries none;
  whoever boots it gives it their own (`tools/image.py personalize`).
- The phone's device tree as Android has it, and its firmware files: they are the vendor's.
- The UEFI build (`firmware/natrium/uefi/` in the kernel's checkout) unless you may publish its vendor's drivers:
  then `tools/image.py publish --with-uefi` puts `boot.img` beside the payload.

`.gitignore` keeps the usual ones out, and `tools/device.py add` leaves the same files where they are when it brings
the package in from a directory; the check in `.github/workflows/` holds every push to the kernel's checks of a
package.
