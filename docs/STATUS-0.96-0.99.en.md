# NativePBR 0.96–0.99 · Implementation status and open issues

[简体中文](STATUS-0.96-0.99.zh-CN.md) | **English** · [Home](../README.en.md) · [Roadmap](ROADMAP.en.md)

This report covers **0.99 RC History3 (H3)**. Copies included with earlier releases also describe H3. A public release makes the build available for download. The 1.00 stability and acceptance criteria remain separate.

The test environment used Skyrim SE 1.5.97, SKSE 2.0.20 and ENB 0.505. H3 release tests ran at a fixed native resolution of 2560×1600. The evidence below includes earlier diagnostic builds as well as H3. Only some of the targeted tests have been repeated on the H3 release binary.

## 0.96 · Frame timing and shimmer reduction

The renderer distinguishes current, previous and unverified resources. It supports reprojection, depth rejection, history resets and gradual recovery after cuts. H2 checks the source viewport. H3 uses one lighting transition time per frame and fixes the zero-confidence endpoint.

- [ ] **Measure shimmer reduction.** A previous slow-pan comparison used 83 aligned frame pairs per setting. High-frequency differences were 4.128 with default material anti-aliasing and 4.130 with it off. This is too small to establish a clear improvement. Repeat with a stationary camera, slow pans, rapid turns and pullbacks. Record detail loss, glints and ghosting.
- [ ] **Separate sources of variation.** Isolate TAA, blue noise, post-process dithering, sharpening and probe updates. Assets with baked normal variance still need the appropriate flag. Automatic detection does not cover all third-party maps.
- [ ] **Improve diagnostics.** Examine extreme highlights, distant pixel coverage and reasons for history rejection. Some detailed counters exist only in test builds.

## 0.97 · Indirect lighting and ambient occlusion

The shader separates several forms of ambient occlusion (AO) and leaves final compositing to ENB. In targeted tests with screen-space indirect lighting (SSIL) off, the peak color difference against the zero-contribution path was zero in both indoor and outdoor steady-state samples. With SSIL on, both scenes showed a nonzero contribution.

- [ ] **Calibrate fill and occlusion.** Some weights remain empirical. Compare indoor and outdoor measurements, strongly tinted interior image-based lighting (IBL), sky and ground colors, weather transitions and the first frame after a cut.
- [ ] **Verify microshadows in game.** Offline tests exercise the enabled path. Some in-game presets had it switched off.
- [ ] **Improve dark-metal visibility at night.** The dark scene also occurred with NativePBR disabled. On a clear night in Riverwood with H3, changing only the ENB night contrast from 1.2 to 1.0 reduced fully black pixels from 53.12% to 12.76%. Median grayscale was still only 4. This comparison applies to one preset. The installer leaves ENB settings unchanged.

## 0.98 · Skylighting and layered shadows

Write masks and blending were checked for the target ENB version. Skylighting writes to R and long shadows write to G. The current skylighting source is retained to avoid darkening sunlight, emission and point lights twice. Samples include a gatehouse, a torch and emissive equipment.

- [ ] **Measure shadow transitions.** Record frame-by-frame luminance for moving cloud shadows, distant terrain and characters crossing building shadows. Look for dark outlines, flicker and double darkening.
- [ ] **Check overlapping lights.** With multiple point lights and emission active, test sun visibility, diffuse skylight, environment specular and microshadows independently. Keep the current algorithm where measurements do not justify a change.

## 0.99 · SSR, dynamic cubemaps and GGX

Hybrid reflections are optional and experimental. They combine screen-space reflection (SSR) history, dynamic probes, local room projection, GGX filtering and separate base, clear-coat and water-film layers. The game and ENB must provide the necessary resources and an effective reflection strength. The example configuration disables NativePBR's own probe by default.

- [ ] **Calibrate local projection and fallback.** Measure box-projection error at different room positions. Test continuity near screen edges, occlusion, misses and camera turns. In a narrow offline sweep after H3, crossing the ray-origin boundary and moving a hit across a light–dark edge each produced a single-step change of about 0.493. This is not a screen-wide in-game error estimate. The published builds contain no subsequent fix.
- [ ] **Separate layers and roughness.** Sweep intermediate roughness values and isolate clear coat, wetness and water film. The tested pauldrons showed no persistent duplicate highlights. More materials and light combinations need coverage.
- [ ] **Test missing ENB resources and GPU spikes.** At a fixed rainy viewpoint, median GPU time for one draw was 55.07 µs for the base, 77.14 µs with clear coat and 91.49 µs with wetness and water film added. One history snapshot series reached 5.84 ms at P95. Its 13 samples are insufficient to estimate sustained cost.

## Remaining release criteria

1. Complete the four areas above covering reflections, indirect lighting, shimmer reduction and shadow continuity.
2. Measure performance and stability separately. Record long frame times, VRAM, committed memory, transition peaks and abnormal exits. Earlier continuous capture runs stalled. Capture completed after moving readback to the Present callback, but the cause remains unknown.
3. Use the same final DLL and shader set to rerun representative scenes, toggles, save loads, perspective switches and fallback cases. All 288 packaged H3 shaders passed WARP creation tests. Three in-game release runs cover only part of the full scene matrix.

Dynamic resolution and upscalers are outside H3 acceptance. Runtime scaling produced repeated tiles even with the plugin disabled. The issue remains unresolved. Full modlist, DLSS and cross-environment testing are part of future support evaluation. The [roadmap](ROADMAP.en.md) tracks 0.95 and 0.99.1 onward separately.
