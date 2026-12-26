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

## Local runtime configuration

Keep private inputs outside version control. Supply `NATRIUM_BOOTSTRAP_DIR` and
`NATRIUM_NATIVE_LOGD_DIR` as local trees preserving the paths used by `build_root`.
The parent of the latter contains `ios165-springboard-files.json`, a mapping from
relative bundle paths to SHA-256 hex digests. `NATRIUM_ICU_DATA` points to the
matching `icudt70l.dat`. `NATRIUM_PREFS_HOOK`, `NATRIUM_PREFS_PROBE` and
`NATRIUM_GRAPHICS_PROBE` point to the corresponding CI artifacts.

The latest desktop experiment sets these flags to `1`:
`NATRIUM_VERIFY_FRESH_LOGS`, `NATRIUM_STOCK_LOGD_HELPER`, `NATRIUM_CONTAINER_MANAGER`,
`NATRIUM_BACKBOARD`, `NATRIUM_BACKBOARD_ON_DEMAND`, `NATRIUM_BACKBOARD_EVENTS`,
`NATRIUM_RUNNINGBOARD`, `NATRIUM_SPRINGBOARD`, `NATRIUM_DATAMIGRATOR`, `NATRIUM_LSD`
and `NATRIUM_SB_RENDERER`. `NATRIUM_NO_LOGD_HELPER_JOB` and `NATRIUM_PRESENT`
stay at `0` to retain the log helper and avoid direct test-pattern output.

See the [hardware notes](../../notes/runtime.md) for evidence and limitations.
