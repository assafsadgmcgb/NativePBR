"""Build variance-preserving DXT5 normal mips or paired material-mask mips."""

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


def encode_bc3_fallback(rgba):
    # Pillow versions without a BC3 encoder can still decode the source.
    # Pad edge blocks by replication so 1x1 and 2x2 mips use one legal block.
    height, width = rgba.shape[:2]
    plane = np.pad(rgba, ((0, (-height) % 4), (0, (-width) % 4), (0, 0)), mode="edge")
    blocks = plane.reshape(plane.shape[0] // 4, 4, plane.shape[1] // 4, 4, 4)
    blocks = blocks.transpose(0, 2, 1, 3, 4).reshape(-1, 16, 4)
    rgb = blocks[..., :3].astype(np.float32)
    alpha = blocks[..., 3].astype(np.float32)
    index = np.arange(len(blocks))
    center = rgb.mean(axis=1, keepdims=True)
    first = rgb[index, np.argmax(np.sum((rgb - center) ** 2, axis=2), axis=1)]
    second = rgb[index, np.argmax(np.sum((rgb - first[:, None, :]) ** 2, axis=2), axis=1)]

    def rgb565(color):
        r, g, b = np.rint(color * (np.array([31, 63, 31]) / 255)).astype(np.uint16).T
        return (r << 11) | (g << 5) | b

    def rgb8(packed):
        return np.stack((packed >> 11, (packed >> 5) & 63, packed & 31), axis=1) * (255 / np.array([31, 63, 31]))

    endpoint0, endpoint1 = rgb565(first), rgb565(second)
    high, low = np.maximum(endpoint0, endpoint1), np.minimum(endpoint0, endpoint1)
    color0, color1 = rgb8(high), rgb8(low)
    palette = np.stack((color0, color1, (2 * color0 + color1) / 3, (color0 + 2 * color1) / 3), axis=1)
    colors = np.argmin(np.sum((rgb[:, :, None, :] - palette[:, None, :, :]) ** 2, axis=3), axis=2)
    color_bits = np.sum(colors.astype(np.uint32) << (2 * np.arange(16, dtype=np.uint32)), axis=1, dtype=np.uint32)

    a0, a1 = alpha.max(axis=1), alpha.min(axis=1)
    ratios = np.arange(1, 7, dtype=np.float32) / 7
    alpha_palette = np.column_stack((a0, a1, a0[:, None] * (1 - ratios) + a1[:, None] * ratios))
    alphas = np.argmin(abs(alpha[:, :, None] - alpha_palette[:, None, :]), axis=2)
    alpha_bits = np.sum(alphas.astype(np.uint64) << (3 * np.arange(16, dtype=np.uint64)), axis=1, dtype=np.uint64)

    packed = np.zeros(len(blocks), dtype=[("alpha", "<u8"), ("high", "<u2"), ("low", "<u2"), ("colors", "<u4")])
    packed["alpha"] = a0.astype(np.uint64) | (a1.astype(np.uint64) << 8) | (alpha_bits << 16)
    packed["high"], packed["low"], packed["colors"] = high, low, color_bits
    return packed.tobytes()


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
        rgba = np.rint(level).astype(np.uint8)
        encoded = io.BytesIO()
        Image.fromarray(rgba).save(encoded, format="DDS", pixel_format="DXT5")
        dds = encoded.getvalue()
        blocks = dds[DDS_HEADER_SIZE:]
        if dds[84:88] != b"DXT5" or len(blocks) != block_size(width, height):
            blocks = encode_bc3_fallback(rgba)
        payload.extend(blocks)
    return bytes(header + payload)


def half_level(level):
    height, width, channels = level.shape
    next_width, next_height = max(1, width // 2), max(1, height // 2)
    return level.reshape(next_height, height // next_height,
                         next_width, width // next_width, channels).mean(axis=(1, 3))


def roughness_mips(normal_image, mask_image, layout, normal_xy):
    width, height = normal_image.size
    if normal_image.size != mask_image.size or any(
            size <= 0 or size & (size - 1) for size in (width, height)):
        raise ValueError("Normal and mask must have matching power-of-two dimensions.")

    normal = np.asarray(normal_image.convert("RGB"), dtype=np.float32) * (2.0 / 255.0) - 1.0
    if normal_xy:
        normal[..., 2] = np.sqrt(np.maximum(0, 1 - np.sum(normal[..., :2] ** 2, axis=-1)))
    normal /= np.maximum(1e-8, np.linalg.norm(normal, axis=-1, keepdims=True))

    pixels = np.asarray(mask_image.convert("RGBA"), dtype=np.uint8)
    packed = pixels.astype(np.float32) / 255.0
    channel = 0 if layout == "rmaos" else 1
    alpha_squared = packed[..., channel:channel + 1] ** 4
    level_count = max(width, height).bit_length()
    # Legacy DDS with independent low-byte R, G, B and A channels.
    head = [124, 0x2100F, height, width, width * 4, 0, level_count] + [0] * 11
    if level_count == 1:
        head[1] &= ~DDSD_MIPMAPCOUNT
    caps = 0x1000 | (DDSCAPS_COMPLEX | DDSCAPS_MIPMAP if level_count > 1 else 0)
    head += [32, 0x41, 0, 32, 0xFF, 0xFF00, 0xFF0000, 0xFF000000, caps, 0, 0, 0, 0]
    result = bytearray(b"DDS " + struct.pack("<31I", *head))
    result.extend(pixels.tobytes())
    for _ in range(1, level_count):
        normal = half_level(normal)
        packed = half_level(packed)
        alpha_squared = half_level(alpha_squared)
        variance = np.maximum(0.0, 1.0 - np.sum(normal * normal, axis=-1))
        kernel = np.minimum(0.25 * variance, 0.04) * (1.0 - alpha_squared[..., 0])
        filtered = ((alpha_squared[..., 0] + kernel) / (1.0 + kernel)) ** 0.25
        # Keep the unmodified mask statistics for the next mip interval.
        output = packed.copy()
        output[..., channel] = filtered
        result.extend(np.rint(np.clip(output, 0, 1) * 255).astype(np.uint8).tobytes())
    return bytes(result)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--roughness-mask", type=Path, help="Bake normal variance into this linear RGBA mask.")
    parser.add_argument("--mask-layout", choices=("rmaos", "orm", "mro"), default="rmaos")
    parser.add_argument("--normal-xy", action="store_true", help="Reconstruct Z from two-channel normals.")
    args = parser.parse_args()
    if args.roughness_mask:
        with Image.open(args.source) as normal, Image.open(args.roughness_mask) as mask:
            result = roughness_mips(normal, mask, args.mask_layout, args.normal_xy)
    else:
        if args.normal_xy:
            parser.error("--normal-xy requires --roughness-mask.")
        result = complete_mips(args.source.read_bytes())
    args.output.parent.mkdir(parents=True, exist_ok=True)
    with args.output.open("xb") as output:
        output.write(result)


if __name__ == "__main__":
    main()
