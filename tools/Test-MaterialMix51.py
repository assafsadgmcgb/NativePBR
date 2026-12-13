"""Compare paired mip shading to shade-first area averaging (diagnostic only).

GGX/height-correlated Smith/Schlick model: https://google.github.io/filament/main/filament.html
Metal vs dielectric statistical mixture motivation: https://academysoftwarefoundation.github.io/OpenPBR/
No game shader, ENB output transform, IBL mirror term, coat, or performance model.
"""

import csv
import importlib.util
import json
import math
from pathlib import Path
import sys

import numpy as np


HERE = Path(__file__).resolve().parent
SPEC = importlib.util.spec_from_file_location("mip_pipeline_51", HERE / "Build-MaterialMips.py")
MIPS = importlib.util.module_from_spec(SPEC)
sys.modules[SPEC.name] = MIPS
SPEC.loader.exec_module(MIPS)

E_PI = math.pi
# Linear irradiance E. Ambient shading here is only diffuse Lambert times AO.
E = np.asarray((0.45, 0.39, 0.31), dtype=np.float64)
# Angle of eye/light from the normal in the same plane, from opposite sides
# if signs differ. Equal and opposite angles put H at the normal.
VIEWS = {
    "normal-highlight": (0.0, 0.0),
    "oblique-highlight": (40.0, -40.0),
    "off-specular": (25.0, 43.0),
    "grazing-highlight": (72.0, -72.0),
}
# RGB is authored sRGB for this synthetic example. Roughness/metalness/AO are
# linear packed bytes; these are controlled examples, not measured presets.
ASSETS = {
    "gold-rough-cloth": ((247, 189, 113), 58, 255, 235, (34, 54, 112), 204, 0, 109),
    "steel-painted": ((180, 188, 198), 105, 255, 230, (130, 33, 26), 151, 0, 153),
}


def vector(angle):
    theta = math.radians(angle)
    return np.array((math.sin(theta), 0, math.cos(theta)))


def shade(base, mask, angles):
    """Return (directional direct RGB, constant-irradiance diffuse RGB)."""
    eye, light = map(vector, angles)
    half = eye + light
    half /= np.linalg.norm(half)
    no_v, no_l, no_h = eye[2], light[2], half[2]
    lo_h = np.clip(light @ half, 0, 1)
    metal = mask[..., 0:1]
    rough = np.maximum(mask[..., 1:2], 0.045)
    ao = mask[..., 2:3]
    a2 = rough**4  # GGX alpha = perceptual roughness squared.
    denominator = no_h * no_h * (a2 - 1) + 1
    distribution = a2 / (E_PI * denominator**2)
    gv = no_l * np.sqrt(no_v**2 * (1 - a2) + a2)
    gl = no_v * np.sqrt(no_l**2 * (1 - a2) + a2)
    visibility = 0.5 / (gv + gl)
    f0 = 0.04 * (1 - metal) + base * metal
    fresnel = f0 + (1 - f0) * (1 - lo_h)**5
    diffuse = (1 - metal) * base / E_PI
    # This simplified directional term uses a Fresnel attenuation on Lambert.
    direct = no_l * (distribution * visibility * fresnel + (1 - fresnel) * diffuse)
    ambient = ao * E * diffuse
    return direct, ambient


def generate(parameters):
    bc0, r0, m0, a0, bc1, r1, m1, a1 = parameters
    y, x = np.indices((32, 32))
    seam = 8 + (y * 3) // 8 + ((y // 4) % 2)
    material = x < seam
    base = np.where(material[..., None], (*bc0, 255), (*bc1, 255)).astype(np.uint8)
    mask = np.where(material[..., None], (m0, r0, a0, 255), (m1, r1, a1, 255)).astype(np.uint8)
    flat = np.broadcast_to(np.array([128, 128, 255, 255], dtype=np.uint8), base.shape)
    return base, mask, flat


def as_color(pixels):
    return MIPS.srgb_decode(pixels[..., :3].astype(np.float64) / 255)


