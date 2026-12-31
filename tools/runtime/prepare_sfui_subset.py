from pathlib import Path
import hashlib
import json
from fontTools import subset
from fontTools.ttLib import TTFont
from fontTools.varLib.instancer import instantiateVariableFont

path = "System/Library/Fonts/CoreUI/SFUI.ttf"
source = Path("ios165-font-source") / path
digest = hashlib.sha256(source.read_bytes()).hexdigest()
assert digest == json.loads(Path("ios165-font-files.json").read_text())[path]
font = TTFont(source, recalcTimestamp=False)
points = set(range(32, 127)) | {160, 0x2026, 0x202f, 0x2212} | set(range(0x2010, 0x201e))
opts = subset.Options()
opts.name_IDs = ["*"]
opts.hinting = False
opts.layout_features = ["kern", "tnum"]
opts.drop_tables.extend(["MERG", "meta", "trak"])
selection = subset.Subsetter(options=opts)
selection.populate(unicodes=points)
selection.subset(font)
instantiateVariableFont(font, {"wdth":100, "GRAD":400, "opsz":28}, inplace=True)
target = Path("ios165-sfui-latin.ttf")
font.save(target)
result = TTFont(target, checkChecksums=2)
assert set(range(32, 127)) <= result.getBestCmap().keys()
assert [a.axisTag for a in result["fvar"].axes] == ["wght"]
names = {result["name"].getDebugName(i.postscriptNameID) for i in result["fvar"].instances}
assert {".SFUI-Regular", ".SFUI-Bold", ".SFUI-Semibold"} <= names and len(names) == 9
for key in result.keys()[1:]:
    result[key]
proof = {"source":digest, "subset":hashlib.sha256(target.read_bytes()).hexdigest()}
Path("ios165-sfui-latin.json").write_text(json.dumps(proof))
print(target.stat().st_size, proof, sorted(names))
