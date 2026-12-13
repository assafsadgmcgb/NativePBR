"""Run: python -B Tools/Test-MaterialMips.py [RoyalLance-output-dir]"""
import importlib.util
import json
from pathlib import Path
import struct
import sys
import tempfile

import numpy as np
from PIL import Image

path = Path(__file__).with_name("Build-MaterialMips.py")
spec = importlib.util.spec_from_file_location("build_material_mips", path)
pipeline = importlib.util.module_from_spec(spec)
sys.modules[spec.name] = pipeline
spec.loader.exec_module(pipeline)


def check_asset(folder):
    plan = json.loads((folder / "material-mip-report.json").read_text(encoding="utf-8"))
    width, height = plan["dimensions"]
    for index, (name, digest) in enumerate(plan["outputs"].items()):
        file = folder / name
        assert pipeline.sha(file) == digest
        data = file.read_bytes()
        header = struct.unpack_from("<36I", data, 4)
        key = "base" if index == 0 else "mask"
        assert header[3] == width and header[2] == height
        assert header[6] == plan["mip_levels"]
        assert header[31] == (29 if index == 0 and plan["base_color_space"] == "srgb" else 28)
        assert header[35] == 0
        expected = sum(max(1, width >> j) * max(1, height >> j) * 4 for j in range(header[6]))
        assert len(data) == expected + 148
        rgba, _ = pipeline.decode(file)
        assert pipeline.hashlib.sha256(rgba.tobytes()).hexdigest() == plan["top_decoded_pixels_sha256"][key]
    return plan


def test_layouts():
    color = np.asarray([[[225, 160, 80, 200], [128, 50, 30, 100]],
                        [[225, 160, 80, 40], [128, 50, 30, 80]]], dtype=np.uint8)
    normal = np.asarray([[[231, 128, 201, 255], [25, 128, 201, 255]],
                         [[231, 128, 201, 255], [25, 128, 201, 255]]], dtype=np.uint8)
    flat = np.broadcast_to(np.asarray([128, 128, 255, 255], dtype=np.uint8), normal.shape)
    for layout, keys in pipeline.LAYOUTS.items():
        src = dict(metallic=(255, 0, 255, 0), roughness=(80, 64, 128, 96), AO=(51, 61, 71, 81))
        mask = np.stack([src[key] for key in keys] + [(5, 55, 85, 135)], axis=1).reshape(color.shape)
        mask = mask.astype(np.uint8)
        srgb = list(pipeline.build_levels(color, mask, normal, layout, "srgb", "rgb"))
        linear = list(pipeline.build_levels(color, mask, normal, layout, "linear", "rgb"))
        no_variance = list(pipeline.build_levels(color, mask, flat, layout, "srgb", "rgb"))
        assert len(srgb) == 2
        assert np.array_equal(srgb[0][0], color) and np.array_equal(srgb[0][1], mask)
        m, r, a = (keys.index(channel) for channel in ("metallic", "roughness", "AO"))
        packed = srgb[1][1][0, 0]
        assert packed[m] == 128 and packed[a] == 66 and packed[3] == 70
        assert packed[r] > no_variance[1][1][0, 0, r]
        assert abs(no_variance[1][1][0, 0, r] - np.rint(np.mean((np.array(src["roughness"]) / 255) ** 4) ** .25 * 255)) <= 1
        assert srgb[1][0][0, 0, 3] == 105 and not np.array_equal(srgb[1][0], linear[1][0])


