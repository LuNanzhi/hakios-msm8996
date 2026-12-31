"""Run only the GitHub-built loader and verify the boot_args and CHRP handoff."""
import hashlib
import argparse
import re
import struct
import sys
import zlib
from pathlib import Path

sys.path.insert(0, str(Path(__file__).with_name("python")))
from unicorn import Uc, UC_ARCH_ARM64, UC_HOOK_CODE, UC_HOOK_MEM_READ, UC_HOOK_MEM_WRITE, UC_MODE_ARM
from unicorn.arm64_const import UC_ARM64_REG_PC, UC_ARM64_REG_X0, UC_ARM64_REG_X1, UC_ARM64_REG_X2

BASE = 0x80080000
PHYS_BASE = 0x93000000
VIRT_BASE = 0xFFFFFFF004000000
RAMOOPS = 0x92920000
UFSHC_BASE = 0x00624000
UFSHC_REGISTERS = {
    0x00: ("CAP", 0x0107001F), 0x08: ("VER", 0x00000200), 0x20: ("IS", 0),
    0x24: ("IE", 0), 0x30: ("HCS", 0x0F), 0x34: ("HCE", 1),
    0x50: ("UTRLBA", 0x84000000), 0x54: ("UTRLBAU", 0),
    0x58: ("UTRLDBR", 0), 0x60: ("UTRLRSR", 1),
}
MASK64 = (1 << 64) - 1


def unpack(fmt, data, offset=0):
    return struct.unpack_from("<" + fmt, data, offset)


def align(value, boundary):
    return (value + boundary - 1) & -boundary


def image_contents(path):
    boot = path.read_bytes()
    assert boot[:8] == b"ANDROID!"
    kernel_size, = unpack("I", boot, 8)
    page_size, = unpack("I", boot, 36)
    kernel_blob = boot[page_size:page_size + kernel_size]
    gzip = zlib.decompressobj(wbits=31)
    composed = gzip.decompress(kernel_blob)
    assert gzip.eof
    assert gzip.unused_data[:4] == b"\xd0\x0d\xfe\xed"
    assert composed[0x38:0x3c] == b"ARM\x64"
    payload = composed[0x40000:]
    assert payload[:4] == b"XNUP"
    assert payload[8:24].rstrip(b"\0") == b"kernel"
    size, = unpack("I", payload, 24)
    kernel = payload[32:32 + size]
    assert len(kernel) == size and kernel[:4] == b"\xcf\xfa\xed\xfe"
    offset = 32 + align(size, 16)
    ramdisk = b""
    while payload[offset:offset + 16] != bytes(16):
        assert offset + 24 <= len(payload)
        name, size, _ = unpack("16sII", payload, offset)
        offset += 24
        assert offset + size <= len(payload)
        if name.rstrip(b"\0") == b"ramdisk":
            ramdisk = payload[offset:offset + size]
            assert ramdisk[32:36] == b"NXSB"
        offset += align(size, 16)
    return composed, kernel, gzip.unused_data, ramdisk


def kernel_layout(kernel):
    cmd_count, cmd_bytes = unpack("II", kernel, 16)
    slide = PHYS_BASE - VIRT_BASE
    offset = 32
    high = 0
    entry = None
    for _ in range(cmd_count):
        cmd, size = unpack("II", kernel, offset)
        assert 8 <= size <= 32 + cmd_bytes - offset
        if cmd == 0x19:
            address, length = unpack("QQ", kernel, offset + 24)
            if length and address >= VIRT_BASE:
                high = max(high, address + slide + length)
        if cmd == 5:
            address, = unpack("Q", kernel, offset + 16 + 32 * 8)
            entry = address + slide
        offset += size
    assert PHYS_BASE <= entry < high
    return entry, align(high, 0x4000)