def check_invariants():
    base, mask, normal = generate(ASSETS["gold-rough-cloth"])
    color = as_color(base)
    values = mask.astype(np.float64) / 255
    for angles in VIEWS.values():
        direct, ambient = shade(color, values, angles)
        zeros, ones = values.copy(), values.copy()
        zeros[..., 2] = 0
        ones[..., 2] = 1
        unlit, ambient0 = shade(color, zeros, angles)
        lit, ambient1 = shade(color, ones, angles)
        assert np.array_equal(direct, unlit) and np.array_equal(direct, lit), "AO leaked into direct term"
        assert np.count_nonzero(ambient0) == 0
        assert np.allclose(ambient, ambient1 * values[..., 2:3], atol=1e-14)
        assert np.count_nonzero(ambient1[values[..., 0] == 1]) == 0, "conductor gained diffuse"
        assert np.min(direct) >= 0 and np.all(np.isfinite(direct))
    for details in ASSETS.values():
        for color_bytes, rough, metal, ao in (details[:4], details[4:]):
            cb = np.broadcast_to(np.asarray((*color_bytes, 255), dtype=np.uint8), (32, 32, 4))
            mb = np.broadcast_to(np.asarray((metal, rough, ao, 255), dtype=np.uint8), (32, 32, 4))
            for b, m in MIPS.build_levels(cb, mb, normal, "mro", "srgb", "rgb"):
                assert np.all(b == cb[0, 0]) and np.all(m == mb[0, 0]), "pure material endpoint drifted"


def rms(value):
    return float(np.sqrt(np.mean(value**2)))


def metrics(name, parameters):
    base, mask, normal = generate(parameters)
    color0 = as_color(base)
    material0 = mask.astype(np.float64) / 255
    coverage = material0[..., 0:1].copy()
    paired = list(MIPS.build_levels(base, mask, normal, "mro", "srgb", "rgb"))
    assert np.array_equal(paired[0][0], base) and np.array_equal(paired[0][1], mask)
    baseline_b, baseline_m = color0, mask.astype(np.float32) / 255
    reference = {view: shade(color0, material0, angles) for view, angles in VIEWS.items()}
    for n, (fitted_color, fitted_mask) in enumerate(paired[1:], 1):
        baseline_b, baseline_m, coverage = tuple(MIPS.reduce2(a) for a in (baseline_b, baseline_m, coverage))
        # The control is independently box-filtered linear RGB and each scalar
        # mask channel, then uploaded with the same 8-bit quantization.
        base_box = as_color(MIPS.quantize(MIPS.srgb_encode(baseline_b)))
        mask_box = MIPS.quantize(baseline_m).astype(np.float64) / 255
        base_fit, mask_fit = as_color(fitted_color), fitted_mask.astype(np.float64) / 255
        mixed = (coverage[..., 0] > 0) & (coverage[..., 0] < 1)
        assert np.any(mixed), "Expected at least one mixed texel in each mip"
        assert np.array_equal(mask_box[..., 0], mask_fit[..., 0]), "control and paired metal coverage differ"
        assert np.array_equal(mask_box[..., 2], mask_fit[..., 2]), "control and paired AO differ"
        for view, angles in VIEWS.items():
            ref_d, ref_a = reference[view] = tuple(MIPS.reduce2(v) for v in reference[view])
            box_d, box_a = shade(base_box, mask_box, angles)
            fit_d, fit_a = shade(base_fit, mask_fit, angles)
            control_direct = (box_d - ref_d)[mixed]
            fitted_direct = (fit_d - ref_d)[mixed]
            control_ambient = (box_a - ref_a)[mixed]
            fitted_ambient = (fit_a - ref_a)[mixed]
            control_total = rms(control_direct + control_ambient)
            fitted_total = rms(fitted_direct + fitted_ambient)
            assert math.isfinite(control_total) and math.isfinite(fitted_total)
            yield {
                "material_pair": name, "view": view, "mip": n, "mixed_pixels": int(np.sum(mixed)),
                "reference_total_rms": rms((ref_d + ref_a)[mixed]),
                "box_direct_rmse": rms(control_direct), "paired_direct_rmse": rms(fitted_direct),
                "box_ambient_rmse": rms(control_ambient), "paired_ambient_rmse": rms(fitted_ambient),
                "box_total_rmse": control_total, "paired_total_rmse": fitted_total,
                "paired_minus_box": fitted_total - control_total,
            }


def main():
    if sys.argv[1:] not in ([], ["--json"]):
        raise SystemExit("Usage: python -B Test-MaterialMix51.py [--json]")
    check_invariants()
    rows = [row for name, params in ASSETS.items() for row in metrics(name, params)]
    assert len(rows) == 40
    if sys.argv[1:]:
        print(json.dumps(rows, indent=2))
    else:
        writer = csv.DictWriter(sys.stdout, fieldnames=list(rows[0]))
        writer.writeheader()
        writer.writerows(rows)
    # Deliberately report regressions too; not asserting a performance or
    # visual-quality win relative to an arbitrary single-lobe projection.
    better = sum(row["paired_minus_box"] < 0 for row in rows)
    worse = sum(row["paired_minus_box"] > 0 for row in rows)
    print(f"PASS: pure endpoints and direct AO isolation; {better}/{len(rows)} cases lower total RGB RMSE, "
          f"{worse}/{len(rows)} higher. Diagnostic model only; no runtime claim.", file=sys.stderr)


if __name__ == "__main__":
    main()
