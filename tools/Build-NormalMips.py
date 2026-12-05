"""Complete a single-level DXT5 RGB normal map while preserving its top level."""

import argparse
import io
import struct
from pathlib import Path

import numpy as np
from PIL import Image


DDS_HEADER_SIZE = 128
DDSD_MIPMAPCOUNT = 0x20000
DDSCAPS_COMPLEX = 0x8
DDSCAPS_MIPMAP = 0x400000


def block_size(width, height):
    return ((width + 3) // 4) * ((height + 3) // 4) * 16


def complete_mips(data):
    if len(data) < DDS_HEADER_SIZE or data[:8] != b"DDS |\0\0\0" or data[84:88] != b"DXT5":
        raise ValueError("Expected a legacy DXT5 DDS with RGB normals in its color channels.")
    height, width, _, depth, count = struct.unpack_from("<5I", data, 12)
    caps2, = struct.unpack_from("<I", data, 112)
    if count > 1 or depth > 1 or caps2:
        raise ValueError("Expected a single-level 2D texture.")
    if any(size <= 0 or size & (size - 1) for size in (width, height)):
        raise ValueError("Expected power-of-two texture dimensions.")
    if len(data) != DDS_HEADER_SIZE + block_size(width, height):
        raise ValueError("DDS payload size does not match its dimensions.")
    level_count = max(width, height).bit_length()
    if level_count == 1:
        return data

    header = bytearray(data[:DDS_HEADER_SIZE])
    flags, = struct.unpack_from("<I", header, 8)
    caps, = struct.unpack_from("<I", header, 108)
    struct.pack_into("<I", header, 8, flags | DDSD_MIPMAPCOUNT)
    struct.pack_into("<I", header, 28, level_count)
    struct.pack_into("<I", header, 108, caps | DDSCAPS_COMPLEX | DDSCAPS_MIPMAP)
    with Image.open(io.BytesIO(data)) as image:
        level = np.asarray(image.convert("RGBA"), dtype=np.float32)
    payload = bytearray(data[DDS_HEADER_SIZE:])
    for _ in range(1, level_count):
        next_width, next_height = max(1, width // 2), max(1, height // 2)
        # Averaging encoded XYZ is equivalent to averaging signed XYZ. Keep
        # the length for the shader's variance estimate and average alpha too.
        level = level.reshape(next_height, height // next_height,
                              next_width, width // next_width, 4).mean(axis=(1, 3))
        width, height = next_width, next_height
        encoded = io.BytesIO()
        Image.fromarray(np.rint(level).astype(np.uint8)).save(encoded, format="DDS", pixel_format="DXT5")
        blocks = encoded.getvalue()[DDS_HEADER_SIZE:]
        if len(blocks) != block_size(width, height):
            raise RuntimeError("DXT5 encoder returned an unexpected mip size.")
        payload.extend(blocks)
    return bytes(header + payload)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    result = complete_mips(args.source.read_bytes())
    args.output.parent.mkdir(parents=True, exist_ok=True)
    with args.output.open("xb") as output:
        output.write(result)


if __name__ == "__main__":
    main()
