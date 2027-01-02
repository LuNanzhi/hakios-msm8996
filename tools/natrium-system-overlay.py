"""Add a second read-only FIEMAP volume and mount it before the OS cryptex."""
from pathlib import Path
import sys

base = Path(sys.argv[1])
driver = base / "drivers/board/natrium_ufs_gpt.c"
init = base / "tools/qemu-init/natrium_smoke.c"

def replace(s, old, new):
    if s.count(old) != 1:
        raise ValueError(f"Unexpected source near {old}")
    return s.replace(old, new)

s = driver.read_text()
row = '\t{ 0, 2, "userdata", "natrium-apfs", 0, 0, NAT_UFS_BLOCK },'
s = replace(s, row, row + '\n' + row.replace("natrium-apfs", "natrium-system"))
s = replace(s, "static struct nat_ufs_apfs_map nat_apfs_map;",
            "static struct nat_ufs_apfs_map nat_maps[2];")
a = s.index("nat_ufs_find_apfs(unsigned i)")
b = s.index("nat_ufs_apfs_lba(uint32_t logical", a)
part = s[a:b].replace("nat_apfs_map.", "map->").replace("sizeof(nat_apfs_map)", "sizeof(*map)").replace("&nat_apfs_map,", "map,")
part = replace(part, "\tDTEntry chosen;", """\tunsigned index = i - NAT_UFS_APFS_MINOR;
\tif (index > 1) return false;
\tstruct nat_ufs_apfs_map *map = &nat_maps[index];
\tDTEntry chosen;""")
part = replace(part, '"natrium-ufs-apfs"', 'index ? "natrium-ufs-system" : "natrium-ufs-apfs"')
part = replace(part, '"NATAPFS1"', 'index ? "NATSYS01" : "NATAPFS1"')
part = replace(part, "\t\ttotal += count;", """\t\t/* No two logical ranges may alias, even across volumes. */
\t\tfor (unsigned m = 0; m <= index; m++) {
\t\t\tif (m != index && !nat_ufs_partitions[NAT_UFS_APFS_MINOR + m].blocks) return false;
\t\t\tunsigned end = m == index ? j : nat_maps[m].count;
\t\t\tfor (unsigned k = 0; k < end; k++) {
\t\t\t\tuint64_t prev = nat_maps[m].extents[k].start;
\t\t\t\tif (prev < (uint64_t)lba + count && lba < prev + nat_maps[m].extents[k].blocks) return false;
\t\t\t}
\t\t}
\t\ttotal += count;""")
s = s[:a] + part + s[b:]
s = replace(s, "nat_ufs_apfs_lba(uint32_t logical", "nat_ufs_apfs_lba(const struct nat_ufs_apfs_map *map, uint32_t logical")
s = s.replace("nat_apfs_map.", "map->").replace("i == NAT_UFS_APFS_MINOR", "i >= NAT_UFS_APFS_MINOR")
s = replace(s, "nat_ufs_apfs_lba(logical,", "nat_ufs_apfs_lba(&nat_maps[i - NAT_UFS_APFS_MINOR], logical,")
if "nat_apfs_map" in s or s.count("i >= NAT_UFS_APFS_MINOR") != 2:
    raise ValueError("Incomplete volume selection")
t = init.read_text()
anchor = '\tstatic const char mountpoint[] = "/System/Cryptexes/OS";'
t = replace(t, anchor, '''\tif (marker("/etc/natrium-system-volume")) {
\t\tlong rc = syscall6(SYS_mount, (long)"apfs", (long)"/System", 1 /* MNT_RDONLY */,
\t\t    (long)"/dev/natrium-system", 0, 0);
\t\tif (!report("UFS System mount", rc)) return rc;
\t\tif (!marker("/System/Library/xpc/launchd.plist") ||
\t\t    !marker("/System/Library/CoreServices/SpringBoard.app/SpringBoard") ||
\t\t    !marker("/usr/share/icu/icudt70l.dat") || !marker("/usr/share/langid/langid.inv")) rc = -EIO;
\t\tif (!report("UFS System resources", rc)) return rc;
\t}
''' + anchor)
driver.write_text(s)
init.write_text(t)
