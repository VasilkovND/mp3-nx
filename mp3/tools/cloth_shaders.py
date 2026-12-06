"""Reproduce the TU6 ped vertex shaders as bound to Max's clothing declarations."""

import hashlib
from pathlib import Path
import struct
import sys


def build(folder):
    layout = Path(__file__).resolve().parents[1] / "containers" / "ped_fetches.txt"
    text = "\n".join(line for line in layout.read_text().splitlines() if not line.startswith("#"))
    for block in text.strip().split("\n\n"):
        header, *rows = block.splitlines()
        donor, load, original_hash, load_hash = header.split()
        source = folder / f"vs_{donor}.bin"
        output = folder / f"vs_ped_{load}.bin"
        if not source.exists():
            output.unlink(missing_ok=True)
            print(f"shaders: ped variant {load} unavailable (missing {source.name})")
            continue
        data = bytearray(source.read_bytes())
        if hashlib.sha256(data).hexdigest() != original_hash:
            raise ValueError(f"{source.name}: unexpected ped shader container")
        virtual_size = struct.unpack_from(">I", data, 4)[0]
        shader = struct.unpack_from(">I", data, 24)[0]
        offset, size = struct.unpack_from(">II", data, shader)
        code = virtual_size + offset
        previous, count = struct.unpack_from(">II", data, shader + 24)
        table = shader + 36 + previous * 4
        elements = struct.unpack_from(f">{count}I", data, table)
        original_code = bytes(data[code:code + size])
        relocation = {}
        for row in rows:
            before, after, *hex_words = row.split()
            before, after = int(before), int(after)
            if len(hex_words) != 3 or not (0 <= before < size // 12 and 0 <= after < size // 12):
                raise ValueError(f"{load}: invalid vertex fetch at {after}")
            start = code + after * 12
            donor_words = struct.unpack_from(">III", original_code, before * 12)
            bound = [word ^ int(mask, 16) for word, mask in zip(donor_words, hex_words)]
            struct.pack_into(">III", data, start, *bound)
            relocation[before] = after
        # The XDK can reorder fetches when binding a vertex declaration. Keep the
        # donor's semantic and manual-buffer ordinal with the instruction that
        # supplies the same shader register, including partial-register writes.
        declared = sorted(element & 0xFFF for element in elements)
        if sorted(relocation) != declared or sorted(relocation.values()) != declared:
            raise ValueError(f"{load}: captured fetches do not match the declaration")
        for i, element in enumerate(elements):
            address = relocation[element & 0xFFF]
            struct.pack_into(">I", data, table + i * 4, (element & ~0xFFF) | address)
        if hashlib.sha256(data[code:code + size]).hexdigest() != load_hash:
            raise ValueError(f"{load}: microcode differs from the ring capture")
        output.write_bytes(data)
        print(f"shaders: verified ped variant {load}")


if __name__ == "__main__":
    build(Path(sys.argv[1]))
