"""Inspect ARM64 call sites in the contiguous portions of the local iOS 16.5 cache."""
import mmap
import re
import struct
import sys
from pathlib import Path
import capstone

def inspect(data, sites):
    maps = []
    # Some APFS extents break the subcache's apparent physical continuity.
    # Prefer verified Mach-O headers for text and local selector stubs.
    for pos, base in ((0x28d63000, 0x1a7aeb000), (0x31f8b000, 0x1b0c96000),
                      (0x45877000, 0x1c44cb000)):
        if data[pos:pos+4] != b'\xcf\xfa\xed\xfe' or struct.unpack_from('<Q', data, pos+56)[0] != base:
            raise ValueError("Unexpected iOS 16.5 cache layout")
        size = struct.unpack_from('<Q', data, pos+64)[0]
        maps.append((base, base+size, pos-base))
    for match in re.finditer(b'dyld_v1   arm64\0', data):
        pos = match.start()
        if pos % 4096:
            continue
        off, count = struct.unpack_from('<II', data, pos+16)
        if count > 32 or off+32*count > 4096:
            continue
        for j in range(count):
            addr, size, fileoff = struct.unpack_from('<QQQ', data, pos+off+32*j)
            maps.append((addr, addr+size, pos+fileoff-addr))

    def read(addr, size):
        for lo, hi, delta in maps:
            if lo <= addr and addr+size <= hi:
                return data[addr+delta:addr+delta+size]
        return b''

    def ptr(addr):
        return int.from_bytes(read(addr, 8), 'little') & 0x7ffffffff

    def string(addr):
        value = read(addr, 160).split(b'\0')[0]
        return value.decode('ascii') if value.isascii() and value.isalnum() or re.fullmatch(rb'[ -~]{2,159}',value) else ''

    cs = capstone.Cs(capstone.CS_ARCH_ARM64, 0)
    def dis(start, size):
        return cs.disasm(read(start, size), start)

    for site in sites:
        for ins in dis(site-100, 116):
            comment = ''
            if ins.mnemonic == 'bl':
                target = int(ins.op_str[1:], 16)
                stub = list(dis(target, 8))
                if len(stub)==2 and stub[0].mnemonic=='adrp' and stub[0].op_str.startswith('x1, ') and stub[1].mnemonic=='ldr':
                    page = int(stub[0].op_str.split('#')[1], 16)
                    offset = re.search(r'#(0x\w+|\d+)', stub[1].op_str)
                    comment = string(ptr(page + (int(offset[1], 0) if offset else 0)))
            print(f'{ins.address:x} {ins.mnemonic} {ins.op_str} {comment}')

if __name__ == '__main__':
    with Path(__file__).with_name('ios165-os-cryptex-verified.dmg').open('rb') as f:
        with mmap.mmap(f.fileno(), 0, access=mmap.ACCESS_READ) as data:
            inspect(data, [int(x, 0) for x in sys.argv[1:]])