def loader_handoff(composed, kernel, dtb, ramdisk, expect_console=False, psci_status=None,
                   cpu_limit=1, checkpoint=0, watchdog_restored=False, ufs_survey=False,
                   ufs_model=None, xnu_ufs=False, apfs_lba=None, natrium_rmi=False):
    entry, rd_pa = kernel_layout(kernel)
    rd_size = align(len(ramdisk), 0x4000)
    dt_pa = rd_pa + rd_size
    arm = Uc(UC_ARCH_ARM64, UC_MODE_ARM)
    arm.mem_map(BASE, align(len(composed), 4096))
    arm.mem_write(BASE, composed)
    arm.mem_map(0x82800000, align(len(dtb), 4096))
    arm.mem_write(0x82800000, dtb)
    arm.mem_map(0x82FF0000, 0x10000)
    if expect_console:
        arm.mem_map(0x84000000, 1080 * 1920 * 4)
        arm.mem_write(0x84000000, bytes([0xA5]) * (1080 * 1920 * 4))
    arm.mem_map(RAMOOPS, 0x80000)
    arm.mem_map(0x9830000, 0x1000)
    if ufs_model is not None:
        ufs_model.install(arm)
    ufs_reads, ufs_writes = [], []
    if ufs_survey:
        arm.mem_map(UFSHC_BASE, 0x1000)
        for offset, (_, value) in UFSHC_REGISTERS.items():
            arm.mem_write(UFSHC_BASE + offset, struct.pack("<I", value))

        def read_ufs(_cpu, _access, address, size, _value, _data):
            ufs_reads.append((address - UFSHC_BASE, size))

        def write_ufs(_cpu, _access, address, size, _value, _data):
            ufs_writes.append((address - UFSHC_BASE, size))

        arm.hook_add(UC_HOOK_MEM_READ, read_ufs, begin=UFSHC_BASE, end=UFSHC_BASE + 0xfff)
        arm.hook_add(UC_HOOK_MEM_WRITE, write_ufs, begin=UFSHC_BASE, end=UFSHC_BASE + 0xfff)
    arm.mem_map(PHYS_BASE, dt_pa - PHYS_BASE + 0x14000)
    arm.reg_write(UC_ARM64_REG_X0, 0x82800000)
    queried = []
    expected_mpidrs = [0]
    if psci_status is not None:
        smc = [BASE + match.start() for match in re.finditer(b"\x03\x00\x00\xd4", composed[:0x40000])
               if match.start() % 4 == 0]
        assert len(smc) == 1, smc

        def psci_call(cpu, address, _size, _data):
            assert cpu.reg_read(UC_ARM64_REG_X0) == 0xc4000004
            assert cpu.reg_read(UC_ARM64_REG_X2) == 0
            assert unpack("I", cpu.mem_read(0x9830008, 4))[0] & 1
            affinity = cpu.reg_read(UC_ARM64_REG_X1)
            queried.append(affinity)
            cpu.reg_write(UC_ARM64_REG_X0, psci_status[affinity] & MASK64)
            cpu.reg_write(UC_ARM64_REG_PC, address + 4)

        arm.hook_add(UC_HOOK_CODE, psci_call, begin=smc[0], end=smc[0])
        expected_queries = []
        for core, status in psci_status.items():
            expected_queries.append(core)
            if status in (1, -1):
                expected_mpidrs.append(core)
                if len(expected_mpidrs) == cpu_limit:
                    break
    arm.emu_start(BASE, entry, timeout=25_000_000)
    _, _, log_size = unpack("III", arm.mem_read(RAMOOPS, 12))
    log = arm.mem_read(RAMOOPS + 12, log_size).decode("ascii")
    assert arm.reg_read(UC_ARM64_REG_PC) == entry, log
    if ufs_survey:
        assert ufs_reads == [(offset, 4) for offset in UFSHC_REGISTERS] and not ufs_writes
        for name, value in UFSHC_REGISTERS.values():
            assert f"natrium ufs: {name}={value:08x}\n" in log
        assert "natrium ufs: controller register survey complete\n" in log
        print("Verified all ten UFSHCI reads, no UFS register writes, and the XNU handoff")
    boot_args = arm.reg_read(UC_ARM64_REG_X0)
    assert boot_args == dt_pa + 0x10000
    assert unpack("Q", arm.mem_read(boot_args + 32, 8)) == (boot_args + 0x4000,)
    video = unpack("6Q", arm.mem_read(boot_args + 40, 48))
    kva, size = unpack("QI", arm.mem_read(boot_args + 96, 12))
    assert (kva + PHYS_BASE - VIRT_BASE) & MASK64 == dt_pa
    assert 0 < size <= 0x10000
    assert re.search(r"apple dt: size=\d+ overflow=0 depth_end=0", log)
    return_slot = re.search(rf"return slot at ([0-9a-f]+) checkpoint {checkpoint} slide ", log)
    assert return_slot, log
    slot = int(return_slot.group(1), 16)
    stub, configured_checkpoint, slide = unpack("QQQ", arm.mem_read(slot + 8, 24))
    assert BASE <= stub < BASE + 0x40000 and configured_checkpoint == checkpoint
    assert slide == (PHYS_BASE - VIRT_BASE) & MASK64
    tree = bytes(arm.mem_read(dt_pa, size))
    _, nodes, _ = read_node(tree, 0)
    _, chosen_children = nodes[b"chosen"]
    memmap, _ = chosen_children[b"memory-map"]
    cmdline = bytes(arm.mem_read(boot_args + 108, 608)).split(b"\0", 1)[0]
    if xnu_ufs:
        assert b"natrium_ufs_gpt=1" in cmdline.split()
        assert b"natrium ufs: XNU GPT diagnostic devices registered\0" not in composed[:0x40000]
        assert b"natrium ufs: XNU GPT diagnostic devices registered\n\0" in kernel
        assert "natrium gpt: begin" not in log
        print("Verified the XNU UFS boot argument and kernel diagnostic")
    if apfs_lba is not None:
        assert f"natrium_apfs_lba=0x{apfs_lba:08x}".encode() in cmdline.split()
        print(f"Verified APFS fixture boot argument at LUN 0 LBA {apfs_lba}")
    if natrium_rmi:
        assert b"natrium_rmi=1" in cmdline.split()
        assert b"natrium rmi: controller identified:" in kernel
        print("Verified the opt-in natrium RMI4 probe and its kernel handoff")
    _, cpu_nodes = nodes[b"cpus"]
    assert list(cpu_nodes) == [f"cpu{i}".encode() for i in range(len(expected_mpidrs))]
    for number, mpidr in enumerate(expected_mpidrs):
        cpu, _ = cpu_nodes[f"cpu{number}".encode()]
        assert unpack("I", cpu["reg"]) == (mpidr,)
        assert unpack("I", cpu["cpu-id"]) == (number,)
        assert cpu["state"] == (b"running\0" if number == 0 else b"waiting\0")
    assert [arg for arg in cmdline.split() if arg.startswith(b"cpus=")] == [
        f"cpus={len(expected_mpidrs)}".encode()
    ]
    if psci_status is not None:
        assert queried == expected_queries
        print(f"Verified PSCI queries {queried}, XNU CPU affinities {expected_mpidrs}")
        if watchdog_restored:
            assert unpack("I", arm.mem_read(0x9830008, 4)) == (0,)
            print("Verified APSS watchdog enabled for affinity queries and restored at XNU handoff")
    if ramdisk:
        assert unpack("QQ", memmap["RAMDisk"]) == (rd_pa, rd_size)
        assert arm.mem_read(rd_pa, rd_size) == ramdisk.ljust(rd_size, b"\0")
        assert b"rd=md0" in cmdline.split()
        limits = [arg for arg in cmdline.split() if arg.startswith(b"loader_return_after=")]
        assert len(limits) == 1 and limits[0] in (
            b"loader_return_after=90", b"loader_return_after=180", b"loader_return_after=360",
            b"loader_return_after=540")
        print(f"Verified {len(ramdisk)}-byte APFS image at {rd_pa:#x} and md0 boot arguments")
    else:
        assert "RAMDisk" not in memmap and b"rd=md0" not in cmdline.split()
    if expect_console:
        assert video == (0x84000000, 0, 4320, 1080, 1920, 32)
        flags = cmdline.split()
        assert b"-v" in flags
        assert [a for a in flags if a.startswith(b"console_screen=")] == [b"console_screen=1"]
        assert [a for a in flags if a.startswith(b"natrium_console=")] == [b"natrium_console=1"]
        assert arm.mem_read(0x84000000, 1080 * 1920 * 4) == bytes(1080 * 1920 * 4)
        assert b"_hakios_natrium_console_init\0" in kernel
        assert 0x83401000 + 1080 * 1920 * 3 <= video[0]
        assert video[0] + video[2] * video[4] <= 0x85800000
        print("Verified cleared XNU video buffer, console boot arguments and linked driver")
    else:
        assert not any(video)
    return tree, log


