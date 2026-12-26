"""Report CA requests even when an earlier logd regression check fails."""
import re
import sys
import struct
import hashlib
from bisect import bisect_right
from pathlib import Path

# ARM64 return addresses after direct calls to imported stubs, not function names.
HELPER_RETURNS = {
    0x27c8: "os_trace_writev", 0x280c: "os_trace_write", 0x2880: "os_trace_write",
    0x2b78: "readdir", 0x2bc8: "os_trace_mmap_at", 0x2ed8: "os_trace_mmap_at",
    0x37a8: "fts_read", 0x38b0: "fts_read", 0x3958: "openat", 0x3dc4: "os_trace_writev",
    0x3f1c: "fsetattrlist", 0x406c: "fsetxattr", 0x42ac: "fsync", 0x42c8: "renameat",
    0x5014: "dyld_shared_cache_for_each_image", 0x5208: "dyld_shared_cache_for_each_image",
    0x519c: "os_trace_writev", 0x5274: "os_trace_writev",
    0x5554: "dyld_image_for_each_segment_info", 0x5594: "dyld_image_for_each_section_info",
    0x57a4: "dyld_image_for_each_section_info", 0x5874: "dyld_image_content_for_section",
    0x594c: "os_trace_write", 0x6370: "os_trace_write", 0x63fc: "fsync", 0x6434: "rename",
}


def cache_images():
    path = Path(__file__).parent / "ios165-cache-index/dyld_shared_cache_arm64"
    if not path.is_file():
        return {}
    index = path.read_bytes()
    offset, count = struct.unpack_from("<II", index, 0x1c0)
    images = {}
    for n in range(count):
        addr, name = struct.unpack_from("<Q16xI", index, offset + n * 32)
        images[addr] = index[name:index.index(b"\0", name)].decode().split("/")[-1]
    return images


def helper_functions():
    """Read LC_FUNCTION_STARTS from the matching local ARM64 executable."""
    binary = Path(__file__).parent / "ios165-next-services/usr/libexec/logd_helper"
    if not binary.is_file():
        return
    data = binary.read_bytes()
    if hashlib.sha256(data).hexdigest() != "f7df7e9871dfcc15fcdaf810d82d260f33034af86550cee0f77ac14617c9313b":
        return
    pos = 32
    for _ in range(struct.unpack_from("<I", data, 16)[0]):
        cmd, size = struct.unpack_from("<II", data, pos)
        if cmd == 0x26:
            off, length = struct.unpack_from("<II", data, pos + 8)
            address = delta = shift = 0
            for byte in data[off:off+length]:
                delta |= (byte & 127) << shift
                if byte & 128:
                    shift += 7
                    continue
                if not delta:
                    return
                address += delta
                yield address
                delta = shift = 0
            return
        pos += size


def stacks(text):
    images = cache_images()
    starts = sorted(images)
    active = None
    for line in text.splitlines():
        header = re.search(r"hakios: stacks of (\S+) \(slide ([a-f0-9]+)\)", line)
        if header:
            active, slide = header[1], int(header[2], 16)
            base = None
            functions = list(helper_functions()) if active == "logd_helper" else []
            continue
        if not active:
            continue
        if line.startswith("---"):
            active = None
            continue
        image = re.search(r"hakios:   image ([a-f0-9]+) /usr/libexec/(\w+)", line)
        if image and image[2] == active:
            base = int(image[1], 16)
            continue
        thread = re.search(r"hakios:   thread (\w+) pc (\w+) lr (\w+):([ a-f0-9]*)", line)
        if not thread or (active == "backboardd" and not thread[4].strip()):
            continue
        chain = []
        for depth, raw in enumerate([thread[2], thread[3], *thread[4].split()]):
            runtime = int(raw, 16)
            if base and base <= runtime < 0x180000000:
                offset = runtime - base
                idx = bisect_right(functions, offset) - 1
                fn = f" (fn {functions[idx]:#x}+{offset-functions[idx]:#x})" if idx >= 0 else ""
                if functions and depth and offset in HELPER_RETURNS:
                    fn += f" [return from {HELPER_RETURNS[offset]}]"
                chain.append(f"{active}+{offset:#x}{fn}")
                continue
            addr = runtime - slide
            i = bisect_right(starts, addr) - 1
            if i < 0 or addr - starts[i] >= 0x4000000:
                chain.append("runtime:0x" + raw)
            else:
                chain.append(f"{images[starts[i]]}+{addr-starts[i]:#x}")
        print(active, "thread", int(thread[1], 16), " ".join(chain))
        if active == "backboardd":
            active = None


