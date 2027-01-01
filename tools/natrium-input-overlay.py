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
