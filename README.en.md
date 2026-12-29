# NativePBR · Equipment materials and ENB lighting for Skyrim SE

[简体中文](README.md) | **English**

**Current release: 0.99 RC History3 (H3)**

NativePBR is an SKSE64 plugin that adds physically based rendering to equipment with compatible Environment Map materials. Set roughness, reflections and occlusion separately for plate armor, leather and cloth, then add layers such as clear coat, fuzz or rainwater. Equipment needs compatible meshes and textures. Installing the plugin alone will not convert every item.

**[Download H3 for MO2](https://github.com/assafsadgmcgb/NativePBR/releases/download/v0.99-rc-history3/NativePBR-0.99-RC-History3-Candidate.zip)** · [Release notes and checksums](https://github.com/assafsadgmcgb/NativePBR/releases/tag/v0.99-rc-history3) · [All releases](https://github.com/assafsadgmcgb/NativePBR/releases)

[Installation](#install) · [Features](#features) · [Material setup](#materials) · [Settings and troubleshooting](#settings) · [Known limitations](#limits) · [Roadmap](#roadmap) · [Build from source](#build)

> H3 is a public release candidate. Try it in a separate MO2 profile first. Hybrid reflections are experimental and can be disabled. We recommend a fixed native resolution. See [0.96–0.99 implementation status and open issues](docs/STATUS-0.96-0.99.en.md) for test coverage.

<a id="install"></a>
## Installation and upgrades

| Component | H3 requirements and test coverage |
| --- | --- |
| Game | Windows x64, Steam edition of Skyrim Special Edition **1.5.97**. This DLL targets that runtime. It does not support 1.6.x or VR. |
| Launcher | SKSE64 **2.0.20**. Launch SKSE through Mod Organizer 2 (MO2). |
| Lighting | Tested with **ENB 0.505**. Keep your ENB preset and its weather and lighting dependencies. ENB is not bundled. Other versions are unverified. |
| Equipment | Use at least one item configured for NativePBR, or follow the material guide below. |
| Optional menu | SKSE Menu Framework provides the in-game settings panel in Chinese. You can edit the INI without it. |
| Validation | The H3 release package completed three in-game regression runs at a fixed native resolution of 2560×1600. Dynamic resolution, DLSS and other upscalers were outside this test scope. |

### Install with MO2

1. Download **NativePBR-0.99-RC-History3-Candidate.zip** from the [H3 release](https://github.com/assafsadgmcgb/NativePBR/releases/tag/v0.99-rc-history3). The Source code archives are for development.
2. Before upgrading, back up your `NativePBR.ini` and `WatchedNifs.txt`. Install the ZIP as a separate mod. Its root should contain `SKSE`. Disable older NativePBR versions and keep their files for rollback.
3. In MO2's **Data** tab, check which mod supplies the files below. The DLL and all three shader sets must come from the same build. Main, Basic and Dry each contain 96 shaders, for 288 total. Check whether `overwrite` or another mod overrides your settings or individual shaders.
4. You can start with the defaults. To configure the plugin manually, copy the example to `SKSE/Plugins/NativePBR.ini` in a separate configuration mod. Merge changes into existing personal settings. The example file does not overwrite them.
5. Launch through SKSE, equip a compatible item and switch to third person to inspect the lighting and reflections. Check the log as described below before enabling optional effects one at a time.

| Path relative to the game's Data directory | Contents |
| --- | --- |
| `SKSE/Plugins/NativePBR.dll` | SKSE plugin |
| `SKSE/Plugins/NativePBR/` | Main shaders, technique mappings, and the `Basic/` and `Dry/` variants |
| `SKSE/Plugins/NativePBR/NativePBR.example.ini` | [Example settings](config/NativePBR.example.ini) |
| `SKSE/Plugins/NativePBR.ini` | Your active settings file, next to the DLL |
| `SKSE/Plugins/NativePBR/WatchedNifs.txt` | Optional [NIF watch list](config/WatchedNifs.txt), read at startup |

**Rollback.** Exit the game, disable H3, restore the previous mod, settings and priority, then check the DLL and shader sources again. Always switch the full set together. H2 and H3 shaders are not interchangeable.

<details>
<summary>Verify the H3 package and DLL with SHA-256</summary>

Open PowerShell in your downloads directory and run the following command.

~~~powershell
Get-FileHash -Algorithm SHA256 -LiteralPath .\NativePBR-0.99-RC-History3-Candidate.zip
~~~

- Installation ZIP — `b370b63b669da0b00f4799cad0499519533a6681e6bc50a063fc63a584c84f18`
- Extracted NativePBR.dll — `bf6cce627a80e090eac9a02c0c776034453d6af7a4829a7fb6abdc4a18f2c7a3`

</details>

<a id="features"></a>
## H3 features

| System | What it does | Requirements and limits |
| --- | --- | --- |
| Core PBR | Metalness, roughness, GGX microfacet highlights, Fresnel, BRDF lookup tables, normals, bent normals, emission and highlight hue preservation | Use the correct NIF material and channel layout. Override settings per mask. |
| Advanced materials | Anisotropy, tinted clear coat with its own normal map, fuzz, glints, thin transmission and approximate scattering | Configure per material for brushed metal, lacquer and fabric. Dedicated skin scattering is outside this feature set. |
| Parallax | Height tracing, intersection refinement, angle and distance fades, and original UVs for opacity | Requires a supported technique and height mask. Advanced parallax self-shadowing is planned. |
| Environment reflections | Static cubemaps, ENB dynamic cubemaps, GGX filtering, NativePBR dynamic probes, room volumes and local projection | Configure native probes and room maps separately. Missing room maps fall back to available sources. |
| Experimental hybrid reflections | Combines screen-space reflection (SSR) history, scene ray queries and environment reflections. The base, clear coat and water film have independent directions and roughness. | Requires game SSR, ENB Reflection, an effective Amount and valid history. An Amount of zero suppresses that contribution. |
| Indirect light and occlusion | Separates material, vertex, screen-space and specular occlusion. Supports microshadows, dark-metal compensation, cavity fill and outdoor daylight fill. | Uses ENB AO, indirect light, skylighting and image-based lighting (IBL) tint to limit duplicate fill. ENB handles final compositing. |
| Lights | Directional lights, point lights, approximate bounce, emitter radius, Lamplighter routing and integration with specific mesh-light versions | Activation depends on version and available resources. Coverage of spell and particle lights is incomplete. |
| Weather and wetness | Weather blending, rain response, runoff, droplet normals, puddles, approximate shelter, porosity and a separate water film | Enable wetness and configure each material. Persistent absorption, drying and immersion are incomplete. |
| Image stability | Specular anti-aliasing, normal variance filtering, motion reprojection, depth rejection, history expiry, resets and fades | Handles perspective changes, teleportation and save loads. More materials need testing to quantify shimmer reduction. |
| Editing and diagnostics | Day, night and interior settings, material previews, debug views, loose DDS and watched NIF material reloading, mask and mip tools | Some per-draw statistics are development-only. The release DLL omits extra timing and readback code. |

### What changed from H2 to H3?

H2 checks the source viewport, rejects mismatched reflection history and gradually restores its weight. H3 uses a common time for lighting transitions within a frame and sets confidence to exactly zero on full rejection. H3 keeps the existing AO, screen-space indirect lighting (SSIL) and IBL strengths. It leaves your nighttime ENB settings untouched.

<a id="materials"></a>
## Set up an equipment material

Use an Environment Map material on a compatible NIF shape. With zero-based slot numbers, slot 4 can hold the environment cubemap and slot 5 holds the environment mask DDS. Match the filename suffix to the packed channels. Renaming a texture does not rearrange its channels.

| Mask suffix | R | G | B | Alpha |
| --- | --- | --- | --- | --- |
| `_mro.dds` | Metalness | Roughness | AO | Ignored for height |
| `_orm.dds` | AO | Roughness | Metalness | Ignored for height |
| `_rmaos.dds` | Roughness | Metalness | AO | Dielectric F0 multiplier by default. Change RmaosMode to select a different interpretation. |
| `_height_mro.dds` | Metalness | Roughness | AO | Height, with white at the highest point. Requires a parallax-capable variant. |

To add clear coat to a pauldron that already uses an MRO mask, add a section like this to your personal INI. Use an unused section number and replace the example path with the mask the pauldron actually uses.

~~~ini
[Material.1]
Mask=textures/armor/example/shoulder_mro.dds
CoatWeight=0.35
CoatRoughness=0.20
~~~

Inspect the base material from the same angle before enabling the coat, then change one setting at a time. Use the complete Data-relative path to avoid matching unrelated files with the same name. See [Material parameters (Chinese)](tools/Parameters.zh-CN.md), [Material mips (Chinese)](tools/MaterialMips.zh-CN.md) and the [mask packing tool](tools/Pack-MaterialMask.py).

<a id="settings"></a>
## Settings and troubleshooting

With SKSE Menu Framework installed, open **NativePBR → Lighting 光照与材质**. Click **保存设置** (Save settings) to write the INI. Restart the game after changing ENB hooks or startup compatibility settings.

| Goal | Starting point in the example INI |
| --- | --- |
| Specular AA and dark metals | `[Surface]` has `SpecularAA=1.15` and `DarkMetalReflection=0.65`. Check that a valid reflection source exists first. |
| Microshadows | `[Surface]` has `MicroShadows=0`, off by default. |
| Dynamic probes | `[Probe]` has `Enabled=0`. Enable the probe under **动态反射与环境光** (Dynamic reflections and ambient lighting). ENB dynamic cubemaps have a separate control. |
| Wetness and water film | `[Wetness]` starts at `Weight=0`. Raise the wetness weight, then adjust `WaterFilm`, `WaterRoughness` and `Porosity` per material. |
| Room reflections | Configure the cell, bounds, fade distance and `ReflectionMap` under `[SkyVolume]`. Set `LocalReflection` above zero on the material. |
| ENB reflections and indirect light | Check `EnbReflectionFilter`, `EnbIndirectBalance`, `EnbScreenLighting`, `EnbSkylightField` and `EnbIblTint` under `[Compatibility]`. Disabling reflection filtering also affects history sampling. |

**How do I know it works?** Open `%TEMP%\NativePBR.log` after launching. If you set the `NATIVEPBR_LOG` environment variable, use that path instead.

- **No load message.** Check the runtime, SKSE launch entry and winning DLL in MO2. H3 still logs `NativePBR 0.99-dev F ENB lighting: SKSE plugin loaded.` Use the DLL checksum above to distinguish H2 from H3.
- **The plugin loads but the item looks unchanged.** Bring the item into view and search for `activated named MRO material` or the corresponding ORM or RMAOS message. This confirms activation of that layout somewhere in the scene. Check the specific item's slot 5, suffix, winning files and shader technique.
- **Missing menu or settings do not stick.** Check SKSE Menu Framework and font support. The INI works without the menu. Check the active file path and MO2's `overwrite` directory.
- **Metal looks too dark.** Check roughness and metalness channels, reflection strength and the environment map. Nighttime contrast in the ENB preset can also crush shadows. Compare against a copy and keep the original preset intact.

<a id="limits"></a>
## Known limitations and remaining tests

| Area | Open work |
| --- | --- |
| 0.96 Shimmer reduction | Expand stationary, slow pan, fast turn and pullback comparisons. Isolate sharpening, dithering and probe updates. Existing slow pans show no clear benefit from material AA. |
| 0.97 Indirect lighting | Calibrate interior and exterior fill. Test tinted interior IBL, microshadows, weather transitions and dark metals at night. The original preset can still lose shadow detail. |
| 0.98 Shadows | Inspect moving cloud shadows, distant terrain, eaves and overlapping point lights frame by frame for flicker and double darkening. |
| 0.99 Reflections | Offline tests found abrupt changes when ray origins cross the screen boundary or hits cross a light–dark edge. H3 does not fix these. Check local projection, roughness transitions, occlusion fallback and duplicate highlights on clear coat and water. |
| Performance and stability | Investigate history snapshot time spikes and earlier capture stalls. Compare frame times, VRAM and resource growth. A single draw time cannot predict whole-frame performance. |
| Final regression | Run representative materials, weather, interiors, exteriors, save loads and fallback cases with one final DLL and shader set. Earlier targeted tests do not establish full H3 coverage. |

Changing render scale at runtime caused repeated image tiles even with the plugin disabled. The cause remains unknown. See [implementation status and open issues](docs/STATUS-0.96-0.99.en.md) for measurements and acceptance criteria.

<a id="roadmap"></a>
## Development roadmap

These milestones describe planned work. Version numbers do not imply release dates. See the [full 0.95–2.50 roadmap](docs/ROADMAP.en.md).

| Milestone | Goal |
| --- | --- |
| 0.95 | Distinguish fixed memory overhead from sustained growth. |
| 0.96–0.99 | Refine timing, lighting, shadows and hybrid reflections. Complete performance and scene regression tests. |
| 0.99.1–0.99.4 | Automatic Complex Material compatibility, advanced parallax self-shadowing, ENB wetness integration and dynamic lights. |
| 0.99.5–1.00 | Performance, stability, settings migration, compatibility diagnostics and release acceptance. |
| 1.10–1.70 | Weather, characters, equipment materials, immersion, intelligent material matching, performance management and multiple ENB versions. |
| 2.00–2.50 | Extend coverage to buildings, terrain, vegetation, creatures, special materials and cross-scene lighting. |

<a id="build"></a>
## Build from source and past releases

Use VS 2022 x64 Build Tools, the Windows SDK and PowerShell 7. Download the [H3 source](https://github.com/assafsadgmcgb/NativePBR/tree/v0.99-rc-history3) or use this branch. Extract the matching installation ZIP into a separate reference directory. From the source root, run the following command. The directory argument must directly contain `techniques.txt`, `Basic` and `Dry`.

~~~powershell
.\build.cmd "D:\Reference\SKSE\Plugins\NativePBR"
~~~

The build writes to `build/staging/SKSE`. Keep it separate from your live game and MO2 mods. Third-party code includes the [aers Lighting reference](https://github.com/aers/Skyrim-SE-Shader-Tools/tree/b54d184a5c3acc25c60e6666a46c68b09a3759ed) ([license](vendor/aers/LICENSE)) and [MinHook](vendor/MinHook/LICENSE.txt).

**Past releases** · [H2](https://github.com/assafsadgmcgb/NativePBR/releases/tag/v0.99-rc-history2) · [0.94](https://github.com/assafsadgmcgb/NativePBR/releases/tag/v0.94-dev) · [0.93](https://github.com/assafsadgmcgb/NativePBR/releases/tag/v0.93-dev) · [0.92](https://github.com/assafsadgmcgb/NativePBR/releases/tag/v0.92-dev) · [0.60 Diagnostics](https://github.com/assafsadgmcgb/NativePBR/releases/tag/v0.60-dev) · [0.33](https://github.com/assafsadgmcgb/NativePBR/releases/tag/v0.33)

**Archive** · [0.60 notes (Chinese)](https://github.com/assafsadgmcgb/NativePBR/blob/v0.60-dev/docs/0.60-dev.zh-CN.md) · [Older user guide (Chinese)](https://github.com/assafsadgmcgb/NativePBR/blob/v0.60-dev/docs/usage.zh-CN.md) · [0.33 gameplay video](https://github.com/user-attachments/assets/12f35a6b-825e-4da4-aed1-0bcbc9157e8d) · [Download 0.33 demo MP4](https://github.com/assafsadgmcgb/NativePBR/releases/download/v0.33/NativePBR-demo.mp4) · [Optional PGLite build](https://github.com/assafsadgmcgb/PGPatcher/releases/tag/pglite-2.4.0-nativepbr.1)
