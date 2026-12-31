"""Apply the natrium-only handoff experiment to the pinned kernel patch set."""
from pathlib import Path
import re
import sys

path = Path(sys.argv[1]) / "kernel/patches/0002-platform-arm64.patch"
original = path.read_text()
section = "+++ b/osfmk/console/video_console.c\n"
if original.count(section) != 1 or "Finish an in-flight scroll" in original:
    raise SystemExit("Unexpected video console patch")
# gc_enable(FALSE) marks the console disabled before acquiring vcputc_lock.
# Normal verbose output, the ticket lock and its timeout stay intact.
extra = """@@ -1117,6 +1117,11 @@ gc_scroll_up(int num, unsigned int top, unsigned int bottom)
 \t\tjump = num * gc_buffer_columns;
 
 \t\tfor (row = top; row < bottom - num; row++) {
+\t\t\t/* Finish an in-flight scroll promptly when graphics takes over. */
+\t\t\tif (!__atomic_load_n(&gc_enabled, __ATOMIC_RELAXED)) {
+\t\t\t\tbreak;
+\t\t\t}
+
 \t\t\tindex = row * gc_buffer_columns;
 
 \t\t\tfor (column = 0; column < gc_buffer_columns; index++, column++) {
"""
head, tail = original.split(section)
video, separator, rest = tail.partition("diff --git ")
video = re.sub(r"(?m)^(@@ -\d+(?:,\d+)? \+)(\d+)", lambda m: m[1] + str(int(m[2])+5), video)
path.write_text(head + section + extra + video + separator + rest, newline="\n")
