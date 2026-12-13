"""Run CLI round-trip and failure fixtures for separate Metal/Rough/AO maps."""
from pathlib import Path
import subprocess
import sys
import tempfile

import numpy as np
from PIL import Image, PngImagePlugin
from runpy import run_path

tools = Path(__file__).parent
core = run_path(str(tools / "Build-MaterialMips.py"))
L = core["LAYOUTS"]

with tempfile.TemporaryDirectory() as work:
    root = Path(work)
    channels = dict(metallic=[[255, 0], [191, 64]], roughness=[[24, 192], [73, 100]], AO=[[20, 255], [96, 240]])
    alpha = [[33, 40], [68, 83]]
    maps = {}
    for key, values in (*channels.items(), ("alpha", alpha)):
        path = maps[key] = root / (key + ".png")
        Image.fromarray(np.asarray(values, dtype=np.uint8)).save(path)
    gloss = root / "gloss.png"
    Image.fromarray(255 - np.asarray(channels["roughness"], dtype=np.uint8)).save(gloss)
    base, norm = (root / f"{name}.png" for name in ("base", "norm"))
    Image.fromarray(np.asarray([[[222, 160, 83, 255]] * 2] * 2, dtype=np.uint8)).save(base)
    Image.fromarray(np.asarray([[[128, 128, 255, 255]] * 2] * 2, dtype=np.uint8)).save(norm)
    for layout, role in [("mro", "unused"), ("mro", "height"), ("orm", "unused"), ("rmaos", "cs-f0"), ("rmaos", "native-specular")]:
        job = root / f"{layout}-{role}"
        job.mkdir()
        tag = "_height_mro" if role == "height" else "_" + layout
        name = f"fixture{tag}.dds"
        output = job / name
        cmd = [sys.executable, "-B", str(tools / "Pack-MaterialMask.py"),
               "--metallic", str(maps["metallic"]), "--gloss", str(gloss), "--ao", str(maps["AO"]),
               "--output", str(output), "--layout", layout, "--alpha-role", role]
        if role != "unused":
            cmd += ["--alpha", str(maps["alpha"])]
        subprocess.run(cmd, check=True, capture_output=True)
        known = np.stack([channels[key] for key in L[layout]] + [alpha if role != "unused" else [[255]*2]*2], axis=-1).astype(np.uint8)
        given = job / name.replace(".dds", ".png")
        Image.fromarray(known).save(given)
        built = [job / key for key in ("packed", "split")]
        for source, dest in zip((given, output), built):
            core["build_asset"](base, source, norm, dest, layout, role, "linear", "rgb")
        assert all((built[0] / f).read_bytes() == (built[1] / f).read_bytes() for f in (name, "base.dds"))
        assert subprocess.run(cmd, capture_output=True).returncode != 0
        assert np.array_equal(core["decode"](output)[0], known)
        if layout == "orm":
            mismatch = job / "wrong-mro"
            try:
                core["build_asset"](base, output, norm, mismatch, "mro", "unused", "linear", "rgb")
                raise AssertionError("A runtime filename/layout mismatch must refuse")
            except ValueError as e:
                assert "Filename advertises ORM" in str(e) and not mismatch.exists()
        if layout == "rmaos":
            invalid = cmd[:-2]
            invalid[invalid.index(role)] = "unused"
            invalid[invalid.index(str(output))] = str(job / "new_rmaos.dds")
            assert b"interpreted as specular" in subprocess.run(invalid, capture_output=True).stderr
        bad = job / ("invalid" + tag + ".dds")
        badargs = cmd[:]
        badargs[badargs.index(str(output))] = str(bad)
        tagged = job / "tagged.png"
        info = PngImagePlugin.PngInfo()
        info.add(b"sRGB", b"\0")
        Image.fromarray(np.asarray(channels["AO"], dtype=np.uint8)).save(tagged, pnginfo=info)
        badargs[badargs.index(str(maps["AO"]))] = str(tagged)
        assert subprocess.run(badargs, capture_output=True).returncode != 0 and not bad.exists()

print("PASS: split/packed byte-identical base and mask at all mips for MRO (unused/height), ORM and RMAOS (CS/native); gloss inversion, tagged scalar rejection, no overwrite")