def test_cli_contract():
    base = np.zeros((2, 2, 4), dtype=np.uint8) + (128, 150, 100, 255)
    mask = np.zeros((2, 2, 4), dtype=np.uint8) + (80, 60, 255, 75)
    normal = np.zeros((2, 2, 4), dtype=np.uint8) + (128, 128, 255, 255)
    with tempfile.TemporaryDirectory() as temp:
        root = Path(temp)
        n = root / "normal.png"
        Image.fromarray(normal.astype(np.uint8)).save(n)
        for layout, role, tag in (("mro", "height", "_height_mro"),
                                  ("orm", "unused", "_orm"),
                                  ("rmaos", "cs-f0", "_rmaos")):
            b, m, o = (root / f for f in (layout + "_base.png", layout + tag + ".png", layout))
            Image.fromarray(base.astype(np.uint8)).save(b)
            Image.fromarray(mask.astype(np.uint8)).save(m)
            try:
                pipeline.build_asset(b, m, n, o, layout, role, "auto", "rgb")
                raise AssertionError("Untyped auto must refuse")
            except ValueError as e:
                assert "ambiguous" in str(e) and not o.exists()
            try:
                pipeline.build_asset(b, m, n, root / ("bad-" + layout), layout, "cs-f0" if layout != "rmaos" else "height",
                                     "linear", "rgb")
                raise AssertionError("Mismatched alpha role must refuse")
            except ValueError as e:
                assert "Invalid alpha role" in str(e)
            report = pipeline.build_asset(b, m, n, o, layout, role, "linear", "rgb")
            assert report["mask_channels"]["A"] == role
            assert report["runtime"]["BakedNormalVariance"] == 1
            if layout == "rmaos":
                assert report["runtime"]["RmaosMode"] == 1
            assert check_asset(o) == report
        rgb = root / "without_alpha_height_mro.png"
        Image.fromarray(mask[:, :, :3].astype(np.uint8)).save(rgb)
        try:
            pipeline.build_asset(b, rgb, n, root / "bad-nonrgba", "mro", "height", "linear", "rgb")
            raise AssertionError("Missing height alpha must refuse")
        except ValueError as e:
            assert "continuous source alpha" in str(e)


def test_srgb_bcn():
    color = struct.pack("<HHI", 0xF800, 0x001F, 0xE4E4E4E4)
    blocks = {
        72: color,
        75: bytes.fromhex("1032547698badcfe") + color,
        78: bytes.fromhex("ee18112233445566") + color,
    }
    with tempfile.TemporaryDirectory() as temp:
        root = Path(temp)
        mask, normal = root / "test_mro.png", root / "test_n.png"
        Image.new("RGBA", (4, 4), (255, 120, 235, 170)).save(mask)
        Image.new("RGB", (4, 4), (128, 128, 255)).save(normal)
        for tagged, block in blocks.items():
            header = bytearray(pipeline.dds_header(4, 4, 1, False))
            struct.pack_into("<I", header, 8, 0x81007)  # DDSD_LINEARSIZE, not PITCH
            struct.pack_into("<I", header, 20, len(block))
            base, control = root / f"base-{tagged}.dds", root / f"unorm-{tagged}.dds"
            struct.pack_into("<I", header, 128, tagged - 1)
            control.write_bytes(header + block)
            with Image.open(control) as image:
                expected = np.asarray(image.convert("RGBA"))
            struct.pack_into("<I", header, 128, tagged)
            original = bytes(header + block)
            base.write_bytes(original)
            pixels, info = pipeline.decode(base)
            assert np.array_equal(pixels, expected)
            assert info.declared_space == "srgb" and info.storage == f"DXGI {tagged}"
            try:
                pipeline.build_asset(base, mask, normal, root / "wrong", "mro", "unused", "linear", "rgb")
                raise AssertionError("Explicit linear must not override a declared sRGB source")
            except ValueError as error:
                assert "conflicts" in str(error)
            result = root / f"pair-{tagged}"
            report = pipeline.build_asset(base, mask, normal, result, "mro", "unused", "auto", "rgb")
            assert report["base_color_space"] == "srgb"
            assert report["inputs"]["base"]["sha256"] == pipeline.hashlib.sha256(original).hexdigest()
            assert report["top_decoded_pixels_sha256"]["base"] == pipeline.hashlib.sha256(expected.tobytes()).hexdigest()
            assert check_asset(result) == report and base.read_bytes() == original
        print("PASS: DX10 BC1/BC2/BC3 sRGB, unchanged encoded top RGB/alpha, original tag/hash, strict color-space and paired export")


def test_real(folder):
    plan = check_asset(folder)
    assert plan["dimensions"] == [1024, 1024] and plan["mip_levels"] == 11
    assert plan["base_color_space"] == "srgb" and plan["inputs"]["base"]["storage"] == "DXGI 99"
    assert plan["mask_channels"] == dict(R="metallic", G="roughness", B="AO", A="unused")
    print("PASS: Royal Lance 1024x1024, 11 levels, output hashes, exact decoded top RGBA, DXGI 29/28 and full payloads")


if __name__ == "__main__":
    test_layouts()
    test_cli_contract()
    test_srgb_bcn()
    print("PASS: combined MRO/ORM/RMAOS, linear/nonlinear transfer, alpha roles, top pixel preservation, variance and strict input checks")
    if len(sys.argv) == 2:
        test_real(Path(sys.argv[1]))
