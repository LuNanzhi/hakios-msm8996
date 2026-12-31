# natrium host tools

These development tools accompany the runtime branch. They do not flash partitions.
Use Python 3.13 with Unicorn 2.1.4 for the packaging and verification tools.
The log summarizer uses only the standard library. From this directory:

```sh
python compare_natrium_backboard.py /path/to/console-ramoops-0
python -m unittest test_runtime
```

The summarizer reports observations, including crashes, signal exits, CA requests
and framebuffer swaps. Missing lines can also mean filtering or truncation.
Optional local symbol inputs beside the script are `ios165-cache-index/dyld_shared_cache_arm64`
and `ios165-next-services/usr/libexec/logd_helper`.

The summary distinguishes an Objective-C exception, a C abort and a fault stack.
It also reports the system HID plugin count, AttentionAwareness connections,
display states and the `image-codec` and `image-codec-vcp` probes. A display-on
state or a swap with zero surface IDs cannot establish that a frame was visible.
For optional call-site inspection, install Capstone and place the verified
`ios165-os-cryptex-verified.dmg` beside `inspect_ios165_calls.py`. Pass unslid
addresses, e.g. `python inspect_ios165_calls.py 0x1a7af1f9c`. The text offsets
are specific to this iOS 16.5 cache layout; fragmented ranges can be incomplete.

## Packaging inputs and safeguards

- `verify_natrium_image.py` emulates the loader handoff. `pack_natrium_runtime.py`
  builds a temporary APFS root and enforces the payload limit. Use normal Python
  with assertions enabled. The standalone packer CLI is for the smaller base test.
- `stage_natrium_ufs_runtime.py` uses the runtime workflow's `natrium-apfs-fiemap`
  and `qcomloader-boot.img`, the kernel's `tools/apfs` directory, a local complete
  APFS OS cryptex, matching ARM64 dyld, and a separately built libSystem probe.
  Its `--help` shows the order. It requires an explicit `NATRIUM_SERIAL`, a booted
  `natrium` with root-capable ADB, and the tested direct ext4 `/data` layout.
- The staging tool writes temporary files, reads the mapped UFS ranges in chunks
  up to 32 MiB, checks every byte, repeats FIEMAP and verifies the loader's device tree.
  The proof goes under `work/` in the current directory. Use a new numeric ID per run.
  The tool stops after packaging. It does **not** handle boot, recovery or final cleanup.
  After testing, remove only the matching temporary file on the same phone, verify its
  absence, retire the proof, and confirm ADB is unprivileged. Check for leftovers after
  interruption. Never reuse an image after the file has moved or been removed.
- `check_natrium_fastboot.ps1` (PowerShell 7) is an optional read-only check
  for a phone already in Fastboot. It requires `NATRIUM_SERIAL` and the platform
  tools on `PATH`. It stops the query after 12 seconds and checks for product
  `MSM8996_B7`. If the phone is in recovery, preserve the previous boot log
  before rebooting. The script does not change modes or send an image.

## Local runtime configuration

Keep private inputs outside version control. Supply `NATRIUM_BOOTSTRAP_DIR` and
`NATRIUM_NATIVE_LOGD_DIR` as local trees preserving the paths used by `build_root`.
The parent of the latter contains `ios165-springboard-files.json`, a mapping from
relative bundle paths to SHA-256 hex digests. `NATRIUM_ICU_DATA` points to the
matching `icudt70l.dat`. `NATRIUM_PREFS_HOOK`, `NATRIUM_PREFS_PROBE` and
`NATRIUM_GRAPHICS_PROBE` point to the corresponding CI artifacts.

The SpringBoard experiment sets these flags to `1`:
`NATRIUM_VERIFY_FRESH_LOGS`, `NATRIUM_STOCK_LOGD_HELPER`, `NATRIUM_CONTAINER_MANAGER`,
`NATRIUM_BACKBOARD`, `NATRIUM_BACKBOARD_ON_DEMAND`, `NATRIUM_BACKBOARD_EVENTS`,
`NATRIUM_RUNNINGBOARD`, `NATRIUM_SPRINGBOARD`, `NATRIUM_DATAMIGRATOR`, `NATRIUM_LSD`
and `NATRIUM_SB_RENDERER`, plus the resource flags below. `NATRIUM_NO_LOGD_HELPER_JOB` and `NATRIUM_PRESENT`
stay at `0` to retain the log helper and avoid direct test-pattern output.