def read_node(data, offset):
    prop_count, child_count = unpack("II", data, offset)
    offset += 8
    props = {}
    for _ in range(prop_count):
        key = data[offset:offset + 32].split(b"\0", 1)[0].decode("ascii")
        size, = unpack("I", data, offset + 32)
        offset += 36
        assert key not in props and offset + size <= len(data)
        props[key] = data[offset:offset + size]
        offset += align(size, 4)
    children = {}
    for _ in range(child_count):
        child, descendants, offset = read_node(data, offset)
        children[child["name"].rstrip(b"\0")] = (child, descendants)
    return props, children, offset


def verify_bank(tree):
    _, children, end = read_node(tree, 0)
    assert end == len(tree) and b"options" in children
    chosen, _ = children[b"chosen"]
    for name, expected in (
        ("nvram-bank-size", 0x2000),
        ("nvram-bank-count", 1),
        ("nvram-current-bank", 0),
    ):
        assert chosen[name] == struct.pack("<I", expected)
    image = chosen["nvram-proxy-data"]
    assert len(image) == 0x2000
    assert unpack("II", image, 16) == (zlib.adler32(image[20:]), 1)
    for offset, signature, size, name in (
        (0, 0x5A, 0x20, b"nvram"),
        (0x20, 0x70, 0x1FE0, b"common"),
    ):
        sig, checksum, blocks, raw_name = unpack("BBH12s", image, offset)
        assert (sig, blocks * 16, raw_name) == (signature, size, name.ljust(12, b"\0"))
        total = sig + sum(image[offset + 2:offset + 16])
        assert checksum == (total - 1) % 255 + 1
    assert image[24:32] == bytes(8) and image[48:] == bytes(0x2000 - 48)
    print(f"Verified {len(tree)}-byte Apple DT and {len(image)}-byte CHRP bank")


