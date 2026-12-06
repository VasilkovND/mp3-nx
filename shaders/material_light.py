"""Specialize the deferred ped and ped_skin NoDmg materials measured in chapter 2."""

import re
import sys
from pathlib import Path

from postfx_light import LITE, replace_once


SKIN = ("9c6ed64620074c86", "bc66d82ea39ae40a")
PED = ("8aaaf050049436d8", "a8e3fc00af043981")


def specialize(source, skin):
    # The translated PC can only be 0, 8 or 12. It branches once around
    # environment reflection and reconverges before block 12. Express that
    # branch directly so the GPU need not predicate every following block,
    # keep partially written registers live, or merge their old values.
    pattern = r"^\t\tif \(pc <= (\d+)\)\n\t\t\{\n(.*?)^\t\t\}"
    blocks = {int(i): body for i, body in re.findall(pattern, source, re.M | re.S)}
    last = 21 if skin else 19
    if list(blocks) != list(range(last + 1)):
        raise ValueError("unexpected block count in ped material")
    if " ".join(blocks[5].split()) != "if (!p0) { pc = 8; }" or blocks[7].strip() != "pc = 12;":
        raise ValueError("unexpected control flow in ped material")
    lightweight = ("".join(blocks[i] for i in range(5)) + "\n\t\t[branch] if (p0) {\n" + blocks[6]
                   + "\t\t} else {\n" + "".join(blocks[i] for i in range(8, 12)) + "\t\t}\n"
                   + "".join(blocks[i] for i in range(12, last + 1)))
    if "pc " in lightweight:
        raise ValueError("unexpected jump in the structured material")

    # Skip a sample only if its contribution is zero for this entire draw.
    # All four render-target exports, the lighting, normals and alpha test
    # still use the translated game instructions.
    skip_reflection = ("matMaterialColorScale.z == 0.0 || ColorCorrectTopAndPedReflectScale.w == 0.0"
                       " || !any(specMapReflectMask.xyz != 0.0)")
    lightweight = replace_once(lightweight, "p0 = -reflectivePower.x >= 0.0;",
                               f"p0 = -reflectivePower.x >= 0.0 || {skip_reflection};")
    sample = next(line for line in lightweight.splitlines() if " = tfetch3D(VolumeSampler_" in line)
    dest = "r7.xyz" if skin else "r7.xyw"
    if not sample.strip().startswith(dest + " = "):
        raise ValueError("unexpected volume sample output")
    lightweight = replace_once(lightweight, sample, f"\t\t\t[branch] if (any(detailSettings.xy != 0.0)) {{\n"
                               f"\t{sample}\n\t\t\t}} else {{\n\t\t\t\t{dest} = 0.5;\n\t\t\t}}")
    start = "\tuint pc = 0;"
    return replace_once(source, start, f"\tif {LITE} {{\n{lightweight}\t}}\n{start}")


if __name__ == "__main__":
    for key in SKIN + PED:
        path = Path(sys.argv[1]) / f"ps_{key}.hlsl"
        if path.exists():
            path.write_text(specialize(path.read_text(), key in SKIN))
            print(path.stem)
