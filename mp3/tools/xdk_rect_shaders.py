#!/usr/bin/env python3
"""Wrap TU6's inline Direct3D rectangle shaders from the local loaded XEX image."""

import hashlib
import struct
import sys
from pathlib import Path


def container(code: bytes, vertex: bool) -> bytes:
    # ShaderContainer, then VertexShader/PixelShader (XenosRecomp/shader.h).
    # No CTAB or defaults. Export 0 connects to PS r0 through COLOR0.
    color0 = 10
    header = [0, len(code), 0, 0xFF00, 0, 1 << 5]
    if vertex:
        # Instruction 3 fetches float3 POSITION0, 4 fetches float4 COLOR0.
        header.extend([0, 2, 0, 3, (color0 << 12) | 4, color0 << 4])
    else:
        header.extend([0, 1, color0 << 4])  # writes render target 0
    words = [0x102A1100 | vertex, (9 + len(header)) * 4, len(code), 0, 0, 0, 36, 0, 0, *header]
    return struct.pack(f">{len(words)}I", *words) + code


def extract(image: Path, output: Path) -> None:
    # Location and digest of each *actual* ring load, including its length.
    # These are adjacent data arrays in TU6, outside the game's shader containers.
    programs = [
        ("ps_xdk_rect.bin", 0x130538, 36, "9d4a64e81064abb794c5cba3642feda86a5a1e6b75a13cd4c4d7917bea83e01e"),
        ("vs_xdk_rect.bin", 0x130560, 108, "abfec28e9858fd1b9b27afd527f08421c38f288e9333cc7fc10d6391ac190fa9"),
    ]
    pair = {}
    if image.is_file():
        with image.open("rb") as source:
            for name, offset, size, digest in programs:
                source.seek(offset)
                code = source.read(size)
                if hashlib.sha256(code).hexdigest() != digest:
                    break
                pair[name] = container(code, name.startswith("vs_"))
    if len(pair) != len(programs):
        for name, *_ in programs:
            (output / name).unlink(missing_ok=True)
        print("shaders: TU6 inline rectangle pair unavailable in this image")
        return
    for name, data in pair.items():
        (output / name).write_bytes(data)
    print("shaders: verified both TU6 inline rectangle programs")


if __name__ == "__main__":
    extract(Path(sys.argv[1]), Path(sys.argv[2]))
