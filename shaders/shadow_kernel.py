"""Specialize complete 3x3 shadow kernels emitted by XenosRecomp for MP3."""
import re
import sys
from pathlib import Path


FETCH = re.compile(
    r"(?P<indent>^[ \t]*)(?P<dst>r\d+\.[xyzw]) = tfetch2D\("
    r"gShadowZSamplerDir_Texture2DDescriptorIndex, gShadowZSamplerDir_SamplerDescriptorIndex, "
    r"(?P<uv>r\d+\.[xyzw]{2}), float2\((?P<x>-?\d+), (?P<y>-?\d+)\), "
    r"gShadowZSamplerDir_InvTamano\)\.x;\n", re.MULTILINE
)
GRID = {(x, y) for x in (-1, 0, 1) for y in (-1, 0, 1)}


def specialize(group):
    taps = {(int(m['x']), int(m['y'])): m for m in group}
    if len(group) != 9 or taps.keys() != GRID or len({m['uv'] for m in group}) != 1:
        return None
    uv_register, channels = group[0]['uv'].split('.')
    destinations = {m['dst'] for m in group}
    if len(destinations) != 9 or any(uv_register + '.' + ch in destinations for ch in channels):
        return None
    axes = [m for (x, y), m in taps.items() if not (x and y)]
    corners = [(x, y, m) for (x, y), m in taps.items() if x and y]
    indent = group[0]['indent']
    # Preserve the nine original comparison weights. Each missing diagonal takes
    # its clockwise neighbour, giving each axis one extra vote and the centre one.
    cheap = ''.join(f"{indent}\t{m['dst']} = {taps[(x, 0) if x == y else (0, y)]['dst']};\n"
                    for x, y, m in corners)
    return (''.join(m[0] for m in axes) +
            indent + 'if (g_SpecConstants() & SPEC_CONSTANT_PCF_BARATO) {\n' +
            cheap + indent + '} else {\n' +
            ''.join('\t' + m[0] for _, _, m in corners) + indent + '}\n')


def optimize(source):
    groups = []
    for m in FETCH.finditer(source):
        if not groups or groups[-1][-1].end() != m.start():
            groups.append([])
        groups[-1].append(m)
    for group in reversed(groups):
        replacement = specialize(group)
        if replacement is not None:
            source = source[:group[0].start()] + replacement + source[group[-1].end():]
    return source


if __name__ == '__main__':
    for shader in sorted(Path(sys.argv[1]).glob('ps_*.hlsl')):
        original = shader.read_text()
        optimized = optimize(original)
        if optimized != original:
            shader.write_text(optimized)
            print(shader.stem)
