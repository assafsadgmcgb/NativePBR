"""Build paired color, coverage and normal-variance mips without altering source files."""

import argparse
from dataclasses import dataclass
import hashlib
import io
import json
from pathlib import Path
import shutil
import struct
import tempfile

import numpy as np
from PIL import Image


LAYOUTS = {"mro": ("metallic", "roughness", "AO"),
           "orm": ("AO", "roughness", "metallic"),
           "rmaos": ("roughness", "metallic", "AO")}
ALPHAS = {"mro": ("unused", "height"), "orm": ("unused",),
          "rmaos": ("unused", "native-specular", "cs-f0")}
SRGB_DXGI = {29, 72, 75, 78, 91, 93, 99}
RGBA8_DXGI = {28, 29, 71, 72, 74, 75, 77, 78, 80, 83, 84, 87, 88, 91, 93, 98, 99}
NO_DDS_ALPHA = {71, 72, 80, 83, 84, 88, 93}


@dataclass(frozen=True)
class ImageInfo:
    storage: str
    declared_space: str
    alpha_available: bool
    signed: bool = False
    two_channels: bool = False


def open_for_decode(path, header):
    try:
        return Image.open(path)
    except NotImplementedError as error:
        # Some Pillow versions decode BC1/2/3 UNORM but not their sRGB tags.
        # The compressed blocks are identical. Change only the decoder's
        # private view of the format tag, never the source file or its color
        # declaration. NativePBR still derives color space from the original
        # header below. This does not transfer-decode the stored RGB values.
        if len(header) == 148 and header[:4] == b"DDS " and header[84:88] == b"DX10":
            fmt, = struct.unpack_from("<I", header, 128)
            unorm = {72: 71, 75: 74, 78: 77}.get(fmt)
            if unorm is not None:
                data = io.BytesIO()
                data.write(header[:128])
                data.write(struct.pack("<I", unorm))
                data.write(header[132:])
                with path.open("rb") as stream:
                    stream.seek(148)
                    shutil.copyfileobj(stream, data)
                data.seek(0)
                return Image.open(data)
        raise ValueError(f"{path.name}: unsupported image format for the installed Pillow decoder") from error


def decode(path):
    with path.open("rb") as stream:
        header = stream.read(148)
    with open_for_decode(path, header) as image:
        if image.mode not in ("RGB", "RGBA"):
            raise ValueError(f"{path.name}: expected a supported 8-bit RGB or RGBA texture")
        declared = "unknown"
        alpha = "A" in image.getbands()
        storage = image.format or image.mode
        signed = False
        two_channels = False
        if image.format == "DDS":
            fourcc = header[84:88]
            if fourcc == b"DX10":
                if len(header) != 148:
                    raise ValueError(f"{path.name}: missing DDS DX10 header")
                dxgi, dimension, flags, count, alpha_mode = struct.unpack_from("<5I", header, 128)
                alpha_mode &= 7
                if dimension != 3 or (flags & 4) or count != 1:
                    raise ValueError(f"{path.name}: expected a single 2D DDS texture, not an array or cube")
                if dxgi not in RGBA8_DXGI or alpha_mode == 2:
                    raise ValueError(f"{path.name}: unsupported format or premultiplied alpha (DXGI {dxgi})")
                declared = "srgb" if dxgi in SRGB_DXGI else "unorm-ambiguous"
                alpha = alpha and alpha_mode != 3 and dxgi not in NO_DDS_ALPHA
                signed = dxgi == 84
                two_channels = dxgi in (83, 84)
                storage = f"DXGI {dxgi}"
            else:
                caps2, = struct.unpack_from("<I", header, 112)
                if caps2 or fourcc in (b"DXT2", b"DXT4"):
                    raise ValueError(f"{path.name}: unsupported DDS (array, cube, volume or premultiplied alpha)")
                storage = fourcc.rstrip(b"\0").decode("ascii", "replace") or f"DDS {image.mode}"
                alpha = alpha and fourcc not in (b"DXT1", b"ATI1", b"ATI2", b"BC5U", b"BC5S")
                signed = fourcc == b"BC5S"
                two_channels = fourcc in (b"ATI2", b"BC5U", b"BC5S")
                declared = "legacy-ambiguous"
        elif image.info.get("icc_profile") is not None:
            raise ValueError(f"{path.name}: embedded ICC profile; export standard sRGB or linear RGB first")
        elif "srgb" in image.info:
            declared = "srgb"
        elif image.info.get("gamma") == 1.0:
            declared = "linear"
        return np.asarray(image.convert("RGBA")), ImageInfo(storage, declared, alpha, signed, two_channels)


