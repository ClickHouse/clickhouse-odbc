"""Print the version resource of Windows DLLs: the binary FILEVERSION and
PRODUCTVERSION (four 16-bit numbers), and the FileVersion and ProductVersion
strings.

Usage: python3 -I dll_version.py <file.dll> [<file.dll> ...]
"""

import struct
import sys

VS_FIXEDFILEINFO_SIGNATURE = 0xFEEF04BD


def string_value(data, key):
    """Return the value of a StringFileInfo entry, or None if it is missing."""
    marker = (key + "\0").encode("utf-16-le")
    start = data.find(marker)
    if start < 0:
        return None
    pos = start + len(marker)
    while pos % 4:  # the values are 32-bit aligned in the resource
        pos += 1
    while data[pos:pos + 2] == b"\0\0":
        pos += 2
    end = pos
    while data[end:end + 2] != b"\0\0":
        end += 2
    return data[pos:end].decode("utf-16-le")


def four_part(high, low):
    return f"{high >> 16}.{high & 0xFFFF}.{low >> 16}.{low & 0xFFFF}"


def main(paths):
    for path in paths:
        with open(path, "rb") as f:
            data = f.read()
        offset = data.find(struct.pack("<I", VS_FIXEDFILEINFO_SIGNATURE))
        if offset < 0:
            print(f"{path}: no version resource")
            continue
        file_ms, file_ls, product_ms, product_ls = struct.unpack_from("<IIII", data, offset + 8)
        print(
            f"{path.rsplit('/', 1)[-1]}: "
            f"FILEVERSION {four_part(file_ms, file_ls)} | "
            f"PRODUCTVERSION {four_part(product_ms, product_ls)} | "
            f"FileVersion {string_value(data, 'FileVersion')!r} | "
            f"ProductVersion {string_value(data, 'ProductVersion')!r}"
        )


if __name__ == "__main__":
    main(sys.argv[1:])
