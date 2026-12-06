"""Rebuild the bound TU6 HUD vertex shader from local shader-create dumps."""
import hashlib
from pathlib import Path
import struct
import sys

HUD_SHA256 = "5a9ed20fef51b600c0350716a1f2489538e27a2401f3cc8a5dabb35a3a521fdf"


def build(folder):
    header = folder / "vs_26f004a300aec3bf.bin"
    program = folder / "vs_3cd51347b7bd77b4.bin"
    output = folder / "vs_9d29d43d5301b96c.bin"
    if not header.is_file() or not program.is_file():
        for cached in (output, Path(__file__).resolve().parents[1] / "containers" / output.name):
            if cached.is_file():
                result = cached.read_bytes()
                if hashlib.sha256(result).hexdigest() == HUD_SHA256:
                    if cached != output:
                        output.write_bytes(result)
                    return
        raise SystemExit(f"HUD shader requires {header.name} and {program.name} from the local TU6 dumps")

    donor = header.read_bytes()
    shader_offset = struct.unpack_from(">I", donor, 24)[0]
    prefix = bytearray(donor[:shader_offset])
    data = program.read_bytes()
    start, size = struct.unpack_from(">II", data, 4)
    code = bytearray(data[start:start + size])
    # Bind POSITION, TEXCOORD and COLOR to the HUD's interleaved vertex stream.
    for slot, binding, offset in ((3, 0x00393000, 0), (4, 0x00253000, 7), (5, 0x00060002, 6)):
        at = slot * 12 + 4
        fmt, address = struct.unpack_from(">II", code, at)
        struct.pack_into(">II", code, at, fmt | binding, address | (offset << 8) | 9)

    # The HUD declaration exports three interpolators. Keep the donor's symbol and constant tables.
    layout = (0, len(code), 0x210002, 0, 0, 0x1863, 1, 3, 3, 0x290,
              3, 0x5004, 0x9005, 0x3050, 0x13151, 0x23252, 0x1008, 0x1009, 0x100A)
    decl = struct.pack(">19I20x", *layout)
    struct.pack_into(">II", prefix, 4, len(prefix) + len(decl), len(code))
    result = prefix + decl + code
    if hashlib.sha256(result).hexdigest() != HUD_SHA256:
        raise ValueError("HUD shader inputs do not match the verified TU6 layout")
    output.write_bytes(result)


if __name__ == "__main__":
    build(Path(sys.argv[1]))
