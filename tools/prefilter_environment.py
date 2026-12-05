"""Bake an equirectangular linear RGB NumPy image into a GGX DDS cube."""

import argparse
import struct
from pathlib import Path

import numpy as np


def sky_lookup(image, direction):
    """Read a bottom-up lat-long image, wrapping longitude."""
    height, width = image.shape[:2]
    x, y, z = np.moveaxis(direction, -1, 0)
    u = (0.5 - np.arctan2(y, x) / (2 * np.pi)) * width - 0.5
    v = np.clip((0.5 + np.arcsin(np.clip(z, -1, 1)) / np.pi) * height - 0.5, 0, height - 1)
    ix = np.floor(u).astype(np.int32)
    iy = np.floor(v).astype(np.int32)
    fu = (u - ix)[..., None]
    fv = (v - iy)[..., None]
    right = (ix + 1) % width
    left = ix % width
    above = np.minimum(iy + 1, height - 1)
    low = image[iy, left] * (1 - fu) + image[iy, right] * fu
    high = image[above, left] * (1 - fu) + image[above, right] * fu
    return low * (1 - fv) + high * fv


def cube_directions(size):
    axis = (np.arange(size, dtype=np.float32) + 0.5) * (2 / size) - 1
    u, v = np.meshgrid(axis, axis)
    one = np.ones_like(u)
    # Direct3D cube face order and orientation.
    faces = [(one, -v, -u), (-one, -v, u), (u, one, v), (u, -one, -v),
             (u, -v, one), (-u, -v, -one)]
    for face in faces:
        directions = np.stack(face, axis=-1)
        yield directions / np.linalg.norm(directions, axis=-1, keepdims=True)


def filter_face(image, directions, roughness, sample_count):
    if roughness == 0:
        return sky_lookup(image, directions)

    # Hammersley points and GGX half-vector importance sampling. The cube
    # stores the specular half of the split-sum with V=N and normalized NoL weights.
    azimuth = np.arange(sample_count) * (2 * np.pi / sample_count)
    width = (sample_count - 1).bit_length()
    sequence = np.array([int(f"{i:0{width}b}"[::-1], 2) for i in range(sample_count)])
    random = (sequence + 0.5) / (1 << width)
    alpha_squared = roughness ** 4
    cosine = np.sqrt((1 - random) / (1 + (alpha_squared - 1) * random))
    sine = np.sqrt(1 - cosine * cosine)
    NoL = 2 * cosine * cosine - 1
    active = NoL > 0
    projection = (2 * cosine * sine)[active].astype(np.float32)
    along = (projection * np.cos(azimuth[active])).astype(np.float32)
    across = (projection * np.sin(azimuth[active])).astype(np.float32)
    weights = NoL[active].astype(np.float32)

    n = directions.reshape(-1, 3)
    up = np.zeros_like(n)
    near_pole = np.abs(n[:, 2]) > 0.99
    up[near_pole, 0] = 1
    up[~near_pole, 2] = 1
    tangent = np.cross(up, n)
    tangent /= np.linalg.norm(tangent, axis=-1, keepdims=True)
    bitangent = np.cross(n, tangent)
    result = np.empty_like(n)
    for start in range(0, len(n), 512):
        batch = slice(start, start + 512)
        rays = (tangent[batch, None, :] * along[None, :, None]
                + bitangent[batch, None, :] * across[None, :, None]
                + n[batch, None, :] * weights[None, :, None])
        result[batch] = np.sum(sky_lookup(image, rays) * weights[None, :, None], axis=1) / np.sum(weights)
    return result.reshape(directions.shape)


def bake_cube(image, size, samples, exposure, output):
    # Keep multiple directions per face in the diffuse irradiance mip.
    diffuse_probe = output.name.lower().endswith("_ibl.dds")
    if diffuse_probe and size < 8:
        raise ValueError("an _ibl.dds probe needs at least an 8x8 base face")
    mips = size.bit_length() - (2 if diffuse_probe else 0)
    faces = [[] for _ in range(6)]
    for mip in range(mips):
        for face, directions in enumerate(cube_directions(size >> mip)):
            filtered = filter_face(image, directions, mip / (mips - 1), samples)
            rgba = np.ones((*filtered.shape[:2], 4), dtype="<f2")
            rgba[:, :, :3] = np.clip(filtered * exposure, 0, 65504)
            faces[face].append(rgba.tobytes())
    # DX10 header: RGBA16_FLOAT, 2D cube, one cube in the array.
    header = (124, 0x2100F, size, size, size * 8, 0, mips, *([0] * 11),
              32, 4, int.from_bytes(b"DX10", "little"), 0, 0, 0, 0, 0,
              0x401008, 0xFE00, 0, 0, 0)
    with output.open("wb") as stream:
        stream.write(b"DDS " + struct.pack("<31I5I", *header, 10, 3, 4, 1, 3))
        for face in faces:
            stream.writelines(face)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("linear_image", type=Path, help="Bottom-up linear RGB equirectangular .npy")
    parser.add_argument("cube", type=Path, help="Use an _ibl.dds suffix to include diffuse irradiance")
    parser.add_argument("--size", type=int, default=128)
    parser.add_argument("--samples", type=int, default=256)
    parser.add_argument("--exposure", type=float, default=1)
    args = parser.parse_args()
    if args.size < 2 or args.size & (args.size - 1) or args.samples < 2:
        parser.error("size must be a power of two and samples must be at least two")
    if args.cube.name.lower().endswith("_ibl.dds") and args.size < 8:
        parser.error("_ibl.dds requires --size of at least 8")
    if not np.isfinite(args.exposure) or args.exposure <= 0:
        parser.error("exposure must be positive and finite")
    image = np.load(args.linear_image).astype(np.float32)
    if image.ndim != 3 or image.shape[2] != 3 or not np.isfinite(image).all():
        parser.error("the linear image must contain finite RGB data")
    bake_cube(np.maximum(image, 0), args.size, args.samples, args.exposure, args.cube)


if __name__ == "__main__":
    main()
