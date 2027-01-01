"""Wire the opt-in TD4722B7 probe into the pinned board initialization."""
from pathlib import Path
import sys

base = Path(sys.argv[1]) / "drivers/board"
path = base / "drivers.c"
text = path.read_text()
for anchor, addition in [('#include "log.h"', '#include "natrium_rmi_probe.h"'),
                         ('\ttouch_controller_init();', '\tnatrium_rmi_probe();')]:
    if text.count(anchor) != 1 or addition in text:
        raise ValueError("Unexpected board driver layout")
    start = text.index("\n", text.index(anchor))
    text = text[:start] + "\n" + addition + text[start:]
(base / "natrium_rmi_probe.h").write_bytes(Path(__file__).with_name("natrium-runtime-rmi.c").read_bytes())
path.write_text(text)

# A root-only diagnostic record never enters the input queue. Keep the
# existing root check and the validation of ordinary touch writes.
path = base / "input.c"
text = path.read_text()
anchor = "\t\tif (t.type < HAKIOS_TOUCH_DOWN || t.type > HAKIOS_BUTTON_UP) {"
if text.count(anchor) != 1 or text.index(anchor) < text.index("touch_write("):
    raise ValueError("Unexpected input writer")
trace = r'''		if (t.type == 0 && t.finger == 0x4e484f4d && t.time == 0 && t.x <= 32) {
			printf("natrium home trace: pid=%d stage=%u value=%u\n", proc_selfpid(), t.x, t.y);
			continue;
		}
'''
path.write_text(text.replace(anchor, trace + anchor))
