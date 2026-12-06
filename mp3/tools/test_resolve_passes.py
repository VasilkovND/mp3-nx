#!/usr/bin/env python3
"""Verify Switch resolve shaders using the repository GLSL."""
import argparse
from pathlib import Path
import random
import re
import shutil
import struct
import subprocess
import tempfile

DEKO = Path(__file__).resolve().parents[2] / "sdk/src/x360/deko"


def shader(file, name):
    text = (DEKO / file).read_text()
    return re.search(rf'{name} = R"\((.*?)\)";', text, re.S)[1]


def verify_byte_pairs():
    # Simulate each RGBA8 UNORM channel rounded to float32 before reading it.
    def f32(x):
        return struct.unpack("<f", struct.pack("<f", x))[0]

    sampled = [round(f32(f32(i / 255.0) * 255.0)) for i in range(256)]
    assert sampled == list(range(256))
    for bits in range(65536):
        lo, hi = sampled[bits & 255], sampled[bits >> 8]
        signed = lo + (hi - 256 * (hi >= 128)) * 256
        reference = int.from_bytes(bits.to_bytes(2, "little"), "little", signed=True)
        assert signed == reference
        assert struct.pack("<e", max(f32(signed / 32767), -1) * 32) == struct.pack(
            "<e", max(f32(reference / 32767), -1) * 32)


def verify_tiles():
    for pitch in range(1, 1025):
        inverse = ((1 << 21) + pitch - 1) // pitch
        assert 2047 * inverse < (1 << 32)
        assert all((tile * inverse) >> 21 == tile // pitch for tile in range(2048))

    # Wrapped bases, partial spans, discard and aligned whole rows.
    rng = random.Random(107)
    for aligned in (False, True):
        for _ in range(10000):
            dp = rng.randrange(1, 65)
            sp = dp if aligned else rng.randrange(1, 65)
            base = rng.randrange(2048)
            rowoff = rng.randrange(0, 2048 // dp)
            source = (base - rowoff * dp) % 2048 if aligned else rng.randrange(2048)
            start = 0 if aligned else rng.randrange(2048)
            length = (rng.randrange(1, 2048 // dp - rowoff + 1) * dp
                      if aligned else rng.randrange(1, 2049))
            x = rng.randrange(dp * 80)
            y = rng.randrange(length // dp * 16) if aligned else rng.randrange(720)
            tile = (base + y // 16 * dp + x // 80) % 2048
            relative = (tile - source) % 2048
            refrow, refcol = divmod(relative, sp)
            expected = (refcol * 80 + x % 80, refrow * 16 + y % 16)
            if (tile - base - start) % 2048 >= length:
                expected = None
            if aligned:
                actual = (x, y + rowoff * 16)
            elif ((tile - base - start) & 2047) >= length:
                actual = None
            else:
                row = relative * (((1 << 21) + sp - 1) // sp) >> 21
                actual = ((relative - row * sp) * 80 + x % 80, row * 16 + y % 16)
            assert actual == expected


def verify_aligned_depth():
    # Compare the new per-axis scale and signed row offset with integer sample coordinates.
    grids = [(1, 1), (1, 2), (2, 2)]
    for dx, dy in grids:
        for sx, sy in grids:
            for delta in (-64, -16, 0, 16, 64):
                for pixel in range(129):
                    assert pixel * (2 * dx // sx) >> 1 == pixel * dx // sx
                    assert (pixel * (2 * dy // sy) >> 1) + delta // sy == (pixel * dy + delta) // sy


def verify_hdr(generic, specialized):
    offsets = [(0, 0)] + [(int(x), int(y)) for x, y in re.findall(
        r'texelFetchOffset\(origen, p, 0, ivec2\((\d+), (\d+)\)\)', specialized)]
    assert offsets == [(0, 0), (1, 0), (0, 1), (1, 1)]
    for expression in ("vec4(31.875, 31.875, 31.875, 1.0)",
                       "vec4(greaterThan(t, vec4(0.0))) * min(t,",
                       "* 0.25 * copia.escala"):
        assert expression in generic and expression in specialized
    assert "p *= 2;" in generic
    assert "(ivec2(gl_FragCoord.xy) + copia.desplazamiento.xy) * 2" in specialized
    for origin in ((0, 0), (1, 9), (24, 40)):
        for destination in ((0, 0), (3, 5), (11, 12)):
            for x, y in ((0, 0), (479, 269), (7, 18)):
                frag = (x + destination[0], y + destination[1])
                p = tuple(2 * (f + o - d) for f, o, d in zip(frag, origin, destination))
                assert [(p[0] + i, p[1] + j) for i, j in offsets] == [
                    (2 * (x + origin[0]) + i, 2 * (y + origin[1]) + j)
                    for j in range(2) for i in range(2)]


def compile_shaders(uam, sources):
    with tempfile.TemporaryDirectory() as tmp:
        shader_file, raw, tgsi = [Path(tmp) / s for s in ("copy.frag", "raw", "tgsi")]
        for name, source in sources.items():
            shader_file.write_text(source)
            subprocess.run([uam, "-s", "frag", "-r", raw, "-t", tgsi, shader_file],
                           check=True, stdout=subprocess.DEVNULL)
            ops = len(re.findall(r"^\s*\d+: ", tgsi.read_text(), re.M))
            print(f"{name}: {raw.stat().st_size} bytes Maxwell, {ops} TGSI instructions")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--uam", default=shutil.which("uam") or "/opt/devkitpro/tools/bin/uam")
    args = parser.parse_args()
    generic = shader("destinos.cpp", "kFsCopia7e3")
    hdr = shader("destinos.cpp", "kFsReduccion7e3")
    shared = shader("edram.cpp", "kFsEdramComun")
    edram = shader("edram.cpp", "kFsRgba8ARg16_1x")
    verify_byte_pairs()
    verify_tiles()
    verify_aligned_depth()
    verify_hdr(generic, hdr)
    compile_shaders(args.uam, {
        "R8 color copy": "#version 460\n#define SOLO_ROJO\n#define FACTOR 1.0\n"
                         + shader("destinos.cpp", "kFsCopiaDirecta"),
        "HDR reference": generic, "HDR 2x2": hdr,
        "EDRAM reference": shared + "#define UNA_MUESTRA\n#define RGBA8_A_RG16\n"
                           + shader("edram.cpp", "kFsEdramColor"),
        "EDRAM RGBA8 to RG16": shared + edram,
        "EDRAM aligned depth": shared + "#define FILAS_Z\n" + shader("edram.cpp", "kFsEdramProfundidad"),
        "EDRAM zero": shared + "#define UNA_MUESTRA\n#define REINTERPRETAR_CERO\n"
                      + shader("edram.cpp", "kFsEdramColor")})
    print("All copy specialization checks passed.")