Each optional resource flag below was set to `1` in device test `5296814397201`.
The four additional JSON files live beside `ios165-springboard-files.json`.
Use local JSON objects mapping paths relative to `NATRIUM_NATIVE_LOGD_DIR`
(forward slashes, no leading slash) to lowercase SHA-256 digests of matching
20F66 files. Keep the resource trees and manifests private.

| Flag | Local inputs |
| --- | --- |
| `NATRIUM_ICON_RESOURCES` | `ios165-mobileicons-files.json`: MobileIcons Info.plist, default images and masks; also supply IconServices Info.plist. |
| `NATRIUM_IMAGE_RESOURCES` | `ios165-image-files.json`: ImageIO, WallpaperKit and SpringBoardHome Info.plist and top-level resources. The ImageIO importer extension is skipped. |
| `NATRIUM_IMAGE_TYPES` | MobileCoreTypes.bundle Info.plist with PNG, JPEG and image declarations. |
| `NATRIUM_UIKIT_INDEX` | `ios165-sectionindex-files.json`: UIKit and UIKitCore Info.plist plus UIKitCore `en.lproj/UITableViewLocalizedSectionIndex.plist`. |
| `NATRIUM_LANGID` | `usr/share/langid/langid.inv` and full ICU data. Compression covers all directories except `usr/lib`; APFS reserves 32 free blocks. |
| `NATRIUM_ADDRESSBOOK` | `ios165-contacts-files.json`: AddressBookLegacy Info.plist and `en.lproj/ABLocalizableDefaults.plist`. |
| `NATRIUM_ATTENTION_FILTER` | AttentionAwareness.framework Info.plist and AttentionAwarenessFilter.plugin Info.plist and `_CodeSignature/CodeResources`. The executable is in the shared cache. |

Test `5301002635201` also sets `NATRIUM_COREEMOJI=1` and `NATRIUM_SFUI=latin`.
Keep these inputs outside Git, beside the other private manifests:

- `ios165-coreemoji-files.json`: SHA-256 map for the top-level files in
  `System/Library/PrivateFrameworks/CoreEmoji.framework` under `NATRIUM_NATIVE_LOGD_DIR`:
  `Info.plist`, `emoji.dat`, `emojimeta.dat`, `emoji.bitmap`, `Emoticons.dat`,
  `equivalences.plist` and `FindReplace-en.dat`.
- `ios165-font-files.json`: map `System/Library/Fonts/CoreUI/SFUI.ttf` to the
  original file's SHA-256. Place the matching file under `ios165-font-source/`
  at that relative path. Run `prepare_sfui_subset.py` from the private manifest
  directory with Python 3.13 and fonttools 4.69.1. Keep assertions enabled.
  The local outputs `ios165-sfui-latin.ttf` and `ios165-sfui-latin.json` retain
  ASCII and selected punctuation with nine weights. The full font (`NATRIUM_SFUI=1`)
  exceeds this build's budget. No fonts or Apple assets are distributed here.

The loader verifier requires `-v console_screen=1 natrium_console=1` in console
mode. The [workflow helper](../natrium-console-handoff.py) applies the scroll
change to the pinned kernel at build time. Check the panic summary even when
nonzero layers are logged; confirm actual display and input on the phone.

The latest CI loader sets a 540-second return timer. The local root contained
323 files in 23,273,472 bytes, leaving 90,800 bytes before the bootloader
device tree. Recalculate this margin on every build. The packer reads back the
files when ICU is supplied. Software HEVC registration is local to a separate
diagnostic process and does not change SpringBoard.

See the [hardware notes](../../notes/runtime.md) for evidence and limitations.