def resolve_base_space(request, info):
    if request == "auto":
        if info.declared_space not in ("srgb", "linear"):
            raise ValueError("Base encoding is ambiguous; pass --base-space srgb or linear using author intent")
        return info.declared_space
    if info.declared_space in ("srgb", "linear") and request != info.declared_space:
        raise ValueError(f"Requested base encoding {request} conflicts with source tag {info.declared_space}")
    return request


def reduce2(image):
    height, width, count = image.shape
    h, w = max(1, height // 2), max(1, width // 2)
    return image.reshape(h, height // h, w, width // w, count).mean(axis=(1, 3))


def srgb_decode(values):
    return np.where(values <= .04045, values / 12.92, ((values + .055) / 1.055) ** 2.4)


def srgb_encode(values):
    values = np.clip(values, 0, 1)
    return np.where(values <= .0031308, values * 12.92, 1.055 * values ** (1 / 2.4) - .055)


def quantize(values):
    return np.rint(np.clip(values, 0, 1) * 255).astype(np.uint8)


def normal_vectors(pixels, encoding):
    vectors = pixels[..., :3].astype(np.float32) * (2 / 255) - 1
    if encoding == "xy-unorm":
        xy = vectors[..., :2]
        vectors[..., 2] = np.sqrt(np.maximum(0, 1 - np.sum(xy * xy, axis=-1)))
    lengths = np.linalg.norm(vectors, axis=-1, keepdims=True)
    if np.any(lengths < .01):
        raise ValueError("Normal input contains near-zero vectors; verify normal encoding")
    return vectors / lengths


def build_levels(base, mask, normal, layout, base_space, normal_encoding):
    if base.shape != mask.shape or base.shape != normal.shape or base.ndim != 3 or base.shape[-1] != 4:
        raise ValueError("Base, mask and normal must all be aligned matching RGBA textures")
    if any(size <= 0 or size & (size - 1) for size in base.shape[:2]):
        raise ValueError("Expected power-of-two dimensions")
    metal = LAYOUTS[layout].index("metallic")
    rough = LAYOUTS[layout].index("roughness")
    color = base.astype(np.float32) / 255
    packed = mask.astype(np.float32) / 255
    rgb = srgb_decode(color[..., :3]) if base_space == "srgb" else color[..., :3]
    coverage = packed[..., metal:metal + 1]
    base_alpha = color[..., 3:4]
    normal = normal_vectors(normal, normal_encoding)
    conductor, dielectric = rgb * coverage, rgb * (1 - coverage)
    rough_moment = packed[..., rough:rough + 1] ** 4
    yield base, mask
    while max(mask.shape[:2]) > 1 and max(packed.shape[:2]) > 1:
        packed, base_alpha, normal = tuple(reduce2(x) for x in (packed, base_alpha, normal))
        conductor, dielectric, rough_moment = tuple(reduce2(x) for x in (conductor, dielectric, rough_moment))
        # Preserve mean signed-vector length from normalized authored level 0.
        # Add the normal term once to the authored GGX alpha² moment (r^4).
        variance = np.maximum(0, 1 - np.sum(normal * normal, axis=2, keepdims=True))
        kernel = np.minimum(.25 * variance, .04) * (1 - rough_moment)
        corrected = ((rough_moment + kernel) / (1 + kernel)) ** .25
        out_mask = quantize(packed)
        out_mask[..., rough:rough + 1] = quantize(corrected)
        coverage = out_mask[..., metal:metal + 1].astype(np.float32) / 255
        exposed = 1 - coverage
        fitted = (coverage * conductor + exposed * dielectric) / (coverage ** 2 + exposed ** 2)
        encoded = srgb_encode(fitted) if base_space == "srgb" else fitted
        yield quantize(np.concatenate((encoded, base_alpha), axis=2)), out_mask


def dds_header(width, height, levels, srgb):
    flags = 0x100F | (0x20000 if levels > 1 else 0)
    caps = 0x1000 | (0x400008 if levels > 1 else 0)
    header = [124, flags, height, width, width * 4, 0, levels] + [0] * 11
    header += [32, 4, int.from_bytes(b"DX10", "little"), 0, 0, 0, 0, 0, caps, 0, 0, 0, 0]
    # Legacy D3DX rejects nonzero miscFlags2; the report describes alpha roles.
    return b"DDS " + struct.pack("<36I", *header, 29 if srgb else 28, 3, 0, 1, 0)


def sha(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def build_asset(base_path, mask_path, normal_path, output, layout, alpha_role, base_space, normal_encoding):
    if output.exists() or output.is_symlink():
        raise ValueError("Use a new output directory; no originals are overwritten")
    if alpha_role not in ALPHAS[layout]:
        raise ValueError(f"Invalid alpha role for {layout}; expected one of {', '.join(ALPHAS[layout])}")
    stem = mask_path.stem.lower()
    for advertised in LAYOUTS:
        if stem.endswith("_" + advertised) and layout != advertised:
            raise ValueError(f"Filename advertises {advertised.upper()}, but --layout is {layout.upper()}; game would map the channels incorrectly")
    if stem.endswith("_height_mro") and alpha_role != "height":
        raise ValueError("NativePBR recognizes _height_mro alpha as height; declare --alpha-role height")
    if alpha_role == "height" and not mask_path.stem.lower().endswith("_height_mro"):
        raise ValueError("Preserving active NativePBR parallax requires a _height_mro mask name")
    base, base_info = decode(base_path)
    mask, mask_info = decode(mask_path)
    normal, normal_info = decode(normal_path)
    if any(i.declared_space == "srgb" or i.signed for i in (mask_info, normal_info)):
        raise ValueError("Mask and normal are unsigned linear data; sRGB-tagged/SNORM input is unsupported")
    if mask_info.two_channels:
        raise ValueError("The material mask requires three independent linear channels")
    if normal_info.two_channels and normal_encoding != "xy-unorm":
        raise ValueError("BC5/ATI2 normals require --normal-encoding xy-unorm")
    if alpha_role != "unused" and not mask_info.alpha_available:
        raise ValueError("The chosen role requires continuous source alpha; use authored RGBA, never synthesize it")
    base_space = resolve_base_space(base_space, base_info)
    bname, mname = base_path.with_suffix(".dds").name, mask_path.with_suffix(".dds").name
    if bname.casefold() == mname.casefold():
        raise ValueError("Base and mask output filenames collide")
    width, height = base.shape[1], base.shape[0]
    levels = max(width, height).bit_length()
    output.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=output.parent) as tmp:
        stage = Path(tmp) / "pair"
        stage.mkdir()
        with (stage / bname).open("xb") as base_out, (stage / mname).open("xb") as mask_out:
            base_out.write(dds_header(width, height, levels, base_space == "srgb"))
            mask_out.write(dds_header(width, height, levels, False))
            for colors, masks in build_levels(base, mask, normal, layout, base_space, normal_encoding):
                base_out.write(colors.tobytes())
                mask_out.write(masks.tobytes())
        report = {
            "version": 1, "dimensions": [width, height], "mip_levels": levels,
            "mask_channels": dict(zip("RGBA", (*LAYOUTS[layout], alpha_role))),
            "base_color_space": base_space, "base_dds_format": "R8G8B8A8_UNORM" + ("_SRGB" if base_space == "srgb" else ""),
            "mask_dds_format": "R8G8B8A8_UNORM", "normal_encoding": normal_encoding,
            "inputs": {role: {"file": path.name, "storage": meta.storage, "encoding_tag": meta.declared_space,
                              "continuous_alpha": meta.alpha_available, "sha256": sha(path)}
                       for role, path, meta in (("base", base_path, base_info), ("mask", mask_path, mask_info),
                                                ("normal", normal_path, normal_info))},
            "outputs": {name: sha(stage / name) for name in (bname, mname)},
            "top_decoded_pixels_sha256": {"base": hashlib.sha256(base.tobytes()).hexdigest(),
                                          "mask": hashlib.sha256(mask.tobytes()).hexdigest()},
            "runtime": {"BakedNormalVariance": 1,
                        "BaseColorSpace": 2 if base_space == "srgb" else 1,
                        "notes": "Keep existing roughness/specular values; replace only the two DDS together."},
        }
        if layout == "rmaos" and alpha_role != "unused":
            report["runtime"]["RmaosMode"] = int(alpha_role == "cs-f0")
        (stage / "material-mip-report.json").write_text(json.dumps(report, indent=2, ensure_ascii=False) + "\n",
                                                         encoding="utf-8")
        stage.rename(output)
    return report


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("base", type=Path)
    parser.add_argument("mask", type=Path)
    parser.add_argument("normal", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--layout", required=True, choices=LAYOUTS)
    parser.add_argument("--alpha-role", required=True, choices=sorted({x for roles in ALPHAS.values() for x in roles}))
    parser.add_argument("--base-space", default="auto", choices=("auto", "srgb", "linear"))
    parser.add_argument("--normal-encoding", required=True, choices=("rgb", "xy-unorm"))
    args = parser.parse_args()
    try:
        report = build_asset(args.base, args.mask, args.normal, args.output, args.layout, args.alpha_role,
                             args.base_space, args.normal_encoding)
    except (OSError, ValueError) as error:
        parser.error(str(error))
    print(f"Wrote {report['mip_levels']} mips ({report['base_color_space']} base, linear mask); "
          f"see {args.output / 'material-mip-report.json'}")


if __name__ == "__main__":
    main()
