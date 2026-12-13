"""Pack aligned linear scalar PNGs as NativePBR/CS mask DDS; run Build-MaterialMips next."""
import argparse
from pathlib import Path
import tempfile

import numpy as np
from PIL import Image

# The sibling builder owns the layouts and DDS header, so the two tools cannot drift.
from runpy import run_path
core = run_path(str(Path(__file__).with_name("Build-MaterialMips.py")))
LAYOUTS, ALPHAS = core["LAYOUTS"], core["ALPHAS"]


def scalar(path):
    with Image.open(path) as image:
        if (image.format != "PNG" or image.mode != "L" or getattr(image, "n_frames", 1) != 1
                or any(key in image.info for key in ("icc_profile", "srgb", "transparency"))
                or image.info.get("gamma", 1.0) != 1.0):
            raise ValueError(f"{path.name}: export single-frame 8-bit linear grayscale PNG without color profile or transparency")
        return np.array(image, dtype=np.uint8)


def pack(paths, output, layout, role, alpha=None, gloss=False):
    if role not in ALPHAS[layout]:
        raise ValueError(f"{role} is not valid in {layout}")
    if layout == "rmaos" and role == "unused":
        raise ValueError("RMAOS is interpreted as specular data in game; supply authored alpha or use MRO/ORM")
    suffix = "_height_mro" if role == "height" else "_" + layout
    name = output.stem.lower()
    if (output.suffix.lower() != ".dds" or not name.endswith(suffix)
            or (role != "height" and name.endswith("_height_mro"))):
        raise ValueError(f"Use an output ending in {suffix}.dds (height is never inferred)")
    if (alpha is None) != (role == "unused"):
        raise ValueError("Provide --alpha for an active alpha role only")
    channels = {key: scalar(path) for key, path in paths.items()}
    dimensions = channels["metallic"].shape
    if gloss:
        channels["roughness"] = 255 - channels["roughness"]
    a = scalar(alpha) if alpha else np.full(dimensions, 255, dtype=np.uint8)
    if any(x.shape != dimensions for x in (*channels.values(), a)):
        raise ValueError("Input dimensions do not match; align UVs and bake to a common grid first")
    h, w = dimensions
    if any(size <= 0 or (size & (size - 1)) for size in dimensions):
        raise ValueError("Use power-of-two dimensions for the paired mip builder")
    if output.exists() or output.is_symlink():
        raise FileExistsError(f"Won't overwrite {output}")
    pixels = np.stack([channels[key] for key in LAYOUTS[layout]] + [a], axis=-1)
    # Publish the complete DDS with no overwrite. Windows rename has that guarantee;
    # hard linking provides it on POSIX. Temporaries are always on the same volume.
    import os
    with tempfile.TemporaryDirectory(dir=output.parent) as temp:
        stage = Path(temp) / "mask.dds"
        stage.write_bytes(core["dds_header"](w, h, 1, False) + pixels.tobytes())
        if os.name == "nt":
            stage.rename(output)
        else:
            os.link(stage, output)
    return pixels


def main():
    p = argparse.ArgumentParser(description=__doc__)
    for flag in ("metallic", "ao", "output"):
        p.add_argument("--" + flag, type=Path, required=True)
    r = p.add_mutually_exclusive_group(required=True)
    r.add_argument("--roughness", type=Path)
    r.add_argument("--gloss", type=Path, help="linear gloss; converted to roughness as 255 minus this value")
    p.add_argument("--layout", choices=LAYOUTS, required=True)
    p.add_argument("--alpha-role", choices=sorted({a for roles in ALPHAS.values() for a in roles}), required=True)
    p.add_argument("--alpha", type=Path)
    args = p.parse_args()
    try:
        pack({"metallic": args.metallic, "roughness": args.roughness or args.gloss, "AO": args.ao},
             args.output, args.layout, args.alpha_role, args.alpha, args.gloss is not None)
    except (OSError, ValueError) as error:
        p.error(str(error))
    print(f"Wrote {args.output} (linear DXGI28, top level only). Use the paired mip builder before installation.")


if __name__ == "__main__":
    main()