if __name__ == "__main__":
    cli = argparse.ArgumentParser()
    cli.add_argument("image", type=Path)
    cli.add_argument("--console", action="store_true")
    cli.add_argument("--smp", action="store_true")
    cli.add_argument("--cpu-limit", type=int, choices=(2, 4), default=4)
    cli.add_argument("--checkpoint", type=int, default=0)
    cli.add_argument("--watchdog-restored", action="store_true")
    cli.add_argument("--ufs-survey", action="store_true")
    cli.add_argument("--xnu-ufs", action="store_true")
    cli.add_argument("--natrium-rmi", action="store_true")
    opts = cli.parse_args()
    image_path = opts.image
    composed, kernel, dtb, ramdisk = image_contents(image_path)
    scenarios = ({1: 1, 0x100: 1, 0x101: 1}, {1: 1, 0x100: 0, 0x101: -1},
                 {1: 2, 0x100: 0, 0x101: -2}) if opts.smp else (None,)
    for scenario in scenarios:
        tree, log = loader_handoff(composed, kernel, dtb, ramdisk, opts.console, scenario,
                                   opts.cpu_limit, opts.checkpoint, opts.watchdog_restored, opts.ufs_survey,
                                   xnu_ufs=opts.xnu_ufs, natrium_rmi=opts.natrium_rmi)
        verify_bank(tree)
    print(log, end="")
    print(f"SHA-256 {hashlib.sha256(image_path.read_bytes()).hexdigest()}")
