"""Reject the broken ps2-packer zero-fill loop shipped in some toolchains.

Its inline-assembly operands alias the cursor and end pointer. It clears one
byte beyond the requested range and leaves the zero tail untouched. This can
corrupt newlib's _impure_ptr when launching over the cube texture cache.
Rebuild the LZMA stub from current ps2dev/ps2-packer source to repair the tool.
"""
from pathlib import Path
import lzma
import struct
import sys


def check(path):
    data = Path(path).read_bytes()
    if data[:6] != b"\x7fELF\x01\x01":
        raise ValueError(f"Not a little-endian ELF32 file: {path}")
    broken_loop = struct.pack("<4I", 0xA0400000, 0x0042182B,
                              0x1460FFFA, 0x24420001)
    if broken_loop in data:
        raise ValueError(
            f"{path}: ps2-packer has a broken zero-fill stub; rebuild its "
            "LZMA stub from https://github.com/ps2dev/ps2-packer before shipping.")
    header = struct.unpack_from("<16sHHIIIIIHHHHHH", data)
    loads = []
    for index in range(header[10]):
        ph = struct.unpack_from("<8I", data, header[5] + index * header[9])
        if ph[0] == 1:
            loads.append(ph)

    def at(address, size):
        for ph in loads:
            offset = address - ph[2]
            if 0 <= offset and offset + size <= ph[4]:
                return data[ph[1] + offset:ph[1] + offset + size]
        raise ValueError(f"{path}: packed data lies outside the ELF segments")

    # The standard ps2-packer startup stores the signature and packed-data
    # pointer immediately before its entry point. Other compressors are not
    # decoded here; the broken-stub check above still applies to them.
    signature, packed = struct.unpack("<2I", at(header[4] - 28, 8))
    if signature != 0x414D5A4C:
        return
    _, count = struct.unpack("<2I", at(packed, 8))
    position = packed + 8
    for _ in range(count):
        original, zeroes, destination, size = struct.unpack("<4I", at(position, 16))
        compressed = at(position + 16, size)
        props = compressed[0]
        filters = [{"id": lzma.FILTER_LZMA1, "lc": props % 9,
                    "lp": props // 9 % 5, "pb": props // 45,
                    "dict_size": struct.unpack_from("<I", compressed, 1)[0]}]
        restored = lzma.decompress(compressed[5:], format=lzma.FORMAT_RAW, filters=filters)
        if len(restored) != original:
            raise ValueError(f"{path}: packer declares {original} bytes but stores "
                             f"{len(restored)}; rebuild the packer executable too")
        position = (position + 16 + size + 3) & ~3


if __name__ == "__main__":
    try:
        for path in sys.argv[1:]:
            check(path)
    except (OSError, ValueError, struct.error, lzma.LZMAError) as error:
        sys.exit(str(error))
