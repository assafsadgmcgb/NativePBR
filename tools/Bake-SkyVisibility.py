"""Mask a linear sky image with visibility from a point in triangulated OBJ geometry."""

import argparse
from pathlib import Path

import numpy as np


def load_triangles(path):
    vertices, faces = [], []
    for line in path.read_text(encoding="utf-8-sig").splitlines():
        fields = line.split("#", 1)[0].split()
        if not fields:
            continue
        if fields[0] == "v":
            if len(fields) < 4:
                raise ValueError("OBJ vertex is missing a coordinate.")
            vertices.append(tuple(map(float, fields[1:4])))
        if fields[0] == "f":
            if len(fields) != 4:
                raise ValueError("Export the OBJ with triangular faces.")
            face = []
            for field in fields[1:]:
                index = int(field.split("/", 1)[0])
                resolved = index - 1 if index > 0 else len(vertices) + index
                if index == 0 or not 0 <= resolved < len(vertices):
                    raise ValueError("OBJ face references an invalid vertex.")
                face.append(resolved)
            faces.append(face)
    if not faces:
        raise ValueError("OBJ has no triangles.")
    positions = np.asarray(vertices, dtype=np.float64)
    if not np.isfinite(positions).all():
        raise ValueError("OBJ vertices must be finite.")
    return positions[faces]


def sky_directions(height, width):
    longitude = (0.5 - (np.arange(width) + 0.5) / width) * (2 * np.pi)
    latitude = ((np.arange(height) + 0.5) / height - 0.5) * np.pi
    longitude, latitude = np.meshgrid(longitude, latitude)
    radius = np.cos(latitude)
    return np.stack((radius * np.cos(longitude), radius * np.sin(longitude),
                     np.sin(latitude)), axis=-1)


def visibility(directions, triangles, origin, max_distance):
    rays = directions.reshape(-1, 3)
    visible = np.ones(len(rays), dtype=bool)
    first, second, third = np.moveaxis(triangles, 1, 0)
    edge_a, edge_b = second - first, third - first
    offset = origin - first
    cross_offset = np.cross(offset, edge_a)
    distance_numerator = np.einsum("ti,ti->t", edge_b, cross_offset)
    for start in range(0, len(rays), 128):
        ray = rays[start:start + 128]
        blocked = np.zeros(len(ray), dtype=bool)
        for begin in range(0, len(triangles), 512):
            batch = slice(begin, begin + 512)
            cross_ray = np.cross(ray[:, None, :], edge_b[None, batch, :])
            determinant = np.einsum("rti,ti->rt", cross_ray, edge_a[batch])
            nonparallel = np.abs(determinant) > 1e-10
            inverse = np.divide(1, determinant, out=np.zeros_like(determinant), where=nonparallel)
            u = np.einsum("rti,ti->rt", cross_ray, offset[batch]) * inverse
            v = (ray @ cross_offset[batch].T) * inverse
            distance = distance_numerator[batch] * inverse
            hit = nonparallel & (u >= 0) & (v >= 0) & (u + v <= 1)
            hit &= (distance > 1e-4) & (distance <= max_distance)
            blocked |= hit.any(axis=1)
            if blocked.all():
                break
        visible[start:start + len(ray)] = ~blocked
    return visible.reshape(directions.shape[:2])


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("mesh", type=Path, help="Z-up, world-space OBJ of opaque occluders.")
    parser.add_argument("sky", type=Path, help="Bottom-up linear RGB equirectangular .npy.")
    parser.add_argument("output", type=Path, help="New masked .npy for prefilter_environment.py.")
    parser.add_argument("--origin", type=float, nargs=3, required=True, help="Probe position in mesh coordinates.")
    parser.add_argument("--max-distance", type=float, default=10000)
    args = parser.parse_args()
    origin = np.asarray(args.origin)
    if not np.isfinite(origin).all() or not np.isfinite(args.max_distance) or args.max_distance <= 0:
        parser.error("Probe coordinates and a positive maximum distance must be finite.")
    sky = np.load(args.sky, allow_pickle=False).astype(np.float32)
    if sky.ndim != 3 or sky.shape[2] != 3 or not sky.size or not np.isfinite(sky).all():
        parser.error("Sky must be a nonempty image with finite linear RGB values.")
    visible = visibility(sky_directions(*sky.shape[:2]), load_triangles(args.mesh), origin, args.max_distance)
    with args.output.open("xb") as output:
        np.save(output, np.maximum(sky, 0) * visible[..., None])
    print(f"{np.count_nonzero(visible)} of {visible.size} sky texels visible")


if __name__ == "__main__":
    main()
