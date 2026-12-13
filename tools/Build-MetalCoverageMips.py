"""Build matched base-color and mask mip chains for a metal/paint boundary."""

import argparse
import struct
import tempfile
from pathlib import Path

import numpy as np
from PIL import Image


def half(image):
    height, width, channels = image.shape
    new_height, new_width = max(1, height // 2), max(1, width // 2)
    return image.reshape(new_height, height // new_height, new_width,
                         width // new_width, channels).mean(axis=(1, 3))


def srgb_to_linear(color):
    return np.where(color <= 0.04045, color / 12.92, ((color + 0.055) / 1.055) ** 2.4)


def linear_to_srgb(color):
    color = np.clip(color, 0, 1)
    return np.where(color <= 0.0031308, color * 12.92, 1.055 * color ** (1 / 2.4) - 0.055)


def dds_header(width, height, mip_count, dxgi_format):
    caps = 0x1000 | (0x400008 if mip_count > 1 else 0)
    flags = 0x100F | (0x20000 if mip_count > 1 else 0)
    header = [124, flags, height, width, width * 4, 0, mip_count] + [0] * 11
    fourcc = int.from_bytes(b"DX10", "little")
    header += [32, 4, fourcc, 0, 0, 0, 0, 0, caps, 0, 0, 0, 0]
    return b"DDS " + struct.pack("<36I", *header, dxgi_format, 3, 0, 1, 1)


def quantize(values):
    return np.rint(np.clip(values, 0, 1) * 255).astype(np.uint8)


def build_mips(base_pixels, mask_pixels, metal_channel):
    base = base_pixels.astype(np.float32) / 255
    mask = mask_pixels.astype(np.float32) / 255
    linear = srgb_to_linear(base[..., :3])
    base_alpha = base[..., 3:4]
    metal = mask[..., metal_channel:metal_channel + 1]
    conductor = linear * metal
    dielectric = linear * (1 - metal)
    roughness_moment = mask[..., 1:2] ** 4
    yield base_pixels, mask_pixels
    while max(mask.shape[:2]) > 1:
        mask = half(mask)
        base_alpha = half(base_alpha)
        conductor = half(conductor)
        dielectric = half(dielectric)
        roughness_moment = half(roughness_moment)
        packed = quantize(mask)
        packed[..., 1:2] = quantize(roughness_moment ** 0.25)
        # Use the exact stored coverage when fitting the one available color.
        coverage = packed[..., metal_channel:metal_channel + 1].astype(np.float32) / 255
        exposed = 1 - coverage
        fitted = (coverage * conductor + exposed * dielectric) / (coverage ** 2 + exposed ** 2)
        yield quantize(np.concatenate((linear_to_srgb(fitted), base_alpha), axis=2)), packed


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("base", type=Path, help="Base texture with sRGB RGB and linear alpha.")
    parser.add_argument("mask", type=Path, help="Linear MRO or ORM texture. Mask alpha remains linear.")
    parser.add_argument("output", type=Path, help="New directory for a matched DDS pair.")
    parser.add_argument("--layout", choices=("mro", "orm"), required=True)
    args = parser.parse_args()
    if args.output.exists():
        parser.error("The output directory already exists.")
    base_name = args.base.with_suffix(".dds").name
    mask_name = args.mask.with_suffix(".dds").name
    if base_name.casefold() == mask_name.casefold():
        parser.error("The base and mask must have different filenames.")
    with Image.open(args.base) as image:
        base = np.asarray(image.convert("RGBA"))
    with Image.open(args.mask) as image:
        mask = np.asarray(image.convert("RGBA"))
    height, width = base.shape[:2]
    if base.shape != mask.shape or any(size <= 0 or size & (size - 1) for size in (width, height)):
        parser.error("The pair must have the same power-of-two dimensions.")
    mip_count = max(width, height).bit_length()
    args.output.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=args.output.parent) as temp:
        stage = Path(temp) / "pair"
        stage.mkdir()
        with (stage / base_name).open("wb") as base_out, (stage / mask_name).open("wb") as mask_out:
            base_out.write(dds_header(width, height, mip_count, 29))
            mask_out.write(dds_header(width, height, mip_count, 28))
            for base_level, mask_level in build_mips(base, mask, 0 if args.layout == "mro" else 2):
                base_out.write(base_level.tobytes())
                mask_out.write(mask_level.tobytes())
        stage.rename(args.output)


if __name__ == "__main__":
    main()