def summarize(path):
    text = path.read_text(errors="replace")
    print(path.name)
    faults = {}
    for pid, sig, pc, lr, slide in re.findall(
            r"hakios: crash SpringBoard\[(\d+)\] signal (\d+) pc ([a-f0-9]+) lr ([a-f0-9]+) .*?slide ([a-f0-9]+)", text):
        key = (sig, int(pc, 16) - int(slide, 16), int(lr, 16) - int(slide, 16))
        faults.setdefault(key, set()).add(int(pid))
    for (sig, pc, lr), pids in faults.items():
        print(f"SpringBoard signal {sig} unslid PC {pc:#x} LR {lr:#x} PIDs", sorted(pids))
    print("fresh log markers confirmed", "natrium smoke: fresh log directories marked PASS" in text)
    print("logd_helper sampled PIDs", sorted(set(re.findall(r"process pid=(\d+) name=logd_helper\b", text))))
    print("logd_helper CPU warnings", len(re.findall(r"process logd_helper\[\d+\].*caught burning CPU", text)))
    for sample in ("early", "late"):
        marker = f"natrium smoke: {sample} process sample"
        if marker not in text:
            print(sample, "not captured")
            continue
        block = text.split(marker, 1)[1].split("natrium smoke: notifyd timezone", 1)[0]
        print(sample, "backboardd", re.findall(r"process pid=(\d+) name=backboardd\b", block))
        print(sample, "container manager", re.findall(r"process pid=(\d+) name=containermanage\w*", block))
        print(sample, "runningboardd", re.findall(r"process pid=(\d+) name=runningboardd\b", block))
        print(sample, "SpringBoard", re.findall(r"process pid=(\d+) name=SpringBoard\b", block))
    for label, pattern in (
        ("HID opened", r"backboardd\[(\d+):\d+\].*HID system open ready"),
        ("window server ready", r"backboardd\[(\d+):\d+\].*window server ready"),
        ("startup complete", r"backboardd\[(\d+):\d+\].*startup complete"),
        ("handshake succeeded", r"backboardd\[(\d+):\d+\].*Handshake succeeded"),
        ("handshake failed", r"backboardd\[(\d+):\d+\].*Handshake failed"),
        ("runningboardd crash", r"hakios: crash runningboardd\[(\d+)\]"),
        ("runningboardd signal exit", r"exec: runningboardd\[(\d+)\] ends by signal"),
        ("SpringBoard crash", r"hakios: crash SpringBoard\[(\d+)\]"),
        ("FrontBoard services initialized", r"SpringBoard\[(\d+):\d+\].*FBSServiceMilestoneServicesInitialized"),
        ("migration check-in requested", r"SpringBoard\[(\d+):\d+\].*_checkIn: \(waits for migration:YES\)"),
        ("migration completed", r"SpringBoard\[(\d+):\d+\].*FBSServiceMilestoneDataMigrationCompleted"),
        ("FrontBoard initialized", r"SpringBoard\[(\d+):\d+\].*FBSServiceMilestoneFrontBoardInitialized"),
        ("main display connected", r"SpringBoard\[(\d+):\d+\].*root display connected Main"),
        ("live rendering skipped with backlight off", r"SpringBoard\[(\d+):\d+\].*because backlight state is Off"),
        ("renderer requested", r"SpringBoard\[(\d+):\d+\].*name=com\.apple\.springboard\.SBRendererService\b"),
        ("renderer log", r"\bSBRendererService\[(\d+):\d+\]"),
        ("render request decode failure", r"SBRendererService\[(\d+):\d+\].*Exception caught during decoding of received selector renderRequest:reply:"),
        ("nil dictionary value", r"SpringBoard\[(\d+):\d+\].*attempt to insert nil object from objects\[0\]"),
        ("RunningBoard guard exception", r"\[runningboardd:(\d+)\] EXC_GUARD AST"),
        ("renderer sampled", r"process pid=(\d+) name=SBRendererServi\w*"),
        ("missing renderer executable", r"SBRendererService \[(\d+)\].*Missing executable detected"),
        ("renderer signal exit", r"exec: SBRendererServi\w*\[(\d+)\] ends by signal"),
        ("lsd sampled", r"process pid=(\d+) name=lsd\b"),
        ("lsd signal exit", r"exec: lsd\[(\d+)\] ends by signal"),
        ("LaunchServices store unavailable", r"SpringBoard\[(\d+):\d+\].*LaunchServices: connection invalid while copying server store"),
        ("nil set removal", r"SpringBoard\[(\d+):\d+\].*removeObject:\]: object cannot be nil"),
        ("missing datamigrator executable", r"com\.apple\.datamigrator \[(\d+)\].*Missing executable detected"),
        ("datamigrator crash", r"hakios: crash (?:com\.apple\.)?datam\w*\[(\d+)\]"),
        ("SpringBoard signal exit", r"exec: SpringBoard\[(\d+)\] ends by signal"),
        ("logd crash", r"hakios: crash logd\[(\d+)\]"),
        ("event configuration error", r"backboardd\[(\d+):\d+\].*error reading /System/Library/BackBoard/EventProcessorConfiguration"),
        ("container lookup failed", r"backboardd\[(\d+):\d+\].*Error getting shared system container"),
        ("nil URL path", r"backboardd\[(\d+):\d+\].*initFileURLWithPath:.*nil str"),
        ("backboardd crash", r"hakios: crash backboardd\[(\d+)\]"),
        ("container manager crash", r"hakios: crash containermanage\w*\[(\d+)\]"),
        ("analyticsd crash", r"hakios: crash analyticsd\[(\d+)\]"),
    ):
        print(label, "observed PIDs", sorted(set(re.findall(pattern, text)), key=int))
    layers = set(re.findall(r"MiniIOMobileFramebuffer: swap (\d+) layer \d+: surface ([1-9]\d*) \(", text))
    print("framebuffer layer records (swap, surface)", sorted(layers))
    for mode in ("ca-display", "ca-context", "display", "graphics", "ca-display-late", "ca-context-late"):
        start = re.search(rf"natrium graphics: start {mode} pid=(\d+)", text)
        if not start:
            print(mode, "not started or missing log")
            continue
        pid = start[1]
        signal = re.search(rf"natrium-graphics-probe\[{pid}\] ends by signal (\d+)", text)
        status = re.search(rf"natrium prefs hook: {mode} (exit=-?\d+|timeout)", text)
        print(mode, pid, status[1] if status else "no exit", "signal", signal[1] if signal else "-")
    for line in text.splitlines():
        if any(s in line for s in ("natrium CA:", "opened by backboardd", "burning CPU!",
                                    "actual recent usage:", "crash backboardd[", "panic(")):
            print(line[:240])
    for match in re.finditer(r"process logd_helper\[(\d+)\] thread (\d+) caught burning CPU![^\n]*\n[^\n]*\n[^\n]*Thread lifetime cpu usage ([\d.]+)s, \(([\d.]+) user, ([\d.]+) sys\)", text):
        print("logd_helper PID", match[1], "thread", match[2], "CPU seconds", match[3],
              "user", match[4], "kernel", match[5])
    stacks(text)


if __name__ == "__main__":
    for arg in sys.argv[1:]:
        summarize(Path(arg))
