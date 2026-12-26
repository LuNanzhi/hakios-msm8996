"""Stage the original APFS cryptex as a temporary Android file and verify its UFS mapping."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import struct
import subprocess
from tempfile import TemporaryDirectory

from pack_natrium_runtime import build_root, pack
from verify_natrium_image import image_contents, loader_handoff, read_node, verify_bank

BLOCK = 4096
MAP_MAGIC = b"NATAPFS1"
MAX_EXTENTS = 128
MAP_BYTES = 16 + MAX_EXTENTS * 8


def device():
    serial = os.environ.get("NATRIUM_SERIAL", "")
    if not re.fullmatch(r"[a-zA-Z0-9._-]+", serial):
        raise ValueError("Set NATRIUM_SERIAL to the USB serial of the intended natrium")
    return ["adb", "-s", serial]


def adb(*args):
    return subprocess.check_output([*device(), *args], timeout=40)


def shell(command):
    return adb("shell", command).decode("utf-8", errors="replace").strip()


def merge_extents(lines, start, bounds, image_blocks):
    result = []
    for line in lines:
        if not re.fullmatch(r"[0-9a-f]{16} [0-9a-f]{16}", line):
            raise ValueError("Invalid FIEMAP output")
        position, size = [int(token, 16) for token in line.split()]
        logical, physical = position // BLOCK, size // BLOCK
        if position % BLOCK or size % BLOCK or not physical or logical + physical > bounds:
            raise ValueError("FIEMAP extent is outside userdata")
        if result and result[-1][0] + result[-1][1] == start + logical:
            first, length = result.pop()
            result.append((first, length + physical))
        else:
            result.append((start + logical, physical))
    end = start
    for first, count in sorted(result):
        if first < end:
            raise ValueError("Overlapping FIEMAP extents")
        end = first + count
    if not result or len(result) > MAX_EXTENTS or sum(count for _, count in result) != image_blocks:
        raise ValueError("FIEMAP did not cover the complete cryptex")
    return result


def verify_extents(image, extents):
    with image.open("rb") as expected:
        verified = 0
        for first, blocks in extents:
            # Bound each ADB transfer to 32 MiB. Never round past the extent.
            while blocks:
                unit = 256 if first % 256 == 0 and blocks >= 256 else 1
                count = min(blocks // unit, 32) if unit == 256 else min(blocks, 256 - first % 256)
                command = (f"dd if=/dev/block/sda bs={unit * BLOCK} skip={first // unit} "
                           f"count={count} 2>/dev/null")
                raw = subprocess.check_output([*device(), "exec-out", command], timeout=45)
                if len(raw) != count * unit * BLOCK:
                    raise ValueError(f"Short or oversized UFS read at image offset {verified:,}")
                if raw != expected.read(len(raw)):
                    raise ValueError(f"Raw UFS bytes differ at image offset {verified:,}")
                verified += len(raw)
                first += count * unit
                blocks -= count * unit
        if expected.read(1):
            raise ValueError("Incomplete UFS image")
    return verified


def stage(run, image, helper):
    if not re.fullmatch(r"[0-9]+", run):
        raise ValueError("Expected numeric run ID")
    if shell("getprop ro.product.device") != "natrium" or shell("getprop sys.boot_completed") != "1":
        raise ValueError("Expected a booted natrium running Android")
    remote = f"/data/natrium-darwin-cryptex-{run}.apfs"
    program = f"/data/local/tmp/natrium-runtime-fiemap-{run}"
    use_root = shell("id -u") != "0"
    owned = False
    try:
        if use_root:
            adb("root")
            adb("wait-for-device")
        if shell("id -u") != "0" or "/dev/block/sda15 /data ext4 rw," not in shell("cat /proc/mounts"):
            raise ValueError("Expected Android root ADB and userdata mounted directly as ext4")
        available = int(shell("df -k /data | tail -1").split()[3]) * 1024
        image_size = image.stat().st_size
        if available < image_size + 64 * 1024 * 1024:
            raise ValueError("Insufficient available userdata space for the cryptex")
        shell(f"test ! -e {remote} && test ! -e {program}")
        owned = True
        shell(f"umask 077; : > {remote}")
        subprocess.run([*device(), "push", str(image), remote], timeout=420, check=True)
        adb("push", str(helper), program)
        shell(f"chmod 600 {remote} && chmod 700 {program} && sync")
        start = int(shell("cat /sys/class/block/sda15/start"))
        size = int(shell("cat /sys/class/block/sda15/size"))
        if start % 8 or size % 8 or int(shell("cat /sys/class/block/sda/queue/logical_block_size")) != BLOCK:
            raise ValueError("Unexpected userdata geometry")
        extents = merge_extents(shell(f"{program} {remote}").splitlines(), start // 8, size // 8,
                                image_size // BLOCK)
        print(f"Located {len(extents)} contiguous UFS ranges. Verifying raw bytes.", flush=True)
        verified = verify_extents(image, extents)
        if merge_extents(shell(f"{program} {remote}").splitlines(), start // 8, size // 8,
                         image_size // BLOCK) != extents:
            raise ValueError("FIEMAP changed during verification")
        print(f"Verified all {verified:,} cryptex bytes from UFS.", flush=True)
        return remote, extents
    except BaseException:
        if owned:
            shell(f"rm -f {remote}")
        raise
    finally:
        try:
            if owned:
                shell(f"rm -f {program} && sync")
        finally:
            if use_root:
                adb("unroot")


def package(args, extents):
    composed, kernel, dtb, root = image_contents(args.boot)
    if composed[:0x40000].count(MAP_MAGIC) != 1:
        raise ValueError("Expected one map placeholder in the CI loader")
    position = composed.index(MAP_MAGIC)
    if composed[position + 8:position + MAP_BYTES] != bytes(MAP_BYTES - 8):
        raise ValueError("CI loader map placeholder already contains data")
    blocks = sum(count for _, count in extents)
    mapping = (struct.pack("<8sII", MAP_MAGIC, len(extents), blocks)
               + b"".join(struct.pack("<II", *entry) for entry in extents)).ljust(MAP_BYTES, b"\0")
    composed = composed[:position] + mapping + composed[position + MAP_BYTES:]
    with TemporaryDirectory() as tmp:
        ramdisk = build_root(root, args.dyld, args.probe, None, args.tools, Path(tmp), cryptex=True)
    args.output.write_bytes(pack(args.boot, composed, kernel, dtb, ramdisk))
    sealed = image_contents(args.output)
    if sealed[1:] != (kernel, dtb, ramdisk):
        raise ValueError("The local packaging changed the kernel or APFS root")
    apple_dt, _ = loader_handoff(*sealed, expect_console=True, psci_status={1: 1, 256: 1, 257: 1},
                                 cpu_limit=4, watchdog_restored=True, ufs_survey=True, xnu_ufs=True)
    verify_bank(apple_dt)
    _, nodes, _ = read_node(apple_dt, 0)
    expected_manifest = hashlib.sha384(b"natrium-ios16.5-development").digest()
    if nodes[b"chosen"][0].get("boot-manifest-hash") != expected_manifest:
        raise ValueError("The Apple DeviceTree lacks the development boot manifest hash")
    if nodes[b"chosen"][0]["natrium-ufs-apfs"] != mapping:
        raise ValueError("The Apple DeviceTree did not receive the exact extent map")
    print("Verified the cryptex extent map handed to XNU.")
    print(f"SHA-256 {hashlib.sha256(args.output.read_bytes()).hexdigest()}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("run")
    for name in ("helper", "boot", "tools", "image", "dyld", "probe", "output"):
        parser.add_argument(name, type=Path)
    args = parser.parse_args()
    if not __debug__:
        parser.error("Loader verification requires Python assertions; do not use -O")
    for path in (args.helper, args.boot, args.image, args.dyld, args.probe, args.tools / "mkapfs.py"):
        if not path.is_file():
            parser.error(f"Missing local input: {path}")
    if not args.run.isascii() or not args.run.isdecimal():
        parser.error("Expected an Actions run number")
    with args.image.open("rb") as source:
        magic, block_size, blocks = struct.unpack_from("<4sIQ", source.read(48), 32)
    if magic != b"NXSB" or block_size != BLOCK or blocks * BLOCK != args.image.stat().st_size:
        parser.error("Expected an original, complete APFS cryptex container")
    proof = Path(f"work/natrium-runtime-stage-{args.run}.json")
    proof.parent.mkdir(exist_ok=True)
    if proof.exists() or proof.with_suffix(".removed.json").exists() or args.output.exists():
        parser.error("Use a fresh run number and output path; saved mappings cannot be reused")
    remote, extents = stage(args.run, args.image, args.helper)
    with proof.open("x") as file:
        json.dump({"file": remote, "extents": extents}, file)
    print(f"After testing, remove {remote} on the same device and retire {proof}.")
    package(args, extents)
